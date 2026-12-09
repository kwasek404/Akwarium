#ifndef CONSTANTS_H
#define CONSTANTS_H

#include <Arduino.h>

// Pin Definitions
const uint8_t BUTTON_RIGHT_PIN = 12;
const uint8_t BUTTON_SET_PIN = 11;
const uint8_t BUTTON_MINUS_PIN = 10;
const uint8_t BUTTON_PLUS_PIN = 9;

const uint8_t RTC_CLK_PIN = 6;
const uint8_t RTC_DAT_PIN = 7;
const uint8_t RTC_RST_PIN = 8;

const uint8_t VOLTAGE_FEEDBACK_PIN = A2;
const uint8_t VOLTAGE_OUTPUT_PIN = 5;

const uint8_t SWITCH_TRANSFORMER_PIN = 2;
const uint8_t SWITCH_BALLAST_1_PIN = 3;
const uint8_t SWITCH_BALLAST_2_PIN = 4;
const uint8_t SWITCH_BALLAST_3_PIN = A3;

// I2C LCD Configuration
const uint8_t LCD_ADDRESS = 0x27;
const uint8_t LCD_COLS = 16;
const uint8_t LCD_ROWS = 2;

// EEPROM Addresses
const int EEPROM_TIMER_START_HOUR_ADDR = 0;
const int EEPROM_TIMER_START_MINUTE_ADDR = 1;
const int EEPROM_TIMER_STOP_HOUR_ADDR = 2;
const int EEPROM_TIMER_STOP_MINUTE_ADDR = 3;
const int EEPROM_TIMEZONE_ADDR = 4;
const int EEPROM_COLD_START_ADDR = 5; // 0-4 are taken by the settings above

// Cold-start setting: X is the per-tube strike floor. A new mask joins only once
// the running mask reaches 100% per tube, floored at max(20, 0.6X) percent system
// for the 1->3 join and max(60, X) percent system for the 3->5 join.
const int COLD_START_MIN_PERCENT = 10;
const int COLD_START_MAX_PERCENT = 60;
const int COLD_START_STEP_PERCENT = 5;
const int COLD_START_DEFAULT_PERCENT = 50;

// Behavior Constants
const unsigned long ACTIVITY_BACKLIGHT_SECONDS = 60;
const unsigned long BUTTON_DEBOUNCE_DELAY = 50; // ms
const unsigned long LONG_PRESS_DELAY = 500; // ms to trigger a long press
const unsigned long HOLD_REPEAT_DELAY = 150; // ms between repeats when holding
const unsigned long SEQUENTIAL_SWITCH_DELAY_MS = 1000; // 1 second between switching ballasts
const unsigned long SOFT_START_DURATION_MS = 120000UL; // 2 min ramp, only when starting from the dark (no ballast lit)
const unsigned long FAN_COOLDOWN_MS = 300000UL; // 5 minutes cooldown after lights off
const unsigned long TRANSFORMER_WARMUP_MS = 1500; // 1.5s for 1-10V circuit stabilization

// 1-10V dimming loop, measured on hardware 2026-12-08:
// feedback percent = 1.320*duty - 14.42, invertible as duty = 10.9 + 0.758*pct.
// Below duty 11 the feedback reads 0, above duty 87 it clips at 100. The plant is
// first order with tau about 5 s, monotone, with no periodic ripple.
const float DUTY_AT_ZERO_PCT   = 10.9f;   // duty that yields 1.0 V, feedback 0 percent
const float DUTY_PER_PCT       = 0.758f;  // duty points per feedback percent point
const float TRIM_KI_PER_SEC    = 0.10f;   // integral trim, percent per second per percent of error
const float TRIM_LIMIT_PCT     = 8.0f;    // trim authority, percent of the 0-100 power scale
const float TRIM_DEADBAND_PCT  = 0.8f;    // no trim inside this band
const float TRIM_ACTIVE_BAND_PCT = 8.0f;  // trim integrates only inside this band (anti-windup)
const float TRIM_RATE_LIMIT_PCT_PER_SEC = 0.5f; // trim integrates only when the feedback moves slower than this
const float SETTLE_BAND_PCT    = 1.5f;    // convergence band
const unsigned long SETTLE_DWELL_MS = 2000UL; // time continuously inside the band
// A cold pre-position at low targets is slow, so 90 s keeps normal operation clear of the fallback.
const unsigned long TRANSITION_SETTLE_TIMEOUT_MS = 90000UL;

// Lighting Control
const int ANALOG_READ_RESOLUTION = 1023;
const int ANALOG_WRITE_RESOLUTION = 255;

// Voltage regulation
const float MIN_WARM_PER_TUBE_POWER = 5.0f;    // warm operation minimum per-tube % (stable arc)
const unsigned long TUBE_WARMUP_MS = 300000UL;  // 5 min for tube arc/gas stabilization

// QTi Osram T5HO 54W power model (per ballast)
// System watts = overhead + tubes * (CATHODE_WATTS + ARC_WATTS_PER_TUBE * dimFraction)
// Verified: B1/B2 @100% = 12 + 2*(3.5+50.5) = 120W, B3 @100% = 8 + 1*54 = 62W
const float BALLAST_PAIR_OVERHEAD_WATTS = 12.0f;  // B1/B2 static electronics draw
const float BALLAST_SINGLE_OVERHEAD_WATTS = 8.0f; // B3 static electronics draw
const float CATHODE_WATTS_PER_TUBE = 3.5f;         // cathode heating, constant when lit
const float ARC_WATTS_PER_TUBE = 50.5f;            // scales linearly with dimming

// UI Constants
const int MAIN_MENU_SIZE = 6;

#endif // CONSTANTS_H
