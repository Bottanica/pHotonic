#include "sensor.h"

#include <Arduino.h>
#include <Wire.h>
#include <EEPROM.h>

#if defined(SENSOR_USE_APDS9960)
  #include <Adafruit_APDS9960.h>
#elif defined(SENSOR_USE_TCS34725)
  #include <Adafruit_TCS34725.h>
#else
  #error "Define either SENSOR_USE_APDS9960 or SENSOR_USE_TCS34725 in sensor.h"
#endif

// ── EEPROM layout (sensor calibration block) ───────────────────────────────────
// We use addresses 200-299 so we don't collide with the webserver's 0-99 block.
static constexpr int     CAL_EEPROM_BASE  = 200;
static constexpr uint8_t CAL_EEPROM_MAGIC = 0xCA;
// Layout: [magic 1B][count 1B][CalPoint×5: hue 4B + ph 4B = 8B each] = 42 B total

// ── Module state ───────────────────────────────────────────────────────────────
#if defined(SENSOR_USE_APDS9960)
static Adafruit_APDS9960 s_apds;
#elif defined(SENSOR_USE_TCS34725)
static Adafruit_TCS34725 s_tcs(TCS34725_INTEGRATIONTIME_154MS, TCS34725_GAIN_16X);
#endif
static bool     s_ready    = false;
static bool     s_lastBtn  = HIGH;          // previous debounced button state
static uint32_t s_btnTime  = 0;             // last edge timestamp (ms)
static constexpr uint16_t DEBOUNCE_MS = 50;

// ── Runtime settings (tunable via web settings page) ──────────────────────────
static uint8_t  s_ledBrightness = SENSOR_LED_BRIGHTNESS;
static uint8_t  s_integTimeIdx  = 4;   // default: TCS34725_INTEGRATIONTIME_154MS
static uint8_t  s_gainIdx       = 2;   // default: TCS34725_GAIN_16X

// ── Live reading cache (updated by sensor_update_live_reading()) ───────────────
static uint16_t s_liveR = 0, s_liveG = 0, s_liveB = 0, s_liveC = 0;
static float    s_liveHue = -1.0f;
static bool     s_hasLive = false;

// No file-scope TCS type arrays — switches used in functions instead.

// Calibration table (loaded from EEPROM on init, written on sensor_cal_add)
static CalPoint s_cal[CAL_MAX_POINTS];
static uint8_t  s_calCount = 0;

// ── Built-in hue→pH map (universal indicator paper, daylight-white LED) ────────
struct PhPoint { float hue; float ph; };
static constexpr PhPoint PH_MAP[] = {
    {  10.0f,  1.0f },
    {  25.0f,  2.0f },
    {  35.0f,  3.0f },
    {  50.0f,  4.0f },
    {  60.0f,  5.0f },
    {  90.0f,  6.0f },
    { 120.0f,  7.0f },
    { 150.0f,  8.0f },
    { 180.0f,  9.0f },
    { 210.0f, 10.0f },
    { 230.0f, 11.0f },
    { 260.0f, 12.0f },
    { 280.0f, 13.0f },
    { 300.0f, 14.0f },
};
static constexpr uint8_t PH_MAP_LEN = sizeof(PH_MAP) / sizeof(PH_MAP[0]);

// ── EEPROM helpers ─────────────────────────────────────────────────────────────
static void cal_eeprom_load() {
    EEPROM.begin(300);
    if (EEPROM.read(CAL_EEPROM_BASE) != CAL_EEPROM_MAGIC) { s_calCount = 0; return; }
    s_calCount = min((uint8_t)EEPROM.read(CAL_EEPROM_BASE + 1), (uint8_t)CAL_MAX_POINTS);
    for (uint8_t i = 0; i < s_calCount; i++) {
        int addr = CAL_EEPROM_BASE + 2 + i * 8;
        EEPROM.get(addr,     s_cal[i].hue);
        EEPROM.get(addr + 4, s_cal[i].ph);
    }
}

static void cal_eeprom_save() {
    EEPROM.begin(300);
    EEPROM.write(CAL_EEPROM_BASE,     CAL_EEPROM_MAGIC);
    EEPROM.write(CAL_EEPROM_BASE + 1, s_calCount);
    for (uint8_t i = 0; i < s_calCount; i++) {
        int addr = CAL_EEPROM_BASE + 2 + i * 8;
        EEPROM.put(addr,     s_cal[i].hue);
        EEPROM.put(addr + 4, s_cal[i].ph);
    }
    EEPROM.commit();
}

