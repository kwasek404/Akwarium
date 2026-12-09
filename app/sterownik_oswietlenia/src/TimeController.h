#ifndef TIME_CONTROLLER_H
#define TIME_CONTROLLER_H

#include <avr/wdt.h>
#include <virtuabotixRTC.h>
#include <TimeLib.h>
#include "Settings.h"
#include "Timezones.h"

// Validity marker in DS1302 RAM, written only by a verified commitTimeEdit and read once at boot. The
// battery-backed RAM keeps it across a power loss, so boot can tell a clock that was really set from
// one that never was. The second byte is a checksum over the marker itself: a checksum over the eight
// clock registers could not be re-verified later, because those registers advance with time.
#define RTC_MARKER_ADDR  0xC0
#define RTC_MARKER_MAGIC 0x5A

// Boot default when the time cannot be trusted: 2000-01-01 00:00:00 UTC. It is the earliest instant the
// date validation accepts, and it starts at 00:00 with an even rotation key (day + month*31 = 32), so
// updateDailyRotation picks B1 as the primary pair: the controller begins in the pre-dawn OFF state and
// runs its normal 24 h cycle from a known point instead of dropping into whichever phase a garbage
// reading happens to encode.
#define RTC_DEFAULT_TIME 946684800UL

class TimeController {
public:
    TimeController(uint8_t clk, uint8_t dat, uint8_t rst) : rtc(clk, dat, rst) {}

    uint8_t bootValidCount = 0;
    uint8_t bootQuorumSize = 0;
    bool bootQuorumReached = false;
    bool rtcWriteError = false;
    bool markerValid = false;
    bool clockTicking = false;
    bool clockStartFault = false;

    void begin() {
        rtc.begin();
        clockStartFault = rtc.clockStartFault;
        markerValid = readValidityMarker();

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

        time_t quorumTime = getQuorumTime(readings, NUM_READS);
        clockTicking = markerValid && bootQuorumSize >= 3 && checkTicking();

        // Agreement between readings says nothing about correctness, so the time is trusted only when
        // the clock was set by this firmware, is running, and still reads consistently.
        bool trusted = markerValid && !clockStartFault && bootQuorumSize >= 3 && clockTicking;
        time_t initialTime = trusted ? quorumTime : RTC_DEFAULT_TIME;

        bootQuorumReached = trusted;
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
        rtcWriteError = false;
        time_t localTime = editBaseTime + editOffset;
        time_t utcTime = (settings.timezone == TZ_WARSAW) ? warsawTZ.toUTC(localTime) : localTime;

        // The burst write reports WP and its own read-back, but neither proves the clock holds the
        // requested value, so the set counts only when a 5-read quorum lands within +-2 s. One retry.
        bool verified = false;
        for (uint8_t attempt = 0; attempt < 2 && !verified; attempt++) {
            if (!rtc.setDS1302Time(::second(utcTime), ::minute(utcTime), ::hour(utcTime), 0,
                                   ::day(utcTime), ::month(utcTime), ::year(utcTime))) {
                continue;
            }
            verified = readBackQuorum(utcTime);
        }

        if (verified && writeValidityMarker()) {
            lastKnownGoodTime = utcTime;
            bootQuorumReached = true;
        } else {
            lastKnownGoodTime = utcTime;
            bootQuorumReached = false;
            rtcWriteError = true;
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
        // A burst read returns whatever the marginal I/O line produced, so every field is range-checked
        // before the struct reaches makeTime.
        if (rtc.year < 2000 || rtc.year > 2099) return 0;
        if (rtc.month < 1 || rtc.month > 12) return 0;
        if (rtc.dayofmonth < 1 || rtc.dayofmonth > 31) return 0;
        if (rtc.hours > 23 || rtc.minutes > 59 || rtc.seconds > 59) return 0;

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
        time_t bestTime = 0;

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
        return bestTime;
    }

    bool checkTicking() {
        uint8_t before = rtc.DS1302_read(0x81);
        for (uint8_t i = 0; i < 12; i++) {
            wdt_reset();
            delay(100);
        }
        uint8_t after = rtc.DS1302_read(0x81);
        return before != after;
    }

    bool readBackQuorum(time_t target) {
        const uint8_t NUM_READS = 5;
        uint8_t matches = 0;
        for (uint8_t i = 0; i < NUM_READS; i++) {
            time_t readBack = getRawRtcTime();
            if (isTimeValid(readBack)) {
                long diff = (long)(readBack - target);
                if (diff < 0) diff = -diff;
                if (diff <= 2) matches++;
            }
            if (i < NUM_READS - 1) delay(30);
        }
        return matches >= 3;
    }

    static uint8_t markerChecksum(uint8_t magic) {
        return (uint8_t)(magic ^ 0xFF);
    }

    bool writeValidityMarker() {
        if (!rtc.DS1302_ramWrite(RTC_MARKER_ADDR, RTC_MARKER_MAGIC)) return false;
        return rtc.DS1302_ramWrite(RTC_MARKER_ADDR + 1, markerChecksum(RTC_MARKER_MAGIC));
    }

    bool readValidityMarker() {
        uint8_t magic = 0;
        uint8_t check = 0;
        if (!rtc.DS1302_ramRead(RTC_MARKER_ADDR, magic)) return false;
        if (!rtc.DS1302_ramRead(RTC_MARKER_ADDR + 1, check)) return false;
        return magic == RTC_MARKER_MAGIC && check == markerChecksum(RTC_MARKER_MAGIC);
    }
};

#endif // TIME_CONTROLLER_H
