#include "LightingController.h"
#include <Arduino.h>

LightingController::LightingController() {
    currentBallastMask = 0;
}

void LightingController::begin() {
    pinMode(VOLTAGE_OUTPUT_PIN, OUTPUT);
    pinMode(SWITCH_TRANSFORMER_PIN, OUTPUT);
    pinMode(SWITCH_BALLAST_1_PIN, OUTPUT);
    pinMode(SWITCH_BALLAST_2_PIN, OUTPUT);
    pinMode(SWITCH_BALLAST_3_PIN, OUTPUT);

    digitalWrite(SWITCH_TRANSFORMER_PIN, HIGH);
    digitalWrite(SWITCH_BALLAST_1_PIN, HIGH);
    digitalWrite(SWITCH_BALLAST_2_PIN, HIGH);
    digitalWrite(SWITCH_BALLAST_3_PIN, HIGH);
    analogWrite(VOLTAGE_OUTPUT_PIN, ANALOG_WRITE_RESOLUTION);
}

void LightingController::update(time_t now, const Settings& settings) {
    detectFaults();

    if (overrideEnabled) {
        softStartActive = false;
        softStartRequested = false;
        transitionState = TransitionState::IDLE;
        transitionTimedOut = false;
        transitionFromCold = false;
        mainState = MainState::EVENING_BLOCK; // prevent regulateOutputVoltage from zeroing target
        currentPhaseName = "Override";
        scheduleTargetBallastMask = (overridePowerPercent > 0) ? (BALLAST_1 | BALLAST_2 | BALLAST_3) : 0;
        scheduleTargetPower = (float)overridePowerPercent;
        // The override drives all five tubes at the same per-tube level.
        scheduleTargetSystemPower = scheduleTargetPower;
        targetPowerPercent = scheduleTargetPower;
        if (isFault) {
            scheduleTargetBallastMask = 0;
            scheduleTargetPower = 0;
            scheduleTargetSystemPower = 0;
            targetPowerPercent = 0;
            currentPhaseName = "Fault";
        }
        // The override is an instant manual power source; the pre-position guards a scheduled transition with a lit mask.
        manageTransformer();
        if (transformerOn) setBallasts(scheduleTargetBallastMask);
        regulateOutputVoltage();
        return;
    }

    if (isFault) {
        scheduleTargetPower = 0;
        scheduleTargetSystemPower = 0;
        scheduleTargetBallastMask = 0;
    } else {
        updateDailyRotation(now);

        tmElements_t tm;
        breakTime(now, tm);
        long nowSeconds = tm.Hour * 3600L + tm.Minute * 60L + tm.Second;
        long startSeconds = settings.startHour * 3600L + settings.startMinute * 60L;
        long stopSeconds = settings.stopHour * 3600L + settings.stopMinute * 60L;
        if (stopSeconds <= startSeconds) {
            if (nowSeconds < startSeconds) { nowSeconds += 24 * 3600L; }
            stopSeconds += 24 * 3600L;
        }
        cachedNowSeconds = nowSeconds;
        cachedStartSeconds = startSeconds;
        cachedStopSeconds = stopSeconds;

        // Soft start scales the system power before the mask is chosen, so the mask
        // grows with the ramp instead of closing relays at a near-zero dim level.
        if (firstUpdate) {
            firstUpdate = false;
            triggerSoftStart();
        }
        if (softStartRequested) {
            softStartRequested = false;
            // F3: a ramp only earns its keep from the dark. While a mask is lit the
            // schedule target is followed directly, so a time or timer edit never
            // sheds the mask to 0 and rebuilds it through a burst of relay switches.
            softStartActive = (currentBallastMask == 0);
            softStartBeginMs = millis();
        }
        float scale = 1.0f;
        if (softStartActive) {
            unsigned long elapsed = millis() - softStartBeginMs;
            if (elapsed >= SOFT_START_DURATION_MS) {
                softStartActive = false;
            } else {
                scale = (float)elapsed / (float)SOFT_START_DURATION_MS;
            }
        }
        powerScale = scale;

        runScheduler(nowSeconds, startSeconds, stopSeconds, (float)settings.coldStartPercent);
        // Nothing scheduled to light means the ramp has nothing to build. Test the
        // main state, never the scaled mask: on the arming iteration the scale is
        // still 0, so a lit phase also yields mask 0 and must not cancel the ramp.
        if (softStartActive && mainState != MainState::MORNING_BLOCK &&
            mainState != MainState::EVENING_BLOCK) {
            softStartActive = false;
        }
    }

    manageTransformer();
    manageTransitions();
    regulateOutputVoltage();
}

