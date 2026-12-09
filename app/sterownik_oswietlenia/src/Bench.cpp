#ifdef BENCH_MODE

// Bench harness for the 1-10V dimming loop. Built only through [env:bench]
// (-D BENCH_MODE). Tests 1-5 drive the control voltage and the ballast relays
// directly, tests 6 and 7 hand the same pins to a real LightingController: test 6
// in override, test 7 as a 1:1 replay of the daily schedule. Test 8 measures the
// DS1302 on its own pins and energizes nothing. One CSV row per sample at 115200
// baud.

#include <Arduino.h>
#include <avr/wdt.h>
#include <math.h>
#include <stdio.h>

#include "Constants.h"
#include "LightingController.h"
#include "Schedule.h"
#include "Settings.h"
#include <virtuabotixRTC.h>

namespace {
const unsigned long BENCH_BAUD = 115200UL;   // serial line carrying the CSV protocol

// Dwell and window timing in milliseconds.
const unsigned long SWEEP_ALL_DWELL_MS = 8000UL;
const unsigned long SWEEP_SINGLE_DWELL_MS = 6000UL;
const unsigned long STEP_SETTLE_MS = 10000UL;
const unsigned long STEP_WINDOW_MS = 20000UL;
const unsigned long RIPPLE_DWELL_MS = 10000UL;
const unsigned long RIPPLE_WINDOW_MS = 10000UL;
const unsigned long WARMUP_OFF_MS = 60000UL;
const unsigned long WARMUP_WINDOW_MS = 30000UL;
const unsigned long LOOPRATE_WINDOW_MS = 5000UL;
const unsigned long CLOSED_STEP_MS = 40000UL;
const unsigned long RUN_COOLDOWN_MS = 10000UL;

const uint16_t STEP_INTERVAL_MS = 10;    // 100 Hz
const uint16_t RIPPLE_INTERVAL_MS = 5;   // 200 Hz
const uint16_t WARMUP_INTERVAL_MS = 50;  // 20 Hz
const uint16_t CLOSED_SAMPLE_MS = 10;    // 100 Hz

const uint16_t STEP_SAMPLES = STEP_WINDOW_MS / STEP_INTERVAL_MS;
const uint16_t RIPPLE_SAMPLES = RIPPLE_WINDOW_MS / RIPPLE_INTERVAL_MS;
const uint16_t WARMUP_SAMPLES = WARMUP_WINDOW_MS / WARMUP_INTERVAL_MS;

const uint8_t SWEEP_SAMPLES = 20;             // 20 readings over 1 s
const uint16_t SWEEP_SAMPLE_GAP_MS = 50;

const uint8_t STEP_FROM[] = { 0, 50, 100, 50, 10 };
const uint8_t STEP_TO[] = { 50, 100, 50, 10, 0 };
const uint8_t STEP_COUNT = sizeof(STEP_FROM) / sizeof(STEP_FROM[0]);

const uint8_t CLOSED_TARGETS[] = { 50, 100, 50, 10, 0 };
const uint8_t CLOSED_TARGET_COUNT = sizeof(CLOSED_TARGETS) / sizeof(CLOSED_TARGETS[0]);

// The override path ignores the clock, so one fixed instant serves every step.
const time_t CLOSED_CLOCK = 1765000000L;

// Test 7 replays the real schedule at 1:1 speed, so the controller's
// millisecond-based settle and timeout timers keep their normal meaning.
const unsigned long REPLAY_DURATION_MS = 360000UL;
const unsigned long REPLAY_SAMPLE_MS = 100;
// An exact midnight epoch, so breakTime() yields the intended wall clock.
const time_t REPLAY_MIDNIGHT_EPOCH = 1796688000L;

const uint8_t FULL_MASK = BALLAST_1 | BALLAST_2 | BALLAST_3;

// Test 8: ten bursts spaced far enough apart that a running clock moves the
// seconds byte, so a static or all-0xFF image is visible in the rows themselves.
const uint8_t RTC_BURST_SAMPLES = 10;
const unsigned long RTC_BURST_GAP_MS = 100;

// The fixed instant test 8 writes: 2026-12-09 12:00:00, day 4 = Wednesday.
const int RTC_SET_YEAR = 2026;          // the driver derives the two BCD year digits
const uint8_t RTC_SET_MONTH = 12;
const uint8_t RTC_SET_DAY = 9;
const uint8_t RTC_SET_DAYOFWEEK = 4;
const uint8_t RTC_SET_HOURS = 12;
const uint8_t RTC_SET_MINUTES = 0;
const uint8_t RTC_SET_SECONDS = 0;

// Same marker TimeController.h keeps at RTC_MARKER_ADDR/RTC_MARKER_MAGIC. Repeated
// here because Bench.cpp must not pull in the controller header just for two bytes.
const uint8_t RTC_MARKER_ADDR = 0xC0;
const uint8_t RTC_MARKER_MAGIC = 0x5A;
const uint8_t RTC_MARKER_CHECK = 0xA5;   // the complement TimeController writes

// Tests 6 and 7 drive the real controller on the same pins, so they need real
// instances. All of them sit at file scope: the 2 KB stack must not hold them.
LightingController closedLoopLighting;
Settings closedLoopSettings;
LightingController replayLighting;
Settings replaySettings;

// The DS1302 is measured directly, on its own pins, without a TimeController.
virtuabotixRTC benchRtc(RTC_CLK_PIN, RTC_DAT_PIN, RTC_RST_PIN);

// First key pressed while benchSetup() idles, handed to the first benchLoop().
int pendingChar = -1;

int readAdc() { return analogRead(VOLTAGE_FEEDBACK_PIN); }

// Same formula and clamping as LightingController::getFeedbackVoltagePercent().
float adcToPercent(int adc) {
    float measuredVoltage = ((float)adc / (float)ANALOG_READ_RESOLUTION) * 5.0f * 2.0f;
    float percent = (measuredVoltage - 1.0f) * (100.0f / 9.0f);
    if (percent < 0.0f) percent = 0.0f;
    if (percent > 100.0f) percent = 100.0f;
    return percent;
}

// Logical duty in percent. The 1-10V output is inverted by the driver stage.
void setDuty(float percent) {
    if (percent < 0.0f) percent = 0.0f;
    if (percent > 100.0f) percent = 100.0f;
    int pwm = (int)(percent * ANALOG_WRITE_RESOLUTION / 100.0f);
    analogWrite(VOLTAGE_OUTPUT_PIN, ANALOG_WRITE_RESOLUTION - pwm);
}

// Ballast and transformer relays are active LOW.
void setBallast(uint8_t pin, bool on) { digitalWrite(pin, on ? LOW : HIGH); }

void turnOffAllBallasts() {
    setBallast(SWITCH_BALLAST_1_PIN, false);
    setBallast(SWITCH_BALLAST_2_PIN, false);
    setBallast(SWITCH_BALLAST_3_PIN, false);
}

void applyMask(uint8_t mask) {
    setBallast(SWITCH_BALLAST_1_PIN, (mask & BALLAST_1) != 0);
    setBallast(SWITCH_BALLAST_2_PIN, (mask & BALLAST_2) != 0);
    setBallast(SWITCH_BALLAST_3_PIN, (mask & BALLAST_3) != 0);
}

void transformerOn() { digitalWrite(SWITCH_TRANSFORMER_PIN, LOW); }
void transformerOff() { digitalWrite(SWITCH_TRANSFORMER_PIN, HIGH); }

// avr-libc links no float printf support unless the float variant is pulled in,
// so fixed-point text is produced from scaled integers instead.
void formatFixed(char* out, size_t outLen, float value, uint8_t decimals) {
    long scale = (decimals == 2) ? 100L : 10L;
    long scaled = (long)(value * (float)scale + 0.5f);
    const char* sign = (scaled < 0) ? "-" : "";
    if (scaled < 0) scaled = -scaled;
    long whole = scaled / scale;
    long frac = scaled % scale;
    if (decimals == 2) snprintf(out, outLen, "%s%ld.%02ld", sign, whole, frac);
    else snprintf(out, outLen, "%s%ld.%01ld", sign, whole, frac);
}

// Busy wait that keeps watching the serial line. Returns false when 'x' aborts.
bool benchDelay(unsigned long durationMs) {
    unsigned long start = millis();
    while ((millis() - start) < durationMs) {
        while (Serial.available() > 0) {
            if (Serial.read() == 'x') return false;
        }
    }
    return true;
}

// Samples sit on a fixed grid since `start`, not on "previous plus interval", so
// a slow row print never accumulates drift.
bool waitUntil(unsigned long start, unsigned long offsetMs) {
    while ((millis() - start) < offsetMs) {
        if (!benchDelay(1)) return false;
    }
    return true;
}

void printHelp() {
    Serial.println(F("1 = SWEEP     static duty -> control voltage transfer, 5-tube up/down, 1-tube up"));
    Serial.println(F("2 = STEPS     open-loop step responses"));
    Serial.println(F("3 = RIPPLE    fixed 50%, 200 Hz sampling"));
    Serial.println(F("4 = WARMUP    transformer power cycle"));
    Serial.println(F("5 = LOOPRATE  loop frequency"));
    Serial.println(F("6 = CLOSED    closed-loop step through the real controller"));
    Serial.println(F("7 = REPLAY    real schedule replay around the 1->3 and 3->5 joins"));
    Serial.println(F("8 = RTC       DS1302 bursts, write protect, write and RAM marker"));
    Serial.println(F("a = run tests 1-5 in order"));
    Serial.println(F("x = abort, everything off"));
    Serial.println(F("? = help"));
}

// Safe state between measurements: output at zero, all tubes off, transformer
// left running so it stays warm across the tests of one run.
void endOfMeasurement() {
    setDuty(0.0f);
    turnOffAllBallasts();
}

// End of a run: cool down, then drop the transformer.
bool shutdownRun() {
    endOfMeasurement();
    bool ok = benchDelay(RUN_COOLDOWN_MS);
    transformerOff();
    return ok;
}

// Abort is the emergency path, so it skips the cooldown: everything off at once.
void abortNow() {
    setDuty(0.0f);
    turnOffAllBallasts();
    transformerOff();
    Serial.println(F("END,ABORT"));
}

// The control circuit needs a moment to settle after transformer closure, and
// every test except WARMUP measures after that transient is gone.
bool beginRun() {
    endOfMeasurement();
    transformerOn();
    return benchDelay(TRANSFORMER_WARMUP_MS);
}

bool sweepPoint(uint8_t mask, const char* dir, uint8_t duty, unsigned long dwellMs) {
    setDuty((float)duty);
    if (!benchDelay(dwellMs)) return false;

    long adcSum = 0;
    float pctSum = 0.0f, pctMin = 100.0f, pctMax = 0.0f;
    for (uint8_t i = 0; i < SWEEP_SAMPLES; i++) {
        int adc = readAdc();
        float pct = adcToPercent(adc);
        adcSum += adc;
        pctSum += pct;
        if (pct < pctMin) pctMin = pct;
        if (pct > pctMax) pctMax = pct;
        if ((i + 1) < SWEEP_SAMPLES && !benchDelay(SWEEP_SAMPLE_GAP_MS)) return false;
    }

    char adcText[8], avgText[8], minText[8], maxText[8];
    formatFixed(adcText, sizeof(adcText), (float)adcSum / (float)SWEEP_SAMPLES, 1);
    formatFixed(avgText, sizeof(avgText), pctSum / (float)SWEEP_SAMPLES, 2);
    formatFixed(minText, sizeof(minText), pctMin, 2);
    formatFixed(maxText, sizeof(maxText), pctMax, 2);

    char line[72];
    snprintf(line, sizeof(line), "SWEEP,%u,%s,%u,%s,%s,%s,%s",
             (unsigned)mask, dir, (unsigned)duty, adcText, avgText, minText, maxText);
    Serial.println(line);
    return true;
}

bool runSweep() {
    if (!beginRun()) return false;
    Serial.println(F("#TEST SWEEP"));
    Serial.println(F("#FIELDS mask,dir,duty,adcAvg,pctAvg,pctMin,pctMax"));

    static const uint8_t allDuty[] = { 0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100 };
    const int allCount = sizeof(allDuty) / sizeof(allDuty[0]);

    applyMask(FULL_MASK);
    for (int i = 0; i < allCount; i++) {
        if (!sweepPoint(FULL_MASK, "up", allDuty[i], SWEEP_ALL_DWELL_MS)) return false;
    }
    for (int i = allCount - 1; i >= 0; i--) {
        if (!sweepPoint(FULL_MASK, "down", allDuty[i], SWEEP_ALL_DWELL_MS)) return false;
    }

    applyMask(BALLAST_3);
    for (uint8_t duty = 0; duty <= 60; duty += 5) {
        if (!sweepPoint(BALLAST_3, "up", duty, SWEEP_SINGLE_DWELL_MS)) return false;
    }

    Serial.println(F("END,SWEEP"));
    return true;
}

bool runStep(uint8_t id, uint8_t from, uint8_t to) {
    setDuty((float)from);
    if (!benchDelay(STEP_SETTLE_MS)) return false;

    char line[48], pctText[8];
    snprintf(line, sizeof(line), "#STEP %u from %u to %u", (unsigned)id, (unsigned)from, (unsigned)to);
    Serial.println(line);

    setDuty((float)to);
    unsigned long start = millis();
    for (uint16_t i = 0; i < STEP_SAMPLES; i++) {
        if (!waitUntil(start, (unsigned long)i * STEP_INTERVAL_MS)) return false;
        int adc = readAdc();
        formatFixed(pctText, sizeof(pctText), adcToPercent(adc), 2);
        snprintf(line, sizeof(line), "STEP,%lu,%d,%s", millis() - start, adc, pctText);
        Serial.println(line);
    }

    snprintf(line, sizeof(line), "END,STEP,%u", (unsigned)id);
    Serial.println(line);
    return true;
}

bool runSteps() {
    if (!beginRun()) return false;
    Serial.println(F("#TEST STEPS"));
    for (uint8_t i = 0; i < STEP_COUNT; i++) {
        if (!runStep(i, STEP_FROM[i], STEP_TO[i])) return false;
    }
    Serial.println(F("END,STEPS"));
    return true;
}

bool runRipple() {
    if (!beginRun()) return false;
    Serial.println(F("#TEST RIPPLE"));

    setDuty(50.0f);
    if (!benchDelay(RIPPLE_DWELL_MS)) return false;

    unsigned long start = millis();
    int adcMin = ANALOG_READ_RESOLUTION + 1, adcMax = -1;
    float mean = 0.0f, m2 = 0.0f;   // Welford accumulator
    uint16_t n = 0;
    char line[48];
    for (uint16_t i = 0; i < RIPPLE_SAMPLES; i++) {
        if (!waitUntil(start, (unsigned long)i * RIPPLE_INTERVAL_MS)) return false;
        int adc = readAdc();
        if (adc < adcMin) adcMin = adc;
        if (adc > adcMax) adcMax = adc;
        n++;
        float delta = (float)adc - mean;
        mean += delta / (float)n;
        m2 += delta * ((float)adc - mean);
        snprintf(line, sizeof(line), "RIPPLE,%lu,%d", millis() - start, adc);
        Serial.println(line);
    }

    // Population standard deviation over the window.
    float stddev = (n > 0) ? sqrtf(m2 / (float)n) : 0.0f;
    char meanText[10], stdText[10];
    formatFixed(meanText, sizeof(meanText), mean, 2);
    formatFixed(stdText, sizeof(stdText), stddev, 2);
    snprintf(line, sizeof(line), "RIPPLESUM,%u,%d,%d,%s,%s",
             (unsigned)n, adcMin, adcMax, meanText, stdText);
    Serial.println(line);

    Serial.println(F("END,RIPPLE"));
    return true;
}

bool runWarmup() {
    endOfMeasurement();
    transformerOff();
    if (!benchDelay(WARMUP_OFF_MS)) return false;

    Serial.println(F("#TEST WARMUP"));

    transformerOn();
    setDuty(50.0f);
    unsigned long start = millis();

    // Online statistics instead of a stored percent history: a 600-sample window
    // costs 600 bytes of the 2 KB SRAM and left the replay chain no stack. Every
    // per-sample row below is unchanged, so a crossing analysis of the final
    // value can still be run offline on the raw CSV.
    uint16_t count = 0;
    uint8_t pctMin = 255, pctMax = 0;
    unsigned long pctSum = 0;     // rounded percent, at most 600 * 100
    unsigned long pctSumSq = 0;   // its square, at most 600 * 100 * 100

    char line[40];
    for (uint16_t i = 0; i < WARMUP_SAMPLES; i++) {
        if (!waitUntil(start, (unsigned long)i * WARMUP_INTERVAL_MS)) return false;
        int adc = readAdc();
        float pct = adcToPercent(adc);
        uint8_t rounded = (uint8_t)(pct + 0.5f);
        count++;
        if (rounded < pctMin) pctMin = rounded;
        if (rounded > pctMax) pctMax = rounded;
        pctSum += rounded;
        pctSumSq += (unsigned long)rounded * (unsigned long)rounded;
        char pctText[8];
        formatFixed(pctText, sizeof(pctText), pct, 2);
        snprintf(line, sizeof(line), "WARMUP,%lu,%d,%s", millis() - start, adc, pctText);
        Serial.println(line);
    }

    // Mean and population standard deviation from the two running sums. The
    // variance numerator stays integral, so a narrow percent band keeps all of
    // its digits instead of losing them to floating-point cancellation.
    float mean = 0.0f, stddev = 0.0f;
    if (count > 0) {
        mean = (float)pctSum / (float)count;
        unsigned long numerator = pctSumSq * (unsigned long)count - pctSum * pctSum;
        stddev = sqrtf((float)numerator / ((float)count * (float)count));
    }

    char meanText[8], stdText[8];
    formatFixed(meanText, sizeof(meanText), mean, 2);
    formatFixed(stdText, sizeof(stdText), stddev, 2);
    snprintf(line, sizeof(line), "WARMUPSUM,%u,%u,%s,%s",
             (unsigned)pctMin, (unsigned)pctMax, meanText, stdText);
    Serial.println(line);
    Serial.println(F("END,WARMUP"));
    return true;
}

bool runLoopRate() {
    if (!beginRun()) return false;
    Serial.println(F("#TEST LOOPRATE"));

    setDuty(50.0f);
    unsigned long start = millis(), iterations = 0;

    // The counted loop is the harness's own idle loop: a busy wait on
    // Serial.available(), which is the production loop's dominant cost path.
    while ((millis() - start) < LOOPRATE_WINDOW_MS) {
        while (Serial.available() > 0) {
            if (Serial.read() == 'x') return false;
        }
        iterations++;
    }

    char hzText[12], line[32];
    formatFixed(hzText, sizeof(hzText),
                (float)iterations * 1000.0f / (float)(millis() - start), 1);
    snprintf(line, sizeof(line), "LOOPRATE,%s", hzText);
    Serial.println(line);
    Serial.println(F("END,LOOPRATE"));
    return true;
}

// One step of the closed-loop test. update() runs at the benchDelay(1) pace, so
// the controller is driven continuously, while rows land on a fixed 10 ms grid.
bool runClosedLoopStep(uint8_t id, uint8_t target) {
    closedLoopLighting.overridePowerPercent = target;

    char line[48];
    snprintf(line, sizeof(line), "#CLOSEDSTEP %u target %u", (unsigned)id, (unsigned)target);
    Serial.println(line);

    unsigned long start = millis();
    unsigned long nextSampleMs = 0;
    while ((millis() - start) < CLOSED_STEP_MS) {
        closedLoopLighting.update(CLOSED_CLOCK, closedLoopSettings);

        unsigned long elapsed = millis() - start;
        if (elapsed >= nextSampleMs) {
            nextSampleMs += CLOSED_SAMPLE_MS;
            char measuredText[8], dutyText[8];
            formatFixed(measuredText, sizeof(measuredText),
                        closedLoopLighting.getCurrentPowerPercent(), 2);
            formatFixed(dutyText, sizeof(dutyText),
                        closedLoopLighting.getOutputDutyPercent(), 2);
            snprintf(line, sizeof(line), "CLOSED,%lu,%u,%s,%s",
                     elapsed, (unsigned)target, measuredText, dutyText);
            Serial.println(line);
        }

        if (!benchDelay(1)) return false;
    }
    return true;
}

bool runClosedLoop() {
    // Fresh instance per run: a finished or aborted run leaves the controller's
    // transformer flag set while shutdownRun() has already dropped the relay.
    closedLoopLighting = LightingController();
    closedLoopLighting.begin();
    closedLoopLighting.overrideEnabled = true;

    Serial.println(F("#TEST CLOSED"));
    Serial.println(F("#FIELDS ms,target,measured,duty"));

    for (uint8_t i = 0; i < CLOSED_TARGET_COUNT; i++) {
        if (!runClosedLoopStep(i, CLOSED_TARGETS[i])) return false;
    }
    Serial.println(F("END,CLOSED"));

    // Test 6 is a complete run, so it owns its teardown: hand the pins back first.
    closedLoopLighting.overrideEnabled = false;
    endOfMeasurement();
    shutdownRun();
    return true;
}

// One window of the schedule replay. The clock starts at a fixed local instant and
// advances with millis(), so the controller sees a continuous day and every
// transition timer behaves exactly as it does on the real clock.
bool runReplayWindow(char window, long preSeconds, long startSeconds) {
    // Fresh instance per window: the previous one left tubes lit and the
    // transformer on, and begin() is the safe state.
    replayLighting = LightingController();
    replayLighting.begin();

    // Consume the one-shot soft start while the schedule is still dark, so the
    // window opens on a plain cold strike instead of a ramp.
    replayLighting.update(REPLAY_MIDNIGHT_EPOCH + preSeconds, replaySettings);

    long wall = startSeconds % 86400L;
    char line[72];
    snprintf(line, sizeof(line), "#REPLAYWIN %c start %02ld:%02ld:%02ld",
             window, wall / 3600L, (wall / 60L) % 60L, wall % 60L);
    Serial.println(line);

    time_t startEpoch = REPLAY_MIDNIGHT_EPOCH + startSeconds;
    unsigned long startMs = millis();
    unsigned long nextSampleMs = 0;
    while ((millis() - startMs) < REPLAY_DURATION_MS) {
        unsigned long elapsed = millis() - startMs;
        time_t now = startEpoch + (time_t)(elapsed / 1000UL);
        replayLighting.update(now, replaySettings);

        if (elapsed >= nextSampleMs) {
            nextSampleMs += REPLAY_SAMPLE_MS;
            char targetText[8], measuredText[8], dutyText[8];
            formatFixed(targetText, sizeof(targetText),
                        replayLighting.getTargetPowerPercent(), 2);
            formatFixed(measuredText, sizeof(measuredText),
                        replayLighting.getCurrentPowerPercent(), 2);
            formatFixed(dutyText, sizeof(dutyText),
                        replayLighting.getOutputDutyPercent(), 2);
            snprintf(line, sizeof(line), "REPLAY,%c,%lu,%s,%s,%s,%s,%u",
                     window, elapsed / 1000UL, replayLighting.getCurrentPhaseName(),
                     targetText, measuredText, dutyText,
                     (unsigned)replayLighting.getActiveBallastMask());
            Serial.println(line);
        }

        if (!benchDelay(1)) return false;
    }
    return true;
}

bool runReplay() {
    Serial.println(F("#TEST REPLAY"));
    Serial.println(F("#FIELDS window,sec,phase,target,measured,duty,mask"));

    // Window A opens in Sunrise at 08:16:00, 160 s before the 1->3 tube join
    // (08:18:40 on the default 08:00-20:00 schedule at the default cold floor), so
    // the 360 s run brackets the pre-position dip and the switch. Window B opens at
    // 15:30:00, 153 s before the 3->5 tube join (15:32:33) for the same reason.
    // 1:1 pacing keeps the day 1:1 with the timer domain.
    if (!runReplayWindow('A', 7L * 3600L, 8L * 3600L + 16L * 60L)) return false;
    if (!runReplayWindow('B', 15L * 3600L, 15L * 3600L + 30L * 60L)) return false;

    Serial.println(F("END,REPLAY"));

    // Test 7 is a complete run, so it owns its teardown: hand the pins back first.
    endOfMeasurement();
    shutdownRun();
    return true;
}

// Eight hex bytes on one row, the shape every burst row uses.
void formatBurst(char* out, size_t outLen, const uint8_t* image) {
    snprintf(out, outLen, "%02X,%02X,%02X,%02X,%02X,%02X,%02X,%02X",
             image[0], image[1], image[2], image[3],
             image[4], image[5], image[6], image[7]);
}

uint8_t toBcd(uint8_t value) { return (uint8_t)(((value / 10) << 4) | (value % 10)); }

// A read-back can never match byte for byte: the seconds counter may tick between
// the write and the read, and setDS1302Time() re-arms WP afterwards, so the last
// byte legitimately reads 0x80. Seconds byte and registers 1..6 must match.
bool burstMatches(const uint8_t* image) {
    if ((image[0] & 0x80) != 0) return false;          // CH set: the clock is halted
    if (image[0] > 0x01) return false;                 // more than one tick past zero
    if (image[1] != toBcd(RTC_SET_MINUTES)) return false;
    if (image[2] != toBcd(RTC_SET_HOURS)) return false;
    if (image[3] != toBcd(RTC_SET_DAY)) return false;
    if (image[4] != toBcd(RTC_SET_MONTH)) return false;
    if (image[5] != RTC_SET_DAYOFWEEK) return false;
    if (image[6] != toBcd((uint8_t)(RTC_SET_YEAR - 2000))) return false;
    return true;
}

// Test 8 measures the DS1302 on its own, with no TimeController in the way: ten
// raw bursts, the seconds register alone, the write-protect bit before and after a
// clear, a fixed time written and read back, and the RAM validity marker. Every
// delay sits before the first write, so an abort can never leave WP clear and can
// never reach the point where the marker bytes need restoring.
bool runRtc() {
    // This test energizes nothing, and the previous test's pins must not stay hot
    // while the RTC is probed.
    endOfMeasurement();

    Serial.println(F("#TEST RTC"));
    Serial.println(F("#FIELDS burst,b0,b1,b2,b3,b4,b5,b6,b7"));
    benchRtc.begin();

    uint8_t image[8];
    // Longest row is a burst: 11 bytes of prefix plus 23 of hex.
    char bytes[24], line[40];

    // The marker shares battery-backed RAM with the running clock, so the value
    // written below survives the run and would make the next production boot trust
    // the time set here. Read the pre-test pair before anything in this test can
    // touch it, and put it back at the end.
    uint8_t origMagic = 0, origCheck = 0;
    bool ramSaved = benchRtc.DS1302_ramRead(RTC_MARKER_ADDR, origMagic);
    if (!benchRtc.DS1302_ramRead(RTC_MARKER_ADDR + 1, origCheck)) ramSaved = false;
    snprintf(line, sizeof(line), "RTCRAM,before,%s,C0,%02X,C1,%02X",
             ramSaved ? "OK" : "FAIL", origMagic, origCheck);
    Serial.println(line);

    for (uint8_t i = 0; i < RTC_BURST_SAMPLES; i++) {
        benchRtc.DS1302_clock_burst_read(image);
        formatBurst(bytes, sizeof(bytes), image);
        snprintf(line, sizeof(line), "RTCBURST,%u,%s", (unsigned)i, bytes);
        Serial.println(line);
        if (!benchDelay(RTC_BURST_GAP_MS)) return false;
    }

    // 0x81 alone is what TimeController::checkTicking() compares, so a static image
    // and a frozen seconds register are told apart here.
    uint8_t secProbe = benchRtc.DS1302_read(0x81);
    snprintf(line, sizeof(line), "RTCPROBE,81,%02X", secProbe);
    Serial.println(line);

    uint8_t wpBefore = benchRtc.DS1302_read(0x8E);
    snprintf(line, sizeof(line), "RTCWP,before,8E,%02X", wpBefore);
    Serial.println(line);

    // A lost clear is the point of this row: report the register, not the return value.
    bool wpClearOk = benchRtc.DS1302_writeProtect(false);
    uint8_t wpCleared = benchRtc.DS1302_read(0x8E);
    snprintf(line, sizeof(line), "RTCWP,clear,%s,8E,%02X", wpClearOk ? "OK" : "FAIL", wpCleared);
    Serial.println(line);

    bool setOk = benchRtc.setDS1302Time(RTC_SET_SECONDS, RTC_SET_MINUTES, RTC_SET_HOURS,
                                        RTC_SET_DAYOFWEEK, RTC_SET_DAY, RTC_SET_MONTH,
                                        RTC_SET_YEAR);
    snprintf(line, sizeof(line), "RTCSET,%s", setOk ? "OK" : "FAIL");
    Serial.println(line);

    benchRtc.DS1302_clock_burst_read(image);
    formatBurst(bytes, sizeof(bytes), image);
    snprintf(line, sizeof(line), "RTCRB,%s", bytes);
    Serial.println(line);

    bool timeMatches = burstMatches(image);
    snprintf(line, sizeof(line), "RTCMATCH,%s", timeMatches ? "OK" : "FAIL");
    Serial.println(line);

    bool markWriteOk = benchRtc.DS1302_ramWrite(RTC_MARKER_ADDR, RTC_MARKER_MAGIC);
    if (!benchRtc.DS1302_ramWrite(RTC_MARKER_ADDR + 1, RTC_MARKER_CHECK)) markWriteOk = false;

    // Read back through the plain reader as well: ramWrite() verifying itself would
    // hide a bus that agrees with every transfer it just made.
    uint8_t marker0 = 0, marker1 = 0;
    bool markReadOk = benchRtc.DS1302_ramRead(RTC_MARKER_ADDR, marker0);
    if (!benchRtc.DS1302_ramRead(RTC_MARKER_ADDR + 1, marker1)) markReadOk = false;
    snprintf(line, sizeof(line), "RTCMARK,%s,C0,%02X,C1,%02X",
             markWriteOk ? "OK" : "FAIL", marker0, marker1);
    Serial.println(line);

    // Undo the marker so the bench does not hand production a forged validity
    // marker over a clock it just moved. A pair that could not be read leaves the
    // test value in place and says so. OK_VALID means the original pair was itself
    // a valid marker, so the next production boot will trust the time set above.
    bool restoreOk = false;
    if (ramSaved) {
        restoreOk = benchRtc.DS1302_ramWrite(RTC_MARKER_ADDR, origMagic);
        if (!benchRtc.DS1302_ramWrite(RTC_MARKER_ADDR + 1, origCheck)) restoreOk = false;
    }
    uint8_t finalMagic = 0, finalCheck = 0;
    bool finalReadOk = benchRtc.DS1302_ramRead(RTC_MARKER_ADDR, finalMagic);
    if (!benchRtc.DS1302_ramRead(RTC_MARKER_ADDR + 1, finalCheck)) finalReadOk = false;
    bool finalMarkerValid = (finalMagic == RTC_MARKER_MAGIC) && (finalCheck == RTC_MARKER_CHECK);
    const char* restoreState = !ramSaved ? "UNREADABLE"
                             : (!restoreOk || !finalReadOk) ? "FAIL"
                             : finalMarkerValid ? "OK_VALID" : "OK";
    snprintf(line, sizeof(line), "RTCRESTORE,%s,C0,%02X,C1,%02X",
             restoreState, finalMagic, finalCheck);
    Serial.println(line);

    // Leave the clock write-protected whatever happened above, and prove it stuck.
    bool wpRestoreOk = benchRtc.DS1302_writeProtect(true);
    uint8_t wpAfter = benchRtc.DS1302_read(0x8E);
    snprintf(line, sizeof(line), "RTCWP,after,8E,%02X", wpAfter);
    Serial.println(line);

    bool wpOk = wpClearOk && ((wpCleared & 0x80) == 0) && wpRestoreOk && ((wpAfter & 0x80) != 0);
    bool writeOk = setOk && timeMatches && markWriteOk && markReadOk
                && marker0 == RTC_MARKER_MAGIC && marker1 == RTC_MARKER_CHECK;
    snprintf(line, sizeof(line), "RTCVERDICT,%s,%s",
             wpOk ? "WP_OK" : "WP_STUCK", writeOk ? "WRITE_OK" : "WRITE_FAIL");
    Serial.println(line);

    Serial.println(F("END,RTC"));
    return true;
}

bool runAll() {
    if (!runSweep()) return false;
    endOfMeasurement();
    if (!runSteps()) return false;
    endOfMeasurement();
    if (!runRipple()) return false;
    endOfMeasurement();
    if (!runWarmup()) return false;
    endOfMeasurement();
    if (!runLoopRate()) return false;
    endOfMeasurement();
    if (!shutdownRun()) return false;
    Serial.println(F("END,ALL"));
    return true;
}

int nextChar() {
    if (pendingChar >= 0) {
        int c = pendingChar;
        pendingChar = -1;
        return c;
    }
    if (Serial.available() > 0) return Serial.read();
    return -1;
}

} // namespace

