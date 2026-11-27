/*
 * jinlonsof - Sound Open Firmware DSP driver for Comet Lake Chromebooks
 * (milestone 1: boot the DSP and receive FW_READY).
 */
#include "driver.h"

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject, _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, JsofEvtDeviceAdd);
    JSOF_LOG("DriverEntry");
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}

NTSTATUS
JsofEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = JsofEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = JsofEvtReleaseHardware;
    pnp.EvtDeviceSelfManagedIoInit = JsofEvtSelfManagedIoInit;
    pnp.EvtDeviceD0Exit = JsofEvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_OBJECT_ATTRIBUTES attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, JSOF_CONTEXT);

    WDFDEVICE device;
    NTSTATUS status = WdfDeviceCreate(&DeviceInit, &attr, &device);
    if (!NT_SUCCESS(status)) {
        JSOF_LOG("WdfDeviceCreate failed 0x%x", status);
        return status;
    }

    PJSOF_CONTEXT ctx = JsofGetContext(device);
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->Device = device;
    return STATUS_SUCCESS;
}

NTSTATUS
JsofEvtPrepareHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Raw, _In_ WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    PJSOF_CONTEXT ctx = JsofGetContext(Device);

    NTSTATUS status = WdfFdoQueryForInterface(Device, &GUID_ADSP_BUS_INTERFACE,
        (PINTERFACE)&ctx->Bus, sizeof(ADSP_BUS_INTERFACE), 1, NULL);
    if (!NT_SUCCESS(status)) {
        JSOF_LOG("ADSP bus interface query failed 0x%x", status);
        JsofReportStage(ctx, JsofStageNone, status);
        return status;
    }
    if (ctx->Bus.Size < sizeof(ADSP_BUS_INTERFACE) || !ctx->Bus.GetResources) {
        JSOF_LOG("ADSP bus interface too small (%u)", ctx->Bus.Size);
        return STATUS_REVISION_MISMATCH;
    }
    ctx->BusAcquired = TRUE;
    JSOF_LOG("ADSP interface v%u, controller dev 0x%04x", ctx->Bus.Version, ctx->Bus.CtlrDevId);
    JsofReportStage(ctx, JsofStageInterface, STATUS_SUCCESS);

    NHLT_INFO nhlt = { 0 };
    BUS_INTERFACE_STANDARD pciConfig = { 0 };
    PVOID ppcap = NULL;
    status = ctx->Bus.GetResources(ctx->Bus.Context, &ctx->HdaBar, &ctx->DspBar, &ppcap, &nhlt, &pciConfig);
    if (!NT_SUCCESS(status)) {
        JSOF_LOG("GetResources failed 0x%x", status);
        JsofReportStage(ctx, JsofStageInterface, status);
        return status;
    }
    ctx->PpCap = (PUINT8)ppcap;
    if (!ctx->DspBar.Base.Base || ctx->DspBar.Len < 0x100000 || !ctx->PpCap) {
        JSOF_LOG("missing DSP resources: bar4=%p len=0x%x ppcap=%p", ctx->DspBar.Base.Base, ctx->DspBar.Len, ctx->PpCap);
        JsofReportStage(ctx, JsofStageInterface, STATUS_DEVICE_CONFIGURATION_ERROR);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    JSOF_LOG("BAR0=%p/0x%x BAR4=%p/0x%x ppcap=%p", ctx->HdaBar.Base.Base, ctx->HdaBar.Len,
        ctx->DspBar.Base.Base, ctx->DspBar.Len, ctx->PpCap);
    JsofReportStage(ctx, JsofStageResources, STATUS_SUCCESS);

    status = JsofLoadFirmwareFile(ctx);
    if (!NT_SUCCESS(status)) {
        JsofReportStage(ctx, JsofStageResources, status);
        return status;
    }
    JsofReportStage(ctx, JsofStageFirmwareFile, STATUS_SUCCESS);

    /* CsAudio provider for the codec drivers (non-fatal if it fails) */
    NTSTATUS cs = JsofCsAudioInit(&ctx->CsAudio);
    JsofRegSetULong(ctx, L"CsAudioStatus", (ULONG)cs);
    return STATUS_SUCCESS;
}