void LightingController::triggerSoftStart() {
    softStartRequested = true;
}

bool LightingController::isTransformerOn() const { return transformerOn; }
bool LightingController::isSystemInFault() const { return isFault; }

float LightingController::getCurrentPowerPercent() const { return currentPowerPercent; }
float LightingController::getTargetPowerPercent() const { return targetPowerPercent; }
const char* LightingController::getCurrentPhaseName() const { return currentPhaseName; }
uint8_t LightingController::getActiveBallastMask() const { return currentBallastMask; }
float LightingController::getOutputDutyPercent() const { return outputDuty; }
bool LightingController::isTransitionTimedOut() const { return transitionTimedOut; }
uint8_t LightingController::getErrorFlags() const {
    return (isFault ? ERROR_FAULT : 0) | (transitionTimedOut ? ERROR_TRANSITION_TIMEOUT : 0);
}
float LightingController::ballastOverhead(uint8_t mask) const {
    float overhead = 0.0f;
    if (mask & BALLAST_1) overhead += BALLAST_PAIR_OVERHEAD_WATTS;
    if (mask & BALLAST_2) overhead += BALLAST_PAIR_OVERHEAD_WATTS;
    if (mask & BALLAST_3) overhead += BALLAST_SINGLE_OVERHEAD_WATTS;
    return overhead;
}

float LightingController::getSystemWatts() const {
    int activeTubes = countTubesInMask(currentBallastMask);
    if (activeTubes == 0) return 0.0f;
    float dimFraction = currentPowerPercent / 100.0f;
    return ballastOverhead(currentBallastMask)
         + activeTubes * (CATHODE_WATTS_PER_TUBE + ARC_WATTS_PER_TUBE * dimFraction);
}

long LightingController::getSecondsToNextPhase() const {
    long totalDuration = cachedStopSeconds - cachedStartSeconds;
    if (totalDuration <= 0) return 0;

    switch (mainState) {
        case MainState::OFF: {
            if (cachedNowSeconds < cachedStartSeconds)
                return cachedStartSeconds - cachedNowSeconds;
            return 0;
        }
        case MainState::SIESTA: {
            long siestaEnd = cachedStartSeconds + cachedMorningDuration + cachedSiestaSeconds;
            return max(0L, siestaEnd - cachedNowSeconds);
        }
        case MainState::MORNING_BLOCK:
        case MainState::EVENING_BLOCK:
            return max(0L, phaseEndSeconds - cachedNowSeconds);
        case MainState::FAULT:
        default:
            return 0;
    }
}

void LightingController::detectFaults() {
    // A deliberate low output during a transition must never latch FAULT.
    if (transitionState != TransitionState::IDLE || targetPowerPercent <= 5.0f || outputDuty <= 14.0f) {
        if (!isFault) faultCheckTimer = 0;
        return;
    }

    if (getFeedbackVoltagePercent() < 1.0f) {
        if (faultCheckTimer == 0) {
            faultCheckTimer = millis();
        }
        if (millis() - faultCheckTimer > 5000) {
            isFault = true;
        }
    } else if (!isFault) {
        faultCheckTimer = 0;
    }
}

void LightingController::updateDailyRotation(time_t now) {
    tmElements_t tm;
    breakTime(now, tm);
    int today = tm.Day + tm.Month * 31;
    if (today == lastRotationDay) return;
    lastRotationDay = today;

    if (today % 2 == 0) {
        primaryPair = BALLAST_1;
        secondaryPair = BALLAST_2;
    } else {
        primaryPair = BALLAST_2;
        secondaryPair = BALLAST_1;
    }
}

