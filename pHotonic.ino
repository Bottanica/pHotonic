/*
 * pHotonic - pH Meter using RGB colour sensor
 * Controller : Raspberry Pi Pico W (RP2040)
 *
 * Core 0 — WiFi + WebServer  (setup / loop)
 * Core 1 — Sensor, Display, Motor, Storage  (setup1 / loop1)
 */

#include <Arduino.h>
#include <Wire.h>

#include "src/sensor/sensor.h"
#include "src/display/display.h"
#include "src/motor/motor.h"
#include "src/webserver/webserver.h"
#include "src/storage/storage.h"

// ── Shared data ───────────────────────────────────────────────────────────────
// Written by core 1, read by core 0. Always access under g_dataMutex.
#include "pico/mutex.h"

static mutex_t   g_dataMutex;
static float     g_phValue      = -1.0f;  // -1 = no reading yet
static uint32_t  g_readingCount = 0;
// Written by core 0 after WiFi init, read by core 1 for the display.
static char      g_ipAddress[24] = {};    // e.g. "192.168.1.42" or "192.168.4.1"
static bool      g_apMode        = false; // true = running as setup access point

// ── Core 0 : WiFi + WebServer ─────────────────────────────────────────────────

void setup() {
    Serial.begin(115200);
    mutex_init(&g_dataMutex);

    // webserver_init handles WiFi (AP config or station connect) and
    // starts the HTTP server. It writes the IP and AP mode flag into the
    // shared variables so core 1 can show them on the OLED.
    webserver_init(&g_dataMutex, &g_phValue, &g_readingCount, g_ipAddress, &g_apMode);
}

void loop() {
    webserver_handle();
}

// ── Core 1 : Sensors, Display, Motor, Storage ────────────────────────────────

void setup1() {
    Wire.begin();                         // I2C for sensor + OLED

    display_init();                       // SSD1306 OLED — shows splash then IP

    sensor_init();                        // TCS34725 RGB sensor + illumination LED
    // TODO: motor_init();               // DRV8833 — paper feeder + solenoid cutter
    // TODO: storage_init();             // SD card SPI
}

void loop1() {
    // ── OLED: only redraw when something changes ──────────────────────────────
    static char   s_lastIp[24]   = {};
    static bool   s_lastApMode   = false;
    if (g_ipAddress[0] != '\0') {
        if (strcmp(s_lastIp, g_ipAddress) != 0 || s_lastApMode != g_apMode) {
            memcpy(s_lastIp, g_ipAddress, sizeof(s_lastIp));
            s_lastApMode = g_apMode;
            display_show_ip(g_ipAddress, g_apMode);
        }
    }

    // ── Button LED state machine ──────────────────────────────────────────
    // AP mode  → fast blink (WiFi not configured)
    // Idle     → slow breathe (ready for measurement)
    // Measuring→ sensor_measure_average() holds LED solid on
    static uint32_t s_ledT      = 0;
    static uint8_t  s_ledPwm    = 0;
    static int8_t   s_ledDir    = 1;
    static bool     s_blinkState = false;
    static bool     s_measuring  = false;

    if (!s_measuring) {
        if (g_apMode) {
            // Fast blink: 100 ms on / 100 ms off
            if (millis() - s_ledT > 100) {
                s_ledT = millis();
                s_blinkState = !s_blinkState;
                sensor_button_led_set(s_blinkState ? 255 : 0);
            }
        } else {
            // Slow breathe: ramp 0→80→0 over ~2 s
            if (millis() - s_ledT > 25) {
                s_ledT = millis();
                s_ledPwm = (uint8_t)constrain((int16_t)s_ledPwm + s_ledDir * 2, 0, 80);
                if (s_ledPwm == 0 || s_ledPwm == 80) s_ledDir = -s_ledDir;
                sensor_button_led_set(s_ledPwm);
            }
        }
    }

    // ── Background live reading for settings/tuning page (~every 2s when idle)──
    static uint32_t s_liveT = 0;
    if (!s_measuring && webserver_tune_active() && millis() - s_liveT > 2000) {
        s_liveT = millis();
        sensor_update_live_reading();
    }

    // ── Measurement (blocks loop1 while running) ──────────────────────────
    if (sensor_button_pressed()) {
        Serial.println(F("[main] Button pressed — measuring..."));
        s_measuring = true;

        float ph = sensor_measure_average();

        // Reset breathe state so it restarts cleanly
        s_ledPwm = 0; s_ledDir = 1; s_measuring = false;

        if (ph >= 0.0f) {
            mutex_enter_blocking(&g_dataMutex);
            g_phValue = ph;
            g_readingCount++;
            mutex_exit(&g_dataMutex);
        }
    }
}