/*
 * One-shot arming: the DSP boot is only attempted when
 * HKLM\SYSTEM\CurrentControlSet\Services\jinlonsof\Parameters\ArmBoot == 1.
 * The flag is cleared and flushed to disk BEFORE the attempt, so a crash
 * during bring-up cannot turn into a boot loop.
 */
static ULONG JsofConsumeArmFlag(_In_ WDFDEVICE Device)
{
    WDFKEY key;
    ULONG armed = 0;
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, L"ArmBoot");

    NTSTATUS status = WdfDriverOpenParametersRegistryKey(WdfDeviceGetDriver(Device),
        KEY_READ | KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (!NT_SUCCESS(status)) {
        JSOF_LOG("cannot open Parameters key 0x%x", status);
        return 0;
    }
    if (!NT_SUCCESS(WdfRegistryQueryULong(key, &name, &armed))) {
        armed = 0;
    }
    if (armed) {
        status = WdfRegistryAssignULong(key, &name, 0);
        if (NT_SUCCESS(status)) {
            status = ZwFlushKey(WdfRegistryWdmGetHandle(key));
        }
        if (!NT_SUCCESS(status)) {
            JSOF_LOG("cannot clear ArmBoot (0x%x), refusing to boot DSP", status);
            armed = 0;
        }
    }
    WdfRegistryClose(key);
    return armed;
}

NTSTATUS
JsofEvtSelfManagedIoInit(_In_ WDFDEVICE Device)
{
    PJSOF_CONTEXT ctx = JsofGetContext(Device);

    ULONG armed = JsofConsumeArmFlag(Device);
    JsofRegSetULong(ctx, L"LastArm", armed);
    if (!armed) {
        JSOF_LOG("ArmBoot not set, DSP boot skipped");
        JsofReportStage(ctx, JsofStageFirmwareFile, STATUS_SUCCESS);
        return STATUS_SUCCESS;
    }

    /* Keep the HDA controller out of idle while we own the DSP. */
    if (NT_SUCCESS(ctx->Bus.SetDSPPowerState(ctx->Bus.Context, PowerDeviceD0))) {
        ctx->PowerReferenced = TRUE;
    }

    NTSTATUS status = JsofBootDsp(ctx);
    if (!NT_SUCCESS(status)) {
        JSOF_LOG("DSP boot failed 0x%x (rom status 0x%08x, rom error 0x%08x)",
            status, ctx->LastRomStatus, ctx->LastRomError);
    } else if (armed == JSOF_ARM_SPEAKER_TEST && ctx->HostBoxSize) {
        status = JsofSpeakerTest(ctx);
        JSOF_LOG("speaker test finished 0x%x", status);
    }
    /* Milestone 1: never fail the device, so the result stays readable in the registry. */
    return STATUS_SUCCESS;
}

NTSTATUS
JsofEvtD0Exit(_In_ WDFDEVICE Device, _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);
    JsofShutdownDsp(JsofGetContext(Device));
    return STATUS_SUCCESS;
}

NTSTATUS
JsofEvtReleaseHardware(_In_ WDFDEVICE Device, _In_ WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Translated);
    PJSOF_CONTEXT ctx = JsofGetContext(Device);

    JsofShutdownDsp(ctx);
    JsofCsAudioDeinit(&ctx->CsAudio);

    if (ctx->PowerReferenced) {
        (void)ctx->Bus.SetDSPPowerState(ctx->Bus.Context, PowerDeviceD3);
        ctx->PowerReferenced = FALSE;
    }
    if (ctx->ClBuffer) {
        MmFreeContiguousMemory(ctx->ClBuffer);
        ctx->ClBuffer = NULL;
    }
    if (ctx->FwData) {
        ExFreePoolWithTag(ctx->FwData, JSOF_POOL_TAG);
        ctx->FwData = NULL;
    }
    if (ctx->BusAcquired && ctx->Bus.InterfaceDereference) {
        ctx->Bus.InterfaceDereference(ctx->Bus.Context);
    }
    ctx->BusAcquired = FALSE;
    return STATUS_SUCCESS;
}
