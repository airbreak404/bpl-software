/**
 * ==============================================================================
 * Bronco Propulsion Laboratory (BPL) - Static Test Stand DAQ & Telemetry Firmware
 * ==============================================================================
 * Target Hardware: ESP32-S3 N16R8 (DevKitC-1 / YD-ESP32-S3)
 * Authors: BPL Software & Electronics Subteams
 *          (Tyler Howard, Olivia Perez, David Insignares)
 * AIAA Pegasus Chapter, Western Michigan University
 *
 * MODES:
 * ------------------------------------------------------------------------------
 * Set BENCH_SIMULATION_MODE to:
 *   - true:  Bench test mode without physical test stand / sensors attached.
 *            Generates realistic simulated motor burns (Aerotech J425R profile)
 *            and beams data wirelessly over ESP-NOW to the ground receiver board.
 *   - false: Live armed test mode with physical TI ADS1256 24-bit load cell ADC.
 *
 * Pinout Strictly Follows KiCad Schematic Rev 2:
 * ------------------------------------------------------------------------------
 * [1] TI ADS1256 24-bit ADC (Load Cell / Thrust Measurement) via FSPI (SPI2):
 *     - CS:       GPIO 10
 *     - MOSI:     GPIO 11
 *     - SCLK:     GPIO 12
 *     - MISO:     GPIO 13
 *     - DRDY:     GPIO 14  (Hardware Interrupt, Active-Low)
 *     - RST/PDWN: GPIO 9
 *     - Analog:   AIN0 (+) / AIN1 (-) differential load cell input on P1
 *
 * [2] 3x MAX31856 Thermocouple Amplifiers via HSPI (SPI3) [Reserved]:
 *     - SCK:      GPIO 4   (Shared)
 *     - MISO:     GPIO 5   (Shared)
 *     - MOSI:     GPIO 6   (Shared)
 *     - CS TC1:   GPIO 7   (Casing Temperature)
 *     - CS TC2:   GPIO 15  (Forward Closure)
 *     - CS TC3:   GPIO 16  (Nozzle Temperature)
 *
 * [3] High-Speed MicroSD Card Logger via Native 4-bit SDMMC:
 *     - CLK:      GPIO 38
 *     - CMD:      GPIO 39
 *     - D0:       GPIO 40
 *     - D1:       GPIO 41
 *     - D2:       GPIO 42
 *     - D3:       GPIO 2
 * ==============================================================================
 */

#include <Arduino.h>
#include <math.h>
#include <SPI.h>
#include <FS.h>
#include <SD_MMC.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

// Onboard WS2812 RGB LED on YD-ESP32-S3 is on GPIO 48
#define PIN_STATUS_LED 48

// ----------------- Operation Mode Configuration ------------------
// Set to true to test the two boards wirelessly on your desk without sensors.
// Set to false when connecting to the real ADS1256 load cell ADC & shared GND.
#define BENCH_SIMULATION_MODE false

// Automatically zero out resting test stand weight at boot (live mode only)
#define AUTO_TARE_ON_BOOT true

// Set to true ONLY when running calibrate.py directly over USB Serial
#define CALIBRATION_SERIAL_RAW false

// ----------------- Pin Definitions (KiCad Rev 2) -----------------
#define PIN_ADS_CS        10
#define PIN_ADS_MOSI      11
#define PIN_ADS_SCLK      12
#define PIN_ADS_MISO      13
#define PIN_ADS_DRDY      14
#define PIN_ADS_RST       9

#define PIN_MAX_SCK       4
#define PIN_MAX_MISO      5
#define PIN_MAX_MOSI      6
#define PIN_MAX_CS_TC1    7
#define PIN_MAX_CS_TC2    15
#define PIN_MAX_CS_TC3    16

#define PIN_SD_CLK        38
#define PIN_SD_CMD        39
#define PIN_SD_D0         40
#define PIN_SD_D1         41
#define PIN_SD_D2         42
#define PIN_SD_D3         2

// ----------------- ADS1256 Register Map & Commands ---------------
#define ADS_CMD_WAKEUP    0x00
#define ADS_CMD_RDATA     0x01
#define ADS_CMD_SDATAC    0x0F
#define ADS_CMD_RREG      0x10
#define ADS_CMD_WREG      0x50
#define ADS_CMD_SELFCAL   0xF0
#define ADS_CMD_RESET     0xFE