bool LightingController::tubesAreWarm() const {
    return (currentBallastMask != 0) &&
           (millis() - lastBallastSwitchTime >= TUBE_WARMUP_MS);
}

uint8_t LightingController::selectOptimalMask(float systemPower, bool isMorning, float coldStartPercent) const {
    if (systemPower <= 0.0f) return 0;

    // A mask joins only once the running mask has reached 100% per tube, so the added
    // tubes take over a saturated load instead of starting at a level that would
    // double the light. The floor keeps the new mask's per-tube level at or above the
    // cold-start setting X, because a tube that joins below X does not strike:
    // 1->3 at max(20, 0.6X) percent system, 3->5 at max(60, X). Morning caps at 3.
    const float join13 = max(20.0f, 0.6f * coldStartPercent);
    const float join35 = max(60.0f, coldStartPercent);
    if (systemPower <= join13) {
        return BALLAST_3;
    }
    if (systemPower <= join35) {
        return BALLAST_3 | primaryPair;
    }
    if (isMorning) {
        return BALLAST_3 | primaryPair;
    }
    return primaryPair | secondaryPair | BALLAST_3;
}

// The pre-switch target is the current mask's own natural per-tube level, so the
// total light stays continuous through a shed. On addition the target is the new
// mask's per-tube level, which the join rule holds at or above the cold floor.
float LightingController::currentMaskTargetPower() const {
    int currentTubes = countTubesInMask(currentBallastMask);
    if (currentTubes == 0) return 0.0f;
    return constrain(scheduleTargetSystemPower * 5.0f / currentTubes, 0.0f, 100.0f);
}

void LightingController::enforceBoundaryOrder(long* boundaries, int count) const {
    for (int i = 1; i < count; i++) {
        if (boundaries[i] < boundaries[i - 1]) boundaries[i] = boundaries[i - 1];
    }
}

void LightingController::buildBlockPlan(long dayDuration, BlockPlan& plan) const {
    const long shapedTotal = SCHEDULE_MORNING_SHAPED_SECONDS + SCHEDULE_EVENING_SHAPED_SECONDS;
    plan.siestaSeconds = constrain(dayDuration - shapedTotal, 0L, SCHEDULE_SIESTA_SECONDS);

    long litSeconds = dayDuration - plan.siestaSeconds;
    plan.morningDuration = litSeconds * 30 / 65;
    plan.eveningDuration = litSeconds - plan.morningDuration;

    // A block shorter than its shaped total compresses its ramps proportionally.
    float f = (float)plan.morningDuration / (float)SCHEDULE_MORNING_SHAPED_SECONDS;
    if (f > 1.0f) f = 1.0f;
    plan.morningBoundaries[0] = 0;
    plan.morningBoundaries[1] = (long)(SCHEDULE_DAWN_SECONDS * f);
    plan.morningBoundaries[2] = (long)((SCHEDULE_DAWN_SECONDS + SCHEDULE_SUNRISE_SECONDS) * f);
    plan.morningBoundaries[3] = plan.morningDuration - (long)(SCHEDULE_MORNING_TAPER_SECONDS * f);
    plan.morningBoundaries[4] = plan.morningDuration;
    enforceBoundaryOrder(plan.morningBoundaries, PRO_SCHEDULE_MORNING_PHASES_COUNT + 1);

    f = (float)plan.eveningDuration / (float)SCHEDULE_EVENING_SHAPED_SECONDS;
    if (f > 1.0f) f = 1.0f;
    long fallPlusDusk = (long)((SCHEDULE_FALL_SECONDS + SCHEDULE_DUSK_SECONDS) * f);
    plan.eveningBoundaries[0] = 0;
    plan.eveningBoundaries[1] = (long)(SCHEDULE_AWAKENING_SECONDS * f);
    plan.eveningBoundaries[2] = (long)((SCHEDULE_AWAKENING_SECONDS + SCHEDULE_RISE_SECONDS) * f);
    plan.eveningBoundaries[3] = plan.eveningDuration - fallPlusDusk;
    plan.eveningBoundaries[4] = plan.eveningBoundaries[3] + (long)(SCHEDULE_FALL_SECONDS * f);
    plan.eveningBoundaries[5] = plan.eveningDuration;
    enforceBoundaryOrder(plan.eveningBoundaries, PRO_SCHEDULE_EVENING_PHASES_COUNT + 1);
}

