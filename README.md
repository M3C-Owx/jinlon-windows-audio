# Jinlon Windows Audio Driver (Open-Source, Free)

Free, open-source, OEM-like Windows 10/11 audio driver stack for the **HP Elite c1030 Chromebook (Google "Jinlon", Comet Lake i5-10310U)** running MrChromebox UEFI firmware.

Runs directly on the Intel SST DSP using community-signed **Sound Open Firmware (SOF 2.2.0)**. No paid drivers required.

> **Disclaimer:** This is a **vibecoded** (AI-assisted) community project. **Install at your own risk.** Because this is a kernel-mode driver, bugs can cause a BSOD or bootloop even though it has been tested and is stable on Jinlon (see [Recovery](#recovery) below). If you prefer an officially signed commercial driver without test-signing mode, you can buy CoolStar's driver here: https://coolstar.org/chromebook/windows-install.html (see also https://docs.chrultrabook.com/).

## Supported Boards

- **Hardware-verified:** `jinlon` (HP Elite c1030 Chromebook, Comet Lake i5-10310U, RT5682 + MAX98357A)
- **Experimental (community-untested):** identical-hardware Comet Lake (`hatch`) siblings with factory ChromeOS `dsp.ini` + `db_at_100` profiles auto-selected from SMBIOS by `install.ps1`: `akemi`, `dragonair`, `dratini`, `kindred`, `kled`. Feedback and test reports are welcome via GitHub Issues.

## Features

- **Speakers** (MAX98357A on SSP1, pipeline 7): 150 Hz high-pass excursion protection in DSP (`EQ_IIR`) plus a built-in user-mode **Audio Processing Object (`jinlonapo.dll`)** packaged directly in `jinlonaudio.inf` implementing the exact factory ChromeOS Jinlon Bang & Olufsen audio chain (`[drc]` 3-band Linkwitz-Riley 400/1000 Hz compressor -> `[eq2]` 8-stage stereo speaker EQ -> `-4.5 dB` `db_at_100` master trim + safety limiter). Supports 4 live speaker profiles (`B&O Stock`, `B&O + Bass`, `Movie / Voice`, `Flat`) and live master trim (`-6.0` to `+3.0 dB`), optimized with 8-sample control-rate blocks for crackle-free playback on battery.
- **Built-in Microphones** (DMIC0, pipeline 3): 2-channel PDM0, 100 Hz high-pass filter, Windows 2-mic linear array geometry, and a built-in **4-band adaptive Noise Suppression APO** (inside `jinlonapo.dll`, active in Default/Communications/Speech modes, bypassed in Raw mode or live from the tray app).
- **Headphones** (RT5682 on SSP0, pipeline 1): bit-exact 24-bit/48 kHz output (no APO) with automatic 3.5 mm jack detection and auto-switch
- **Headset Microphone** (RT5682 on SSP0, pipeline 2): 0 dB analog boost, clean +18 dB DSP gain, and 100 Hz high-pass filter
- **Inline Headset Buttons**: Play/Pause, Voice, Volume Up/Down via HID Consumer Control (CTIA/Android 4-button headsets; Apple 3.5 mm headsets support Play/Pause)
- **Native Tray Control App (`JinlonAudioTray.exe`)**: optional 140 KB zero-dependency Win32 system tray flyout to switch speaker profiles, adjust master trim, toggle DMIC noise suppression live (no service restart), and enable autostart with Windows
- **Interrupt-driven streaming and IPC**: HDA BDL IOC interrupts (no 1 ms polling timer, stable under 100% CPU load and on battery) and interrupt-driven DSP IPC (`PPCTL.PIE`)
- **Battery friendly**: PortCls runtime idle powers the DSP down to **D3** after 10 s of silence, and wakes cleanly to D0 on playback/capture and S3 sleep/resume

## Important Note: Test-Signing Mode

Because this is a free community project without a paid EV Code Signing certificate / Microsoft Partner Center attestation signature, Windows requires **test-signing mode** (`bcdedit /set testsigning on`) to load the `.sys` drivers and the test-signed APO DLL.

## Installation (Pre-built Release ZIP)

1. Download and extract the latest `jinlon-windows-audio-*.zip` from **Releases**.
2. Open **PowerShell as Administrator** in the extracted folder and run:
   ```powershell
   .\install.ps1
   ```
   *(The installer checks Secure Boot, creates a System Restore point, imports the test certificate, enables test-signing, unlocks non-admin profile switching, and installs all 4 drivers silently without playing test sounds.)*
3. **Reboot** when prompted.
4. *(Optional)* Run `JinlonAudioTray.exe` from the extracted folder to switch speaker profiles, adjust master trim, or toggle mic noise suppression live from the system tray.

### Optional scripts
- `.\toggle-eq.ps1 -Off` / `.\toggle-eq.ps1 -On`: toggle speaker DSP 150 Hz HPF without rebooting
- `.\cleanup-ghosts.ps1`: remove stale non-present Jinlon audio endpoints after upgrades
- `.\uninstall.ps1`: remove all 4 drivers, remove the test certificate, and disable test-signing

## Building from Source

1. Install **Visual Studio 2022 Build Tools** (C++ desktop workload) and NuGet packages for Windows SDK + WDK `10.0.26100.6584` into `packages/` (see `src/Directory.Build.props`).
2. Create a local test-signing certificate and configure it in Visual Studio / WDK signing settings.
3. Build and test-sign the Speaker DRC + Mic Noise Suppression APO (`jinlonapo.dll`) and copy it into `src/jinlonaudio/`:
   ```powershell
   cd src\jinlonapo
   cmd /c '"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul && cl /nologo /O2 /MT /EHsc /LD /DUNICODE /D_UNICODE /I"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Include\10.0.26100.0\um" /I"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Include\10.0.26100.0\shared" /I"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Include\10.0.26100.0\ucrt" jinlonapo.cpp /Fe:jinlonapo.dll /link /DEF:jinlonapo.def /LIBPATH:"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Lib\10.0.26100.0\um\x64" /LIBPATH:"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Lib\10.0.26100.0\ucrt\x64" ole32.lib uuid.lib kernel32.lib advapi32.lib'
   signtool sign /v /sha1 <CERT_THUMBPRINT> /fd SHA256 jinlonapo.dll
   Copy-Item jinlonapo.dll ..\jinlonaudio\jinlonapo.dll -Force
   ```
4. *(Optional)* Build the native tray control app (`JinlonAudioTray.exe`):
   ```powershell
   cd src\jinlontray
   cmd /c '"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul && cl /nologo /O2 /MT /EHsc /I"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Include\10.0.26100.0\um" /I"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Include\10.0.26100.0\shared" /I"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Include\10.0.26100.0\ucrt" jinlontray.cpp /Fe:JinlonAudioTray.exe /link /SUBSYSTEM:WINDOWS /LIBPATH:"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Lib\10.0.26100.0\um\x64" /LIBPATH:"..\..\packages\Microsoft.Windows.SDK.CPP.10.0.26100.6584\c\Lib\10.0.26100.0\ucrt\x64" user32.lib gdi32.lib shell32.lib advapi32.lib'
   ```
5. Build each kernel driver for `Release | x64` with MSBuild:
   - `src/sklhdaudbus/sklhdaudbus.vcxproj`
   - `src/max98357a/max98357a/max98357a.vcxproj`
   - `src/rt5682/rt5682/rt5682.vcxproj`
   - `src/jinlonaudio/jinlonaudio.vcxproj`

### Regenerating the SOF IPC topology header
```powershell
cd src\tools
cmd /c '"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul && cl /nologo /O2 tplg2ipc.c /Fe:tplg2ipc.exe'
.\tplg2ipc.exe ..\jinlonsof\firmware\sof-cml-rt5682-max98357a.tplg ..\jinlonsof\jinlonsof\tplg_spk.h 7 7eq 1 2 2eq 3 3eq
```

## Recovery

If a driver build ever fails to boot, boot into Safe Mode / WinRE and disable the service:
```
HKLM\SYSTEM\CurrentControlSet\Services\jinlonaudio\Start = 4
```

## Licenses

Original code is MIT-licensed (`LICENSE`). Third-party open-source components (`SimpleAudioSample`, `sklhdaudbus`, `max98357a`, `rt5682`, SOF firmware) retain their original permissive licenses (see `THIRD_PARTY_LICENSES.md`).
