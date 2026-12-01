/**
 * ==============================================================================
 * Bronco Propulsion Laboratory (BPL) - Ground Station Receiver ESP32 Firmware
 * ==============================================================================
 * Target Hardware: ESP32-S3 N16R8 (DevKitC-1 / YD-ESP32-S3)
 * Author: BPL Software Subteam (Tyler Howard)
 * AIAA Pegasus Chapter, Western Michigan University
 *
 * Description:
 * Plugs directly into the Ground Station laptop via USB-C.
 * Listens for low-latency, long-range ESP-NOW telemetry packets beamed from
 * the static test stand transmitter board.
 *
 * Accepts both the full 20-byte SensorPacket (thrust + thermocouples) and the
 * 8-byte thrust-only packet, always printing 6-column CSV with RSSI over USB
 * Serial at 115200 baud for bpl_web_server.py, ground_station.py, and Serial Studio.
 * ==============================================================================
 */

#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

// Onboard WS2812 RGB LED on YD-ESP32-S3 is on GPIO 48
#define PIN_STATUS_LED 48

// Structured sensor packet matching the test stand transmitter
typedef struct __attribute__((packed)) {
    uint32_t timestamp_ms;
    float    thrust_lbf;
    float    temp_casing_f;
    float    temp_nozzle_f;
    float    temp_ambient_f;
} SensorPacket;

// Backward-compatible thrust-only packet (if stand runs 8-byte firmware)
typedef struct __attribute__((packed)) {
    uint32_t timestamp_ms;
    float    thrust_lbf;
} LegacyThrustPacket;

portMUX_TYPE rxMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t packetsReceived = 0;
volatile bool newPacketFlag = false;
volatile int8_t latestRSSI = 0;
SensorPacket latestPacket;

// ESP-NOW Receive Callback (ESP-IDF 5.x / Arduino ESP32 core 3.x compatible)
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
void onDataRecv(const esp_now_recv_info_t *recv_info, const uint8_t *data, int len) {
#else
void onDataRecv(const uint8_t *mac_addr, const uint8_t *data, int len) {
#endif
    SensorPacket incoming;
    if (len == sizeof(SensorPacket)) {
        memcpy(&incoming, data, sizeof(SensorPacket));
    } else if (len == sizeof(LegacyThrustPacket)) {
        // Older 8-byte thrust-only firmware: fill placeholder room temps for dashboard compatibility
        LegacyThrustPacket legacy;
        memcpy(&legacy, data, sizeof(LegacyThrustPacket));
        incoming.timestamp_ms = legacy.timestamp_ms;
        incoming.thrust_lbf = legacy.thrust_lbf;
        incoming.temp_casing_f = 72.0f;
        incoming.temp_nozzle_f = 72.0f;
        incoming.temp_ambient_f = 72.0f;
    } else {
        return;
    }

    // Lock briefly so the main loop never reads a half-copied packet
    portENTER_CRITICAL_ISR(&rxMux);
    memcpy(&latestPacket, &incoming, sizeof(SensorPacket));
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
    if (recv_info && recv_info->rx_ctrl) {
        latestRSSI = recv_info->rx_ctrl->rssi;
    }
#endif
    packetsReceived++;
    newPacketFlag = true;
    portEXIT_CRITICAL_ISR(&rxMux);
}

void setup() {
    Serial.begin(115200);
    delay(500);

    // Initialize RGB LED
    pinMode(PIN_STATUS_LED, OUTPUT);
    neopixelWrite(PIN_STATUS_LED, 10, 10, 0); // Yellow while starting

    Serial.println("\n=======================================================");
    Serial.println("  BPL STATIC TEST STAND — GROUND RECEIVER (ESP-NOW)    ");
    Serial.println("=======================================================");

    // Set Wi-Fi to Station mode for ESP-NOW
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();

    // Long Range (LR) mode for maximum open-field distance
    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);

    Serial.print("[✓] Receiver MAC Address: ");
    Serial.println(WiFi.macAddress());

    // Initialize ESP-NOW
    if (esp_now_init() != ESP_OK) {
        Serial.println("[!] ESP-NOW Initialization Failed. Rebooting in 3s...");
        neopixelWrite(PIN_STATUS_LED, 20, 0, 0); // Red
        delay(3000);
        ESP.restart();
    }

    esp_now_register_recv_cb(onDataRecv);

    Serial.println("[✓] ESP-NOW Receiver Online.");
    Serial.println("[✓] Listening for Stand Telemetry Packets...\n");
    Serial.println("timestamp_ms,thrust_lbf,temp_casing_f,temp_nozzle_f,temp_ambient_f,rssi_dbm");

    // Soft lavender-pink while ready and listening
    neopixelWrite(PIN_STATUS_LED, 12, 2, 10);
}

void loop() {
    if (newPacketFlag) {
        SensorPacket pkt;
        int8_t rssi;

        portENTER_CRITICAL(&rxMux);
        newPacketFlag = false;
        memcpy(&pkt, &latestPacket, sizeof(SensorPacket));
        rssi = latestRSSI;
        portEXIT_CRITICAL(&rxMux);

        // Print raw CSV row with RSSI over USB Serial to laptop
        char buffer[140];
        snprintf(buffer, sizeof(buffer), "%lu,%.2f,%.1f,%.1f,%.1f,%d",
                 (unsigned long)pkt.timestamp_ms,
                 pkt.thrust_lbf,
                 pkt.temp_casing_f,
                 pkt.temp_nozzle_f,
                 pkt.temp_ambient_f,
                 rssi);

        Serial.println(buffer);

        // Color-code LED: Green/Cyan = Strong, Amber = Fair, Neon Pink = Fringe
        if (rssi >= -65) {
            neopixelWrite(PIN_STATUS_LED, 0, 30, 15); // Emerald cyan
        } else if (rssi >= -80) {
            neopixelWrite(PIN_STATUS_LED, 25, 15, 0); // Amber
        } else {
            neopixelWrite(PIN_STATUS_LED, 35, 2, 25); // Neon pink
        }
    }

    // Small yield for background RTOS tasks
    vTaskDelay(pdMS_TO_TICKS(1));
}
