# Contributing

Contributions, bug reports, and feature ideas are very welcome!

## Ideas for Contributions
* Dual-color OLED (yellow/blue 16px/48px split) layout mode toggle in the Web UI
* ESP32-C3 Mini support (tuning stack/heap & I2C pins GPIO 8/9)
* Additional screen layouts (e.g., Currently Playing game status, Recent Achievements, clock/NTP)
* Multi-language UI and OLED labels
* PlatformIO `platformio.ini` configuration

## Development Guidelines
1. Keep the firmware **credential-free**—never hardcode Wi-Fi credentials, Steam API keys, or SteamID64s in committed files.
2. Keep RAM usage low so libraries with **1,000+ games** work reliably even with PSRAM disabled (prefer streaming parsers over full-response `String` buffers).
3. Test changes with Arduino ESP32 Core 3.x and ArduinoJson 7.x, and verify `ESP.getFreeHeap()` stays healthy during a full fetch cycle.
4. Open a pull request describing what you changed and which board/library size you tested on.
