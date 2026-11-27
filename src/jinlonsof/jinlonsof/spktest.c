/*
 * Milestone 2a: speaker test tone through SOF pipeline 7 (PCM5P -> PGA7.0 -> SSP1 -> MAX98357A).
 *
 * Sequence follows Linux SOF (pcm.c / ipc3-pcm.c / hda-pcm.c) for an HDA-platform playback:
 *   topology (pipeline 7 messages) -> amp on (CsAudio) -> host stream + PCM_PARAMS ->
 *   host DMA start, then TRIG_START -> play -> TRIG_STOP, then host DMA stop -> PCM_FREE ->
 *   DAI_CONFIG(HW_FREE) -> amp off.
 */
#include "driver.h"
#include "tplg_spk.h"

#define SPK_BUFFER_BYTES   (64 * 1024)          /* = PCM caps buffer_size_max for "Speakers" */
#define SPK_PERIODS        4
#define SPK_RATE           48000
#define SPK_CHANNELS       2
#define SPK_TONE_HZ        375                  /* 8192 frames * 375 / 48000 = 64 whole cycles: no clicks */
#define SPK_PLAY_MS        3000

/* sin(2*pi*k/128) * 2^30, k = 0..31 (first quarter); avoids floating point in the kernel. */
static const INT32 kQuarterSine[33] = {
    0, 52686014, 105245103, 157550647, 209476638, 260897982, 311690799, 361732726, 
    410903207, 459083786, 506158392, 552013618, 596538995, 639627258, 681174602, 721080937, 
    759250125, 795590213, 830013654, 862437520, 892783698, 920979082, 946955747, 970651112, 
    992008094, 1010975242, 1027506862, 1041563127, 1053110176, 1062120190, 1068571464, 1072448455, 
    1073741824
};

static INT32 sine128(UINT32 k)  /* full-scale 2^30 amplitude, period 128 */
{
    k &= 127;
    if (k <= 32) return kQuarterSine[k];
    if (k <= 64) return kQuarterSine[64 - k];
    if (k <= 96) return -kQuarterSine[k - 64];
    return -kQuarterSine[128 - k];
}

static PVOID alloc_dma(SIZE_T size)
{
    PHYSICAL_ADDRESS low = { 0 }, high, skip = { 0 };
    high.QuadPart = MAXULONG32;
    PVOID p = MmAllocateContiguousNodeMemory(size, low, high, skip, PAGE_READWRITE | PAGE_NOCACHE, MM_ANY_NODE_OK);
    if (p) RtlZeroMemory(p, size);
    return p;
}

static NTSTATUS stream_cmd(PJSOF_CONTEXT ctx, UINT32 cmd)
{
    struct j_stream s;
    RtlZeroMemory(&s, sizeof(s));
    s.hdr.size = sizeof(s);
    s.hdr.cmd = SOF_IPC_GLB_STREAM_MSG | cmd;
    s.comp_id = JSOF_PIPE7_HOST_COMP_ID;
    return JsofIpcTx(ctx, &s, sizeof(s), NULL, 0);
}

