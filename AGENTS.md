# AGENTS.md - Aquarium Lighting Controller

## Project Overview

PlatformIO-based Arduino firmware for an aquarium lighting controller targeting **Arduino Nano (ATmega328)**. Controls 3 fluorescent ballasts (5 tubes total) via 1-10V analog dimming with a closed-loop voltage feedback system. Features a proportional multi-phase lighting schedule with siesta, quadratic ramps, pre-positioned ballast switching, and dynamic ballast selection with daily B1/B2 rotation for even tube wear and varied aquarium zone illumination.

## Commands

```bash
# Build (from the PlatformIO project directory)
cd app/sterownik_oswietlenia
pio run

# Upload to device (requires /dev/ttyUSB0)
pio run --target upload

# Serial monitor (9600 baud)
pio device monitor

# Diagnostics harness, separate env, see Bench Diagnostics
pio run -e bench
pio run -e bench --target upload
```

There are no unit tests, linters, or CI pipelines in this project. The `env:bench` harness is the closest thing to a test suite: it must keep building (`pio run -e bench`) whenever the lighting logic changes.

## Branching

Single-developer repository. Commit directly to the default branch (`master`) unless a change genuinely needs isolation - a risky experiment, work that must not ship yet, or a change that needs review before it lands. No PR is required and there is no CI, so a branch only earns its keep when it protects something.

## Code Organization

```
app/sterownik_oswietlenia/
  platformio.ini          # Build config: production env nanoatmega328, diagnostics env bench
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
    Bench.h               # Diagnostics harness interface (bench build only)
    Bench.cpp             # Bench harness: sweep, steps, ripple, warmup, loop rate, closed loop, replay
    UIManager.h           # Menu system (6 screens), inline edit with blinking cursor
  lib/
    virtuabotixRTC/       # Vendored DS1302 RTC library (not available via PlatformIO registry)
```

## Bench Diagnostics

`env:bench` is a permanent hardware diagnostics harness, built from `src/Bench.cpp` under `#ifdef BENCH_MODE`. The production env never references it: `Bench.cpp` compiles to an empty translation unit and the production `firmware.hex` must stay byte-identical after any bench change. Verify that with a clean build plus `sha256sum` before and after.

The bench links the DS1302 driver directly for the RTC diagnostic (test 8) but does not start the LCD, the UI or the TimeController. It boots with every relay off and PWM at logical 0, prints a menu and waits for a key. Nothing is energized until a key arrives, and `x` aborts back to that safe state.

```bash
cd app/sterownik_oswietlenia
pio run -e bench                      # build check, run whenever LightingController changes
pio run -e bench --target upload      # flash over /dev/ttyUSB0, monitor at 115200
```

Tests, keyed from the serial menu:

- `1` SWEEP: static duty -> control-voltage transfer, all five tubes 0..100 up and down, then B3 only 0..60 up.
- `2` STEPS: open-loop step responses (0->50, 50->100, 100->50, 50->10, 10->0), 100 Hz for 20 s.
- `3` RIPPLE: fixed 50%, 200 Hz for 10 s, plus min/max/mean/std.
- `4` WARMUP: transformer off 60 s, then on at duty 50, sampled for 30 s. The summary row reports min/max/mean/stddev (`WARMUPSUM`) rather than time-to-threshold, and the 50%/90% crossings are derived from the unchanged raw `WARMUP` rows.
- `5` LOOPRATE: loop iterations per second.
- `6` CLOSED: closed-loop step response through the real `LightingController` override path.
- `7` REPLAY: real 08:00-20:00 schedule around the 1->3 (08:18:40) and 3->5 (15:32:33) joins, run at 1:1 time. Window A opens at 08:16:00, window B at 15:30:00, so each 360 s run starts before the join and captures the pre-position dip and the switch.
- `8` RTC: raw clock bursts, the seconds probe, the WP state and the WP-clear read-back, a fixed-time write and read-back, the validity marker, and a `WP_OK`/`WP_STUCK` plus `WRITE_OK`/`WRITE_FAIL` verdict. The original RAM marker pair at `0xC0`/`0xC1` is read before the test and restored after it (`RTCRAM,before,...` and `RTCRESTORE,...`), so a bench run does not forge the production validity marker.
- `a` runs 1-5 in order, `?` help, `x` abort.

