# Earwig
An unofficial, native Windows controller for **Anker Soundcore earbuds**. Built and tested around my **Soundcore R50i NC** (A3959), and it may work with other Soundcore models that speak the same protocol.
No installation required.

<img width="862" height="611" alt="Screenshot 2026-11-29 183356" src="https://github.com/user-attachments/assets/32ed79e6-f0cf-44b7-a1ce-86f0d0ac3c41" />

## Features

- **Autodetect**: finds your paired Soundcore/Anker earbuds and connects on launch. Your recent devices are saved
- **Noise control**: Noise cancelling, Transparency or Normal; ANC type (Adaptive, Manual, Transport, Indoor, Outdoor); manual strength 1-5; wind noise reduction.
- **Equalizer**: the 22 Soundcore presets plus a custom 8-band EQ
- **Battery**: percentage and charging state for each earbud.
- **Diagnostics**: serial number, firmware (left/right), earbud link status, raw battery steps, RFCOMM channel, response time, uptime, packet counts, an activity log and the raw state packet. One click copies it all to the clipboard for bug reports.
- **Native look**: standard Win32 controls that follow your Windows theme and screen DPI

## Supported devices

I have no idea, but for sure it is tested in **soundcore R50i NC**
Earwig lists any paired Soundcore/Anker device it finds. If you try another model, please open an issue with what worked and what didn't (use **Copy diagnostics** and include the model name). Confirmed models will be added to this table.

## Requirements

- Windows 10 or 11 with Bluetooth
- Earbuds **paired in Windows** (Settings > Bluetooth & devices)
- The Soundcore phone app **closed** (the earbuds accept one control connection at a time)

## Build

C++17 compilers are required for build.bat

**MinGW-w64 (easiest)**
```
winget install BrechtSanders.WinLibs.POSIX.UCRT
```
Open a new terminal, then double-click `build.bat`.

**Visual Studio Build Tools**
Open the *x64 Native Tools Command Prompt*, `cd` to this folder and run `build.bat`.

Both produce `Earwig.exe`.

## Usage

1. Pair the earbuds in Windows and close the Soundcore app.
2. Run `Earwig.exe`. It scans and connects automatically. The first connection can take a few minutes while it searches for the right RFCOMM channel; after that it reconnects quickly.
3. Closing the window releases the earbuds so your phone can use them again.

If nothing is found, press **Scan**, or type the earbuds' MAC address manually in the box and click **Connect**

## Troubleshooting

| Problem | Try |
|---|---|
| "No paired Soundcore earbuds found" | Pair them in Windows Bluetooth settings, then press **Scan**. |
| "No channel answered" | Close the Soundcore phone app, put the earbuds in range, and try again. |
| "State reply too short" or garbled values | The model probably uses a different protocol layout than the R50i NC. |
| Battery shows 50% when full | Set `BATTERY_MAX` to `5` in `protocol.h` and rebuild. Battery is reported in steps and the scale is assumed to be 0-10. |
| Windows SmartScreen warning | Unsigned executables trigger this. Choose *More info > Run anyway*, or build it yourself. |

## Project layout

## Credits and origins

Earwig is based on the work of these projects:

- [SoundcoreLifeAPI](https://github.com/KillerBOSS2019/SoundcoreLifeAPI) by KillerBOSS2019: the original unofficial Python API for Soundcore headphones, which this project grew out of.
- [SoundcoreDesktop](https://github.com/DamienStaebler/SoundcoreDesktop) by DamienStaebler: the desktop application built on that API, which was the starting point for the app and its interface.
- [OpenSCQ30](https://github.com/Oppzippy/OpenSCQ30) by Oppzippy: the R50i NC protocol details (packet layouts, EQ presets and the DRC calculation) are ported from here.

Thank you to all three authors.

## AI disclosure

This project was developed with the help of [Claude](https://claude.ai), an AI assistant made by Anthropic. Claude was used to port the earlier Python code to the R50i NC protocol, rewrite it in C++, design the Win32 interface and write the documentation. The protocol layer was checked against the Python version, but the Windows GUI has had limited real-world testing, so please review the code before relying on it.

## License

GPL-3.0-or-later. See `LICENSE`.

## Disclaimer

Earwig is not affiliated with or endorsed by Anker or Soundcore. It uses an unofficial, reverse-engineered protocol based on other projects mentioned above.