NTSTATUS JsofSpeakerTest(_In_ PJSOF_CONTEXT ctx)
{
    NTSTATUS status;
    UINT32 sent = 0;
    HANDLE stream = NULL;
    UINT8 tag = 0;
    BOOLEAN prepared = FALSE, dmaRunning = FALSE, ipcRunning = FALSE, paramsSet = FALSE, ampOn = FALSE;
    PVOID audio = NULL, pgtab = NULL;
    JSOF_SPK_STAGE stage = JsofSpkNone;

    /* 1. topology for the speaker pipeline */
    status = JsofIpcSendList(ctx, JSOF_PIPE7_SETUP, &sent);
    JsofRegSetULong(ctx, L"SpkTplgSent", sent);
    if (!NT_SUCCESS(status)) {
        JSOF_LOG("pipeline 7 setup failed at message %u (cmd 0x%08x, err %d)", sent, ctx->IpcLastCmd, ctx->IpcLastError);
        goto out;
    }
    stage = JsofSpkTopology;

    /* 2. speaker amp (MAX98357A SD_MODE) via CsAudio */
    JsofRegSetULong(ctx, L"SpkAmpRegistered", (ULONG)ctx->CsAudio.SpeakerRegistered);
    JsofCsAudioNotify(&ctx->CsAudio, CSAudioEndpointTypeSpeaker, CSAudioEndpointStart);
    ampOn = TRUE;
    stage = JsofSpkAmpOn;

    /* 3. host buffer with the tone (S32_LE stereo, -20 dBFS) and its SOF page table */
    audio = alloc_dma(SPK_BUFFER_BYTES);
    pgtab = alloc_dma(PAGE_SIZE);
    if (!audio || !pgtab) {
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto out;
    }
    {
        INT32* s = (INT32*)audio;
        UINT32 frames = SPK_BUFFER_BYTES / (SPK_CHANNELS * 4);
        for (UINT32 f = 0; f < frames; f++) {
            /* phase index in 1/128 cycle units: f * 375 * 128 / 48000 = f * 1 (exact) */
            INT32 v = sine128((UINT32)((ULONGLONG)f * SPK_TONE_HZ * 128 / SPK_RATE)) / 5; /* 2^30/5 ~ -20 dBFS of 2^31 */
            s[2 * f] = v;
            s[2 * f + 1] = v;
        }
    }
    UINT32 pages = SPK_BUFFER_BYTES / PAGE_SIZE;
    for (UINT32 i = 0; i < pages; i++) {
        /* snd_sof_create_page_table: 20-bit PFNs packed 2.5 bytes apart */
        PHYSICAL_ADDRESS pa = MmGetPhysicalAddress((PUINT8)audio + (SIZE_T)i * PAGE_SIZE);
        UINT32 pfn = (UINT32)(pa.QuadPart >> PAGE_SHIFT);
        PUINT8 pt = (PUINT8)pgtab + ((5 * i) >> 1);
        UINT32 v;
        if (i & 1) {
            v = (pt[0] & 0xf) | (pfn << 4);
        } else {
            v = pfn;
        }
        RtlCopyMemory(pt, &v, 4);
    }

    /* 4. HDA host DMA stream (playback, 48 kHz, 2 ch, 32 bit) */
    {
        HDAUDIO_STREAM_FORMAT fmt = { 0 };
        fmt.SampleRate = SPK_RATE;
        fmt.ValidBitsPerSample = 32;
        fmt.ContainerSize = 32;
        fmt.NumberOfChannels = SPK_CHANNELS;
        status = ctx->Bus.GetRenderStream(ctx->Bus.Context, fmt, &stream, &tag);
        if (!NT_SUCCESS(status)) {
            stream = NULL;
            goto out;
        }
        JSOF_BDLE* bdl = NULL;
        status = ctx->Bus.PrepareDSP(ctx->Bus.Context, stream, SPK_BUFFER_BYTES, SPK_PERIODS, (PVOID*)&bdl);
        if (!NT_SUCCESS(status) || !bdl) {
            if (NT_SUCCESS(status)) status = STATUS_UNSUCCESSFUL;
            goto out;
        }
        prepared = TRUE;
        UINT32 period = SPK_BUFFER_BYTES / SPK_PERIODS;
        for (UINT32 i = 0; i < SPK_PERIODS; i++) {
            PHYSICAL_ADDRESS pa = MmGetPhysicalAddress((PUINT8)audio + (SIZE_T)i * period);
            bdl[i].addr_l = pa.LowPart;
            bdl[i].addr_h = (UINT32)pa.HighPart;
            bdl[i].size = period;
            bdl[i].ioc = 1;
        }
        KeMemoryBarrier();
        /* hda_dsp_pcm_hw_params: SPIB disabled when rewinds are allowed (default) */
        ctx->Bus.DSPDisableSPIB(ctx->Bus.Context, stream);
        JsofRegSetULong(ctx, L"SpkStreamTag", tag);
    }
    stage = JsofSpkStream;

    /* 5. PCM_PARAMS (sof_ipc3_pcm_hw_params with HDA platform params) */
    {
        struct j_pcm_params p;
        struct j_pcm_params_reply rep;
        RtlZeroMemory(&p, sizeof(p));
        p.hdr.size = sizeof(p);
        p.hdr.cmd = SOF_IPC_GLB_STREAM_MSG | SOF_IPC_STREAM_PCM_PARAMS;
        p.comp_id = JSOF_PIPE7_HOST_COMP_ID;
        p.params.hdr.size = sizeof(p.params);
        p.params.buffer.phy_addr = MmGetPhysicalAddress(pgtab).LowPart;
        p.params.buffer.pages = pages;
        p.params.buffer.size = SPK_BUFFER_BYTES;
        p.params.direction = SOF_IPC_STREAM_PLAYBACK;
        p.params.frame_fmt = SOF_IPC_FRAME_S32_LE;
        p.params.buffer_fmt = SOF_IPC_BUFFER_INTERLEAVED;
        p.params.rate = SPK_RATE;
        p.params.stream_tag = tag;
        p.params.channels = SPK_CHANNELS;
        p.params.sample_valid_bytes = 4;
        p.params.sample_container_bytes = 4;
        p.params.host_period_bytes = SPK_BUFFER_BYTES / SPK_PERIODS;
        p.params.no_stream_position = 1;    /* position comes from the HDA DPIB buffer */
        status = JsofIpcTx(ctx, &p, sizeof(p), &rep, sizeof(rep));
        if (!NT_SUCCESS(status)) {
            JSOF_LOG("PCM_PARAMS failed, err %d", ctx->IpcLastError);
            goto out;
        }
        paramsSet = TRUE;
        JsofRegSetULong(ctx, L"SpkPosnOffset", rep.posn_offset);
    }
    stage = JsofSpkParams;

    /* 6. start: host DMA first, then the DSP pipeline (IPC3 has ipc_first_on_start = false) */
    ctx->Bus.TriggerDSP(ctx->Bus.Context, stream, TRUE);
    dmaRunning = TRUE;
    status = stream_cmd(ctx, SOF_IPC_STREAM_TRIG_START);
    if (!NT_SUCCESS(status)) {
        JSOF_LOG("TRIG_START failed, err %d", ctx->IpcLastError);
        goto out;
    }
    ipcRunning = TRUE;
    stage = JsofSpkRunning;

    /* 7. play, sampling the DMA position */
    {
        UINT32 pos[6] = { 0 };
        for (int i = 0; i < 6; i++) {
            JsofSleepUs(SPK_PLAY_MS * 1000 / 6);
            pos[i] = ctx->Bus.StreamPosition(ctx->Bus.Context, stream);
        }
        JsofRegSetULong(ctx, L"SpkPos1", pos[0]);
        JsofRegSetULong(ctx, L"SpkPos3", pos[2]);
        JsofRegSetULong(ctx, L"SpkPos6", pos[5]);
        JSOF_LOG("positions %u %u %u %u %u %u", pos[0], pos[1], pos[2], pos[3], pos[4], pos[5]);
    }

out:
    /* stop: DSP pipeline first, then host DMA */
    if (ipcRunning) {
        NTSTATUS s2 = stream_cmd(ctx, SOF_IPC_STREAM_TRIG_STOP);
        if (!NT_SUCCESS(s2) && NT_SUCCESS(status)) status = s2;
    }
    if (dmaRunning) {
        ctx->Bus.TriggerDSP(ctx->Bus.Context, stream, FALSE);
    }
    if (paramsSet) {
        NTSTATUS s2 = stream_cmd(ctx, SOF_IPC_STREAM_PCM_FREE);
        if (!NT_SUCCESS(s2) && NT_SUCCESS(status)) status = s2;
        s2 = JsofIpcTx(ctx, JSOF_PIPE7_DAI_CONFIG_HW_FREE, sizeof(JSOF_PIPE7_DAI_CONFIG_HW_FREE), NULL, 0);
        if (!NT_SUCCESS(s2) && NT_SUCCESS(status)) status = s2;
    }
    if (ampOn) {
        JsofCsAudioNotify(&ctx->CsAudio, CSAudioEndpointTypeSpeaker, CSAudioEndpointStop);
    }
    if (stream) {
        if (prepared) {
            (void)ctx->Bus.CleanupDSP(ctx->Bus.Context, stream);
        }
        (void)ctx->Bus.FreeStream(ctx->Bus.Context, stream);
    }
    if (audio) MmFreeContiguousMemory(audio);
    if (pgtab) MmFreeContiguousMemory(pgtab);

    if (NT_SUCCESS(status) && stage == JsofSpkRunning) {
        stage = JsofSpkDone;
    }
    JsofRegSetULong(ctx, L"SpkStage", (ULONG)stage);
    JsofRegSetULong(ctx, L"SpkStatus", (ULONG)status);
    JsofRegSetULong(ctx, L"IpcLastCmd", ctx->IpcLastCmd);
    JsofRegSetULong(ctx, L"IpcLastError", (ULONG)ctx->IpcLastError);
    JsofRegSetULong(ctx, L"IpcRxCount", ctx->IpcRxCount);
    JsofRegSetULong(ctx, L"IpcLastRx", ctx->IpcLastRx);
    return status;
}
