#ifndef SENSOR_H
#define SENSOR_H

#include <stdint.h>

// ── Sensor selection ───────────────────────────────────────────────────────────
// Comment out the one you are NOT using.
// #define SENSOR_USE_APDS9960   // uses Adafruit_APDS9960
#define SENSOR_USE_TCS34725  // uses Adafruit_TCS34725

// ── Pin assignments ────────────────────────────────────────────────────────────
static constexpr uint8_t SENSOR_INT_PIN    = 2;   // GP2  — sensor interrupt (active-low)
static constexpr uint8_t SENSOR_LED_PIN    = 3;   // GP3  — external illumination LED (LOW = off)
static constexpr uint8_t BUTTON_PIN        = 13;  // GP13 — trigger button (active-low, pulled up)
static constexpr uint8_t BUTTON_LED_PIN    = 12;  // GP12 — button LED (PWM, 0=off, 255=full)

// ── Measurement config ─────────────────────────────────────────────────────────
static constexpr uint8_t  MEASURE_SAMPLES      = 8;   // readings averaged per measurement
static constexpr uint16_t MEASURE_DELAY_MS     = 200; // ms between individual samples
static constexpr uint8_t  SENSOR_LED_BRIGHTNESS = 55; // illumination LED PWM level (0-255); lower = less saturation

// ── Calibration ───────────────────────────────────────────────────────────────
// Up to 5 reference points (known pH solution → measured hue).
// Stored in EEPROM by the sensor module.
static constexpr uint8_t CAL_MAX_POINTS = 5;

struct CalPoint { float hue; float ph; };

// ── Public API ─────────────────────────────────────────────────────────────────

// Call once in setup1().
bool sensor_init();

// Take one raw RGBC reading (illumination LED on for duration).
bool sensor_read_raw(uint16_t& r, uint16_t& g, uint16_t& b, uint16_t& c, uint16_t& lux);

// Average MEASURE_SAMPLES readings and return pH.
// Fades the button LED while busy. Returns -1 on failure.
float sensor_measure_average();

// Returns true if the button was pressed since last call (debounced).
bool sensor_button_pressed();

// Drive the button LED: 0=off, 255=full on, or call sensor_led_fade_tick()
// repeatedly in a loop to animate the fade-in/out during measurement.
void sensor_button_led_set(uint8_t brightness);

// ── Calibration API ───────────────────────────────────────────────────────────

// Add a calibration point: measure current hue and pair it with knownPh.
// Returns false if the sensor is not ready or the table is full.
bool sensor_cal_add(float knownPh);

// Clear all calibration points (reverts to built-in hue map).
void sensor_cal_clear();

// Return how many calibration points are currently stored.
uint8_t sensor_cal_count();

// Fill buf (length >= CAL_MAX_POINTS) with current points. Returns count.
uint8_t sensor_cal_get(CalPoint* buf);

// ── Runtime settings API ──────────────────────────────────────────────────────
// All changes take effect immediately on the sensor hardware.

// Illumination LED brightness for measurements (0=off, 255=full).
void    sensor_set_led_brightness(uint8_t pwm);
uint8_t sensor_get_led_brightness();

// TCS34725 integration time index (ignored for APDS9960):
//   0=2.4 ms  1=24 ms  2=50 ms  3=101 ms  4=154 ms (default)  5=700 ms
void    sensor_set_integration_time_idx(uint8_t idx);
uint8_t sensor_get_integration_time_idx();

// TCS34725 gain index (ignored for APDS9960):
//   0=1x  1=4x  2=16x (default)  3=60x
void    sensor_set_gain_idx(uint8_t idx);
uint8_t sensor_get_gain_idx();

// Take one LED-on raw reading and cache it. Call periodically from core 1
// when not measuring to feed the settings/tuning web page.
void sensor_update_live_reading();

// Read the most recently cached live values. Returns false if none yet.
bool sensor_get_last_raw(uint16_t& r, uint16_t& g, uint16_t& b,
                         uint16_t& c, float& hue);

#endif // SENSOR_H
