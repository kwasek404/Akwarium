# AGENTS.md - Aquarium Lighting Controller

## Project Overview

PlatformIO-based Arduino firmware for an aquarium lighting controller targeting **Arduino Nano (ATmega328)**. Controls 3 fluorescent ballasts (5 tubes total) via 1-10V analog dimming with a closed-loop voltage feedback system. Features a proportional multi-phase lighting schedule with siesta, quadratic ramps, lumen-compensated ballast switching, and dynamic ballast selection with daily B1/B2 rotation for even tube wear and varied aquarium zone illumination.

## Commands

```bash
# Build (from the PlatformIO project directory)
cd app/sterownik_oswietlenia
pio run

# Upload to device (requires /dev/ttyUSB0)
pio run --target upload

# Serial monitor (9600 baud)
pio device monitor
```

There are no tests, linters, or CI pipelines in this project.

## Branching

Single-developer repository. Commit directly to the default branch (`master`) unless a change genuinely needs isolation - a risky experiment, work that must not ship yet, or a change that needs review before it lands. No PR is required and there is no CI, so a branch only earns its keep when it protects something.

## Code Organization

```
app/sterownik_oswietlenia/
  platformio.ini          # Build config: nanoatmega328, Arduino framework
  src/
    main.ino              # Entry point: setup() and loop()
    Constants.h           # All pin definitions, EEPROM addresses, timing constants
    Debug.h               # Compile-time debug macros (disabled by default)
    Settings.h            # EEPROM-persisted user settings (start/stop times, timezone)
    Timezones.h           # Warsaw timezone DST rules (using Timezone library)
    Schedule.h            # Lighting schedule definition (phase arrays, power anchors, minute budgets)
    TimeController.h      # DS1302 RTC wrapper: quorum boot, ATmega time extrapolation, verified time-set
    DisplayController.h   # 16x2 I2C LCD wrapper with auto-backlight timeout
    InputManager.h        # 4-button input with debounce, short press, and hold-repeat
    LightingController.h  # Header for the lighting state machine
    LightingController.cpp# Core logic: scheduler, ballast transitions, voltage feedback loop
    UIManager.h           # Menu system (6 screens), inline edit with blinking cursor
  lib/
    virtuabotixRTC/       # Vendored DS1302 RTC library (not available via PlatformIO registry)
```

## Architecture and Control Flow

### Main Loop

`loop()` runs continuously: reads the ATmega-tracked UTC time (`nowUTC()` never touches the RTC) -> converts to local -> updates `LightingController` -> if the relay-switch EMI flag is set, reinits the LCD after a 100ms settle -> updates `DisplayController` (backlight timeout) -> updates `UIManager` (input + rendering).

### LightingController - Two Nested State Machines

1. **MainState** (`OFF` / `MORNING_BLOCK` / `SIESTA` / `EVENING_BLOCK` / `FAULT`): Determined each loop by comparing current time against schedule boundaries. The day is split into morning and evening blocks around a **fixed 180-minute siesta**.

2. **TransitionState** (ballast switching sub-FSM): When the schedule demands a different ballast combination, the controller waits for the feedback envelope to converge, switches one relay, then lets the regulation loop follow the new mask's per-tube target. There is no pre-dim. Multiple ballast changes are sequenced with 1-second delays via `FINISH_TRANSITION`.

### Power Model - Critical to Understand

The schedule defines **Total System Power** as a percentage of all 5 tubes at full output. The controller translates this to **per-ballast power** for the feedback loop:

```
perTubePower = (scheduleTotalSystemPower * 5.0) / tubesInMask
```

The voltage feedback loop uses a proportional controller with a per-iteration step clamp (`VOLTAGE_KP = 0.01`, `MAX_VOLTAGE_STEP = 0.1%`) comparing the 1-10V feedback reading against the target, adjusting PWM output each loop iteration. The PWM output is **inverted** (`ANALOG_WRITE_RESOLUTION - outputVoltage`).

### Ballast Mask System

Ballasts are addressed via bitmask: `BALLAST_1 = 0x01` (2 tubes), `BALLAST_2 = 0x02` (2 tubes), `BALLAST_3 = 0x04` (1 tube). `countTubesInMask()` maps these to tube counts. Relay pins are **active LOW** (LOW = ON, HIGH = OFF).

### Dynamic Ballast Selection

The schedule no longer contains ballast masks - it defines only power curves. `selectOptimalMask()` chooses the minimum number of tubes needed for the current system power level, derived from the runtime cold-start setting X (default 50%, see UI):