#define ADS_REG_STATUS    0x00
#define ADS_REG_MUX       0x01
#define ADS_REG_ADCON     0x02
#define ADS_REG_DRATE     0x03

#define ADS_STATUS_VALUE  0x04  // Auto-Calibration ON, input buffer OFF
#define ADS_MUX_VALUE     0x01  // Differential channel: AIN0 (+) - AIN1 (-)
#define ADS_ADCON_VALUE   0x06  // PGA Gain = 64x, clock/detect OFF
#define ADS_DRATE_VALUE   0xA1  // 1000 SPS raw conversion rate

#define ADS_SAMPLES_PER_OUTPUT  5     // 1000 SPS / 5 = 200 Hz telemetry output
#define ADS_TARE_SAMPLES        2000  // ~2.0 seconds of samples for boot tare

// ----------------- Telemetry & Logging Configuration -------------
File logFile;
bool sdCardActive = false;

// Calibration scale factor: Raw 24-bit ADC counts to pounds of force (lbf)
// Negative sign matches load cell compression polarity (push = positive thrust)
float calibration_counts_per_lbf = -5814.5;
float zero_tare_offset = 0.0;

// Structured sensor packet matching the ground station receiver & web dashboard
typedef struct __attribute__((packed)) {
    uint32_t timestamp_ms;
    float    thrust_lbf;
    float    temp_casing_f;
    float    temp_nozzle_f;
    float    temp_ambient_f;
} SensorPacket;

QueueHandle_t txQueue;
QueueHandle_t sdQueue = NULL;
TaskHandle_t samplingTaskHandle = NULL;
volatile bool sensorFault = false;

// Broadcast address for ESP-NOW: beams to ANY listening receiver board
uint8_t broadcastAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

#if !BENCH_SIMULATION_MODE
// ----------------- TI ADS1256 24-bit ADC Driver ------------------
SPIClass adsSPI(FSPI);
static const SPISettings adsSettings(1000000, MSBFIRST, SPI_MODE1);

// Pull CS low to talk to the ADC chip, high when finished
static inline void adsSelect() {
    adsSPI.beginTransaction(adsSettings);
    digitalWrite(PIN_ADS_CS, LOW);
    delayMicroseconds(1);
}

static inline void adsDeselect() {
    digitalWrite(PIN_ADS_CS, HIGH);
    adsSPI.endTransaction();
}

// Send a single 1-byte control command (reset, self-cal, etc.)
static void adsCommand(uint8_t cmd) {
    adsSelect();
    adsSPI.transfer(cmd);
    adsDeselect();
}

// Write one or more setup registers starting at startReg
static void adsWriteRegs(uint8_t startReg, const uint8_t *data, uint8_t count) {
    adsSelect();
    adsSPI.transfer(ADS_CMD_WREG | startReg);
    adsSPI.transfer(count - 1);
    for (uint8_t i = 0; i < count; i++) {
        adsSPI.transfer(data[i]);
    }
    adsDeselect();
}

// Read back a single setup register to verify the chip is responding
static uint8_t adsReadReg(uint8_t reg) {
    adsSelect();
    adsSPI.transfer(ADS_CMD_RREG | reg);
    adsSPI.transfer(0x00);
    delayMicroseconds(10);
    uint8_t value = adsSPI.transfer(0x00);
    adsDeselect();
    return value;
}

// Read one 24-bit load cell sample and convert it to a signed 32-bit integer
static int32_t adsReadData() {
    adsSelect();
    adsSPI.transfer(ADS_CMD_RDATA);
    delayMicroseconds(10); // Datasheet t6 delay (>= 50 * CLKIN period)
    uint32_t b0 = adsSPI.transfer(0x00);
    uint32_t b1 = adsSPI.transfer(0x00);
    uint32_t b2 = adsSPI.transfer(0x00);
    adsDeselect();

    uint32_t raw = (b0 << 16) | (b1 << 8) | b2;
    if (raw & 0x800000) raw |= 0xFF000000; // Sign-extend 24-bit two's complement
    return (int32_t)raw;
}

// Wait for the ADC's DRDY pin to drop low (meaning a new reading is ready)
static bool adsWaitDRDY(uint32_t timeoutMs) {
    uint32_t start = millis();
    while (digitalRead(PIN_ADS_DRDY) != LOW) {
        if (millis() - start > timeoutMs) return false;
        delayMicroseconds(50);
    }
    return true;
}