Output is line-oriented CSV stamped with `#BENCH v1`. Every test opens with `#TEST <name>` and closes with `END,<name>`, and `a` closes with `END,ALL`. Column layouts are declared in `#FIELDS` where a row is not self-describing. The raw-loop tests carry the raw ADC so the measurement can be recalibrated offline instead of trusting the assumed 5.0 V reference, while the closed-loop and replay tests carry the measured percent and the commanded duty.

Measured on hardware 2026-12-08 (run 1): static transfer `pct = 1.320*duty - 14.42`, so `duty = 10.9 + 0.758*pct`. Duty below 11 reads 0 percent and duty above about 87 clips at 100 percent (ADC saturates at 10 V). The plant is first order with tau 3.6..7.6 s, monotone steps, and no periodic ripple (0.42 adc sample noise). The transformer power cycle has tau 6.0 s.

Constraints: the harness is measurement code, not production logic. Do not move plant behavior into it, do not add a controller there, and keep the production hash guarantee intact.

## Architecture and Control Flow

### Main Loop

`loop()` runs continuously: reads the ATmega-tracked UTC time (`nowUTC()` never touches the RTC) -> converts to local -> updates `LightingController` -> if the transformer relay switched, reinits the LCD after a 100ms settle, and if a ballast relay switched, runs the cheap LCD reinitialization -> updates `DisplayController` (backlight timeout) -> updates `UIManager` (input + rendering).

### LightingController - Two Nested State Machines

1. **MainState** (`OFF` / `MORNING_BLOCK` / `SIESTA` / `EVENING_BLOCK` / `FAULT`): Determined each loop by comparing current time against schedule boundaries. The day is split into morning and evening blocks around a **fixed 180-minute siesta**.

2. **TransitionState** (ballast switching sub-FSM): When the schedule demands a different ballast combination, the controller first drives the control voltage to the new mask's per-tube level and waits for a real convergence band, then switches one relay, then lets the regulation loop follow the new mask's per-tube target. Multiple ballast changes are sequenced with 1-second delays via `FINISH_TRANSITION`.

### Power Model - Critical to Understand

The schedule defines **Total System Power** as a percentage of all 5 tubes at full output. The controller translates this to **per-ballast power** for the feedback loop:

```
perTubePower = (scheduleTotalSystemPower * 5.0) / tubesInMask
```

The voltage loop is **feed-forward plus a slow trim**, not a per-iteration proportional loop. The measured actuator transfer is `pct = 1.320*duty - 14.42` (duty 20..90, R^2 0.9993), so the forward path sets `duty = 10.9 + 0.758*target` directly and a time-based trim (`0.10` per second, bounded to `+-8` percent, deadband `0.8`, active band `8`, and only while the feedback moves slower than `0.5` percent per second) corrects the residual. Because the trim is expressed per second, the loop iteration rate does not affect the gain. The PWM output is **inverted** (`ANALOG_WRITE_RESOLUTION - pwm`).

### Ballast Mask System

Ballasts are addressed via bitmask: `BALLAST_1 = 0x01` (2 tubes), `BALLAST_2 = 0x02` (2 tubes), `BALLAST_3 = 0x04` (1 tube). `countTubesInMask()` maps these to tube counts. Relay pins are **active LOW** (LOW = ON, HIGH = OFF).

### Dynamic Ballast Selection

The schedule no longer contains ballast masks - it defines only power curves. `selectOptimalMask()` chooses the minimum number of tubes needed for the current system power level, derived from the runtime cold-start setting X (default 50%, see UI):

- **Both blocks**: B3 solo up to `max(20.0, 0.6X)`, B3 + primaryPair up to `max(60.0, X)`, all 5 tubes above that (evening only)
- **Morning caps at 3 tubes** - the secondary pair is never lit before the siesta

