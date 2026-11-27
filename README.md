# Jinlon Windows Audio Driver

Free, open-source Windows 10/11 audio driver for the **HP Elite c1030 Chromebook ("Jinlon")** running MrChromebox UEFI firmware.

Uses Intel's community-signed Sound Open Firmware (SOF 2.2.0) directly on the built-in DSP. No paid drivers needed.

> **Disclaimer:** This is a vibecoded (AI-assisted) community project. Install at your own risk. Kernel drivers can cause a BSOD if something goes wrong (see Recovery below). If you want an officially signed commercial driver without test-signing mode, use CoolStar's driver: https://coolstar.org/chromebook/windows-install.html

## Supported Models

**Tested and verified:**
- **HP Elite c1030 Chromebook** (`jinlon`)

**Experimental (untested, same Comet Lake RT5682 + MAX98357A audio hardware, factory ChromeOS speaker profile auto-selected during install):**
- **Lenovo IdeaPad Flex 5 Chromebook 13"** (`akemi`)
- **HP Chromebook x360 14c** (`dragonair`)
- **HP Pro c640 Chromebook** (`dratini`)
- **Acer Chromebook 712 (C871)** (`kindred`)
- **Acer Chromebook Spin 713 (CP713-2W)** (`kled`)

Feedback and test reports for experimental models are welcome via GitHub Issues.

## What Works

- **Speakers:** factory ChromeOS Bang & Olufsen EQ + 3-band DRC built into Windows (`jinlonapo.dll`)
- **Headphones:** 24-bit/48 kHz output with automatic 3.5 mm jack detection and headset buttons (Play/Pause, Vol+, Vol-)
- **Microphones:** built-in 2-mic array with built-in noise suppression, plus headset mic
- **Power & stability:** low idle power (DSP sleeps to D3 after 10 s), wakes cleanly from sleep, crackle-free on battery and under load
- **Tray app (`JinlonAudioTray.exe`):** optional lightweight system tray app to switch speaker profiles (`B&O Stock`, `B&O + Bass`, `Movie / Voice`, `Flat`), adjust volume trim, and toggle mic noise suppression live

## Install

Requires Windows **test-signing mode** (the installer turns it on for you, so Secure Boot must be disabled in UEFI).

1. Download and extract the latest `jinlon-windows-audio-*.zip` from **Releases**.
2. Open **PowerShell as Administrator** in the extracted folder and run:
   ```powershell
   .\install.ps1
   ```
3. **Reboot** when prompted.
4. *(Optional)* Run `JinlonAudioTray.exe` if you want the system tray controls.

To uninstall everything and turn off test-signing:
```powershell
.\uninstall.ps1
```

## Recovery

If Windows fails to boot after an update, open Safe Mode / WinRE and set:
```
HKLM\SYSTEM\CurrentControlSet\Services\jinlonaudio\Start = 4
```

## Building from Source

Requires Visual Studio 2022 Build Tools (C++), Windows SDK + WDK `10.0.26100.6584` in `packages/`, and a local test-signing cert.

1. Build `src/jinlonapo/jinlonapo.cpp` into `jinlonapo.dll`, sign it, and copy it into `src/jinlonaudio/`.
2. *(Optional)* Build `src/jinlontray/jinlontray.cpp` into `JinlonAudioTray.exe`.
3. Build `Release | x64` with MSBuild:
   - `src/sklhdaudbus/sklhdaudbus.vcxproj`
   - `src/max98357a/max98357a/max98357a.vcxproj`
   - `src/rt5682/rt5682/rt5682.vcxproj`
   - `src/jinlonaudio/jinlonaudio.vcxproj`

## License

MIT (`LICENSE`). Third-party open-source components keep their original licenses (`THIRD_PARTY_LICENSES.md`).
