/*
 * pHotonic - pH Meter using RGB colour sensor
 * Controller : Raspberry Pi Pico W (RP2040)
 *
 * Core 0 — WiFi + WebServer
 * Core 1 — Sensor, Display, Motor, Storage
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>

#include "src/sensor/sensor.h"
#include "src/display/display.h"
#include "src/motor/motor.h"
#include "src/webserver/webserver.h"
#include "src/storage/storage.h"

// ── Shared data (written by core 1, read by core 0) ──────────────────────────
// Use a mutex when accessing these from both cores.
#include "pico/mutex.h"

static mutex_t   g_dataMutex;
static float     g_phValue    = -1.0f;   // latest pH reading, -1 = no reading yet
static uint32_t  g_readingCount = 0;

// ── Core 0 : WiFi + WebServer ─────────────────────────────────────────────────

void setup() {
    Serial.begin(115200);

    mutex_init(&g_dataMutex);

    // TODO: load WiFi credentials (from storage / hard-coded / captive portal)
    // WiFi.begin(SSID, PASSWORD);

    // TODO: webserver_init(&g_dataMutex, &g_phValue, &g_readingCount);
}

void loop() {
    // TODO: webserver_handle();
}

// ── Core 1 : Sensors, Display, Motor, Storage ────────────────────────────────

void setup1() {
    Wire.begin();                         // I2C for sensor + OLED

    // TODO: sensor_init();              // TCS34725 RGB sensor + illumination LED
    // TODO: display_init();             // 0.96" SSD1306 OLED 128×64 I2C
    // TODO: motor_init();               // DRV8833 — paper feeder + solenoid cutter
    // TODO: storage_init();             // SD card SPI
}

void loop1() {
    // TODO: motor_advance_paper();      // feed a strip of pH paper under the sensor

    // TODO: float ph = sensor_read_ph(); // illuminate, capture RGB, map to pH

    // mutex_enter_blocking(&g_dataMutex);
    // g_phValue = ph;
    // g_readingCount++;
    // mutex_exit(&g_dataMutex);

    // TODO: display_show_ph(ph);        // update OLED

    // TODO: storage_log(ph);            // write to SD card

    // TODO: motor_cut_paper();          // fire solenoid cutter

    delay(5000);                          // measure every 5 seconds
}