void LightingController::runScheduler(long nowSeconds, long startSeconds, long stopSeconds,
                                      float coldStartPercent) {
    long totalDuration = stopSeconds - startSeconds;
    if (totalDuration <= 0) {
        mainState = MainState::OFF;
        scheduleTargetPower = 0;
        scheduleTargetSystemPower = 0;
        scheduleTargetBallastMask = 0;
        currentPhaseName = "Off";
        return;
    }

    BlockPlan plan;
    buildBlockPlan(totalDuration, plan);
    cachedMorningDuration = plan.morningDuration;
    cachedSiestaSeconds = plan.siestaSeconds;

    long siestaStartSeconds = startSeconds + plan.morningDuration;
    long siestaEndSeconds = siestaStartSeconds + plan.siestaSeconds;

    if (nowSeconds < startSeconds || nowSeconds >= stopSeconds) {
        mainState = MainState::OFF;
    } else if (nowSeconds >= siestaStartSeconds && nowSeconds < siestaEndSeconds) {
        mainState = MainState::SIESTA;
    } else if (nowSeconds < siestaStartSeconds) {
        mainState = MainState::MORNING_BLOCK;
    } else {
        mainState = MainState::EVENING_BLOCK;
    }

    switch (mainState) {
        case MainState::OFF:
        case MainState::FAULT:
            scheduleTargetPower = 0;
            scheduleTargetSystemPower = 0;
            scheduleTargetBallastMask = 0;
            currentPhaseName = (mainState == MainState::FAULT) ? "Fault" : "Off";
            break;
        case MainState::SIESTA:
            scheduleTargetPower = 0;
            scheduleTargetSystemPower = 0;
            scheduleTargetBallastMask = 0;
            currentPhaseName = "Siesta";
            break;
        case MainState::MORNING_BLOCK:
            processActiveBlock(startSeconds, plan.morningBoundaries,
                               PRO_SCHEDULE_MORNING, PRO_SCHEDULE_MORNING_PHASES_COUNT,
                               nowSeconds, true, coldStartPercent);
            break;
        case MainState::EVENING_BLOCK:
            processActiveBlock(siestaEndSeconds, plan.eveningBoundaries,
                               PRO_SCHEDULE_EVENING, PRO_SCHEDULE_EVENING_PHASES_COUNT,
                               nowSeconds, false, coldStartPercent);
            break;
    }
}

void LightingController::processActiveBlock(long blockStartSeconds, const long* boundaries,
                                            const SchedulePhase* phases, int phaseCount,
                                            long nowSeconds, bool isMorning, float coldStartPercent) {
    long offset = nowSeconds - blockStartSeconds;
    if (offset < 0) return;

    // Half-open [b_i, b_i+1) intervals, the last one inclusive. A zero-length
    // segment is never selected here, so no progress division by zero is possible.
    int index = -1;
    for (int i = 0; i < phaseCount; i++) {
        if (offset >= boundaries[i] && offset < boundaries[i + 1]) {
            index = i;
            break;
        }
    }
    if (index < 0) index = phaseCount - 1;

    const SchedulePhase& phase = phases[index];
    currentPhaseName = phase.name;

    long phaseSpan = boundaries[index + 1] - boundaries[index];
    float progress = 1.0f;
    if (phaseSpan > 0) {
        progress = (float)(offset - boundaries[index]) / (float)phaseSpan;
        progress = constrain(progress, 0.0f, 1.0f);
    }

    float rampProgress = progress;
    if (phase.type == PhaseType::RAMP_QUAD_IN) {
        rampProgress = progress * progress;
    } else if (phase.type == PhaseType::RAMP_QUAD_OUT) {
        rampProgress = 1.0f - (1.0f - progress) * (1.0f - progress);
    } else if (phase.type == PhaseType::HOLD) {
        rampProgress = 0.0f;
    }

    float startPower = phaseStartPower(phase, coldStartPercent);
    float endPower = phaseEndPower(phase, coldStartPercent);
    float systemPower = startPower + (endPower - startPower) * rampProgress;
    systemPower *= powerScale;

    scheduleTargetBallastMask = selectOptimalMask(systemPower, isMorning, coldStartPercent);

    // Warm-hold: if current tubes are warm and can sustain warm MIN,
    // keep them even if selectOptimalMask suggests fewer (smoother ramp-down)
    bool warm = tubesAreWarm();
    int currentTubes = countTubesInMask(currentBallastMask);
    int targetTubes = countTubesInMask(scheduleTargetBallastMask);
    if (warm && currentTubes > 0 && targetTubes < currentTubes) {
        float perTubeWithCurrent = (systemPower * 5.0f) / currentTubes;
        if (perTubeWithCurrent >= MIN_WARM_PER_TUBE_POWER) {
            scheduleTargetBallastMask = currentBallastMask;
        }
    }

    int tubesInMask = countTubesInMask(scheduleTargetBallastMask);
    if (tubesInMask > 0) {
        float perTubePower = constrain((systemPower * 5.0f) / tubesInMask, 0.0f, 100.0f);
        if (systemPower > 0.0f) {
            float activeMin = warm ? MIN_WARM_PER_TUBE_POWER : coldStartPercent;
            perTubePower = max(perTubePower, activeMin);
        }
        scheduleTargetPower = perTubePower;
    } else {
        scheduleTargetPower = 0.0f;
    }

    scheduleTargetSystemPower = (systemPower > 0.0f) ? systemPower : 0.0f;
    phaseEndSeconds = blockStartSeconds + boundaries[index + 1];
}

