#ifndef SCHEDULE_H
#define SCHEDULE_H

#include <stdint.h>

const uint8_t BALLAST_1 = 1 << 0; // 2 tubes: Grolux + Aquastar
const uint8_t BALLAST_2 = 1 << 1; // 2 tubes: Grolux + Aquastar
const uint8_t BALLAST_3 = 1 << 2; // 1 tube:  Grolux

enum class PhaseType {
    RAMP_LINEAR,
    RAMP_QUAD_IN,
    RAMP_QUAD_OUT,
    HOLD
};

// Phase timing is derived at runtime from the day budget. The shaped budgets below
// are the minimum shape: when a block is shorter than its shaped total the segments
// compress proportionally, and when it is longer the surplus goes to its HOLD phase.
// See LightingController::buildBlockPlan().
const long SCHEDULE_DAWN_SECONDS           = 12L * 60L;
const long SCHEDULE_SUNRISE_SECONDS        = 20L * 60L;
const long SCHEDULE_MORNING_TAPER_SECONDS  = 15L * 60L;
const long SCHEDULE_AWAKENING_SECONDS      = 18L * 60L;
const long SCHEDULE_RISE_SECONDS           = 16L * 60L;
const long SCHEDULE_FALL_SECONDS           = 12L * 60L;
const long SCHEDULE_DUSK_SECONDS           = 20L * 60L;
const long SCHEDULE_MORNING_SHAPED_SECONDS = SCHEDULE_DAWN_SECONDS + SCHEDULE_SUNRISE_SECONDS + SCHEDULE_MORNING_TAPER_SECONDS;
const long SCHEDULE_EVENING_SHAPED_SECONDS = SCHEDULE_AWAKENING_SECONDS + SCHEDULE_RISE_SECONDS + SCHEDULE_FALL_SECONDS + SCHEDULE_DUSK_SECONDS;
const long SCHEDULE_SIESTA_SECONDS         = 180L * 60L;

struct SchedulePhase {
    const char* name;
    PhaseType type;
    float startPower;      // absolute system % when the matching cold factor is 0
    float endPower;
    float startColdFactor; // > 0: anchor is this multiple of the cold-start setting
    float endColdFactor;
};

inline float phaseStartPower(const SchedulePhase& phase, float coldStartPercent) {
    return (phase.startColdFactor > 0.0f) ? phase.startColdFactor * coldStartPercent : phase.startPower;
}

inline float phaseEndPower(const SchedulePhase& phase, float coldStartPercent) {
    return (phase.endColdFactor > 0.0f) ? phase.endColdFactor * coldStartPercent : phase.endPower;
}

// Morning: 1 tube at the cold floor -> 3 tubes -> hold -> taper down into the siesta
const int PRO_SCHEDULE_MORNING_PHASES_COUNT = 4;
const SchedulePhase PRO_SCHEDULE_MORNING[PRO_SCHEDULE_MORNING_PHASES_COUNT] = {
    { "Dawn",    PhaseType::RAMP_QUAD_IN,    0,   0, 0.2f, 0.3f },
    { "Sunrise", PhaseType::RAMP_LINEAR,     0,  60, 0.3f, 0.0f },
    { "Morning", PhaseType::HOLD,           60,  60, 0.0f, 0.0f },
    { "SiestaR", PhaseType::RAMP_QUAD_OUT,  60,   0, 0.0f, 0.0f }
};

// Evening: 1 tube -> 3 tubes -> all five -> hold -> taper down to off
const int PRO_SCHEDULE_EVENING_PHASES_COUNT = 5;
const SchedulePhase PRO_SCHEDULE_EVENING[PRO_SCHEDULE_EVENING_PHASES_COUNT] = {
    { "Awakening", PhaseType::RAMP_QUAD_IN,   0,  40, 0.2f, 0.0f },
    { "ZenithRmp", PhaseType::RAMP_LINEAR,   40, 100, 0.0f, 0.0f },
    { "Zenith",    PhaseType::HOLD,         100, 100, 0.0f, 0.0f },
    { "ZenithD",   PhaseType::RAMP_LINEAR,  100,  40, 0.0f, 0.0f },
    { "Dusk",      PhaseType::RAMP_QUAD_OUT, 40,   0, 0.0f, 0.0f }
};

#endif // SCHEDULE_H