// Reset, configure (AIN0/AIN1, 64x gain, 1000 SPS), and self-calibrate the ADC
static bool adsInit() {
    pinMode(PIN_ADS_CS, OUTPUT);
    digitalWrite(PIN_ADS_CS, HIGH);
    pinMode(PIN_ADS_RST, OUTPUT);
    pinMode(PIN_ADS_DRDY, INPUT_PULLUP);

    adsSPI.begin(PIN_ADS_SCLK, PIN_ADS_MISO, PIN_ADS_MOSI, -1);

    // Hardware reset pulse
    digitalWrite(PIN_ADS_RST, LOW);
    delay(10);
    digitalWrite(PIN_ADS_RST, HIGH);
    delay(100);

    adsCommand(ADS_CMD_RESET);
    delay(50);
    (void)adsWaitDRDY(50);
    adsCommand(ADS_CMD_SDATAC); // Stop continuous stream so we can read on demand

    const uint8_t cfg[4] = {ADS_STATUS_VALUE, ADS_MUX_VALUE, ADS_ADCON_VALUE, ADS_DRATE_VALUE};
    adsWriteRegs(ADS_REG_STATUS, cfg, 4);
    if (!adsWaitDRDY(200)) {
        Serial.println("[!] ADS1256 did not complete register config auto-cal.");
        return false;
    }

    // Confirm chip ID == 3 and data rate register stuck
    uint8_t status = adsReadReg(ADS_REG_STATUS);
    uint8_t drate  = adsReadReg(ADS_REG_DRATE);
    Serial.printf("[*] ADS1256 STATUS=0x%02X DRATE=0x%02X\n", status, drate);
    if ((status >> 4) != 0x03 || drate != ADS_DRATE_VALUE) {
        return false;
    }

    adsCommand(ADS_CMD_SELFCAL);
    if (!adsWaitDRDY(2000)) {
        Serial.println("[!] ADS1256 self-calibration timed out.");
        return false;
    }
    return true;
}

// Average 2,000 resting samples (~2 sec) at boot to zero out stand weight
static bool adsMeasureTare(float &offsetOut) {
    int64_t acc = 0;
    uint32_t got = 0;
    uint32_t consecutiveTimeouts = 0;

    for (uint32_t i = 0; i < ADS_TARE_SAMPLES; i++) {
        if (!adsWaitDRDY(50)) {
            // Bail early if ADC stops pulsing instead of hanging the whole boot
            if (++consecutiveTimeouts >= 20) {
                Serial.println("[!] ADS1256 DRDY stalled during tare.");
                return false;
            }
            yield();
            continue;
        }
        consecutiveTimeouts = 0;
        acc += adsReadData();
        got++;
        if ((i % 200) == 0) {
            yield();
        }
    }

    if (got < ADS_TARE_SAMPLES / 2) return false;
    offsetOut = (float)((double)acc / (double)got);
    return true;
}

// Hardware interrupt: wakes up the Core 1 sampling task the instant DRDY drops low
void IRAM_ATTR ads1256_drdy_isr() {
    BaseType_t woken = pdFALSE;
    if (samplingTaskHandle != NULL) {
        vTaskNotifyGiveFromISR(samplingTaskHandle, &woken);
    }
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}
#endif // !BENCH_SIMULATION_MODE

#if BENCH_SIMULATION_MODE
// ----------------- Simulation Model (Aerotech J425R Profile) -----
// Realistic test curve: 2s countdown -> 1.8s burn -> peak 95 lbf -> cooldown
SensorPacket generate_simulated_sample(uint32_t sim_start_ms) {
    uint32_t now = millis();
    uint32_t elapsed_ms = now - sim_start_ms;
    float t_sec = elapsed_ms / 1000.0f;

    float thrust = 0.0f;
    float temp_casing = 72.0f;
    float temp_nozzle = 72.0f;
    float temp_ambient = 72.0f;

    // Phase 1: 0.0s - 2.0s = Armed / Pre-ignition baseline
    if (t_sec < 2.0f) {
        thrust = 0.0f + (random(-10, 10) / 100.0f);
    }
    // Phase 2: 2.0s - 3.8s = Active Motor Burn (J425R Redline curve)
    else if (t_sec >= 2.0f && t_sec <= 3.8f) {
        float burn_t = t_sec - 2.0f;
        if (burn_t < 0.2f) {
            thrust = (burn_t / 0.2f) * 95.0f;
        } else {
            thrust = 95.0f - (burn_t - 0.2f) * 35.0f;
        }
        thrust += (random(-150, 150) / 100.0f);

        temp_nozzle = 72.0f + (burn_t / 1.8f) * 380.0f;
        temp_casing = 72.0f + (burn_t / 1.8f) * 65.0f;
    }
    // Phase 3: 3.8s+ = Post-burnout cooldown
    else {
        thrust = 0.0f + (random(-5, 5) / 100.0f);
        float cool_t = t_sec - 3.8f;
        temp_nozzle = max(72.0f, 450.0f - (cool_t * 8.0f));
        temp_casing = max(72.0f, 137.0f - (cool_t * 2.0f));
    }

    if (thrust < 0.0f) thrust = 0.0f;

    SensorPacket pkt;
    pkt.timestamp_ms = elapsed_ms;
    pkt.thrust_lbf = thrust;
    pkt.temp_casing_f = temp_casing;
    pkt.temp_nozzle_f = temp_nozzle;
    pkt.temp_ambient_f = temp_ambient;
    return pkt;
}
#endif // BENCH_SIMULATION_MODE