// ── Colour helpers ─────────────────────────────────────────────────────────────
static float compute_hue(uint16_t r, uint16_t g, uint16_t b, uint16_t c) {
    if (c < 10) return -1.0f;
    float fr = (float)r / (float)c;
    float fg = (float)g / (float)c;
    float fb = (float)b / (float)c;
    float cmax = max(fr, max(fg, fb));
    float cmin = min(fr, min(fg, fb));
    float delta = cmax - cmin;
    if (delta < 0.01f) return -1.0f;
    float hue;
    if (cmax == fr)      hue = 60.0f * fmod((fg - fb) / delta, 6.0f);
    else if (cmax == fg) hue = 60.0f * (((fb - fr) / delta) + 2.0f);
    else                 hue = 60.0f * (((fr - fg) / delta) + 4.0f);
    if (hue < 0.0f) hue += 360.0f;
    return hue;
}

// Interpolate within a sorted array of (hue, ph) pairs.
static float interp_ph(const float* hues, const float* phs, uint8_t len, float hue) {
    if (hue <= hues[0])       return phs[0];
    if (hue >= hues[len - 1]) return phs[len - 1];
    for (uint8_t i = 0; i < len - 1; i++) {
        if (hue >= hues[i] && hue < hues[i + 1]) {
            float t = (hue - hues[i]) / (hues[i + 1] - hues[i]);
            return phs[i] + t * (phs[i + 1] - phs[i]);
        }
    }
    return -1.0f;
}

static float hue_to_ph(float hue) {
    // If we have calibration points, sort and use them; otherwise fall back to built-in map.
    if (s_calCount >= 2) {
        // Simple insertion sort into temp arrays (max 5 points, cost negligible)
        float hues[CAL_MAX_POINTS], phs[CAL_MAX_POINTS];
        for (uint8_t i = 0; i < s_calCount; i++) { hues[i] = s_cal[i].hue; phs[i] = s_cal[i].ph; }
        for (uint8_t i = 1; i < s_calCount; i++) {
            float kh = hues[i], kp = phs[i]; int j = (int)i - 1;
            while (j >= 0 && hues[j] > kh) { hues[j+1] = hues[j]; phs[j+1] = phs[j]; j--; }
            hues[j+1] = kh; phs[j+1] = kp;
        }
        return interp_ph(hues, phs, s_calCount, hue);
    }
    // Built-in map
    float hues[PH_MAP_LEN], phs[PH_MAP_LEN];
    for (uint8_t i = 0; i < PH_MAP_LEN; i++) { hues[i] = PH_MAP[i].hue; phs[i] = PH_MAP[i].ph; }
    return interp_ph(hues, phs, PH_MAP_LEN, hue);
}

// ── Public API ─────────────────────────────────────────────────────────────────

bool sensor_init() {
    pinMode(SENSOR_LED_PIN, OUTPUT);
    digitalWrite(SENSOR_LED_PIN, LOW);
    pinMode(SENSOR_INT_PIN, INPUT_PULLUP);
    pinMode(BUTTON_PIN,     INPUT_PULLUP);
    pinMode(BUTTON_LED_PIN, OUTPUT);
    analogWrite(BUTTON_LED_PIN, 0);

    cal_eeprom_load();
    Serial.print(F("[sensor] Calibration points loaded: "));
    Serial.println(s_calCount);

#if defined(SENSOR_USE_APDS9960)
    if (!s_apds.begin()) {
        Serial.println(F("[sensor] APDS9960 not found on I2C."));
        return false;
    }
    // Enable colour/clear channel; disable proximity and gesture (not needed)
    s_apds.enableColor(true);
    s_apds.enableProximity(false);
    s_ready = true;
    Serial.println(F("[sensor] APDS9960 ready."));

#elif defined(SENSOR_USE_TCS34725)
    if (!s_tcs.begin()) {
        Serial.println(F("[sensor] TCS34725 not found on I2C."));
        return false;
    }
    s_tcs.setInterrupt(false);
    s_ready = true;
    Serial.println(F("[sensor] TCS34725 ready."));
#endif

    return true;
}

