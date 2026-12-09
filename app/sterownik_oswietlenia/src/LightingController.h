#ifndef LIGHTING_CONTROLLER_H
#define LIGHTING_CONTROLLER_H

#include <TimeLib.h>
#include "Constants.h"
#include "Settings.h"
#include "Schedule.h"

class LightingController {
public:
    LightingController();
    void begin();
    void update(time_t now, const Settings& settings);

    float       getCurrentPowerPercent() const;
    float       getTargetPowerPercent() const;
    float       getSystemWatts() const;
    long        getSecondsToNextPhase() const;
    const char* getCurrentPhaseName() const;
    uint8_t     getActiveBallastMask() const;
    bool        isSystemInFault() const;
    bool        isTransformerOn() const;
    float       getOutputDutyPercent() const;
    bool        isTransitionTimedOut() const;
    void        triggerSoftStart();

    enum ErrorFlag : uint8_t {
        ERROR_NONE = 0,
        ERROR_FAULT = 1 << 0,
        ERROR_TRANSITION_TIMEOUT = 1 << 1
    };
    uint8_t     getErrorFlags() const;

    bool        relaySwitched = false;
    bool        ballastSwitched = false;
    bool        overrideEnabled = false;
    uint8_t     overridePowerPercent = 0;

private:
    enum class MainState {
        OFF,
        MORNING_BLOCK,
        SIESTA,
        EVENING_BLOCK,
        FAULT
    };
    MainState mainState = MainState::OFF;

    enum class TransitionState {
        IDLE,
        START_TRANSITION,
        WAIT_FOR_SETTLE,
        SWITCH_BALLAST,
        RAMP_UP,
        WAIT_FOR_BRIGHT,
        FINISH_TRANSITION
    };
    TransitionState transitionState = TransitionState::IDLE;

    const char* currentPhaseName = "Off";
    float       currentPowerPercent = 0.0f;
    uint8_t     currentBallastMask = 0;
    float       targetPowerPercent = 0.0f;
    uint8_t     scheduleTargetBallastMask = 0;
    float       scheduleTargetPower = 0.0f;
    float       scheduleTargetSystemPower = 0.0f;

    unsigned long lastBallastSwitchTime = 0;
    unsigned long transitionStartTime = 0;

    bool          isFault = false;
    unsigned long faultCheckTimer = 0;

    // Actual PWM duty 0-100 and the residual trim added to the schedule target
    float         outputDuty = 0.0f;
    float         trimPct = 0.0f;
    unsigned long lastRegulateMs = 0;
    // Feedback rate, measured over a 200 ms window so the trim can wait for the plant to stop moving
    float         lastRatePct = 0.0f;
    unsigned long lastRateMs = 0;
    float         feedbackRatePctPerSec = 0.0f;

    bool          transformerOn = false;
    unsigned long transformerOnTime = 0;
    unsigned long lightsOffTime = 0;
    bool          cooldownActive = false;

    uint8_t     primaryPair = BALLAST_1;
    uint8_t     secondaryPair = BALLAST_2;
    int         lastRotationDay = -1;

    long        phaseEndSeconds = 0;
    long        cachedNowSeconds = 0;
    long        cachedStartSeconds = 0;
    long        cachedStopSeconds = 0;
    long        cachedMorningDuration = 0;
    long        cachedSiestaSeconds = 0;

    // Settle gate: the feedback has no periodic ripple, so convergence is a
    // plain error band held for a dwell time.
    float         settleTargetPct = 0.0f;
    bool          settleInBand = false;
    unsigned long settleInBandSince = 0;
    bool          transitionTimedOut = false;
    float         transitionPreSwitchTarget = 0.0f;
    bool          transitionFromCold = false; // first strike of a sequence skips the post-switch gate

    bool          softStartActive = false;
    bool          softStartRequested = false;
    unsigned long softStartBeginMs = 0;
    bool          firstUpdate = true;
    float         powerScale = 1.0f;

    // Day budget: block durations plus phase boundaries in seconds from the start
    // of each block. Index 0 is the block start, the last entry is its end.
    struct BlockPlan {
        long siestaSeconds;
        long morningDuration;
        long eveningDuration;
        long morningBoundaries[PRO_SCHEDULE_MORNING_PHASES_COUNT + 1];
        long eveningBoundaries[PRO_SCHEDULE_EVENING_PHASES_COUNT + 1];
    };

    void detectFaults();
    void buildBlockPlan(long dayDuration, BlockPlan& plan) const;
    void enforceBoundaryOrder(long* boundaries, int count) const;
    void runScheduler(long nowSeconds, long startSeconds, long stopSeconds, float coldStartPercent);
    void processActiveBlock(long blockStartSeconds, const long* boundaries,
                            const SchedulePhase* phases, int phaseCount,
                            long nowSeconds, bool isMorning, float coldStartPercent);
    void updateDailyRotation(time_t now);
    uint8_t selectOptimalMask(float systemPower, bool isMorning, float coldStartPercent) const;
    float currentMaskTargetPower() const;
    void manageTransitions();
    void resetSettleGate();
    bool settleGateConverged();
    void manageTransformer();
    void setBallasts(uint8_t mask);
    int  countTubesInMask(uint8_t mask) const;

    bool tubesAreWarm() const;
    float ballastOverhead(uint8_t mask) const;
    float getFeedbackVoltagePercent() const;
    void  regulateOutputVoltage();
};

#endif // LIGHTING_CONTROLLER_H
