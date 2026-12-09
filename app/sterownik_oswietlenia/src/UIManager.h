#ifndef UI_MANAGER_H
#define UI_MANAGER_H

#include "DisplayController.h"
#include "TimeController.h"
#include "LightingController.h"
#include "InputManager.h"
#include "Settings.h"
#include <TimeLib.h>

class UIManager {
public:
    UIManager(DisplayController& display, TimeController& time, LightingController& lighting, InputProcessor& input, Settings& settings)
        : display(display), time(time), lighting(lighting), inputProcessor(input), settings(settings), currentScreen(0), lastUpdate(0) {}

        void update() {

            ButtonAction action = inputProcessor.getAction();
            uint8_t errors = lighting.getErrorFlags();
            if (!time.bootQuorumReached || time.rtcWriteError) errors |= UI_ERROR_RTC;
            if (errors == 0) acknowledgedErrors = 0;
            if ((errors & (uint8_t)~acknowledgedErrors) && editMode == EditMode::NONE) {
                display.setBacklight(((millis() / 400) & 1) != 0);
                if (millis() - lastErrorDraw >= 250) {
                    drawErrorScreen(errors);
                    lastErrorDraw = millis();
                }
                if (action.button != BTN_NONE) {
                    acknowledgedErrors = errors;
                    display.setBacklight(true);
                    display.recordActivity();
                    drawCurrentScreen(false);
                    lastUpdate = millis();
                }
                return;
            }

            if (action.button != BTN_NONE) {

                bool backlightWasOn = display.getBacklightState();

                display.recordActivity();

    

                // First button press on a dark screen should only wake it up.

                if (backlightWasOn) {

                     handleInput(action);

                }

            }

    

                        // Refresh screen periodically, but handle blinking separately

    

                        if (editMode == EditMode::NONE && millis() - lastUpdate > 500) {

    

                            drawCurrentScreen(false);

    

                            lastUpdate = millis();

    

                        }

            

            if (editMode != EditMode::NONE) {

                handleBlinking();

            }

        }

    

    private:

        enum class EditMode { NONE, TIME, TIMER, OVERRIDE, COLD_START };

        

        DisplayController& display;

        TimeController& time;

        LightingController& lighting;

        InputProcessor& inputProcessor;

        Settings& settings;

    

        int currentScreen;

        EditMode editMode = EditMode::NONE;

        int editPos = 0;

        unsigned long lastUpdate;

        bool blinkState = false;
        uint8_t acknowledgedErrors = 0;
        static const uint8_t UI_ERROR_RTC = 1 << 2;
        unsigned long lastErrorDraw = 0;

        // Override edit staging - applied only on BTN_SET confirmation
        bool editOverrideEnabled = false;
        uint8_t editOverridePower = 0;
        // Cold start edit staging - applied only on BTN_SET confirmation
        int editColdStart = COLD_START_DEFAULT_PERCENT;

    

        void handleInput(ButtonAction action) {

            if (editMode != EditMode::NONE) {

                handleEditInput(action);

                drawCurrentScreen(false);

                return;

            }

    

            // Only handle short presses for navigation

            if (action.event != EVENT_PRESS) return;

    

            switch (action.button) {

                case BTN_RIGHT:

                    currentScreen = (currentScreen + 1) % MAIN_MENU_SIZE;

                    drawCurrentScreen(true);

                    break;

                case BTN_SET:

                    if (currentScreen == 1) {

                        editMode = EditMode::TIME;

                        editPos = 0;

                        time.beginTimeEdit(settings);

                        drawCurrentScreen(true);

                    }

                    if (currentScreen == 2) {

                        editMode = EditMode::TIMER;

                        editPos = 0;

                        drawCurrentScreen(true);

                    }

                    if (currentScreen == 4) {

                        editMode = EditMode::OVERRIDE;

                        editPos = 0;

                        editOverrideEnabled = lighting.overrideEnabled;

                        editOverridePower = lighting.overridePowerPercent;

                        drawCurrentScreen(true);

                    }

                    if (currentScreen == 5) {

                        editMode = EditMode::COLD_START;

                        editPos = 0;

                        editColdStart = settings.coldStartPercent;

                        drawCurrentScreen(true);

                    }

                    break;

                case BTN_PLUS:

                case BTN_MINUS:

                    if (currentScreen == 3) handleTimezoneEdit(action.button);

                    break;

                default:

                    break;

            }

        }

    