void LightingController::manageTransitions() {
    if (transitionState == TransitionState::IDLE) {
        if (currentBallastMask != scheduleTargetBallastMask) {
            transitionState = TransitionState::START_TRANSITION;
        } else {
            targetPowerPercent = scheduleTargetPower;
        }
        return;
    }

    unsigned long elapsed = millis() - transitionStartTime;

    switch(transitionState) {
        case TransitionState::START_TRANSITION: {
            // On addition the new mask's per-tube level is lower than the current one,
            // so the control voltage is driven down and the running tubes dim before
            // the new ones strike at or above the cold floor. A shed holds the current level.
            bool adding = countTubesInMask(scheduleTargetBallastMask) > countTubesInMask(currentBallastMask);
            transitionPreSwitchTarget = adding ? scheduleTargetPower : currentMaskTargetPower();
            targetPowerPercent = transitionPreSwitchTarget;
            settleTargetPct = transitionPreSwitchTarget;
            transitionTimedOut = false;
            transitionStartTime = millis();
            resetSettleGate();
            transitionFromCold = (currentBallastMask == 0);
            if (currentBallastMask == 0) {
                // Nothing is lit yet, so there is no level to move away from before the
                // strike. Connect the ballast first and let the ramp ignite it at the target.
                transitionState = TransitionState::SWITCH_BALLAST;
            } else {
                transitionState = TransitionState::WAIT_FOR_SETTLE;
            }
            break;
        }

        case TransitionState::WAIT_FOR_SETTLE:
            // Frozen pre-switch target, never recomputed from the live schedule ramp
            targetPowerPercent = transitionPreSwitchTarget;
            settleTargetPct = transitionPreSwitchTarget;

            // Block while 1-10V circuit is warming up: feedback unreliable, output not yet driven
            if (transformerOn && (millis() - transformerOnTime < TRANSFORMER_WARMUP_MS)) {
                resetSettleGate();
                transitionStartTime = millis(); // keep timeout reset while blocked
                break;
            }

            if (settleGateConverged()) {
                resetSettleGate();
                transitionTimedOut = false;
                transitionState = TransitionState::SWITCH_BALLAST;
            } else if (elapsed > TRANSITION_SETTLE_TIMEOUT_MS) {
                resetSettleGate();
                transitionTimedOut = true;
                transitionState = TransitionState::SWITCH_BALLAST;
            }
            break;

        case TransitionState::SWITCH_BALLAST: {
            uint8_t to_add = scheduleTargetBallastMask & ~currentBallastMask;
            uint8_t to_remove = currentBallastMask & ~scheduleTargetBallastMask;
            uint8_t nextMask = currentBallastMask;

            if (to_add) {
                uint8_t add = (to_add & BALLAST_1) ? BALLAST_1 : ((to_add & BALLAST_2) ? BALLAST_2 : BALLAST_3);
                nextMask |= add;
            } else if (to_remove) {
                uint8_t remove = (to_remove & BALLAST_3) ? BALLAST_3 : ((to_remove & BALLAST_2) ? BALLAST_2 : BALLAST_1);
                nextMask &= ~remove;
            }

            setBallasts(nextMask);
            // The new ballasts start at the output level the current mask settled at,
            // which is exactly where the new mask needs them - no lumen compensation.
            transitionState = TransitionState::RAMP_UP;
            transitionStartTime = millis();
            if (to_add) lastBallastSwitchTime = millis();  // only a strike restarts the warm clock
            break;
        }

        case TransitionState::RAMP_UP: {
            // Intermediate mask on a multi-ballast add holds the frozen final level,
            // never the intermediate mask's own per-tube level.
            if (currentBallastMask == scheduleTargetBallastMask) {
                targetPowerPercent = scheduleTargetPower;
            } else if (countTubesInMask(scheduleTargetBallastMask) > countTubesInMask(currentBallastMask)) {
                targetPowerPercent = transitionPreSwitchTarget;
            } else {
                targetPowerPercent = currentMaskTargetPower();
            }
            transitionPreSwitchTarget = targetPowerPercent;
            settleTargetPct = targetPowerPercent;
            if (transitionFromCold) {
                transitionFromCold = false; // a first strike has no post-switch transient to gate on
                transitionState = TransitionState::FINISH_TRANSITION;
            } else {
                transitionState = TransitionState::WAIT_FOR_BRIGHT;
            }
            transitionStartTime = millis();
            resetSettleGate();
            break;
        }

        case TransitionState::WAIT_FOR_BRIGHT:
            // Frozen at the RAMP_UP level, no live schedule tracking
            targetPowerPercent = transitionPreSwitchTarget;
            settleTargetPct = transitionPreSwitchTarget;

            if (settleGateConverged()) {
                resetSettleGate();
                transitionState = TransitionState::FINISH_TRANSITION;
            } else if (elapsed > TRANSITION_SETTLE_TIMEOUT_MS) {
                resetSettleGate();
                transitionTimedOut = true;
                transitionState = TransitionState::FINISH_TRANSITION;
            }
            break;

        case TransitionState::FINISH_TRANSITION:
            if (currentBallastMask != scheduleTargetBallastMask) {
                if (millis() - lastBallastSwitchTime > SEQUENTIAL_SWITCH_DELAY_MS) {
                    transitionState = TransitionState::START_TRANSITION;
                }
            } else {
                // A timeout latched here survives until the next transition starts or
                // the override clears it, so the banner stays readable.
                transitionState = TransitionState::IDLE;
            }
            break;

        case TransitionState::IDLE: break;
    }
}