bool sensor_read_raw(uint16_t& r, uint16_t& g, uint16_t& b, uint16_t& c, uint16_t& lux) {
    if (!s_ready) return false;

#if defined(SENSOR_USE_APDS9960)
    // Wait for a colour sample to be ready (poll with timeout)
    uint32_t t0 = millis();
    while (!s_apds.colorDataReady() && millis() - t0 < 300) delay(5);
    s_apds.getColorData(&r, &g, &b, &c);
    lux = c;   // APDS9960 has no lux function; use clear channel as brightness proxy

#elif defined(SENSOR_USE_TCS34725)
    // Delay matches the current integration time setting
    static const uint16_t int_delays[6] = { 5, 28, 55, 105, 160, 618 };
    delay(int_delays[s_integTimeIdx]);
    s_tcs.getRawData(&r, &g, &b, &c);
    lux = s_tcs.calculateLux(r, g, b);
    // Cache for live readout
    s_liveR = r; s_liveG = g; s_liveB = b; s_liveC = c;
    s_liveHue = compute_hue(r, g, b, c);
    s_hasLive = true;
#endif

    Serial.print(F("[sensor] R=")); Serial.print(r);
    Serial.print(F(" G="));        Serial.print(g);
    Serial.print(F(" B="));        Serial.print(b);
    Serial.print(F(" C="));        Serial.print(c);
    Serial.print(F(" Lux="));      Serial.println(lux);
    return true;
}

float sensor_measure_average() {
    if (!s_ready) return -1.0f;

    // Turn illumination LED on (PWM-dimmed to avoid sensor saturation) and wait to stabilise
    analogWrite(SENSOR_LED_PIN, s_ledBrightness);
    analogWrite(BUTTON_LED_PIN, 255);
    delay(300);   // 300 ms warmup — lets the LED settle and paper colour stabilise

    // Collect samples
    float hues[MEASURE_SAMPLES];
    uint8_t good = 0;

    for (uint8_t i = 0; i < MEASURE_SAMPLES; i++) {
        uint16_t r, g, b, c, lux;
        if (sensor_read_raw(r, g, b, c, lux)) {
            float h = compute_hue(r, g, b, c);
            if (h >= 0.0f) hues[good++] = h;
        }
        delay(MEASURE_DELAY_MS);
    }

    // LED off — caller resumes its own animation
    analogWrite(SENSOR_LED_PIN, 0);
    analogWrite(BUTTON_LED_PIN, 0);

    if (good == 0) {
        Serial.println(F("[sensor] Average: no valid readings."));
        return -1.0f;
    }

    // Outlier rejection: drop readings outside 1.5× IQR (only if enough samples)
    float hue;
    if (good >= 4) {
        // Simple insertion sort
        for (uint8_t i = 1; i < good; i++) {
            float k = hues[i]; int j = (int)i - 1;
            while (j >= 0 && hues[j] > k) { hues[j+1] = hues[j]; j--; }
            hues[j+1] = k;
        }
        float q1 = hues[good / 4];
        float q3 = hues[(good * 3) / 4];
        float iqr = q3 - q1;
        float lo = q1 - 1.5f * iqr;
        float hi = q3 + 1.5f * iqr;
        float sum = 0.0f; uint8_t n = 0;
        for (uint8_t i = 0; i < good; i++) {
            if (hues[i] >= lo && hues[i] <= hi) { sum += hues[i]; n++; }
        }
        hue = (n > 0) ? sum / n : hues[good / 2];  // fallback to median
    } else {
        float sum = 0.0f;
        for (uint8_t i = 0; i < good; i++) sum += hues[i];
        hue = sum / good;
    }

    float ph = hue_to_ph(hue);
    Serial.print(F("[sensor] Average hue=")); Serial.print(hue, 1);
    Serial.print(F("  pH≈"));                Serial.println(ph, 2);
    return ph;
}

bool sensor_button_pressed() {
    bool cur = (digitalRead(BUTTON_PIN) == LOW);
    uint32_t now = millis();
    if (cur != s_lastBtn && (now - s_btnTime) > DEBOUNCE_MS) {
        s_lastBtn = cur;
        s_btnTime = now;
        if (cur) return true;   // falling edge = press
    }
    return false;
}

void sensor_button_led_set(uint8_t brightness) {
    analogWrite(BUTTON_LED_PIN, brightness);
}

// ── Calibration API ───────────────────────────────────────────────────────────

