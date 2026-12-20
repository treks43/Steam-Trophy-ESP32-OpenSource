# Troubleshooting & FAQ

## Completed Games count is lower than Steam's "Perfect Games"

Open the Web UI (`http://<device-ip>/`) and compare the **Detected 100% Completed Games** tags against your Steam profile list, then inspect any missing game with the built-in diagnostic URL:

```text
http://<device-ip>/check?appid=<GAME_APPID>
```

*(Find a game's AppID in its Steam Store URL: `https://store.steampowered.com/app/<APPID>/...`)*

Common reasons a game doesn't count as 100%:

1. **Steam Family Sharing game:**
   * Steam's `GetOwnedGames` API only returns games owned directly on your account—not games borrowed via Steam Family Sharing.
   * **Fix:** Paste the game's AppID into **Extra AppIDs** in the Web UI (comma-separated, e.g. `4197610`) and click **Save & Reboot**.
2. **Newly added or hidden achievements (`locked > 0`):**
   * Sometimes a developer adds new achievements (or DLC achievements) after you last played, or Steam's profile summary page still shows a cached `42/42` while Steam's live achievement API returns `42/44`.
   * `/check?appid=<ID>` will show the exact `unlocked`, `locked`, and `total` counts returned live by Steam. Once you unlock the remaining achievements and your playtime ticks up, the board re-scans it automatically.
3. **Steam Privacy Settings (`HTTP 403` on all games):**
   * Go to Steam → **Profile → Edit Profile → Privacy Settings** and ensure both **My profile** and **Game details** are set to **Public**.
   * Also check that individual completed games aren't marked **Private** in your Steam Library.
4. **Completed in offline mode with 0 recorded playtime:**
   * By default, **Only scan games with playtime > 0** is enabled for fast scanning. If you completed a game with `0` recorded minutes, uncheck that box in the Web UI and click **Save & Reboot**.

---

## Web UI won't open / iOS can't load `192.168.4.1/ui`

* Make sure your phone or PC is connected to the same Wi-Fi network as the ESP32-S3 (or to `SteamTrophy_Setup` during initial setup).
* On **iOS**, disable **Private Wi-Fi Address** for the `SteamTrophy_Setup` network (`Settings → Wi-Fi → (i) → Private Wi-Fi Address → Off`), then open **`http://192.168.4.1/ui`** directly (note `http://`, not `https://`).

---

## OLED stays blank

* Double-check wiring: **`D8` (GPIO 17) → SDA**, **`D9` (GPIO 18) → SCL**, **`3.3V` → VCC**, **`GND` → GND**.
* If your ESP32-S3 Nano came with un-soldered header pins, solder them—loose pin contact will prevent I2C communication.
* Open a Serial Monitor at **`115200` baud** to check for `[OLED] SSD1306 init failed` messages.

---

## Viewing Live Serial Debug Logs

Plug the ESP32-S3 Nano into your PC via USB-C and open a Serial Monitor at **`115200` baud** (e.g. in Arduino IDE). Every 2-minute cycle logs:
* Downloaded `/og.json` size and free heap (`FreeHeap=...`)
* Games parsed, played count, scannable count, cached count, and completed count
* Each newly detected 100% completed game (`[ACH] 100% COMPLETED: ...`)
* Any HTTP `400`, `403`, `429`, or `500` responses with the exact AppID and Steam message