void benchSetup() {
    wdt_disable();

    // Everything off before anything else: relays are active LOW, output at 0.
    pinMode(SWITCH_TRANSFORMER_PIN, OUTPUT);
    pinMode(SWITCH_BALLAST_1_PIN, OUTPUT);
    pinMode(SWITCH_BALLAST_2_PIN, OUTPUT);
    pinMode(SWITCH_BALLAST_3_PIN, OUTPUT);
    digitalWrite(SWITCH_TRANSFORMER_PIN, HIGH);
    turnOffAllBallasts();
    pinMode(VOLTAGE_OUTPUT_PIN, OUTPUT);
    setDuty(0.0f);

    Serial.begin(BENCH_BAUD);
    Serial.println(F("#BENCH v1"));
    printHelp();
    Serial.println(F("# press a command key"));

    // Nothing may run unattended. The arming key is handed to the first
    // benchLoop() call, so it also counts as the first command.
    while (Serial.available() <= 0) {
        // idle
    }
    pendingChar = Serial.read();
}

void benchLoop() {
    int c = nextChar();
    if (c < 0) return;

    bool ok = true;
    switch (c) {
        case '1': ok = runSweep(); break;
        case '2': ok = runSteps(); break;
        case '3': ok = runRipple(); break;
        case '4': ok = runWarmup(); break;
        case '5': ok = runLoopRate(); break;
        case '6': ok = runClosedLoop(); break;
        case '7': ok = runReplay(); break;
        case '8': ok = runRtc(); break;
        case 'a': ok = runAll(); break;
        case 'x': abortNow(); return;
        case '?': printHelp(); return;
        case '\r':
        case '\n': return;
        default: printHelp(); return;
    }

    if (!ok) {
        abortNow();
        return;
    }

    // A single test is a complete run: tear it down with the cooldown.
    // runAll(), runClosedLoop() and runReplay() already do their own teardown.
    if (c != 'a' && c != '6' && c != '7') {
        endOfMeasurement();
        shutdownRun();
    }
}

#endif // BENCH_MODE