A mask joins only once the running mask has reached 100% per tube, so the added tubes take over a saturated load. The floor is there because a tube that joins below X does not strike: the first rule puts the join at `max(20.0, 0.6X)` system so the 3-tube mask carries at least X per tube, the second at `max(60.0, X)` so the 5-tube mask does. At X = 10 the joins are 20 and 60 percent system. The 3->5 floor is inert across the whole UI range (X maxes out at 60) and the 1->3 floor binds below X = 33.3, so the 1->3 join is what X currently controls.

Continuousness at the joins: the 3->5 join is always continuous, because at `max(60.0, X)` the 3-tube mask sits at exactly 100% per tube and 5 tubes at the same system power deliver the same total. The 1->3 join is continuous only while the floor binds (X <= 33), since the single tube clamps at 100% per tube and can never exceed 20 percent system. Above X = 33 the join waits for `0.6X` and leaves a step of `0.6X - 20` points, which is 10 points at the default X = 50.

Both blocks start and end on **B3 solo** (single Grolux). The warm-pair evening look is a deliberate aesthetic choice for the low-power tails, and it keeps B1/B2 off during the long dim periods.

`primaryPair` alternates daily between B1 and B2 based on `(day + month*31) % 2`. This ensures different aquarium zones receive the "primary" solo light on alternating days, evening out tube wear as a side effect.

## Hardware Interface Gotchas

- **Relays are active LOW**: `digitalWrite(pin, LOW)` turns a ballast ON. The constructor sets all relay pins HIGH (off) as the safe default.
- **PWM output is inverted**: Higher `outputVoltage` value means the analog write gets a *lower* value (`255 - outputVoltage`), which maps to higher voltage on the 1-10V circuit.
- **Transformer pin** (`SWITCH_TRANSFORMER_PIN`, pin 2) powers the 1-10V control circuit. `setup()` leaves it off (pin HIGH) and `manageTransformer()` energizes it in the main loop. It must be on before any ballast switching makes sense.
- **Voltage feedback** uses a voltage divider on `A2`, reading 0-10V mapped to 0-5V ADC range. The `getFeedbackVoltagePercent()` formula: `(ADC / 1023 * 5.0 * 2.0 - 1.0) * (100.0 / 9.0)` maps the 1-10V range to 0-100%.
- **Measured actuator range**: duty below 11 reads 0 percent (the output floor is about 0.5 V, below the 1 V offset in the formula) and duty above about 87 clips at 100 percent (ADC saturates at 10 V). The feed-forward mapping keeps the commanded duty inside the linear span by construction.
- **EEPROM addresses 0-5** are used for settings. Adding new persistent settings must use addresses >= 6.
- **DS1302 signal line filtering**: All three signal lines (CE, SCLK, I/O) have 220 ohm series resistors to suppress EMI-induced transients from transformer/starter cables. CE has 10k pull-down + 100nF cap on the module. SCLK and I/O have 10k pull-downs to force LOW when ATmega pins float (reset, boot, brownout).
- **DS1302 power supply**: Must be fed from the Arduino 5V rail, not the 3.3V rail, with a 220uF electrolytic on Vcc/GND at the module. The datasheet specifies no VOH at 3.3V and the ATmega's VIH is 0.6 x VCC, so on the 5.05V rail the 3.3V high level has no guaranteed margin; at 5V VCC2 the part drives about 4.6V against a 3.0V threshold. Do not fit the planned 1N5819: it would drop VCC2 to about 3.0V, below the read threshold. The 220uF and the 220R series resistors still filter the transformer PSU transients.
- **DS1302 Write Protect**: WP bit (register 0x8E) is re-enabled (WP=1) after every explicit time-set, and only cleared momentarily during one. The datasheet states the initial power-on state of the WP bit is not defined, so the firmware must never assume WP is already set or already clear.
- **12V relay EMI**: The transformer relay (pin 2) generates inductive kickback on switching that can corrupt DS1302 reads and the LCD HD44780 controller. Software mitigation: a transformer switch reinitializes the LCD fully after a 100ms settle, a ballast switch uses the cheap reinitialization, and both run the I2C bus recovery with the TWI peripheral disabled first. No runtime RTC reads exist to corrupt - see RTC Reliability.
- **Potential I2C RTC upgrade**: If DS1302 reliability remains insufficient after all hardware mitigations, the I2C bus (A4/A5) is already available (shared with LCD at 0x27). A DS3231 or PCF8563 module can be added without rewiring - only firmware changes needed.