void LightingController::resetSettleGate() {
    settleInBand = false;
    settleInBandSince = 0;
}

// The feedback has no periodic ripple (0.42 adc sample noise) and the plant is
// first order with tau about 5 s, so convergence is a plain band held for a dwell.
bool LightingController::settleGateConverged() {
    float error = fabs(currentPowerPercent - settleTargetPct);
    if (error > SETTLE_BAND_PCT) {
        settleInBand = false;
        return false;
    }

    unsigned long nowMs = millis();
    if (!settleInBand) {
        settleInBand = true;
        settleInBandSince = nowMs;
    }
    return (nowMs - settleInBandSince >= SETTLE_DWELL_MS);
}

void LightingController::setBallasts(uint8_t mask) {
    if (currentBallastMask == mask) return;
    digitalWrite(SWITCH_BALLAST_1_PIN, (mask & BALLAST_1) ? LOW : HIGH);
    digitalWrite(SWITCH_BALLAST_2_PIN, (mask & BALLAST_2) ? LOW : HIGH);
    digitalWrite(SWITCH_BALLAST_3_PIN, (mask & BALLAST_3) ? LOW : HIGH);
    currentBallastMask = mask;
    ballastSwitched = true;
}

int LightingController::countTubesInMask(uint8_t mask) const {
    int count = 0;
    if (mask & BALLAST_1) count += 2;
    if (mask & BALLAST_2) count += 2;
    if (mask & BALLAST_3) count += 1;
    return count;
}

