# Steam Trophy ESP32-S3 Display (Open-Source Edition)

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform: ESP32-S3](https://img.shields.io/badge/Platform-ESP32--S3%20Nano-green.svg)](docs/WIRING_AND_FLASHING.md)
[![ArduinoJson](https://img.shields.io/badge/ArduinoJson-v7-orange.svg)](https://arduinojson.org/)

An **open-source (MIT)**, drop-in replacement firmware for the 3D-printed **Steam Stats Trophy Display** powered by an **ESP32-S3 Nano** and a **0.96" 128×64 SSD1306 I2C OLED**.

It is 100% wiring-compatible with [tomtechie's Steam-Trophies-ESP-Display](https://github.com/tomtechie/Steam-Trophies-ESP-Display) hardware build, written from scratch to solve the **200-game EEPROM cache limit**, **large-library memory limits**, and **closed-source `.bin` limitations**.

---

## Why This Open-Source Rewrite?

If you built the Steam Trophy display and noticed **Completed Games** staying at `0` or missing titles on libraries over 200 games, this firmware fixes the root causes:

| Capability | Closed-Source S3 Binary | This Open-Source Firmware |
|---|---|---|
| **Source Code** | Closed (`.bin` only) | **100% Open Source (MIT)** |
| **Achievement Cache Storage** | 4 KB EEPROM (**hard cap at 200 games**) | **LittleFS `/ach_cache.bin`** (thousands of games) |
| **`GetOwnedGames` Parsing** | Filtered JSON DOM in RAM | **Element-by-element file stream** (`< 2 KB` RAM) |
| **`GetPlayerAchievements` Parsing** | Buffered `String` + JSON DOM | **Zero-RAM `Stream` counter** (handles 1,000+ ach games) |
| **Unvetted / New / Free Titles** | Often omitted (`skip_unvetted_apps` default) | Included (`&skip_unvetted_apps=false&include_free_sub=true`) |
| **Steam Family Sharing Games** | Not supported | **Supported** via **Extra AppIDs** in the Web UI |
| **Scan Priority** | Fixed library order | **Highest playtime first** + `Only scan played games` default |
| **Per-Game HTTP 403 / 500 Handling** | Silent skip / stuck retries | Skips broken/private apps cleanly without blocking scan |
| **Web UI Extras** | Config & Wi-Fi info | **Live scan progress**, **completed games list**, **Wi-Fi editor**, **Rescan / Refresh**, **`/check?appid=` debugger** |

---

## Supported Metrics (13 Total)

All 13 metrics can be toggled on/off, assigned to any of **1–10 screens**, placed in vertical **slots 1–4**, and rendered in **Default** or **Big** text from the built-in Web UI:

| Metric | Description |
|---|---|
| `Username` | Steam display name |
| `SteamLevel` | Current Steam profile level |
| `TotalGames` | Total owned games |
| `PlayedGames` | Games with `playtime_forever > 0` |
| `GameBacklog` | Owned games never played |
| `Playtime` | Total hours played across library |
| `AveragePlaytime` | Average hours per played game |
| `CompletedGames` | Games with 100% unlocked achievements |
| `Badges` | Total Steam badges earned |
| `XP` | Total Steam player XP |
| `Friends` | Total Steam friends |
| `FriendsOnline` | Friends currently online |
| `MostPlayedGames` | Top 4 most-played games with hours |

---

## Hardware Required

* **ESP32-S3 Nano** (Arduino Nano ESP32 / Geekble Nano ESP32-S3 / compatible clone)
* **0.96" SSD1306 OLED (128×64, I2C)** — auto-detects `0x3C` or `0x3D`
* **USB-C cable** for flashing and power
* **3D-Printed Trophy Enclosure:** Original 3D models by **tomtechie** on [MakerWorld](https://makerworld.com/en/@tomtechie)

### Wiring

| ESP32-S3 Nano | SSD1306 OLED |
|---|---|
| `D8` (GPIO 17) | `SDA` |
| `D9` (GPIO 18) | `SCL` |
| `3.3V` | `VCC / VDD` |
| `GND` | `GND` |

---

## Quick Start

### Option A: Web Flasher (No Coding Needed)
1. Download `SteamTrophyESP32S3-v1.0.0-merged.bin` from the **Releases** page.
2. Open [esptool.spacehuhn.com](https://esptool.spacehuhn.com) in Chrome or Edge.
3. Connect your ESP32-S3 Nano via USB-C, click **Connect**, select your board, choose the `.merged.bin` at offset **`0x0`**, and click **Program**.

### Option B: Compile & Flash with Arduino IDE
1. Install **esp32** board support by *Espressif Systems* (v3.x recommended).
2. Install these libraries from Library Manager:
   * **Adafruit SSD1306**
   * **Adafruit GFX Library**
   * **ArduinoJson** (**v7.x**)
3. Open [`firmware/SteamTrophyESP32S3/SteamTrophyESP32S3.ino`](firmware/SteamTrophyESP32S3/SteamTrophyESP32S3.ino).
4. Select **Geekble nano ESP32-S3** (or **Arduino Nano ESP32** / **ESP32S3 Dev Module**) with a partition scheme that includes SPIFFS/LittleFS, and click **Upload**.

See [docs/WIRING_AND_FLASHING.md](docs/WIRING_AND_FLASHING.md) for step-by-step instructions (including bootloader mode if needed).

---

## First-Time Setup

1. **Power on the board.** With no Wi-Fi saved, it starts a setup access point:
   * **SSID:** `SteamTrophy_Setup`
   * **Password:** `Steam1234`
2. Connect from your phone or PC and browse to **`http://192.168.4.1/ui`**.
3. Enter your home Wi-Fi credentials and click **Save & Connect**.
4. The board reboots onto your Wi-Fi and displays its **local IP** on the OLED (e.g. `192.168.1.42`).
5. Open **`http://<device-ip>/`** in a browser:
   * Paste your **Steam Web API Key** ([get one here](https://steamcommunity.com/dev/apikey)) and **SteamID64** (`7656119xxxxxxxxxx`)
   * *(Optional)* Add any **Steam Family Sharing** game AppIDs under **Extra AppIDs** (comma-separated)
   * Customize your screens & metrics and click **Save & Reboot**

> **Important Steam Privacy Requirement:** In Steam → **Profile → Edit Profile → Privacy Settings**, set both **My profile** and **Game details** to **Public** so the Steam Web API can read your games and achievements.

---

## Documentation

* [Wiring & Flashing Guide](docs/WIRING_AND_FLASHING.md) — Hardware wiring, Web Flasher, and Arduino IDE setup
* [Technical Architecture](docs/TECHNICAL.md) — Streaming JSON parser, LittleFS binary cache format, Steam API endpoints, and HTTP routes
* [Troubleshooting & FAQ](docs/TROUBLESHOOTING.md) — Diagnosing missing games (`/check?appid=`), HTTP 403/500, Steam Family games, and serial debugging
* [Changelog](CHANGELOG.md) — Release history
* [Contributing](CONTRIBUTING.md) — How to fork, test, and submit PRs

---

## Credits & License

* Inspired by and hardware-compatible with [tomtechie/Steam-Trophies-ESP-Display](https://github.com/tomtechie/Steam-Trophies-ESP-Display) and their 3D-printed trophy enclosure on [MakerWorld](https://makerworld.com/en/@tomtechie).
* This firmware is an independent, clean-room open-source implementation released under the **MIT License** — see [LICENSE](LICENSE).
