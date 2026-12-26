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
 * Queues incoming packets safely from the Wi-Fi callback and forwards them
 * as 6-column CSV with RSSI over USB Serial at 115200 baud for
 * bpl_web_server.py, ground_station.py, and Serial Studio.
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

typedef struct {
    SensorPacket pkt;
    int8_t       rssi;
} RxQueueItem;

QueueHandle_t rxQueue = NULL;
volatile uint32_t packetsReceived = 0;

// ESP-NOW Receive Callback (ESP-IDF 5.x / Arduino ESP32 core 3.x compatible)
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
void onDataRecv(const esp_now_recv_info_t *recv_info, const uint8_t *data, int len) {
#else
void onDataRecv(const uint8_t *mac_addr, const uint8_t *data, int len) {
#endif
    RxQueueItem item = {};
    if (len == sizeof(SensorPacket)) {
        memcpy(&item.pkt, data, sizeof(SensorPacket));
    } else if (len == sizeof(LegacyThrustPacket)) {
        // Older 8-byte thrust-only firmware: fill placeholder room temps for dashboard compatibility
        LegacyThrustPacket legacy;
        memcpy(&legacy, data, sizeof(LegacyThrustPacket));
        item.pkt.timestamp_ms = legacy.timestamp_ms;
        item.pkt.thrust_lbf = legacy.thrust_lbf;
        item.pkt.temp_casing_f = 72.0f;
        item.pkt.temp_nozzle_f = 72.0f;
        item.pkt.temp_ambient_f = 72.0f;
    } else {
        return;
    }

#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
    if (recv_info && recv_info->rx_ctrl) {
        item.rssi = recv_info->rx_ctrl->rssi;
    }
#endif

    // Push into FreeRTOS queue so back-to-back packets never overwrite each other
    if (rxQueue != NULL) {
        xQueueSend(rxQueue, &item, 0);
        packetsReceived++;
    }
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

    rxQueue = xQueueCreate(64, sizeof(RxQueueItem));

    // Set Wi-Fi to Station mode for ESP-NOW
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();

    // Long Range (LR) mode + explicit Channel 1 to match stand transmitter
    esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);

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

    Serial.println("[✓] ESP-NOW Receiver Online (Channel 1).");
    Serial.println("[✓] Listening for Stand Telemetry Packets...\n");
    Serial.println("timestamp_ms,thrust_lbf,temp_casing_f,temp_nozzle_f,temp_ambient_f,rssi_dbm");

    // Soft lavender-pink while ready and listening
    neopixelWrite(PIN_STATUS_LED, 12, 2, 10);
}

void loop() {
    RxQueueItem item;
    if (xQueueReceive(rxQueue, &item, pdMS_TO_TICKS(5)) == pdTRUE) {
        // Print raw CSV row with RSSI over USB Serial to laptop
        char buffer[140];
        snprintf(buffer, sizeof(buffer), "%lu,%.2f,%.1f,%.1f,%.1f,%d",
                 (unsigned long)item.pkt.timestamp_ms,
                 item.pkt.thrust_lbf,
                 item.pkt.temp_casing_f,
                 item.pkt.temp_nozzle_f,
                 item.pkt.temp_ambient_f,
                 item.rssi);

        Serial.println(buffer);

        // Update LED once queue catches up and signal tier changes (avoids WS2812 timing delays mid-burst)
        if (uxQueueMessagesWaiting(rxQueue) == 0) {
            static uint8_t lastTier = 0;
            uint8_t tier = (item.rssi >= -65) ? 1 : (item.rssi >= -80) ? 2 : 3;
            if (tier != lastTier) {
                lastTier = tier;
                if (tier == 1) {
                    neopixelWrite(PIN_STATUS_LED, 0, 30, 15); // Emerald cyan (Strong)
                } else if (tier == 2) {
                    neopixelWrite(PIN_STATUS_LED, 25, 15, 0); // Amber (Fair)
                } else {
                    neopixelWrite(PIN_STATUS_LED, 35, 2, 25); // Neon pink (Fringe)
                }
            }
        }
    }
}