- **Both blocks**: B3 solo up to `0.6X`, B3 + primaryPair up to `X`, all 5 tubes above `X` (evening only)
- **Morning caps at 3 tubes** - the secondary pair is never lit before the siesta

The thresholds are exactly the points where the new mask's per-tube power equals X, so every added ballast ignites at its cold-strike floor by construction. Consequence worth knowing: the 1->3 tube add steps the light by `3X - 100` percentage points when X > 33.3 (the single tube is already clamped at 100%). Setting X <= 33 makes that transition continuous - no firmware change needed.

Both blocks start and end on **B3 solo** (single Grolux). The warm-pair evening look is a deliberate aesthetic choice for the low-power tails, and it keeps B1/B2 off during the long dim periods.

`primaryPair` alternates daily between B1 and B2 based on `(day + month*31) % 2`. This ensures different aquarium zones receive the "primary" solo light on alternating days, evening out tube wear as a side effect.

## Hardware Interface Gotchas

- **Relays are active LOW**: `digitalWrite(pin, LOW)` turns a ballast ON. The constructor sets all relay pins HIGH (off) as the safe default.
- **PWM output is inverted**: Higher `outputVoltage` value means the analog write gets a *lower* value (`255 - outputVoltage`), which maps to higher voltage on the 1-10V circuit.
- **Transformer pin** (`SWITCH_TRANSFORMER_PIN`, pin 2) powers the 1-10V control circuit. It is activated in `begin()` after a 1-second hardware stabilization delay in `setup()`. It must be on before any ballast switching makes sense.
- **Voltage feedback** uses a voltage divider on `A2`, reading 0-10V mapped to 0-5V ADC range. The `getFeedbackVoltagePercent()` formula: `(ADC / 1023 * 5.0 * 2.0 - 1.0) * (100.0 / 9.0)` maps the 1-10V range to 0-100%.
- **EEPROM addresses 0-4** are used for settings. Adding new persistent settings must use addresses >= 5.
- **DS1302 signal line filtering**: All three signal lines (CE, SCLK, I/O) have 220 ohm series resistors to suppress EMI-induced transients from transformer/starter cables. CE has 10k pull-down + 100nF cap on the module. SCLK and I/O have 10k pull-downs to force LOW when ATmega pins float (reset, boot, brownout).
- **DS1302 power supply**: Fed from Arduino's 3.3V regulator (not 5V) with a 220uF electrolytic on Vcc/GND at the module. Pending: 1N5819 Schottky diode in series on Vcc to block reverse current during power-off, ensuring clean battery switchover (parts on order). The 3.3V regulator filters transformer PSU transients that previously caused DS1302 resets on cold boot.
- **DS1302 Write Protect**: WP bit (register 0x8E) is kept enabled (WP=1) as default state. Only cleared momentarily during explicit user time-set operations. WP is battery-backed, protecting clock registers from spurious writes during power transients.
- **12V relay EMI**: The transformer relay (pin 2) generates inductive kickback on switching that can corrupt DS1302 reads and LCD HD44780 controller. Software mitigation: the LCD is reinitialized after a 100ms settle time (no runtime RTC reads exist to corrupt - see RTC Reliability).
- **Potential I2C RTC upgrade**: If DS1302 reliability remains insufficient after all hardware mitigations, the I2C bus (A4/A5) is already available (shared with LCD at 0x27). A DS3231 or PCF8563 module can be added without rewiring - only firmware changes needed.

## Schedule Modification

**Budget protocol.** Phase timing is not proportional to the block length. Seven shaped segments have fixed minute budgets and the two HOLD phases absorb whatever remains, so the visible shape of the day is identical at any photoperiod and extra day length becomes plateau time instead of steeper ramps:

- Morning (47 min shaped): Dawn 12 (quad-in), Sunrise 20 (linear), Morning HOLD, SiestaR 15 (quad-out)
- Evening (66 min shaped): Awakening 18 (quad-in), ZenithRmp 16 (linear), Zenith HOLD, ZenithD 12 (linear), Dusk 20 (quad-out)
- Siesta is a **fixed 180 minutes**, not a fraction of the day, clamped only so the shaped budgets still fit
- The lit time keeps the original 30:35 morning:evening split
- Boundaries are computed at runtime by `buildBlockPlan()` in `LightingController.cpp`; the ramps compress proportionally only below roughly 5h03 of photoperiod (the evening block is the binding constraint)

`SchedulePhase` in `Schedule.h` carries name, ramp type and power anchors only - no percentages. Power anchors are **system-level** percentages (not per-tube); the Dawn/Awakening start and the Dawn end are derived from the cold-start setting (`0.2X`, `0.3X`), the 40/60/100 anchors are tube-count-derived and fixed. Ballast masks are computed dynamically by `selectOptimalMask()`.