## Schedule Modification

**Budget protocol.** Phase timing is not proportional to the block length. Seven shaped segments have fixed minute budgets and the two HOLD phases absorb whatever remains, so the visible shape of the day is identical at any photoperiod and extra day length becomes plateau time instead of steeper ramps:

- Morning (47 min shaped): Dawn 12 (quad-in), Sunrise 20 (linear), Morning HOLD, SiestaR 15 (quad-out)
- Evening (66 min shaped): Awakening 18 (quad-in), ZenithRmp 16 (linear), Zenith HOLD, ZenithD 12 (linear), Dusk 20 (quad-out)
- Siesta is a **fixed 180 minutes**, not a fraction of the day, clamped only so the shaped budgets still fit
- The lit time keeps the original 30:35 morning:evening split
- Boundaries are computed at runtime by `buildBlockPlan()` in `LightingController.cpp`; the ramps compress proportionally only below roughly 5h03 of photoperiod (the evening block is the binding constraint)

`SchedulePhase` in `Schedule.h` carries name, ramp type and power anchors only - no percentages. Power anchors are **system-level** percentages (not per-tube); the Dawn/Awakening start and the Dawn end are derived from the cold-start setting (`0.2X`, `0.3X`), the 40/60/100 anchors are tube-count-derived and fixed. Ballast masks are computed dynamically by `selectOptimalMask()`.

**Ballast transitions.** The 1-10V line is shared, so at a mask change the light scales with the tube count and the control voltage must be pre-positioned. On an addition the controller drives the control to the new mask's per-tube level - which the join rule holds at or above the cold floor X - and waits for `|error| <= SETTLE_BAND_PCT` continuously for `SETTLE_DWELL_MS` before closing the relay. Consequence: the existing tubes dim first for roughly 15-25 s, then the new tubes strike and the light rises to exactly the schedule target with no post-switch transient. Counting only the tubes still lit, the 1->3 pre-position drops the system power from 20 to about 6.7 percent and the 3->5 from 60 to 36 percent (X = 10), both back to the schedule level on the switch. On a shed the relay opens first and the per-tube target follows. The stays-frozen pre-switch target is what makes the gate meaningful. When no ballast is lit yet, the first strike skips both the pre-position and the post-switch gate: it connects immediately and ramps, since there is no existing light to protect and the unloaded line would charge too slowly. `TRANSITION_SETTLE_TIMEOUT_MS` (90 s) remains the hard fallback and raises the ERROR banner. On a multi-ballast addition the intermediate masks hold the final per-tube level, so consecutive adds do not swing between levels.

The soft start ramps only when no ballast is lit, so a cold start still ignites the first tube at the strike floor and grows the mask. A time-set or timer edit during a lit phase steps the light to the new schedule target without shedding the mask, so it never triggers a relay cascade.

## UI Structure

6 screens navigated by BTN_RIGHT: Info (time + system watts + phase countdown + tube status) -> Date/Time (editable) -> Timer Start/Stop (editable) -> Timezone (toggle) -> Override (ON/OFF + power %) -> ColdStart (strike floor % + derived join thresholds). BTN_SET enters edit mode on screens 1-2, 4 and 5; BTN_RIGHT cycles edit positions; BTN_PLUS/MINUS adjust values with hold-repeat. First button press on a dark screen only wakes the backlight. A `*` next to the time on the Info screen flags a clock that was never verified against the RTC (failed boot quorum or unverified time-set). A hardware fault, a transition that hits the 90 s fallback, or an unverified or failed RTC raises a full-screen `!!! ERROR !!!` banner with the reason (`FAULT - RESET`, `TRANS TIMEOUT`, `RTC UNVERIFIED` or a combination). The backlight blinks and any button press acknowledges it without touching settings or navigation. While an edit is in progress the banner is deferred, so a SET confirmation is never swallowed; it returns when the edit ends. The Info screen phase field always shows the real phase. The Override screen is an instant manual source: it drives the mask directly (all five tubes or none) and shares the regulator and the fault detector, but not the transition pre-position, because there is no scheduled transition to protect.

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

