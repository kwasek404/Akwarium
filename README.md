# Testy akwarium
| Data | pH | GH | KH | CO2 | NO3 | PO4 | K | Ca | Mg | Fe |
|---|---|---|---|---|---|---|---|---|---|---|


# Akwarium Controller - "Prestige Plus" Firmware

This firmware implements an advanced, dynamic lighting schedule for professional-grade plant growth and aesthetics.

## How It Works

The controller uses a proportional, multi-phase schedule that adapts to the **Start** and **Stop** times you set in the menu. The day is divided into a **Morning Block**, a **Siesta** (mid-day dark period), and an **Evening Block**.

The schedule uses a **budget protocol**: the seven shaped segments (dawn, sunrise, morning taper, awakening, zenith rise, zenith fall, dusk) have fixed minute lengths, and the two bright plateaus absorb whatever time is left. The siesta is a **fixed 3 hours** regardless of photoperiod. This means the shape of the day is the same whether you run 8 or 12 hours of light - a longer photoperiod gives more time at the plateaus, not steeper ramps or a longer dark break. Ramps stay gentle for the fish and give plants time to ramp up photosynthesis.

The **cold-start setting** (menu, default 50%) defines the minimum per-tube power at which a cold tube reliably strikes. It drives the dawn start level and the exact power at which each additional ballast joins, so you can calibrate it to your own tubes instead of reflashing firmware.

The system features:
- **Smooth Ballast Switching:** Before adding a ballast the controller drives the shared 1-10V control down to the level the new tubes must strike at (the cold-start floor) and waits for the feedback to actually settle there, so the relay closes from a known state and there is no overshoot afterwards. The existing tubes dim for roughly 15-25 seconds first, then the light steps up to the scheduled level.
- **Quadratic Ramps:** "Ease-in" and "ease-out" light changes for more natural and organic dawn/dusk effects.
- **Fault Detection:** Automatically detects if the 1-10V control circuit fails and safely shuts down the ballasts.
- **Error Banner:** any hardware fault or ballast-transition timeout shows a full-screen ERROR with its cause, and the backlight blinks until you press any button.
- **System Power Logic:** The schedule defines the desired **Total System Power** (as a % of all 5 tubes). The controller intelligently calculates the required per-ballast power to achieve this target, with a safety clamp at 100%.
- **Dynamic Ballast Selection:** The schedule defines only power curves - ballast masks are computed at runtime using the minimum number of tubes needed, with every added ballast igniting exactly at the cold-start floor. This maximizes total tube-hours (tube lifetime).
- **Daily B1/B2 Rotation:** The "primary pair" (the two-tube stage between the single dawn/dusk tube and full output) alternates daily between B1 and B2, illuminating different aquarium zones on alternating days.

## Recommended Lamp Configuration

For the schedule to work as designed, the lamps should be arranged as follows:
-   **BALLAST 1 (2 tubes):** 1x Sylvania Grolux + 1x Sylvania Aquastar (alternates daily with B2 as the primary pair)
-   **BALLAST 2 (2 tubes):** 1x Sylvania Grolux + 1x Sylvania Aquastar (alternates daily with B1 as the primary pair)
-   **BALLAST 3 (1 tube):** 1x Sylvania Grolux (the solo tube at every dawn and dusk)

## Schedule Simulation for 10:00 - 18:00

The example below uses **Start: 10:00** and **Stop: 18:00** with the default cold-start setting (50%). This is the starting photoperiod - it may be lengthened incrementally while watching water parameters, and the shape of the day stays the same.

-   **Total Day Duration:** 8 hours
-   **Siesta Period:** 12:18 - 15:18 (fixed 3 hours)

### Morning Block (10:00 - 12:18)
| Phase | Start Time | End Time | Duration | Active Tubes | Power (System%) | Power (Per-Tube%) |
|---|---|---|---|---|---|---|
| **Dawn** | 10:00 | 10:12 | 12 min | 1 (B3) | 10% -> 15% (ease-in) | 50% -> 75% |
| **Sunrise** | 10:12 | 10:32 | 20 min | 1 -> 3 (B3, then + primary) | 15% -> 60% (linear) | 75% -> 100%, then 50% -> 100% |
| **Morning** | 10:32 | 12:03 | 1h 31m | 3 (B3 + primary) | HOLD 60% | 100% |
| **SiestaR** | 12:03 | 12:18 | 15 min | 3 -> 1 (B3) | 60% -> 0% (ease-out)| 100% -> 0% |

### Evening Block (15:18 - 18:00)
| Phase | Start Time | End Time | Duration | Active Tubes | Power (System%) | Power (Per-Tube%) |
|---|---|---|---|---|---|---|
| **Awakening** | 15:18 | 15:36 | 18 min | 1 -> 3 (B3, then + primary) | 10% -> 40% (ease-in) | 50% -> 100%, then 50% -> 67% |
| **ZenithRmp** | 15:36 | 15:52 | 16 min | 3 -> 5 (All) | 40% -> 100% (linear) | 67% -> 100% |
| **Zenith** | 15:52 | 17:28 | 1h 36m | 5 (All) | HOLD 100% | 100% |
| **ZenithD** | 17:28 | 17:40 | 12 min | 5 (All) | 100% -> 40% (linear) | 100% -> 40% |
| **Dusk** | 17:40 | 18:00 | 20 min | 5 -> 1 (B3) | 40% -> 0% (ease-out)| 40% -> 0% |