// ----------------- Core 1 Task: High-Speed Sampling -------------
void TaskSamplingCore1(void *pvParameters) {
#if BENCH_SIMULATION_MODE
    uint32_t simStartMs = millis();

    for (;;) {
        // Collect samples at 200 Hz (5 ms intervals)
        vTaskDelay(pdMS_TO_TICKS(5));

        // Auto-loop the simulated test every 10 seconds for continuous bench testing
        if (millis() - simStartMs > 10000) {
            simStartMs = millis();
        }

        SensorPacket pkt = generate_simulated_sample(simStartMs);
        xQueueSend(txQueue, &pkt, 0);
        if (sdQueue != NULL) xQueueSend(sdQueue, &pkt, 0);
    }
#else
    pinMode(PIN_ADS_DRDY, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_ADS_DRDY), ads1256_drdy_isr, FALLING);

    const uint32_t startMs = millis();
    int64_t accum = 0;
    uint8_t accumCount = 0;

    for (;;) {
        // Sleep until the ADC says a new sample is ready (or flag fault after 100 ms)
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100)) == 0) {
            sensorFault = true;
            Serial.println("[!] ADS1256 DRDY timeout - check load cell ADC wiring.");
            continue;
        }
        sensorFault = false;

        // Average 5 raw 1000 Hz samples into one clean 200 Hz reading to cut noise
        accum += adsReadData();
        if (++accumCount < ADS_SAMPLES_PER_OUTPUT) continue;

        float avg_counts = (float)((double)accum / (double)accumCount);
        accum = 0;
        accumCount = 0;

#if CALIBRATION_SERIAL_RAW
        Serial.println((long)avg_counts);
#endif

        // Keep signed thrust so reversed load cell wires (negative) or zero drift show up clearly
        float measured_thrust = (avg_counts - zero_tare_offset) / calibration_counts_per_lbf;

        SensorPacket pkt;
        pkt.timestamp_ms = millis() - startMs;
        pkt.thrust_lbf = measured_thrust;
        // Thermocouples (MAX31856) not yet wired; send room-temp defaults for dashboard compatibility
        pkt.temp_casing_f = 72.0f;
        pkt.temp_nozzle_f = 72.0f;
        pkt.temp_ambient_f = 72.0f;
        xQueueSend(txQueue, &pkt, 0);
        if (sdQueue != NULL) xQueueSend(sdQueue, &pkt, 0);
    }
#endif
}

static constexpr float LBF_TO_NEWTONS = 4.4482216f;
static constexpr char SD_LOG_HEADER[] =
    "timestamp_ms,thrust_lbf,temp_casing_f,temp_nozzle_f,temp_ambient_f,thrust_n";

// Separate task for SD card writes so flash wear-leveling pauses never block wireless telemetry
void TaskSDLogger(void *pvParameters) {
    (void)pvParameters;
    SensorPacket pkt;
    uint32_t lastFlush = millis();

    for (;;) {
        if (xQueueReceive(sdQueue, &pkt, pdMS_TO_TICKS(500)) == pdTRUE) {
            if (sdCardActive && logFile) {
                char buffer[128];
                snprintf(buffer, sizeof(buffer), "%lu,%.2f,%.1f,%.1f,%.1f,%.2f",
                         (unsigned long)pkt.timestamp_ms, pkt.thrust_lbf,
                         pkt.temp_casing_f, pkt.temp_nozzle_f, pkt.temp_ambient_f,
                         pkt.thrust_lbf * LBF_TO_NEWTONS);
                logFile.println(buffer);
            }
        }
        if (sdCardActive && logFile && (millis() - lastFlush > 500)) {
            logFile.flush();
            lastFlush = millis();
        }
    }
}

