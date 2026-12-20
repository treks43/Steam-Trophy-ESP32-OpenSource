# Technical Architecture

## Memory & Large-Library Design

A common failure mode on ESP32 Steam displays is loading the full `GetOwnedGames` response (100–500+ KB for large libraries) or a huge `GetPlayerAchievements` response (1,000+ achievements) into a RAM `String` and full JSON DOM, causing out-of-memory failures or heap fragmentation.

This firmware avoids those limits entirely:

1. **Streamed `GetOwnedGames` Download → `/og.json` (LittleFS):**
   * Uses `HTTPClient::writeToStream(&file)` to write Steam's response directly to flash without buffering the full payload in RAM.
   * Re-opens `/og.json` and streams the `"games"` array **one JSON object at a time** with an ArduinoJson v7 filter (`appid`, `name`, `playtime_forever`, `has_community_visible_stats`), keeping peak parse RAM under **~2 KB** even for 1,000+ games.
   * Only the **Top 4 most-played game names** are retained in RAM; per-game tracking uses a compact `GameEntry` struct (~20 bytes/game).

2. **Zero-RAM Streaming Achievement Parser (`AchCounterStream`):**
   * `GetPlayerAchievements/v1` responses are piped directly into `AchCounterStream` (a custom `Stream` subclass) via `HTTPClient::writeToStream(&counter)`.
   * Counts `"achieved":1` vs `"achieved":0`, detects `"success":true/false`, and captures `"gameName"` using a 96-byte sliding window—no `String` payload buffering and no JSON DOM allocation.

3. **Unlimited LittleFS Binary Achievement Cache (`/ach_cache.bin`):**
   * Replaces the 4 KB / 200-game EEPROM limit with a packed binary file in LittleFS:
     * **Header (12 bytes):** `magic` (`0x53544143` = `"STAC"`), `version` (`1`), `reserved`, `count` (`uint32_t`).
     * **Records (`count × 12 bytes`):** `appid`, `lastMinutes`, `checked`, `completed`, `reserved`.
   * A 500-game library uses only **~6 KB** of LittleFS (~1.4 MB available on the default 4 MB partition).
   * On every 2-minute `GetOwnedGames` refresh, cached entries are restored in $O(N \log N)$ via binary search. If a game's `playtime_forever` increased above `lastMinutes`, `checked` is automatically reset to `false` to trigger a rescan.

---

## Steam Web API Endpoints Used

| Endpoint | Frequency | Purpose |
|---|---|---|
| `ISteamUser/GetPlayerSummaries/v2` | Every 2 min | Username (`personaname`) & online status of friends (batched 100/request) |
| `IPlayerService/GetSteamLevel/v1` | Every 2 min | Steam profile level |
| `IPlayerService/GetBadges/v1` | Every 2 min | Badge count & total player XP |
| `ISteamUser/GetFriendList/v1` | Every 2 min | Total friends & SteamIDs for online check |
| `IPlayerService/GetOwnedGames/v1` | Every 2 min | Library list (`include_appinfo=true&include_played_free_games=true&include_free_sub=true&skip_unvetted_apps=false`) |
| `ISteamUserStats/GetPlayerAchievements/v1` | Up to 25 uncached games / 2 min | Checks achievement completion (`locked == 0 && unlocked > 0`) |

---

## Achievement Scanner Behavior

* **Priority Queue:** Unchecked eligible games are sorted by `playtime_forever` descending so your most-played games are scanned first.
* **`Only scan games with playtime > 0` (default: ON):** Scans **all** games with `playtime_forever > 0`, even if Steam omitted `has_community_visible_stats`.
* **Error Resilience:**
  * `HTTP 400` ("Requested app has no stats") → marked `checked = true, completed = false`.
  * `HTTP 500` ("Internal server error" on broken/delisted apps) → marked `checked = true, completed = false`.
  * `HTTP 403` (isolated per-game private/restricted app when other games succeed) → marked `checked = true, completed = false`; if 5 consecutive apps return `403` with 0 successes, pauses and displays the exact Steam error in the Web UI.
  * `HTTP 429` (rate limit) → immediately pauses the batch and retries on the next 2-minute cycle.

---

## Built-In HTTP Routes

| Method & Route | Description |
|---|---|
| `GET /` | Main Web UI (or Wi-Fi setup page in AP mode) |
| `GET /ui` | Dedicated Wi-Fi setup page (`http://192.168.4.1/ui`) |
| `GET /getConfig` | Returns current `/config.json` settings (excluding Wi-Fi password) |
| `POST /saveConfig` | Saves Steam & display settings to `/config.json` and reboots |
| `GET /wifi` | Returns current SSID, IP, and RSSI |
| `POST /saveWifi` | Saves Wi-Fi credentials and reboots to connect |
| `GET /status` | Live stats, scan progress, free heap, error string, and completed game names |
| `POST /refreshNow` | Triggers an immediate fetch & achievement scan batch |
| `POST /rescan` | Deletes `/ach_cache.bin` and re-scans all eligible games from scratch |
| `GET /check?appid=<ID>` | Live diagnostic check of Steam's `GetPlayerAchievements` response + local cache state for a single AppID |

---

## LittleFS Files

* `/config.json` — Wi-Fi credentials, Steam API Key, SteamID64, Extra AppIDs, screen layout, and metric configuration.
* `/og.json` — Most recent streamed `GetOwnedGames` JSON response (also used on demand to resolve completed game names for the Web UI).
* `/ach_cache.bin` — Persistent binary achievement scan cache.