        void handleEditInput(ButtonAction action) {

            if (action.button == BTN_SET && action.event == EVENT_PRESS) {

                if (editMode == EditMode::TIME) {

                    time.commitTimeEdit(settings);

                    lighting.triggerSoftStart();

                } else if (editMode == EditMode::OVERRIDE) {

                    lighting.overrideEnabled = editOverrideEnabled;

                    lighting.overridePowerPercent = editOverridePower;

                } else if (editMode == EditMode::COLD_START) {

                    settings.coldStartPercent = editColdStart;

                    settings.save();

                } else {

                    settings.save();

                    lighting.triggerSoftStart();

                }

                editMode = EditMode::NONE;

                drawCurrentScreen(true);

                return;

            }

    

            if (editMode == EditMode::TIME) {

                handleTimeEdit(action);

            } else if (editMode == EditMode::TIMER) {

                handleTimerEdit(action);

            } else if (editMode == EditMode::OVERRIDE) {

                handleOverrideEdit(action);

            } else if (editMode == EditMode::COLD_START) {

                handleColdStartEdit(action);

            }

        }

    

        void handleTimeEdit(ButtonAction action) {

            long adjustment = 0;

            if (action.button == BTN_RIGHT && action.event == EVENT_PRESS) {

                editPos = (editPos + 1) % 6;

            }

            

            if (action.button == BTN_PLUS || action.button == BTN_MINUS) {

                int dir = (action.button == BTN_PLUS) ? 1 : -1;

                switch (editPos) {

                    case 0: adjustment = dir * 3600L; break;

                    case 1: adjustment = dir * 60L; break;

                    case 2: adjustment = dir * 1L; break;

                    case 3: {
                        // Each repeat adds 365 days, so the offset only moves while the
                        // resulting year stays inside the TimeLib 2000..2099 range.
                        time_t tentative = time.getEditTime() + (time_t)dir * 365 * 24 * 3600L;
                        if (year(tentative) >= 2000 && year(tentative) <= 2099) {
                            adjustment = dir * 365 * 24 * 3600L;
                        }
                        break;
                    }

                    case 4: adjustment = dir * 30 * 24 * 3600L; break;

                    case 5: adjustment = dir * 24 * 3600L; break;

                }

                time.adjustEditOffset(adjustment);

            }

        }

    

        void handleTimerEdit(ButtonAction action) {

            if (action.button == BTN_RIGHT && action.event == EVENT_PRESS) {

                editPos = (editPos + 1) % 4;

            }

            

            if (action.button == BTN_PLUS || action.button == BTN_MINUS) {

                int dir = (action.button == BTN_PLUS) ? 1 : -1;

                switch (editPos) {

                    case 0: settings.startHour = (settings.startHour + dir + 24) % 24; break;

                    case 1: settings.startMinute = (settings.startMinute + dir + 60) % 60; break;

                    case 2: settings.stopHour = (settings.stopHour + dir + 24) % 24; break;

                    case 3: settings.stopMinute = (settings.stopMinute + dir + 60) % 60; break;

                }

            }

        }

    

        void handleOverrideEdit(ButtonAction action) {

            if (action.button == BTN_RIGHT && action.event == EVENT_PRESS) {

                editPos = (editPos + 1) % 2;

            }

            if (editPos == 0 && (action.button == BTN_PLUS || action.button == BTN_MINUS) && action.event == EVENT_PRESS) {

                editOverrideEnabled = !editOverrideEnabled;

            }

            if (editPos == 1 && (action.button == BTN_PLUS || action.button == BTN_MINUS)) {

                int dir = (action.button == BTN_PLUS) ? 1 : -1;

                int p = (int)editOverridePower + dir * 10;

                editOverridePower = (uint8_t)constrain(p, 0, 100);

            }

        }

    

