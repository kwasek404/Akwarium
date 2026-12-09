#ifndef BENCH_MODE

#include <Arduino.h>
#include <avr/wdt.h>
#include <Timezone.h>

TimeChangeRule CEST = {"CEST", Last, Sun, Mar, 2, 120};
TimeChangeRule CET = {"CET", Last, Sun, Oct, 3, 60};
Timezone warsawTZ(CEST, CET);

#include "Constants.h"
#include "Debug.h"
#include "Settings.h"
#include "TimeController.h"
#include "DisplayController.h"
#include "InputManager.h"
#include "LightingController.h"
#include "UIManager.h"

// Global objects for our controllers
Settings settings;
TimeController timeController(RTC_CLK_PIN, RTC_DAT_PIN, RTC_RST_PIN);
DisplayController displayController(LCD_ADDRESS, LCD_COLS, LCD_ROWS);
InputManager inputManager;
InputProcessor inputProcessor(inputManager);
LightingController lightingController;
UIManager uiManager(displayController, timeController, lightingController, inputProcessor, settings);

void setup() {
    wdt_disable();

    pinMode(SWITCH_TRANSFORMER_PIN, OUTPUT);
    digitalWrite(SWITCH_TRANSFORMER_PIN, HIGH);

    pinMode(RTC_RST_PIN, OUTPUT);
    digitalWrite(RTC_RST_PIN, LOW);

    // Armed before the LCD init: lcd.init() blocks about 1.05 s and the bus
    // recovery could hang on a stuck slave, so the watchdog has to be live there.
    wdt_enable(WDTO_2S);
    displayController.begin();
    wdt_reset();

    delay(500);
    wdt_reset();

    timeController.begin();
    settings.load();
    wdt_reset();

    delay(500);
    wdt_reset();

    lightingController.begin();
    displayController.clear();
    wdt_reset();
}

void loop() {
    wdt_reset();

    time_t utc_now = timeController.nowUTC();
    time_t local_now = timeController.toLocal(utc_now, settings);
    
    // Update all controllers
    lightingController.update(local_now, settings);

    // A ballast switch only disturbs the LCD controller state, so the cheap
    // reinit keeps the gap short enough that a SET press is never swallowed.
    if (lightingController.ballastSwitched) {
        lightingController.ballastSwitched = false;
        delay(100);
        displayController.reinitLight();
    }

    // The transformer's inductive kickback needs the full mode-set replay.
    if (lightingController.relaySwitched) {
        lightingController.relaySwitched = false;
        delay(100);
        displayController.reinit();
    }

    displayController.update();
    uiManager.update();
}

#else // BENCH_MODE

// Bench/diagnostics build ([env:bench]). Replaces the whole production program
// with the measurement harness in Bench.cpp, which owns the pins directly.
#include <Arduino.h>
#include "Bench.h"

void setup() {
    benchSetup();
}

void loop() {
    benchLoop();
}

#endif // BENCH_MODE
