# GearTray

A small Windows tray app for gaming gear: battery level, headphone sound, microphone cleanup and mouse info in one window. One exe, no installer.

Sound and microphone settings work with any headphones and microphone that Equalizer APO supports. Battery level and mouse info work only with the HATOR devices listed below.

> Unofficial project. Not affiliated with or endorsed by HATOR. HATOR is a trademark of its owner.

![Headphones](docs/headphones.png)

![Mouse](docs/mouse.png)

## Features

- **Any headphones and microphone:** choose them from a list, HATOR Hyperpunk 3 is found automatically
- **Battery** of the mouse and headphones in the tray, with a low battery warning at 20%
- **Headphones:** equalizer, stereo width, ready-made and custom presets
- **Microphone:** equalizer, volume leveling, background noise removal, record and compare before and after
- **Sound per app:** switches presets when a game starts and restores the old sound when it closes
- **Mouse:** shows DPI levels and polling rate (view only, nothing is written to the mouse)
- English, Ukrainian and Russian, chosen by the Windows display language

## Tested devices

| Device | USB ID | What works |
| --- | --- | --- |
| HATOR Hyperpunk 3 Wireless | `379A:6300` | battery (over Bluetooth LE), sound, microphone |
| HATOR Pulsar Pro Wireless | `258A:002F`, model code `2610` | battery, DPI, polling rate |

Other models may work partly or not at all. If yours does not, open the Mouse tab, press "Save report" and attach the file to an issue.

## How to use

1. Download `GearTray.exe` from Releases and run it. Windows may warn about an unknown publisher because the file is not signed.
2. For the headphone battery, keep Bluetooth on in Windows. Pairing is not needed, sound stays on the 2.4 GHz dongle.
3. For sound and microphone settings, install [Equalizer APO](https://sourceforge.net/projects/equalizerapo/), select the headphones and the microphone in its Device Selector, then restart the PC.
4. Open settings and choose your headphones and microphone in the list at the top of each tab.
5. Hover over the tray icon for a quick look, click for the panel, double-click for settings.

The app backs up your previous Equalizer APO config as `config-before-geartray.txt`.

## Privacy

The app does not connect to the internet. Settings are stored in the Windows registry (`HKCU\Software\GearTray`). Test recordings stay in memory only. "Save report" creates a local `geartray-log.txt` with device data, the headphone Bluetooth address is hidden. For "Sound per app" it only reads names of running processes.

## Build

MinGW-w64, from the `src` folder:

```
g++ -std=c++17 -O2 -s -shared level.cpp -o geartray-level.dll -static
windres app.rc -O coff -o app.res
g++ -std=c++17 -O2 -s -municode -mwindows main.cpp app.res -o GearTray.exe -lhid -lsetupapi -lshell32 -lgdi32 -luser32 -ladvapi32 -lole32 -lgdiplus -lwinmm -ldwmapi -lcomdlg32 -static
```

## Credits

- [noise-suppression-for-voice](https://github.com/werman/noise-suppression-for-voice) 1.21 by werman, GPL-3.0: `rnnoise_mono.dll`, based on [RNNoise](https://github.com/xiph/rnnoise)
- `vst2.h`: clean-room VST2 header by Xaymar Dirks, BSD license inside the file
- Protocol notes: [OpenMouse](https://github.com/OpenMouse-Project/mouse-protocol), [BatteryTray](https://github.com/qu1ncky/BatteryTray), [BatteryHub](https://github.com/ferloom/Wireless-Device-Battery-Monitor), [perihub](https://github.com/hex-dump/perihub), [my-devices](https://github.com/VermilParsifal/my-devices)
- Built with the help of Claude

## License

[GPL-3.0](LICENSE)
