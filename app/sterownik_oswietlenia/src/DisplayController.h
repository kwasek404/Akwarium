#ifndef DISPLAY_CONTROLLER_H
#define DISPLAY_CONTROLLER_H

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include "Constants.h"

class DisplayController {
public:
    DisplayController(uint8_t addr, uint8_t cols, uint8_t rows) : lcd(addr, cols, rows) {}

    void begin() {
        // A hung slave would otherwise block the TWI ISR forever; the watchdog
        // needs Wire to give the bus back after 25 ms.
        Wire.setWireTimeout(25000, true);
        recoverI2cBus();
        lcd.init();
        lcd.backlight();
        lastActivityTime = millis();
        isBacklightOn = true;
    }

    void update() {
        if (isBacklightOn && (millis() - lastActivityTime > ACTIVITY_BACKLIGHT_SECONDS * 1000)) {
            lcd.noBacklight();
            isBacklightOn = false;
        }
    }

    void recordActivity() {
        if (!isBacklightOn) {
            lcd.backlight();
            isBacklightOn = true;
        }
        lastActivityTime = millis();
    }

    void setBacklight(bool on) {
        if (on && !isBacklightOn) lcd.backlight();
        if (!on && isBacklightOn) lcd.noBacklight();
        isBacklightOn = on;
        lastActivityTime = millis();
    }

    void print(uint8_t col, uint8_t row, const char* text) {
        lcd.setCursor(col, row);
        lcd.print(text);
    }

    void clear() {
        lcd.clear();
    }

    // Full reinit: a transformer switch corrupts the HD44780 far enough that the
    // mode set must be replayed. Costs lcd.init()'s delays, so it is not used on
    // the ballast path.
    void reinit() {
        recoverI2cBus();
        lcd.init();
        if (isBacklightOn) lcd.backlight();
        else lcd.noBacklight();
    }

    // Ballast-path reinit: only the controller state is lost, the function set
    // still holds, so a display/clear/home replay is enough and costs no delays.
    void reinitLight() {
        recoverI2cBus();
        Wire.begin();
        lcd.display();
        lcd.clear();
        lcd.home();
    }

    bool getBacklightState() {
        return isBacklightOn;
    }

private:
    // The PCF8574 keeps SDA low through an ATmega reset, so lcd.init() would hang
    // and the watchdog would reset in a loop. Clock the slave free, then issue a STOP.
    void recoverI2cBus() {
        // The TWI unit owns the pins once Wire.begin() ran, so the bit-bang below
        // needs the peripheral out of the way. Clearing TWEN also drops TWIE.
        TWCR &= ~(_BV(TWEN) | _BV(TWIE));

        pinMode(SDA, INPUT_PULLUP);
        pinMode(SCL, OUTPUT);
        digitalWrite(SCL, HIGH);
        delayMicroseconds(5);

        // START: SDA high while SCL is high, then SDA pulled low with SCL still high
        pinMode(SDA, OUTPUT);
        digitalWrite(SDA, HIGH);
        delayMicroseconds(5);
        digitalWrite(SDA, LOW);
        delayMicroseconds(5);
        pinMode(SDA, INPUT_PULLUP);

        // Nine clocks let a slave that holds SDA low clock out and release the line
        for (uint8_t i = 0; i < 9; i++) {
            digitalWrite(SCL, LOW);
            delayMicroseconds(5);
            digitalWrite(SCL, HIGH);
            delayMicroseconds(5);
        }

        // STOP: SDA pulled low with SCL low, then SDA rises while SCL is high
        digitalWrite(SCL, LOW);
        delayMicroseconds(5);
        pinMode(SDA, OUTPUT);
        digitalWrite(SDA, LOW);
        delayMicroseconds(5);
        digitalWrite(SCL, HIGH);
        delayMicroseconds(5);
        digitalWrite(SDA, HIGH);
        delayMicroseconds(5);

        pinMode(SDA, INPUT_PULLUP);
        pinMode(SCL, INPUT_PULLUP);
    }

    LiquidCrystal_I2C lcd;
    unsigned long lastActivityTime;
    bool isBacklightOn;
};

#endif // DISPLAY_CONTROLLER_H
