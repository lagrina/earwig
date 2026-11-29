# Earwig
An unofficial native Windows controller for the Anker Soundcore R50i NC. Not affiliated with Anker or Soundcore.

A small native Win32 program in C++17. One exe, no Python, no browser, no runtime to install.

- Finds paired Soundcore/Anker earbuds automatically and connects on start (last device is remembered in the registry).
- Battery percentage per earbud, noise cancelling / transparency / normal, ANC type and strength, wind noise reduction.
- Presets and a custom 8-band equalizer.
- Diagnostics: serial, firmware, earbud link, raw battery steps, charging, channel, response time, uptime, packet counts, activity log, "Copy diagnostics".

## Build
Needs a C++ compiler on Windows. Either:
- **MinGW-w64** (easiest): `winget install BrechtSanders.WinLibs.POSIX.UCRT`, open a new terminal, run `build.bat`
- **Visual Studio Build Tools**: run `build.bat` from the "x64 Native Tools Command Prompt"

Output: `Earwig.exe`. Pair the earbuds in Windows first and close the Soundcore phone app.

Battery is reported in steps (assumed 0-10). If a full charge shows 50%, set `BATTERY_MAX` to 5 in `protocol.h`.

`protocol.h` holds the wire protocol (no Windows code). It was checked byte-for-byte against the earlier Python version.
Protocol details are ported from [OpenSCQ30](https://github.com/Oppzippy/OpenSCQ30) (GPL-3.0-or-later). Licensed under GPL v3; see LICENSE.
