#ifndef WEBSERVER_H
#define WEBSERVER_H

#include <Arduino.h>
#include "pico/mutex.h"

// Initialise WiFi and start the web server.
//   - Reads credentials from EEPROM.
//   - If credentials are missing or the connection fails, starts a Wi-Fi
//     access point ("pHotonic-Setup") and serves a setup page so the user
//     can enter their credentials. On save the Pico reboots and connects.
//   - On successful connection, serves the pH dashboard on port 80.
//
// dataMutex    — mutex protecting the shared variables below
// phValue      — pointer to the latest pH reading (-1 = no reading yet)
// readingCount — pointer to the total number of readings taken
// ipAddress    — char[24] buffer; filled with the device IP after WiFi init
// apMode       — set to true if running as setup access point, false in station mode
void webserver_init(mutex_t* dataMutex, float* phValue, uint32_t* readingCount,
                    char* ipAddress, bool* apMode);

// Must be called from loop() on core 0 every iteration.
void webserver_handle();

// Returns true if the Tune page is currently open (polled /sensor/raw within 6 s).
bool webserver_tune_active();

#endif // WEBSERVER_H