        void handleColdStartEdit(ButtonAction action) {
            if (action.button != BTN_PLUS && action.button != BTN_MINUS) return;
            int dir = (action.button == BTN_PLUS) ? 1 : -1;
            editColdStart = constrain(editColdStart + dir * COLD_START_STEP_PERCENT,
                                      COLD_START_MIN_PERCENT, COLD_START_MAX_PERCENT);
        }

    void handleTimezoneEdit(Button btn) {

            if (settings.timezone == TZ_UTC) {

                settings.timezone = TZ_WARSAW;

            } else {

                settings.timezone = TZ_UTC;

            }

            settings.save();

            drawCurrentScreen(false);

        }

    

        void handleBlinking() {

            bool newBlinkState = (millis() / 400) % 2 == 0;

            if (newBlinkState == blinkState) return;

            blinkState = newBlinkState;

    

            time_t t;
            if (editMode == EditMode::TIME) {
                t = time.getEditTime();
            } else {
                t = time.toLocal(time.nowUTC(), settings);
            }

            char buffer[5];

            char space_buffer[5];

    

            if (editMode == EditMode::TIME) {

                const uint8_t positions[6][2] = {{6, 0}, {9, 0}, {12, 0}, {6, 1}, {11, 1}, {14, 1}};

                const uint8_t lengths[6] = {2, 2, 2, 4, 2, 2};

                const int values[6] = {hour(t), minute(t), second(t), year(t), month(t), day(t)};

                const char* formats[6] = {"%02d", "%02d", "%02d", "%04d", "%02d", "%02d"};

    

                if (blinkState) {

                    memset(space_buffer, ' ', lengths[editPos]);

                    space_buffer[lengths[editPos]] = '\0';

                    display.print(positions[editPos][0], positions[editPos][1], space_buffer);

                } else {

                    snprintf(buffer, sizeof(buffer), formats[editPos], values[editPos]);

                    display.print(positions[editPos][0], positions[editPos][1], buffer);

                }

            } else if (editMode == EditMode::TIMER) {

                const uint8_t positions[4][2] = {{7, 0}, {10, 0}, {7, 1}, {10, 1}};

                const int values[4] = {settings.startHour, settings.startMinute, settings.stopHour, settings.stopMinute};

    

                if (blinkState) {

                    memset(space_buffer, ' ', 2);

                    space_buffer[2] = '\0';

                    display.print(positions[editPos][0], positions[editPos][1], space_buffer);

                } else {

                    snprintf(buffer, sizeof(buffer), "%02d", values[editPos]);

                    display.print(positions[editPos][0], positions[editPos][1], buffer);

                }

            } else if (editMode == EditMode::OVERRIDE) {

                if (editPos == 0) {

                    if (blinkState) {

                        display.print(13, 0, "   ");

                    } else {

                        display.print(13, 0, editOverrideEnabled ? " ON" : "OFF");

                    }

                } else {

                    if (blinkState) {

                        display.print(12, 1, "    ");

                    } else {

                        snprintf(buffer, sizeof(buffer), "%3d%%", editOverridePower);

                        display.print(12, 1, buffer);

                    }

                }

            } else if (editMode == EditMode::COLD_START) {

                if (blinkState) {

                    display.print(11, 0, "   ");

                } else {

                    snprintf(buffer, sizeof(buffer), "%3d", editColdStart);

                    display.print(11, 0, buffer);

                }

            }

        }

    void drawErrorScreen(uint8_t errors) {
        display.print(0, 0, "!!! ERROR !!!");
        display.print(13, 0, "   ");
        const char* reason = "TRANS TIMEOUT";
        if (errors & LightingController::ERROR_FAULT) {
            reason = (errors & LightingController::ERROR_TRANSITION_TIMEOUT) ? "FAULT+TIMEOUT" : "FAULT - RESET";
        } else if (errors & UI_ERROR_RTC) {
            reason = "RTC UNVERIFIED";
        }
        char buffer[17];
        snprintf(buffer, sizeof(buffer), "%-16s", reason);
        display.print(0, 1, buffer);
    }

    void drawCurrentScreen(bool shouldClear) {
        if (shouldClear) {
             display.clear();
        }
        switch (currentScreen) {
            case 0: drawInfoScreen(); break;
            case 1: drawDateScreen(); break;
            case 2: drawTimerScreen(); break;
            case 3: drawTimezoneScreen(); break;
            case 4: drawOverrideScreen(); break;
            case 5: drawColdStartScreen(); break;
        }
    }

