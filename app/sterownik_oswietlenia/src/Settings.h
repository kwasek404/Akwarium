#ifndef SETTINGS_H
#define SETTINGS_H

#include <EEPROM.h>
#include "Debug.h"
#include "Constants.h"

enum TimezoneSetting { TZ_UTC, TZ_WARSAW };

// Documented defaults, applied per field when the stored value cannot be valid.
const int SETTINGS_DEFAULT_START_HOUR = 8;
const int SETTINGS_DEFAULT_START_MINUTE = 0;
const int SETTINGS_DEFAULT_STOP_HOUR = 20;
const int SETTINGS_DEFAULT_STOP_MINUTE = 0;

struct Settings {
    int startHour = SETTINGS_DEFAULT_START_HOUR;
    int startMinute = SETTINGS_DEFAULT_START_MINUTE;
    int stopHour = SETTINGS_DEFAULT_STOP_HOUR;
    int stopMinute = SETTINGS_DEFAULT_STOP_MINUTE;
    TimezoneSetting timezone = TZ_WARSAW;
    int coldStartPercent = COLD_START_DEFAULT_PERCENT;

    void load() {
        DEBUG_PRINTLN("Settings: Loading from EEPROM...");
        // A blank or corrupted cell reads 0xFF, so every field is range checked
        // before it can reach the scheduler.
        int storedStartHour = EEPROM.read(EEPROM_TIMER_START_HOUR_ADDR);
        int storedStartMinute = EEPROM.read(EEPROM_TIMER_START_MINUTE_ADDR);
        int storedStopHour = EEPROM.read(EEPROM_TIMER_STOP_HOUR_ADDR);
        int storedStopMinute = EEPROM.read(EEPROM_TIMER_STOP_MINUTE_ADDR);
        startHour = (storedStartHour <= 23) ? storedStartHour : SETTINGS_DEFAULT_START_HOUR;
        startMinute = (storedStartMinute <= 59) ? storedStartMinute : SETTINGS_DEFAULT_START_MINUTE;
        stopHour = (storedStopHour <= 23) ? storedStopHour : SETTINGS_DEFAULT_STOP_HOUR;
        stopMinute = (storedStopMinute <= 59) ? storedStopMinute : SETTINGS_DEFAULT_STOP_MINUTE;
        timezone = (TimezoneSetting)EEPROM.read(EEPROM_TIMEZONE_ADDR);
        if (timezone > TZ_WARSAW) timezone = TZ_WARSAW; // Basic validation
        int storedColdStart = EEPROM.read(EEPROM_COLD_START_ADDR);
        coldStartPercent = (storedColdStart >= COLD_START_MIN_PERCENT && storedColdStart <= COLD_START_MAX_PERCENT &&
                            (storedColdStart - COLD_START_MIN_PERCENT) % COLD_START_STEP_PERCENT == 0)
                           ? storedColdStart : COLD_START_DEFAULT_PERCENT;
        DEBUG_PRINTF("Settings: Start=%02d:%02d, Stop=%02d:%02d, TZ=%d, ColdStart=%d\n", startHour, startMinute, stopHour, stopMinute, timezone, coldStartPercent);
    }

    void save() {
        DEBUG_PRINTLN("Settings: Saving to EEPROM...");
        EEPROM.write(EEPROM_TIMER_START_HOUR_ADDR, startHour);
        EEPROM.write(EEPROM_TIMER_START_MINUTE_ADDR, startMinute);
        EEPROM.write(EEPROM_TIMER_STOP_HOUR_ADDR, stopHour);
        EEPROM.write(EEPROM_TIMER_STOP_MINUTE_ADDR, stopMinute);
        EEPROM.write(EEPROM_TIMEZONE_ADDR, timezone);
        EEPROM.write(EEPROM_COLD_START_ADDR, coldStartPercent);
        DEBUG_PRINTLN("Settings: Save complete.");
    }
};

#endif // SETTINGS_H