bool sensor_cal_add(float knownPh) {
    if (!s_ready || s_calCount >= CAL_MAX_POINTS) return false;

    // Take a fresh averaged hue reading with LED on (PWM-dimmed)
    float hueSum = 0; uint8_t good = 0;
    analogWrite(SENSOR_LED_PIN, s_ledBrightness);
    for (uint8_t i = 0; i < MEASURE_SAMPLES; i++) {
        uint16_t r, g, b, c, lux;
        if (sensor_read_raw(r, g, b, c, lux)) {
            float h = compute_hue(r, g, b, c);
            if (h >= 0.0f) { hueSum += h; good++; }
        }
        delay(MEASURE_DELAY_MS);
    }
    analogWrite(SENSOR_LED_PIN, 0);
    if (good == 0) return false;
    float hue = hueSum / good;

    // Replace existing point if same pH, otherwise append
    for (uint8_t i = 0; i < s_calCount; i++) {
        if (fabsf(s_cal[i].ph - knownPh) < 0.05f) {
            s_cal[i].hue = hue;
            cal_eeprom_save();
            Serial.print(F("[cal] Updated pH=")); Serial.print(knownPh);
            Serial.print(F(" hue=")); Serial.println(hue, 1);
            return true;
        }
    }
    s_cal[s_calCount++] = { hue, knownPh };
    cal_eeprom_save();
    Serial.print(F("[cal] Added pH=")); Serial.print(knownPh);
    Serial.print(F(" hue=")); Serial.println(hue, 1);
    return true;
}

void sensor_cal_clear() {
    s_calCount = 0;
    EEPROM.begin(300);
    EEPROM.write(CAL_EEPROM_BASE, 0x00);
    EEPROM.commit();
    Serial.println(F("[cal] Calibration cleared."));
}

uint8_t sensor_cal_count() { return s_calCount; }

uint8_t sensor_cal_get(CalPoint* buf) {
    for (uint8_t i = 0; i < s_calCount; i++) buf[i] = s_cal[i];
    return s_calCount;
}

// ── Runtime settings API ──────────────────────────────────────────────────────

void sensor_set_led_brightness(uint8_t pwm) { s_ledBrightness = pwm; }
uint8_t sensor_get_led_brightness()         { return s_ledBrightness; }

void sensor_set_integration_time_idx(uint8_t idx) {
    if (idx > 5) idx = 5;
    s_integTimeIdx = idx;
#ifdef SENSOR_USE_TCS34725
    if (s_ready) {
        uint8_t t;
        switch (idx) {
            case 0:  t = TCS34725_INTEGRATIONTIME_2_4MS; break;
            case 1:  t = TCS34725_INTEGRATIONTIME_24MS;  break;
            case 2:  t = TCS34725_INTEGRATIONTIME_50MS;  break;
            case 3:  t = TCS34725_INTEGRATIONTIME_101MS; break;
            case 4:  t = TCS34725_INTEGRATIONTIME_154MS; break;
            default: t = TCS34725_INTEGRATIONTIME_614MS; break;
        }
        s_tcs.setIntegrationTime(t);
    }
#endif
}
uint8_t sensor_get_integration_time_idx() { return s_integTimeIdx; }

void sensor_set_gain_idx(uint8_t idx) {
    if (idx > 3) idx = 3;
    s_gainIdx = idx;
#ifdef SENSOR_USE_TCS34725
    if (s_ready) {
        tcs34725Gain_t g;
        switch (idx) {
            case 0:  g = TCS34725_GAIN_1X;  break;
            case 1:  g = TCS34725_GAIN_4X;  break;
            case 2:  g = TCS34725_GAIN_16X; break;
            default: g = TCS34725_GAIN_60X; break;
        }
        s_tcs.setGain(g);
    }
#endif
}
uint8_t sensor_get_gain_idx() { return s_gainIdx; }

void sensor_update_live_reading() {
    if (!s_ready) return;
    analogWrite(SENSOR_LED_PIN, s_ledBrightness);
    // sensor_read_raw already waits for integration; just call it directly
    uint16_t r, g, b, c, lux;
    sensor_read_raw(r, g, b, c, lux);   // also updates s_live* cache internally
    analogWrite(SENSOR_LED_PIN, 0);
}

bool sensor_get_last_raw(uint16_t& r, uint16_t& g, uint16_t& b,
                         uint16_t& c, float& hue) {
    if (!s_hasLive) return false;
    r = s_liveR; g = s_liveG; b = s_liveB; c = s_liveC; hue = s_liveHue;
    return true;
}