The DS1302 has no defined power-on register state and its write-protect bit is undefined at power-up: a burst write while WP is set is a silent no-op. The battery-backed registers keep the time with a healthy cell; with a dead or missing cell they are undefined. The hardware filters below handle the transformer transients, and the software layers trust the time only after a boot validation and a verified time-set.

1. **Hardware**: 5V supply (not 3.3V), 220uF cap, 220R series resistors on all signal lines, 10k pull-downs on CE/SCLK/IO, CE 100nF bypass cap. Do not fit the planned 1N5819: it would drop VCC2 to about 3.0V, below the read threshold. The 3.3V rail gave no guaranteed VOH at 3.3V against the ATmega's 0.6 x VCC input threshold.
2. **Minimal bus access**: the DS1302 is touched only at boot and on explicit user time-set. `nowUTC()` never reads the hardware - it extrapolates the ATmega clock in 1s increments (the small millis delta keeps the 49.7-day millis wrap-around harmless). Normal operation keeps the bus silent, removing the power-cut-mid-transaction failure window.
3. **Boot validation**: `begin()` validates the seconds BCD and, when CH=1, clears it with a valid value (0x00) and requires the CH read-back to be 0; `TimeController::begin()` then takes 7 reads with 30ms spacing and requires 3+ to agree within +-2s with every field range-checked, a 1.2s ticking check (the countdown chain is reset by the CH write, so the check must span more than a second), and the RAM validity marker (0xC0=0x5A, 0xC1=0xA5). The time is trusted only when the marker is valid, the clock started cleanly, the quorum passes and the clock ticks.
4. **Untrusted fallback**: when any of those checks fails, the system runs a deterministic default of 2000-01-01 00:00:00 UTC (the pre-dawn OFF state, so the day still has a light cycle) and shows the `*`. The marker is written only by a verified time-set, so the first boot after flashing this firmware requires one time-set.
5. **Verified time-set**: `setDS1302Time()` returns false unless the WP clear is read back (bit 7 == 0) and the WP restore is read back (bit 7 == 1); `commitTimeEdit()` then verifies with 5 reads and 3 within +-2s, retries once, and writes the RAM marker on success. `bootQuorumReached` is set only then; on failure `rtcWriteError` is set and the `*` stays.
6. **No automatic writes**: RTC is never written to in the main loop. Only explicit user time-set operations write to DS1302. This prevents garbled reads from being written back as "corrections".
7. **LCD EMI handling**: a transformer switch reinits the LCD fully after a 100ms settle; a ballast switch uses the cheap `reinitLight()` (no 1.05s init delays). Both first bit-bang a 9-clock I2C bus recovery with the TWI peripheral (TWEN/TWIE) disabled, because a PCF8574 that holds SDA low is not cleared by an ATmega reset, and the Wire library runs a 25ms timeout.
8. **Visible RTC failure**: a failed boot validation or a failed time-set read-back sets `rtcWriteError` and raises the `RTC UNVERIFIED` banner in addition to the `*` marker. The flag clears on the next time-set attempt.

## Fault Detection

If target power > 5% but feedback reads < 1% for 5 consecutive seconds, the system enters `FAULT` state and shuts down all ballasts. The fault is latching - it persists and requires a device reset to clear. The detector only runs in `IDLE` and only while the commanded output is above the low-output floor, so a deliberate transition dip cannot latch it. The Override mode runs the same detector and never clears a latched fault.
