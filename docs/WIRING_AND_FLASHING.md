# Wiring & Flashing Guide

## 1. Hardware Wiring (ESP32-S3 Nano → SSD1306 128×64 OLED)

Connect your 0.96" I2C OLED display using female-to-female jumper wires or solder:

| ESP32-S3 Nano Pin | GPIO | SSD1306 OLED Pin |
|---|---|---|
| `D8` | GPIO 17 | `SDA` |
| `D9` | GPIO 18 | `SCL` |
| `3.3V` | — | `VCC` / `VDD` |
| `GND` | — | `GND` |

> The firmware automatically probes I2C address **`0x3C`** and falls back to **`0x3D`** if needed.

---

## 2. Flashing Option A: Web Flasher (Prebuilt Binary)

If you downloaded `SteamTrophyESP32S3-v1.0.0-merged.bin` from the GitHub **Releases** page:

1. Open [https://esptool.spacehuhn.com](https://esptool.spacehuhn.com) in **Chrome** or **Edge**.
2. Plug your ESP32-S3 Nano into your computer via USB-C.
   * *Note:* If your board doesn't enter flash mode automatically, connect a jumper wire between **`B1`** and **`GND`** before plugging in USB, then remove the jumper after flashing completes.
3. Click **Connect** and select your ESP32-S3 serial port.
4. *(Recommended if switching from another firmware)* Click **Erase** first to wipe old partitions.
5. Select `SteamTrophyESP32S3-v1.0.0-merged.bin` and set the flash offset to **`0x0`**.
6. Click **Program**, wait for verification to reach 100%, remove any `B1`–`GND` jumper, and press **Reset** (or unplug/replug USB).

---

## 3. Flashing Option B: Arduino IDE (From Source)

### Step 1 — Install ESP32 Board Support
1. Open **Arduino IDE** → **File → Preferences**.
2. Add this URL to **Additional Boards Manager URLs**:
   ```text
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
3. Go to **Tools → Board → Boards Manager**, search for **`esp32`** (by *Espressif Systems*), and install version **3.x** (tested on `3.3.13`).

### Step 2 — Install Required Libraries
Open **Sketch → Include Library → Manage Libraries** and install:
* **Adafruit SSD1306** (accept dependency installs such as *Adafruit BusIO*)
* **Adafruit GFX Library**
* **ArduinoJson** (**v7.x**, tested on `7.4.3`)

### Step 3 — Board Settings & Upload
1. Open `firmware/SteamTrophyESP32S3/SteamTrophyESP32S3.ino`.
2. Select your board under **Tools → Board → esp32**:
   * **Geekble nano ESP32-S3** (matches boards with USB VID `0x303A` / PID `0x82C5`)
   * **Arduino Nano ESP32** (for official Arduino Nano ESP32 boards — sketch automatically uses `D8`/`D9` macros)
   * **ESP32S3 Dev Module** (for generic S3 Nano clones — uses GPIO 17/18)
3. Recommended **Tools** menu settings:
   * **USB Mode:** `Hardware CDC and JTAG` or `Default`
   * **Upload Mode:** `UART0 / Hardware CDC` (`cdc`)
   * **Partition Scheme:** `Default 4MB with spiffs` (any scheme with LittleFS/SPIFFS enabled)
   * **PSRAM:** `Disabled` (not required; sketch uses `< 2 KB` for library streaming)
4. Select the board's COM port and click **Upload**.

---

## 4. Flashing Option C: Arduino CLI

```powershell
arduino-cli compile `
  --fqbn esp32:esp32:Geekble_Nano_ESP32S3:USBMode=default,UploadMode=cdc,PartitionScheme=default,PSRAM=disabled `
  --output-dir build `
  firmware/SteamTrophyESP32S3

arduino-cli upload `
  -p COM3 `
  --fqbn esp32:esp32:Geekble_Nano_ESP32S3:USBMode=default,UploadMode=cdc,PartitionScheme=default,PSRAM=disabled `
  --input-dir build `
  firmware/SteamTrophyESP32S3
```

*(Replace `COM3` with your board's serial port.)*