// Open a fresh numbered CSV on each boot (/bpl_run_001.csv, etc.) so tests don't overwrite each other
static bool openNextLogFile() {
    char path[32];
    for (int idx = 1; idx <= 999; idx++) {
        snprintf(path, sizeof(path), "/bpl_run_%03d.csv", idx);
        if (!SD_MMC.exists(path)) {
            logFile = SD_MMC.open(path, FILE_WRITE);
            if (logFile) {
                logFile.println(SD_LOG_HEADER);
                logFile.flush();
                Serial.printf("[✓] MicroSD Logging to %s (4-bit High Speed)\n", path);
                return true;
            }
            return false;
        }
    }

    // Use a separate fallback file so older five-column logs stay readable.
    logFile = SD_MMC.open("/bpl_test_stand_log_with_newtons.csv", FILE_APPEND);
    if (logFile) {
        if (logFile.size() == 0) {
            logFile.println(SD_LOG_HEADER);
            logFile.flush();
        }
        Serial.println("[✓] MicroSD Logging to /bpl_test_stand_log_with_newtons.csv");
        return true;
    }
    return false;
}

// ----------------- Setup & Core 0 Loop ---------------------------
void setup() {
    Serial.begin(115200);
    delay(500);

    // Initialize RGB Status LED
    pinMode(PIN_STATUS_LED, OUTPUT);
    neopixelWrite(PIN_STATUS_LED, 10, 10, 0); // Yellow initializing

    Serial.println("\n=======================================================");
    Serial.println("  BPL STATIC TEST STAND — TELEMETRY TRANSMITTER      ");
    Serial.println("=======================================================");

#if BENCH_SIMULATION_MODE
    Serial.println("[*] MODE: BENCH SIMULATION (No physical stand required)");
    Serial.println("[*] Simulating Aerotech J425R motor firings at 200 Hz (Blue LED = Sim)");
#else
    Serial.println("[*] MODE: LIVE ARMED HARDWARE (KiCad Rev 2, ADS1256 Load Cell)");
    Serial.println("[!] SAFETY: Thermocouples not wired (temps fixed at 72.0 F).");
    Serial.println("[!]         Do NOT use screen temperature to judge safe stand approach!");
#endif

    // 1. Create FreeRTOS Queues (separate queues keep SD writes from stalling ESP-NOW)
    txQueue = xQueueCreate(256, sizeof(SensorPacket));
    sdQueue = xQueueCreate(512, sizeof(SensorPacket));

#if !BENCH_SIMULATION_MODE
    // 2. Initialize TI ADS1256 24-bit Load Cell ADC (auto-retry on power-up glitches)
    while (!adsInit()) {
        Serial.println("[!] ADS1256 not responding. Retrying in 2s... (Check SPI wiring, 5V power, and shared GND)");
        neopixelWrite(PIN_STATUS_LED, 30, 0, 0); // Red error
        delay(1000);
        neopixelWrite(PIN_STATUS_LED, 0, 0, 0);
        delay(1000);
    }
    Serial.println("[✓] ADS1256 Load Cell ADC Ready (1000 SPS, PGA 64x, 5:1 avg -> 200 Hz)");

#if AUTO_TARE_ON_BOOT
    Serial.println("[*] Taring... keep the stand unloaded and still for ~2 seconds.");
    if (adsMeasureTare(zero_tare_offset)) {
        Serial.printf("[✓] Zero offset measured: %.1f counts\n", zero_tare_offset);
        if (fabsf(zero_tare_offset) > 7000000.0f) {
            Serial.println("[!] WARNING: ADC reading is near rail! Check load cell wires on AIN0/AIN1.");
        }
    } else {
        Serial.println("[!] Tare failed (ADC stalled). Using stored zero_tare_offset.");
    }
#else
    Serial.printf("[*] Using stored zero offset: %.1f counts\n", zero_tare_offset);
#endif
#endif // !BENCH_SIMULATION_MODE

    // 3. Initialize MicroSD Card in 4-bit SDMMC Mode (graceful fallback if absent)
    if (!SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0, PIN_SD_D1, PIN_SD_D2, PIN_SD_D3)) {
        Serial.println("[!] SD_MMC pin assignment failed.");
    } else if (SD_MMC.begin("/sdcard", false)) {
        sdCardActive = openNextLogFile();
    }
    if (!sdCardActive) {
        Serial.println("[!] MicroSD Card Not Detected — streaming over wireless only.");
    }

    // 4. Initialize Wi-Fi in Station Mode & Long-Range ESP-NOW (Channel 1)
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);

    Serial.print("[✓] Stand Transmitter MAC Address: ");
    Serial.println(WiFi.macAddress());

    if (esp_now_init() != ESP_OK) {
        Serial.println("[!] ESP-NOW Initialization Failed. Rebooting in 3s...");
        neopixelWrite(PIN_STATUS_LED, 30, 0, 0);
        delay(3000);
        ESP.restart();
    }

    // Register broadcast peer so ANY ground receiver board catches packets
    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, broadcastAddress, 6);
    peerInfo.channel = 1;
    peerInfo.encrypt = false;

    if (esp_now_add_peer(&peerInfo) == ESP_OK) {
        Serial.println("[✓] ESP-NOW Broadcast Peer Configured.");
    }

    // 5. Pin High-Speed Sampling Task to Core 1, and SD Writer to Core 0
    if (sdCardActive && sdQueue != NULL) {
        xTaskCreatePinnedToCore(TaskSDLogger, "SDLoggerTask", 4096, NULL, 1, NULL, 0);
    }
    xTaskCreatePinnedToCore(
        TaskSamplingCore1,
        "SamplingTask",
        4096,
        NULL,
        2,                    // High priority
        &samplingTaskHandle,  // Stored so DRDY ISR can notify this task
        1                     // Run on Core 1
    );

    Serial.println("[✓] Test Stand Telemetry Transmitter Ready.\n");
}

