# BPL Static Test Stand — Firmware

This directory contains the Arduino C++ firmware for the two ESP32-S3 boards used on the Bronco Propulsion Laboratory (BPL) Static Test Stand.

---

## Architecture: Dual ESP32-S3 Link (ESP-NOW)

```
[ TEST STAND ]                                      [ GROUND STATION ]
+----------------------------+                      +----------------------------+
| Board 2: Transmitter (TX)  |                      | Board 1: Receiver (RX)     |
| ESP32-S3 @ Test Stand      |                      | ESP32-S3 @ Mission Laptop  |
|                            |                      |                            |
| * Core 1: 200 Hz Sampling  |  >>> ESP-NOW >>>     | * Catches wireless packets |
| * Core 0: ESP-NOW & SDMMC  |  (Long-Range 2.4GHz) | * Streams CSV over USB     |
+----------------------------+                      +--------------+-------------+
                                                                   | USB Serial
                                                                   v
                                                    [ Laptop: ground_station.py ]
```

### Why Two Boards?
Standard Wi-Fi direct to a laptop can struggle over 100–300+ feet across an open field. By using a pair of ESP32s communicating directly via **ESP-NOW**, we get an ultra-fast, robust, long-range wireless bridge without needing a router or Wi-Fi hotspot.

---

## 1. Ground Receiver (`firmware/bpl_receiver_esp32`)
* **Board:** Board 1 (Ground Receiver)
* **Function:** Stays plugged into your laptop via USB-C. Catches telemetry packets beamed through the air (accepting both 20-byte full packets and 8-byte thrust-only packets) and forwards them as 6-column CSV text with signal strength (`rssi_dbm`) over USB Serial (115200 baud).
* **LED Status (GPIO 48):**
  * Soft lavender-pink: Ready and listening.
  * Emerald cyan / Amber / Neon pink: Actively receiving packets (color-coded by RF signal strength).

## 2. Test Stand Transmitter (`firmware/bpl_test_stand_esp32`)
* **Board:** Board 2 (Test Stand Transmitter)
* **Function:** Mounts on the physical static test stand. Reads the TI ADS1256 24-bit load cell ADC at 1000 SPS (averaged 5:1 to 200 Hz, with automatic boot tare via `AUTO_TARE_ON_BOOT`), logs each boot to sequential MicroSD files (`/bpl_run_001.csv`, `/bpl_run_002.csv`, ...), and broadcasts packets over ESP-NOW.
* **Modes (`BENCH_SIMULATION_MODE`):**
  * `true` *(default for desk testing)*: Simulates an Aerotech J425R motor firing so the team can rehearse and test the ground station without the physical stand.
  * `false` *(live test day)*: Reads the real TI ADS1256 hardware over SPI2 (`FSPI`) using differential `AIN0` / `AIN1` inputs.
* **Calibration Helper (`CALIBRATION_SERIAL_RAW`):**
  * Set `CALIBRATION_SERIAL_RAW true` temporarily when running `calibrate.py` directly over USB Serial to stream raw ADC counts.
* **Transmitter LED Status (GPIO 48):**
  * **Green pulse:** Live armed mode + MicroSD logging OK.
  * **Amber blink:** Live armed mode, but MicroSD card failed to mount / missing.
  * **Blue pulse:** `BENCH_SIMULATION_MODE` is still `true` (sending fake test data).
  * **Flashing Red:** ADS1256 ADC not responding or stalled (auto-retrying at boot).
  * **Bright Neon Pink:** Active motor firing (`thrust > 2.0 lbf`).

### KiCad Rev 2 Hardware Pinout
| Component | Function | ESP32-S3 Pin | Bus |
| :--- | :--- | :--- | :--- |
| **TI ADS1256 (24-bit ADC)** | Load Cell Thrust (`AIN0`/`AIN1`) | GPIO 10 (CS), 11 (MOSI), 12 (SCLK), 13 (MISO), 14 (DRDY), 9 (RST) | SPI2 (FSPI) |
| **Zemic H3G-250lb Load Cell** | Force Bridge -> ADS1256 / 5V | Green (`AIN0`), White (`AIN1`), Red (`5V`), Black (`GND`), Shield (`GND` ADC side) | Analog |
| **3x MAX31856** *(Reserved)* | Casing / Fwd / Nozzle Temps | GPIO 4 (SCK), 5 (MISO), 6 (MOSI), 7 / 15 / 16 (CS) | SPI3 (HSPI) |
| **MicroSD Logger** *(3.3V only!)* | High-Speed 4-bit Log | GPIO 38 (CLK), 39 (CMD), 40 (D0), 41 (D1), 42 (D2), 2 (D3), `3V3`, `GND` | SDMMC |

---

## How to Flash the Boards

### Option A: Arduino IDE
1. Install the **ESP32** board package (`esp32 by Espressif Systems`).
2. Select Board: **ESP32S3 Dev Module**.
3. Settings:
   * **USB CDC On Boot:** Disabled (Default)
   * **Flash Size:** 16MB (128Mb)
   * **PSRAM:** OPI PSRAM
4. Open the sketch and click **Upload**.

### Option B: Arduino CLI
```bash
# Flash Receiver:
arduino-cli compile --fqbn esp32:esp32:esp32s3:CDCOnBoot=default,FlashSize=16M,PSRAM=opi firmware/bpl_receiver_esp32
arduino-cli upload -p /dev/cu.usbmodem* --fqbn esp32:esp32:esp32s3:CDCOnBoot=default,FlashSize=16M,PSRAM=opi firmware/bpl_receiver_esp32

# Flash Transmitter:
arduino-cli compile --fqbn esp32:esp32:esp32s3:CDCOnBoot=default,FlashSize=16M,PSRAM=opi firmware/bpl_test_stand_esp32
arduino-cli upload -p /dev/cu.usbmodem* --fqbn esp32:esp32:esp32s3:CDCOnBoot=default,FlashSize=16M,PSRAM=opi firmware/bpl_test_stand_esp32
```