    void drawInfoScreen() {
        char buffer[17];
        time_t t = time.toLocal(time.nowUTC(), settings);

        float watts = lighting.getSystemWatts();
        int w = (int)(watts + 0.5f);
        long countdown = lighting.getSecondsToNextPhase();
        int cH = countdown / 3600;
        int cM = (countdown % 3600) / 60;
        // '*' flags a clock that was never verified against the RTC
        char timeMarker = time.bootQuorumReached ? ' ' : '*';
        snprintf(buffer, sizeof(buffer), "%02d:%02d%c%3dW %02d:%02d",
                 hour(t), minute(t), timeMarker, w, cH, cM);
        display.print(0, 0, buffer);

        // --- Line 2: Phase Name and Ballasts ---
        uint8_t mask = lighting.getActiveBallastMask();
        char t1 = (mask & BALLAST_1) ? '1' : '-';
        char t2 = (mask & BALLAST_1) ? '2' : '-';
        char t3 = (mask & BALLAST_2) ? '3' : '-';
        char t4 = (mask & BALLAST_2) ? '4' : '-';
        char t5 = (mask & BALLAST_3) ? '5' : '-';
        // PhaseName B:12345 -> max 10 for name + " 12345" = 16 chars
        snprintf(buffer, sizeof(buffer), "%-10s %c%c%c%c%c", lighting.getCurrentPhaseName(), t1, t2, t3, t4, t5);
        display.print(0, 1, buffer);
    }

    void drawDateScreen() {
        char buffer[17];
        time_t t;
        if (editMode == EditMode::TIME) {
            t = time.getEditTime();
        } else {
            t = time.toLocal(time.nowUTC(), settings);
        }
        
        snprintf(buffer, sizeof(buffer), "Time: %02d:%02d:%02d", hour(t), minute(t), second(t));
        display.print(0, 0, buffer);
        snprintf(buffer, sizeof(buffer), "Date: %04d-%02d-%02d", year(t), month(t), day(t));
        display.print(0, 1, buffer);
    }

    void drawTimerScreen() {
        char buffer[17];
        snprintf(buffer, sizeof(buffer), "Start: %02d:%02d", settings.startHour, settings.startMinute);
        display.print(0, 0, buffer);
        snprintf(buffer, sizeof(buffer), "Stop:  %02d:%02d", settings.stopHour, settings.stopMinute);
        display.print(0, 1, buffer);
    }

    void drawTimezoneScreen() {
        display.print(0, 0, "Timezone:");
        const char* tzString = (settings.timezone == TZ_WARSAW) ? "Warsaw" : "UTC";
        char buffer[17];
        snprintf(buffer, sizeof(buffer), "> %-13s", tzString);
        display.print(0, 1, buffer);
    }

    void drawOverrideScreen() {
        char buffer[17];
        bool en = (editMode == EditMode::OVERRIDE) ? editOverrideEnabled : lighting.overrideEnabled;
        uint8_t pwr = (editMode == EditMode::OVERRIDE) ? editOverridePower : lighting.overridePowerPercent;
        snprintf(buffer, sizeof(buffer), "Override:    %s", en ? " ON" : "OFF");
        display.print(0, 0, buffer);
        snprintf(buffer, sizeof(buffer), "Power:      %3d%%", pwr);
        display.print(0, 1, buffer);
    }

    void drawColdStartScreen() {
        char buffer[17];
        int value = (editMode == EditMode::COLD_START) ? editColdStart : settings.coldStartPercent;
        snprintf(buffer, sizeof(buffer), "ColdStart: %3d%%", value);
        display.print(0, 0, buffer);
        // Joins follow the 100% rule, floored so a joining tube never strikes below
        // the cold floor: 1->3 at max(20, 0.6X), 3->5 at max(60, X).
        int join13 = max(20, value * 6 / 10);
        int join35 = max(60, value);
        snprintf(buffer, sizeof(buffer), "Join %2d/%2d%% sys", join13, join35);
        display.print(0, 1, buffer);
    }
};

#endif // UI_MANAGER_H
