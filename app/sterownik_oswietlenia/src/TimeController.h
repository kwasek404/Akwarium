#ifndef TIME_CONTROLLER_H
#define TIME_CONTROLLER_H

#include <virtuabotixRTC.h>
#include <TimeLib.h>
#include "Settings.h"
#include "Timezones.h"

class TimeController {
public:
    TimeController(uint8_t clk, uint8_t dat, uint8_t rst) : rtc(clk, dat, rst) {}

    uint8_t bootValidCount = 0;
    uint8_t bootQuorumSize = 0;
    bool bootQuorumReached = false;

    void begin() {
        rtc.begin();

        const uint8_t NUM_READS = 7;
        time_t readings[NUM_READS];
        for (uint8_t i = 0; i < NUM_READS; i++) {
            readings[i] = getRawRtcTime();
            if (i < NUM_READS - 1) delay(30);
        }

        uint8_t validCount = 0;
        for (uint8_t i = 0; i < NUM_READS; i++) {
            if (isTimeValid(readings[i])) validCount++;
        }
        bootValidCount = validCount;

        time_t initialTime = getQuorumTime(readings, NUM_READS);

        ::setTime(initialTime);
        lastKnownGoodTime = initialTime;
        lastSyncMillis = millis();
    }

    time_t nowUTC() {
        // The RTC bus stays silent outside boot and explicit time-set. The
        // ATmega clock extrapolates in 1s increments, keeping the millis
        // delta small so the 49.7-day millis wrap-around is harmless.
        unsigned long now = millis();
        unsigned long delta = now - lastSyncMillis;
        if (delta >= 1000) {
            lastKnownGoodTime += delta / 1000;
            lastSyncMillis += (delta / 1000) * 1000;
        }
        return lastKnownGoodTime;
    }

    time_t toLocal(time_t utc, const Settings& settings) {
        if (settings.timezone == TZ_WARSAW) {
            return warsawTZ.toLocal(utc);
        }
        return utc;
    }

    void beginTimeEdit(const Settings& settings) {
        editBaseTime = toLocal(nowUTC(), settings);
        editOffset = 0;
    }

    void adjustEditOffset(long adjustment) {
        editOffset += adjustment;
    }

    time_t getEditTime() const {
        return editBaseTime + editOffset;
    }

    void commitTimeEdit(const Settings& settings) {
        time_t localTime = editBaseTime + editOffset;
        time_t utcTime = (settings.timezone == TZ_WARSAW) ? warsawTZ.toUTC(localTime) : localTime;
        rtc.setDS1302Time(::second(utcTime), ::minute(utcTime), ::hour(utcTime), 0, ::day(utcTime), ::month(utcTime), ::year(utcTime));

        // Verify the write landed; one retry, then fall back to the requested
        // value and leave bootQuorumReached false so the UI keeps warning.
        time_t readBack = getRawRtcTime();
        long diff = (long)(readBack - utcTime);
        if (diff < 0) diff = -diff;
        if (!isTimeValid(readBack) || diff > 2) {
            rtc.setDS1302Time(::second(utcTime), ::minute(utcTime), ::hour(utcTime), 0, ::day(utcTime), ::month(utcTime), ::year(utcTime));
            readBack = getRawRtcTime();
            diff = (long)(readBack - utcTime);
            if (diff < 0) diff = -diff;
        }

        if (isTimeValid(readBack) && diff <= 2) {
            lastKnownGoodTime = readBack;
            bootQuorumReached = true;
        } else {
            lastKnownGoodTime = utcTime;
            bootQuorumReached = false;
        }

        lastSyncMillis = millis();
    }

private:
    time_t editBaseTime = 0;
    long editOffset = 0;

    virtuabotixRTC rtc;
    time_t lastKnownGoodTime = 0;
    unsigned long lastSyncMillis = 0;

    time_t getRawRtcTime() {
        rtc.updateTime();
        tmElements_t tm;
        tm.Year = rtc.year - 1970;
        tm.Month = rtc.month;
        tm.Day = rtc.dayofmonth;
        tm.Hour = rtc.hours;
        tm.Minute = rtc.minutes;
        tm.Second = rtc.seconds;
        return makeTime(tm);
    }

    bool isTimeValid(time_t t) {
        if (t <= 0) return false;
        int y = ::year(t);
        int m = ::month(t);
        int d = ::day(t);
        int h = ::hour(t);
        int mi = ::minute(t);
        int s = ::second(t);
        if (m < 1 || m > 12) return false;
        if (d < 1 || d > 31) return false;
        if (h > 23) return false;
        if (mi > 59) return false;
        if (s > 59) return false;
        if (y < 2000 || y > 2099) return false;
        return true;
    }

    time_t getQuorumTime(time_t* readings, uint8_t count) {
        uint8_t bestCount = 0;
        time_t bestTime = readings[0];

        for (uint8_t i = 0; i < count; i++) {
            if (!isTimeValid(readings[i])) continue;
            uint8_t matches = 0;
            for (uint8_t j = 0; j < count; j++) {
                if (!isTimeValid(readings[j])) continue;
                long diff = (long)(readings[j] - readings[i]);
                if (diff < 0) diff = -diff;
                if (diff <= 2) matches++;
            }
            if (matches > bestCount) {
                bestCount = matches;
                bestTime = readings[i];
            }
        }

        bootQuorumSize = bestCount;
        bootQuorumReached = (bestCount >= 3);

        if (bestCount >= 3) return bestTime;

        for (uint8_t i = 0; i < count; i++) {
            if (isTimeValid(readings[i])) return readings[i];
        }

        return readings[count - 1];
    }
};

#endif // TIME_CONTROLLER_H