void loop() {
    static bool wasFiring = false;
    SensorPacket pkt;
    if (xQueueReceive(txQueue, &pkt, pdMS_TO_TICKS(200)) == pdTRUE) {
        // 1. Send wirelessly over ESP-NOW to ground receiver board
        esp_now_send(broadcastAddress, (const uint8_t *)&pkt, sizeof(SensorPacket));

        // 2. Status LED feedback (visible from behind safety perimeter)
        if (sensorFault) {
            wasFiring = false;
            static bool faultBlink = false;
            faultBlink = !faultBlink;
            neopixelWrite(PIN_STATUS_LED, faultBlink ? 35 : 0, 0, 0); // Red fault flash
        } else if (pkt.thrust_lbf > 2.0f) {
            if (!wasFiring) {
                neopixelWrite(PIN_STATUS_LED, 40, 2, 25); // Vibrant neon pink on active firing
                wasFiring = true;
            }
        } else {
            wasFiring = false;
            static uint8_t pulseCounter = 0;
            pulseCounter++;
#if BENCH_SIMULATION_MODE
            // Blue pulse warns that fake desk simulation mode is active
            if (pulseCounter % 40 == 0) {
                neopixelWrite(PIN_STATUS_LED, 0, 8, 35);
            } else if (pulseCounter % 40 == 20) {
                neopixelWrite(PIN_STATUS_LED, 0, 2, 10);
            }
#else
            if (sdCardActive) {
                // Steady-ish green pulse = Armed live mode + MicroSD logging OK
                if (pulseCounter % 40 == 0) {
                    neopixelWrite(PIN_STATUS_LED, 0, 25, 4);
                } else if (pulseCounter % 40 == 20) {
                    neopixelWrite(PIN_STATUS_LED, 0, 10, 2);
                }
            } else {
                // Slow amber blink = Armed live mode, but MicroSD NOT logging!
                if (pulseCounter % 40 == 0) {
                    neopixelWrite(PIN_STATUS_LED, 25, 12, 0);
                } else if (pulseCounter % 40 == 20) {
                    neopixelWrite(PIN_STATUS_LED, 0, 0, 0);
                }
            }
#endif
        }
    } else {
        // No sample arrived in 200 ms -> flash red fault LED
        wasFiring = false;
        static bool stallBlink = false;
        stallBlink = !stallBlink;
        neopixelWrite(PIN_STATUS_LED, stallBlink ? 35 : 0, 0, 0);
    }
}
