# Earwig
An unofficial native Windows controller for the Anker Soundcore R50i NC. Not affiliated with Anker or Soundcore.

A small native Win32 program in C++17. One exe, no Python, no browser, no runtime to install.

- Finds paired Soundcore/Anker earbuds automatically and connects on start (last device is remembered in the registry).
- Battery percentage per earbud, noise cancelling / transparency / normal, ANC type and strength, wind noise reduction.
- Presets and a custom 8-band equalizer.
- Diagnostics: serial, firmware, earbud link, raw battery steps, charging, channel, response time, uptime, packet counts, activity log, "Copy diagnostics".
