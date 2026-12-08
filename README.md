# Bronco Propulsion Laboratory (BPL) — Static Test Stand Software & DAQ

[![Python 3.10+](https://img.shields.io/badge/python-3.10+-blue.svg)](https://www.python.org/)
[![Hardware](https://img.shields.io/badge/hardware-ESP32--S3-green.svg)](https://www.espressif.com/en/products/socs/esp32-s3)
[![Protocol](https://img.shields.io/badge/wireless-ESP--NOW-purple.svg)](https://www.espressif.com/en/solutions/low-power-solutions/esp-now)
[![License](https://img.shields.io/badge/team-WMU%20AIAA-orange.svg)](https://github.com/airbreak404/bpl-software)

Official software, firmware, and ground station data acquisition system for the **Bronco Propulsion Laboratory (BPL) Static Test Stand** at Western Michigan University.

---

## What Does This Project Do?

When we test a solid rocket motor on the test stand, the motor fires for about 1.5 to 2.5 seconds. Our electronics and software system handles three critical jobs:

1. **High-Speed Sensor Reading (200 Hz):** Reads the thrust scale (load cell) at a target of 200 samples per second. The current stand firmware uses placeholder temperatures.
2. **Dual-Board Wireless Telemetry:** An onboard ESP32-S3 writes force readings to a MicroSD card and beams real-time data through the air via **ESP-NOW** to a receiver board plugged into the mission laptop.
3. **Automated Data Processing:** Python software zeroes the scale, isolates the rocket burn window, calculates peak thrust, average thrust, burn time, and total impulse, and exports clean graphs and Excel reports in seconds.

---

## Reading thrust data

- **SD card** — New `bpl_run_*.csv` files include `thrust_n` (newtons) and `thrust_lbf` (pounds-force). Update the stand transmitter using the [firmware guide](firmware/README.md) to get the new column. The checked-in sketch defaults to bench simulation. Follow the [pre-test checklist](docs/Pre_Test_Checklist.md) for live measurements.
- **Dashboard** — The thrust readout shows both units. The needle stops at 120 lbf, and the numbers display readings above that range.
- **Offline report** — Run `python3 processor.py path/to/bpl_run_001.csv` to review saved thrust data. Existing five-column logs are supported.

## System Architecture

```
┌───────────────────────────────────────┐                 ┌───────────────────────────────────────┐
│     TEST STAND (Transmitter)          │                 │     GROUND STATION (Receiver)         │
│     ESP32-S3 @ Static Test Stand      │                 │     ESP32-S3 @ Mission Laptop         │
├───────────────────────────────────────┤                 ├───────────────────────────────────────┤
│ • 24-bit ADC Load Cell (Thrust Force) │   ESP-NOW 2.4G  │ • Catches wireless telemetry packets  │
│ • 3x MAX31856 Probes (Temperatures)   │ ───────────────>│ • Streams CSV lines over USB Serial   │
│ • High-Speed MicroSD Logger (SDMMC)   │   (Long Range)  └───────────────────┬───────────────────┘
│ • Built-in J425R Simulation Mode      │                                     │ USB (115200 baud)
└───────────────────────────────────────┘                                     v
                                                          ┌───────────────────────────────────────┐
                                                          │  🌸 BPL Web Mission Control (5050)    │
                                                          │  • Single-Screen Cyberpunk Dark/Pink  │
                                                          │  • 200 Hz Serial DAQ, 25 Hz SSE Decim │
                                                          │  • Real-time Dials, Reticles, Radar   │
                                                          │  • NFPA 1127 Regulatory Safety Matrix │
                                                          │  • 1-Click Launch (Windows/Mac/Linux) │
                                                          └───────────────────────────────────────┘
```

---

## 🚀 One-Click Launchers (Cross-Platform)

| Operating System | Launcher Script | Instructions |
| :--- | :--- | :--- |
| **Windows 10 / 11** | `Launch_BPL_Web_Dashboard.bat` | Double-click to auto-detect COM port & open browser. See [Windows Setup Guide](docs/WINDOWS_SETUP_GUIDE.md). |
| **macOS** | `Launch_BPL_Web_Dashboard.command` | Double-click to launch server and open Chrome/Safari at `http://localhost:5050`. |
| **Linux (Ubuntu/Debian)** | `Launch_BPL_Web_Dashboard.sh` | Run `./Launch_BPL_Web_Dashboard.sh` to auto-detect `/dev/ttyACM0` and start dashboard. |

---

## 🌐 Browser Compatibility Matrix

| Browser | OS Compatibility | Hardware Acceleration | Audio Telemetry |
| :--- | :--- | :--- | :--- |
| **Google Chrome** | Windows, macOS, Linux | ✅ Yes | ✅ Supported (Toggle in header) |
| **Microsoft Edge** | Windows, macOS | ✅ Yes | ✅ Supported |
| **Brave Browser** | Windows, macOS, Linux | ✅ Yes (Throttling eliminated) | ✅ Supported |
| **Mozilla Firefox** | Windows, macOS, Linux | ✅ Yes | ✅ Supported |
| **Safari / WebKit** | macOS, iPadOS, iOS (LAN) | ✅ Yes | ✅ Supported |

---

## Repository Structure

```
bpl-software/
├── bpl_web_server.py                  # High-performance 200 Hz Serial DAQ & 25 Hz SSE Web Server
├── web/
│   ├── index.html                     # Mission Control Glassmorphism Dashboard UI
│   └── dashboard_screenshot.png       # Live 1440x900 verified dashboard render
├── Launch_BPL_Web_Dashboard.bat       # 1-Click Windows Launcher
├── Launch_BPL_Web_Dashboard.command   # 1-Click macOS Launcher
├── Launch_BPL_Web_Dashboard.sh        # 1-Click Linux Launcher
├── ground_station.py                  # Terminal telemetry monitor (USB serial & Wi-Fi bridge)
├── processor.py                       # Automated data analysis, thrust curves & Excel reports
├── simulator.py                       # Simulated rocket burn generator (J425R, J435WS, KNSB)
├── calibrate.py                       # Interactive load cell scale calibration tool
├── requirements.txt                   # Minimal Python dependencies (pyserial>=3.5)
├── docs/
│   ├── WINDOWS_SETUP_GUIDE.md         # Step-by-step Windows team guide
│   └── ...                            # Architecture & PDR docs
├── reports/
│   ├── ANTENNA_BENCHMARK_REPORT.md    # 3-Phase external antenna range benchmark report
│   └── ...                            # Analysis graphs and summary spreadsheets
└── firmware/
    ├── bpl_receiver_esp32/            # Board 1: Ground receiver firmware (ESP-NOW)
    └── bpl_test_stand_esp32/          # Board 2: Stand transmitter & DAQ firmware
```

---

## Quickstart Guide

### 1. Set Up Python Environment

**Windows:**
```cmd
git clone https://github.com/airbreak404/bpl-software.git
cd bpl-software
python -m venv venv
venv\Scripts\activate
pip install -r requirements.txt
```
*(Or simply double-click **`run_live_monitor.bat`**)*

**macOS / Linux:**
```bash
git clone https://github.com/airbreak404/bpl-software.git
cd bpl-software
python3 -m venv venv
source venv/bin/activate
pip install -r requirements.txt
```
*(Or simply double-click **`run_live_monitor.command`**)*

---

### 2. Live Desk Testing with the Two ESP32 Boards
No physical rocket test stand built yet? No problem! The firmware includes a built-in bench simulation mode:

1. **Plug Board 1 (Receiver)** into your laptop via USB.
   * *Windows automatically assigns it a COM port (`COM3`, `COM4`, etc.). The software auto-detects it!*
2. **Power Board 2 (Transmitter)** with any USB charger, second port, or power bank.
3. Launch the ground station:
   * **Windows:** Double-click `run_live_monitor.bat` (or run `python ground_station.py`)
   * **macOS:** Double-click `run_live_monitor.command` (or run `python ground_station.py`)
4. The receiver will catch the simulated Aerotech J425R motor burn through the air at 200 Hz, display live status in terminal, and log everything to `data/telemetry_<timestamp>.csv`.

### 3. Generate Analysis Graphs & Reports
Run the processor on any captured test CSV:
```bash
python processor.py
```
This automatically:
* Tares the scale baseline weight.
* Identifies ignition, peak thrust, and burnout timestamps.
* Calculates total impulse and motor classification (e.g. `J Class`).
* Generates a high-resolution graph (`reports/*_report.png`) and formatted spreadsheet (`reports/*_summary.xlsx`).

---

## Hardware Pinout (KiCad Schematic Rev 2)

| Subsystem | Sensor / IC | Interface | ESP32-S3 Pins |
| :--- | :--- | :--- | :--- |
| **Thrust Measurement** | TI ADS1256 (24-bit ADC) | SPI2 (FSPI) | `CS: 10`, `MOSI: 11`, `SCLK: 12`, `MISO: 13`, `DRDY: 14`, `RST: 9` |
| **Casing Temperature** | MAX31856 Thermocouple | SPI3 (HSPI) | `CS: 7`, `SCK: 4`, `MISO: 5`, `MOSI: 6` |
| **Forward Closure Temp** | MAX31856 Thermocouple | SPI3 (HSPI) | `CS: 15`, `SCK: 4`, `MISO: 5`, `MOSI: 6` |
| **Nozzle Temperature** | MAX31856 Thermocouple | SPI3 (HSPI) | `CS: 16`, `SCK: 4`, `MISO: 5`, `MOSI: 6` |
| **Onboard Data Backup** | MicroSD Card Logger | 4-bit SDMMC | `CLK: 38`, `CMD: 39`, `D0: 40`, `D1: 41`, `D2: 42`, `D3: 2` |
| **Status Indicator** | WS2812 RGB LED | Single-Wire | `GPIO 48` |

---

## Team & Credits

**Western Michigan University — AIAA Pegasus Chapter**  
* **BPL Team Lead:** Alex Fischer
* **Software Subteam:** Olivia Perez (Sublead), Tyler Howard, Sarah Marcinkiewicz, Sofia Martinez, Ingrid Kublick
* **Electronics Subteam:** David Insignares (Sublead)
* **Systems Subteam:** Safia Abiad (Sublead / Safety Officer)
* **Faculty Advisors:** Dr. O'Connell, Dr. Roy

For questions or contributions, submit a pull request or open an issue on [GitHub](https://github.com/airbreak404/bpl-software).
