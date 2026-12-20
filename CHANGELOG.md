# Changelog

All notable changes to this project will be documented in this file.

## [1.0.0] - 2026-12-20

### Added
* Complete open-source (MIT) ESP32-S3 Nano firmware for the 128×64 SSD1306 Steam Trophy display.
* **Unlimited LittleFS achievement cache** (`/ach_cache.bin`) replacing the 4 KB / 200-game EEPROM limit.
* **Element-by-element streaming parser** for `GetOwnedGames` (`/og.json`) using `< 2 KB` RAM regardless of library size.
* **Zero-RAM streaming `AchCounterStream`** for `GetPlayerAchievements` supporting games with 1,000+ achievements without heap fragmentation.
* **Highest-playtime-first achievement scanning** with `Only scan games with playtime > 0` enabled by default and automatic playtime-triggered rescans.
* Support for `&include_free_sub=true&skip_unvetted_apps=false` so free-to-play and newly released / unvetted Steam games are included.
* **Extra AppIDs** configuration field for tracking Steam Family Sharing titles not returned by `GetOwnedGames`.
* Resilient handling for per-game Steam HTTP `400` ("no stats"), HTTP `403` (private/restricted apps), HTTP `429` (rate limit pause), and HTTP `500` (broken/delisted apps).
* Built-in Steam-themed Web UI with:
  * Live status cards & achievement scan progress bar
  * List of detected 100% completed game titles
  * **Refresh Now** and **Clear Cache & Rescan** controls
  * Editable Wi-Fi credentials without reflashing
  * Customizable screens (1–10), titles, metrics (13), vertical slots (1–4), and text size (Default/Big)
* Diagnostic endpoint `GET /check?appid=<APPID>` to inspect Steam's live achievement counts and local cache state for any individual game.