Ballast switch moments: 10:18 (1 -> 3 tubes), 12:15 (3 -> 1), 12:18 (1 -> 0), 15:18 (0 -> 1), 15:33 (1 -> 3), 15:39 (3 -> 5), 17:53 (5 -> 3), 17:54 (3 -> 1). At every addition the running tubes dim for roughly 15-25 seconds while the control settles at the new strike level, then the light steps up by the tube-count ratio to the scheduled level. At the default 50% cold-start the 1 -> 3 addition dips from 20% to 10% of system power and steps up to 30%, and the 3 -> 5 addition dips from 50% to 30% and steps up to 50%. Sheds happen at low system power, where the tube-count step is small.

*Note: "primary" alternates daily between B1 and B2 based on `(day + month*31) % 2`. Both blocks begin and end on B3 solo (single Grolux): the low-power tails are where color matters more than brightness, and it keeps the pairs off during the long dim periods.*

## CO2 Dosing Recommendations

To maximize plant growth and health with this new lighting schedule, CO2 dosing should be adjusted as follows:

-   **CO2 Start:** **08:00** (2 hours before the first light appears). This allows CO2 levels in the water to reach optimal concentration by the time the plants "wake up".
-   **CO2 Stop:** **17:00** (as the Zenith period begins to end). Plants will not consume significant CO2 during the low-light dusk, and this prevents CO2 buildup overnight, which can be harmful to fish.
-   **IMPORTANT:** **Do NOT turn off CO2 during the Siesta** (12:18 - 15:18). The siesta is designed to allow CO2 levels to replenish in the water. When the "Awakening" phase begins, your plants will be met with a rich supply of CO2, triggering explosive growth.

If you change the photoperiod, move the CO2 window with it: start 2 hours before lights on, stop as the evening zenith begins to fall.

---

## DS1302 RTC Reliability

The DS1302 RTC module loses time when power is cut while a transaction with it is in progress - reads and writes both trigger the reset; with the bus idle at power-off the RTC survives on battery and keeps time. Multiple hardware and software defense layers have been implemented.

### Current Hardware Modifications

**Power supply** (done):
- RTC Vcc rewired from 5V to Arduino's 3.3V regulator (filters transformer transients)
- 220uF electrolytic capacitor on Vcc/GND at the module

**Signal line filtering** (done):
- 220 ohm series resistors on all three signal lines (CE, SCLK, I/O)
- 10k pull-down resistors on CE, SCLK, and I/O (forces LOW when ATmega pins float)
- 100nF bypass capacitor on CE/GND (on the module)

**Pending** (parts on order):
- 1N5819 Schottky diode in series on Vcc to block reverse current during power-off

### Pending Modification - Schottky Diode

When the 1N5819 arrives, solder it in series on the Vcc line:

```
                        1N5819
                   (stripe toward RTC)

Arduino 3.3V ------|>|------+------ Vcc DS1302 module
                            |
                          [220uF]
                          + |  -
                            |
Arduino GND ----------------+------ GND DS1302 module
```

The Schottky diode blocks reverse current when power drops, preventing the capacitor and RTC from discharging back through the falling 3.3V rail. DS1302 operates from 2.0V minimum - 3.3V minus 0.3V diode drop = 3.0V, well within spec.

### Software Defenses

1. **Minimal bus access**: the DS1302 is read only at boot and written only during explicit user time-set; normal operation runs on the ATmega's own clock, so the bus is silent when power is cut
2. **Boot quorum**: 7 reads with 30ms spacing, requires 3+ to agree within +-2 seconds; every reading is validated (year/month/day/hour/min/sec ranges)
3. **Fail-soft on quorum failure**: the schedule continues on the last raw reading (a phase-shifted light cycle) so an unattended aquarium keeps its light; the Info screen shows a `*` next to the time until a verified time-set
4. **Verified time-set**: the time-set write is read back and retried once; the `*` clears only when the read-back matches within +-2 seconds
5. **No automatic writes**: RTC is never written to in the main loop, only during explicit user time-set
6. **EMI handling**: relay switching events reinit the LCD after a 100ms settle
7. **Write Protect**: WP bit kept enabled, only cleared during user time-set operations

### Fallback Plan - I2C RTC

If DS1302 reliability remains insufficient after all mitigations, the I2C bus (A4/A5) is already in use for the LCD (address 0x27). A DS3231 module can be added to the same bus without rewiring - only firmware changes needed. The DS3231 has a built-in temperature-compensated oscillator (no external crystal), making it inherently more resistant to EMI.

---