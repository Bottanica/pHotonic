#ifndef DISPLAY_H
#define DISPLAY_H

#include <Arduino.h>

// I2C0 pins — change here if you've wired differently
static constexpr uint8_t DISPLAY_SDA_PIN = 4;
static constexpr uint8_t DISPLAY_SCL_PIN = 5;

// SSD1306 I2C address (0x3C is the most common; some modules use 0x3D)
static constexpr uint8_t DISPLAY_I2C_ADDR = 0x3C;

// Initialise the SSD1306 OLED.
// Returns true on success, false if the display was not found on I2C.
bool display_init();

// Show the device IP address (and optionally a mode label) on the OLED.
//   ipAddress — e.g. "192.168.1.42" or IP string from WiFi.localIP().toString()
//   apMode    — true → show "Setup AP" header instead of "pHotonic"
void display_show_ip(const char* ipAddress, bool apMode = false);

// Blank the display (call when going to sleep / no readings yet)
void display_clear();

#endif // DISPLAY_H