**Ballast transitions.** On addition there is no pre-dim: the current mask is held at its own natural per-tube value and the new tubes strike exactly at X. On removal the switch happens first and the per-tube target follows, which keeps total light continuous through every shed. The pre-switch settle gate measures **error-envelope shrinkage between windows**, never absolute error: the 1-10V feedback line sits behind a capacitor discharge gate, so it ripples forever and the regulator corrects continuously - a "quiet" criterion can never be satisfied. `TRANSITION_SETTLE_WINDOW_MS` must be at least 2x the measured ripple period and is the first constant to calibrate on hardware, ahead of the peak ceiling and the shrink tolerance. `TRANSITION_STABILIZE_TIMEOUT` (60s) remains the hard fallback.

## UI Structure

6 screens navigated by BTN_RIGHT: Info (time + system watts + phase countdown + tube status) -> Date/Time (editable) -> Timer Start/Stop (editable) -> Timezone (toggle) -> Override (ON/OFF + power %) -> ColdStart (strike floor % + derived join thresholds). BTN_SET enters edit mode on screens 1-2, 4 and 5; BTN_RIGHT cycles edit positions; BTN_PLUS/MINUS adjust values with hold-repeat. First button press on a dark screen only wakes the backlight. A `*` next to the time on the Info screen flags a clock that was never verified against the RTC (failed boot quorum or unverified time-set).

## Dependencies

Managed via `platformio.ini`:
- `marcoschwartz/LiquidCrystal_I2C` - I2C LCD driver
- `PaulStoffregen/Time` - `TimeLib.h` time manipulation
- `jchristensen/Timezone` - DST-aware timezone conversion
- `lib/virtuabotixRTC/` - vendored DS1302 RTC driver (not in PlatformIO registry)

## Conventions

- Header-only classes except `LightingController` (split into .h/.cpp due to size)
- `camelCase` for variables and methods, `PascalCase` for classes and enums, `UPPER_SNAKE_CASE` for constants
- No dynamic memory allocation (embedded target with 2KB RAM)
- Debug output via `DEBUG_PRINTLN`/`DEBUG_PRINTF` macros, disabled by default (uncomment `#define DEBUG_ENABLED` in `Debug.h`)
- LCD buffer formatting uses `snprintf` with 17-char buffers (16 columns + null terminator)
- Time is stored and processed as UTC internally; conversion to local happens at display/scheduling boundaries via `TimeController::toLocal()`

## RTC Reliability

The DS1302 RTC is vulnerable to power transients from the transformer PSU, and it resets (loses time) when power is cut while a transaction with it is in progress - reads and writes both trigger it; an idle bus survives on battery. Multiple defense layers are implemented:

1. **Hardware**: 3.3V supply (filtered by regulator), 220uF cap, 220R series resistors on all signal lines, 10k pull-downs on CE/SCLK/IO, CE 100nF bypass cap. Pending: 1N5819 Schottky diode on Vcc (parts on order).
2. **Minimal bus access**: the DS1302 is touched only at boot and on explicit user time-set. `nowUTC()` never reads the hardware - it extrapolates the ATmega clock in 1s increments (the small millis delta keeps the 49.7-day millis wrap-around harmless). Normal operation keeps the bus silent, removing the power-cut-mid-transaction failure window.
3. **Boot quorum**: `begin()` performs 7 reads with 30ms spacing, requires 3+ to agree within +-2 seconds; every reading is BCD-validated (year 2000-2099, month 1-12, day 1-31, hour 0-23, min/sec 0-59).
4. **Fail-soft on quorum failure**: the system continues on the last raw reading (typically a phase-shifted 24h light cycle) instead of shutting down - intentional, so an unattended aquarium keeps its light cycle. The Info screen shows a `*` next to the time (driven by `bootQuorumReached`) until a verified time-set.
5. **Verified time-set**: `commitTimeEdit()` writes, reads back, retries once, and sets `bootQuorumReached` only when the read-back is valid and matches within +-2s; on failure the flag is cleared so the `*` warning stays visible.
6. **No automatic writes**: RTC is never written to in the main loop. Only explicit user time-set operations write to DS1302. This prevents garbled reads from being written back as "corrections".
7. **LCD EMI handling**: Relay switching events reinit the LCD after a 100ms settle (there are no runtime RTC reads to suppress).

## Fault Detection

If target power > 5% but feedback reads < 1% for 5 consecutive seconds, the system enters `FAULT` state and shuts down all ballasts. The fault is latching - it persists and requires a device reset to clear.
