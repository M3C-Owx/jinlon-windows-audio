# Third-Party Licenses & Notices

This repository combines original code with permissive open-source components.
No proprietary or paid third-party binaries are included.

## 1. `src/jinlonaudio/` — Microsoft Public License (MS-PL)
- Derived from Microsoft's `SimpleAudioSample` Windows Driver Sample.
- Copyright (c) Microsoft Corporation.
- WaveRT stream zero-divide guards, `MapAllocatedPages` `NULL` check, early timer teardown, and `m_PositionSpinLock` hardening ported from https://github.com/echoforgeteam-cell/jinlon-windows-audio (branch `echoforgeteam-cell-guard-zero-divide-bsod`, commits `edbaac8`, `bfa0790`, `7f8fb8a`), with additional non-paged code-segment and `SetState` fixes.
- Full license text: `src/jinlonaudio/LICENSE-MS-PL.txt`.

## 2. `src/sklhdaudbus/` — BSD-3-Clause License
- Derived from `coolstar/sklhdaudbus` (Copyright 2024 CoolStar).
- Modifications: disabled legacy HDA codec child enumeration (`g_JinlonEnumerateHdaCodecs = FALSE`)
  so the Intel SST DSP child PDO is handled cleanly on Jinlon.
- Modifications (v1.0.8):
  - HVCI / Memory Integrity hardening: defined `POOL_NX_OPTIN 1`, switched pool allocations to
    `NonPagedPoolNx`, added `NULL` check after `sofTplg` allocation, switched DMA/BDL contiguous
    allocations to `MmAllocateContiguousNodeMemory(..., PAGE_READWRITE, ...)`, and switched
    BAR0/BAR4/NHLT mappings to `MmMapIoSpaceEx`.
  - Synced INF, `.vcxproj`, and `.rc` versions to `1.0.8.0`.
- Modifications (v1.0.9):
  - Synchronized `ADSPRegisterInterrupt` and `ADSPUnregisterInterrupt` with
    `WdfInterruptAcquireLock`/`WdfInterruptReleaseLock` to prevent ISR races.
- Full license text: `src/sklhdaudbus/LICENSE.txt`.

## 3. `src/max98357a/` — Apache License 2.0
- Derived from `coolstar/max98357a` (Copyright 2022 CoolStar).
- Built from source for the MAX98357A speaker amplifier.
- Modifications (v1.0.4):
  - Serialized `CSAudioEndpointStart`/`Stop` and `WdfDeviceStopIdle`/`ResumeIdle` onto a single
    `WDFWORKITEM` to prevent unbalanced idle counters and out-of-order GPIO writes.
  - Unregister callback and flush/delete work item before `GpioTargetDeinitialize` in `OnReleaseHardware`.
- Modifications (v1.0.5):
  - HVCI / Memory Integrity hardening: defined `POOL_NX_OPTIN 1` and called
    `ExInitializeDriverRuntime(DrvRtPoolNxOptIn)` in `DriverEntry`.
- Full license text: `src/max98357a/LICENSE.txt`.

## 4. `src/rt5682/` — Apache License 2.0
- Derived from `coolstar/rt5682` (Copyright 2021 CoolStar).
- Modifications (v1.0.5):
  - Comet Lake analog mic boost `RT5682_CBJ_BST_CTRL` lowered from `0x0300` (+30 dB) to `0x0000`
    (0 dB) to eliminate preamp hiss (paired with clean +18 dB digital gain in SOF DSP).
  - Fixed HID Consumer Control inline button bitmask (`0x01`/`0x02`/`0x04`/`0x08` instead of
    `1`/`2`/`3`/`4`) and added button release report (`ControlCode = 0`) after each press.
- Modifications (v1.0.6):
  - Enabled hardware Stereo DAC Noise Gate 2 (`RT5682_NG2_EN` in `RT5682_STO_NG2_CTRL_1`) on Comet Lake
    to suppress idle hiss/electrical whine during digital silence.
  - Added `CSAudioEndpointStart`/`Stop` headphone amplifier power management (`rt5682_hp_set_power`,
    matching upstream Linux `rt5682_hp_event` `PRE_PMU`/`POST_PMD` sequence).
- Modifications (v1.0.7):
  - Replaced unchecked per-ISR `WdfWorkItemCreate` in `OnInterruptIsr` with a single reusable
    `JdetWorkItem` flushed in `OnD0Exit` alongside `HpWorkItem`.
- Modifications (v1.0.8):
  - HVCI / Memory Integrity hardening: defined `POOL_NX_OPTIN 1`, called
    `ExInitializeDriverRuntime(DrvRtPoolNxOptIn)` in `DriverEntry`, and switched active SPB pool
    allocations to `NonPagedPoolNx`.
  - Removed erroneous `WdfObjectDelete` on failed `WdfIoTargetCreate` and cleared deleted handles
    in `SpbTargetDeinitialize`.
- Full license text: `src/rt5682/LICENSE.txt`.

## 5. `src/jinlonsof/firmware/` — BSD-3-Clause License (SOF Project)
- `sof-cml.ri` (community-signed SOF 2.2.0 firmware for Comet Lake) and
  `sof-cml-rt5682-max98357a.tplg` (topology from `linux-firmware` / `thesofproject/sof-bin`).
- Official release (SOF v2.2.0): https://github.com/thesofproject/sof-bin/releases/tag/v2.2
- SHA-256 checksums:
  - `sof-cml.ri`: `d7fd6388946fffe83ac10a5449e58dd80cb21598149e4ef903cf26b3ad40f3e9`
  - `sof-cml-rt5682-max98357a.tplg`: `94684dcd0a6f2d851d982710e9c1d011d8cf2ac4ae51dd18d2724a91cd1b130f`
- Copyright (c) Intel Corporation and SOF Project contributors.
- Licensed under the BSD-3-Clause License.