float LightingController::getFeedbackVoltagePercent() const {
    float measuredVoltage = (analogRead(VOLTAGE_FEEDBACK_PIN) / (float)ANALOG_READ_RESOLUTION) * 5.0f * 2.0f;
    float power = (measuredVoltage - 1.0f) * (100.0f / 9.0f);
    return constrain(power, 0.0f, 100.0f);
}

void LightingController::manageTransformer() {
    bool lightsNeeded = (scheduleTargetBallastMask != 0) || (scheduleTargetPower > 0);

    if (lightsNeeded) {
        cooldownActive = false;
        if (!transformerOn) {
            digitalWrite(SWITCH_TRANSFORMER_PIN, LOW);
            transformerOn = true;
            transformerOnTime = millis();
            relaySwitched = true;
        }
    } else {
        if (transformerOn && !cooldownActive) {
            cooldownActive = true;
            lightsOffTime = millis();
        }
        if (cooldownActive && (millis() - lightsOffTime >= FAN_COOLDOWN_MS)) {
            digitalWrite(SWITCH_TRANSFORMER_PIN, HIGH);
            transformerOn = false;
            cooldownActive = false;
            relaySwitched = true;
        }
    }
}

// Feed-forward from the measured transfer does the work, the time-based trim only
// corrects the residual near the target, so the loop rate no longer matters.
void LightingController::regulateOutputVoltage() {
    currentPowerPercent = getFeedbackVoltagePercent();
    unsigned long nowMs = millis();
    float dt = (nowMs - lastRegulateMs) / 1000.0f;
    if (dt > 0.5f) dt = 0.5f;
    lastRegulateMs = nowMs;

    // 200 ms window: short against the plant tau, long enough to ride out ADC noise.
    if (nowMs - lastRateMs >= 200) {
        feedbackRatePctPerSec = (currentPowerPercent - lastRatePct) / ((nowMs - lastRateMs) / 1000.0f);
        lastRatePct = currentPowerPercent;
        lastRateMs = nowMs;
    }

    bool forcedOff = (mainState == MainState::OFF) || (mainState == MainState::FAULT) || !transformerOn;
    bool warmingUp = transformerOn && (nowMs - transformerOnTime < TRANSFORMER_WARMUP_MS);
    if (forcedOff || warmingUp) {
        targetPowerPercent = 0.0f;
        trimPct = 0.0f;
        outputDuty = 0.0f;
        analogWrite(VOLTAGE_OUTPUT_PIN, ANALOG_WRITE_RESOLUTION);
        // Restart the rate window at the resume point, never across the idle gap.
        lastRatePct = currentPowerPercent;
        lastRateMs = nowMs;
        feedbackRatePctPerSec = 0.0f;
        return;
    }

    float error = targetPowerPercent - currentPowerPercent;
    // Integrating while the plant is still moving pushes the tail of the transient past the target.
    if (fabs(error) > TRIM_DEADBAND_PCT && fabs(error) <= TRIM_ACTIVE_BAND_PCT
        && fabs(feedbackRatePctPerSec) <= TRIM_RATE_LIMIT_PCT_PER_SEC) {
        trimPct += error * TRIM_KI_PER_SEC * dt;
        trimPct = constrain(trimPct, -TRIM_LIMIT_PCT, TRIM_LIMIT_PCT);
    }

    float commanded = constrain(targetPowerPercent + trimPct, 0.0f, 100.0f);
    outputDuty = constrain(DUTY_AT_ZERO_PCT + commanded * DUTY_PER_PCT, 0.0f, 100.0f);
    int pwm = (int)(outputDuty * ANALOG_WRITE_RESOLUTION / 100.0f);
    analogWrite(VOLTAGE_OUTPUT_PIN, ANALOG_WRITE_RESOLUTION - pwm);
}
