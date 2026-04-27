#include "display.h"

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

static constexpr uint8_t SCREEN_W   = 128;
static constexpr uint8_t SCREEN_H   = 64;
static constexpr int8_t  OLED_RESET = -1;   // shared reset line with MCU

static Adafruit_SSD1306 s_display(SCREEN_W, SCREEN_H, &Wire, OLED_RESET);
static bool s_ready = false;

bool display_init() {
    Wire.setSDA(DISPLAY_SDA_PIN);
    Wire.setSCL(DISPLAY_SCL_PIN);
    // Wire.begin() is called in setup1() before display_init()

    if (!s_display.begin(SSD1306_SWITCHCAPVCC, DISPLAY_I2C_ADDR)) {
        Serial.println(F("[display] SSD1306 not found on I2C."));
        return false;
    }

    s_ready = true;
    s_display.clearDisplay();
    s_display.setTextColor(SSD1306_WHITE);
    s_display.setTextWrap(false);

    // Splash on first boot
    s_display.setTextSize(2);
    s_display.setCursor(4, 10);
    s_display.print(F("pHotonic"));
    s_display.setTextSize(1);
    s_display.setCursor(28, 34);
    s_display.print(F("pH Meter v1.0"));
    s_display.setCursor(12, 48);
    s_display.print(F("Starting WiFi..."));
    s_display.display();

    Serial.println(F("[display] SSD1306 ready."));
    return true;
}

void display_show_ip(const char* ipAddress, bool apMode) {
    if (!s_ready) return;

    s_display.clearDisplay();

    // ── Header bar ────────────────────────────────────────────────────────────
    s_display.fillRect(0, 0, SCREEN_W, 14, SSD1306_WHITE);
    s_display.setTextColor(SSD1306_BLACK);
    s_display.setTextSize(1);
    if (apMode) {
        s_display.setCursor(20, 3);
        s_display.print(F("pHotonic Setup AP"));
    } else {
        s_display.setCursor(34, 3);
        s_display.print(F("pHotonic"));
    }
    s_display.setTextColor(SSD1306_WHITE);

    // ── Mode / instruction label ──────────────────────────────────────────────
    s_display.setTextSize(1);
    if (apMode) {
        s_display.setCursor(0, 18);
        s_display.print(F("Connect to WiFi:"));
        s_display.setCursor(0, 28);
        s_display.print(F("pHotonic-Setup"));
        s_display.setCursor(0, 40);
        s_display.print(F("Then open:"));
    } else {
        s_display.setCursor(0, 18);
        s_display.print(F("Device IP address:"));
    }

    // ── IP address (auto-fit) ─────────────────────────────────────────────────
    int16_t  x1, y1;
    uint16_t w, h;
    uint8_t  textSize = apMode ? 1 : 2;
    s_display.setTextSize(textSize);
    s_display.getTextBounds(ipAddress, 0, 0, &x1, &y1, &w, &h);
    // If it overflows, drop to size 1
    if (w > SCREEN_W) {
        textSize = 1;
        s_display.setTextSize(1);
        s_display.getTextBounds(ipAddress, 0, 0, &x1, &y1, &w, &h);
    }
    int16_t cx = ((int16_t)SCREEN_W - (int16_t)w) / 2;
    int16_t cy = apMode ? 50 : (textSize == 2 ? 40 : 44);
    s_display.setCursor(cx < 0 ? 0 : cx, cy);
    s_display.print(ipAddress);

    s_display.display();
}

void display_clear() {
    if (!s_ready) return;
    s_display.clearDisplay();
    s_display.display();
}
