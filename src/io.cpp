#include "io.h"
#include <Arduino.h>
#include <Wire.h>
#include "config.h"

// TCA9554 registers
static const uint8_t REG_OUTPUT = 0x01;
static const uint8_t REG_CONFIG = 0x03;   // 1 = input, 0 = output

static uint8_t relayBits = 0;
static bool ready = false;   // expander set up and answering
static bool sensed[NUM_CHANNELS];
static bool lastRead[NUM_CHANNELS];
static uint32_t lastChange[NUM_CHANNELS];

static bool writeReg(uint8_t reg, uint8_t val) {
    Wire.beginTransmission(TCA9554_ADDR);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

static bool readInput(int ch) {
    bool level = digitalRead(PIN_DI[ch]);
    return DI_ACTIVE_LOW ? !level : level;
}

static bool readReg(uint8_t reg, uint8_t &val) {
    Wire.beginTransmission(TCA9554_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(TCA9554_ADDR, (uint8_t)1) != 1) return false;
    val = Wire.read();
    return true;
}

IoStart io_begin() {
    for (int i = 0; i < NUM_CHANNELS; i++) {
        pinMode(PIN_DI[i], INPUT_PULLUP);
    }
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);

    uint32_t now = millis();
    for (int i = 0; i < NUM_CHANNELS; i++) {
        sensed[i] = lastRead[i] = readInput(i);
        lastChange[i] = now;
    }

    // The TCA9554 powers up with every pin an input (config 0xFF). If its pins
    // are already outputs, only the ESP32 restarted: the expander kept power and
    // is still holding the relays, so adopt its state and leave the outputs alone.
    uint8_t config, output;
    if (readReg(REG_CONFIG, config) && config == 0x00 && readReg(REG_OUTPUT, output)) {
        relayBits = output;
        ready = true;
        return IO_KEPT;
    }

    // Real power-up: output latch to 0 before switching the pins to outputs,
    // so no relay pulls in.
    relayBits = 0;
    if (writeReg(REG_OUTPUT, relayBits) && writeReg(REG_CONFIG, 0x00)) { ready = true; return IO_POWER_UP; }
    return IO_FAIL;
}

uint8_t io_relay_bits() { return relayBits; }

bool io_set_relay(int ch, bool on) {
    if (ch < 0 || ch >= NUM_CHANNELS) return false;
    uint8_t bits = on ? (relayBits | (1 << ch)) : (relayBits & ~(1 << ch));
    if (bits == relayBits) return true;
    if (!ready) {
        Serial.printf("Relay %d: expander not working, not switched\n", ch + 1);
        return false;
    }
    if (writeReg(REG_OUTPUT, bits) || writeReg(REG_OUTPUT, bits)) {   // one retry
        relayBits = bits;
        return true;
    }
    Serial.printf("Relay %d: I2C write failed twice, not switched\n", ch + 1);
    return false;
}

bool io_ready() { return ready; }

IoCheck io_check() {
    if (!ready) {
        // Didn't answer at start-up: try again. Outputs off before the pins become outputs.
        if (writeReg(REG_OUTPUT, 0) && writeReg(REG_CONFIG, 0x00)) {
            relayBits = 0;
            ready = true;
            return IO_CHECK_STARTED;
        }
        return IO_CHECK_FAIL;
    }
    uint8_t config, output;
    if (!readReg(REG_CONFIG, config) || !readReg(REG_OUTPUT, output)) {
        Serial.println("Relay expander not answering");
        return IO_CHECK_FAIL;
    }
    if (config == 0x00 && output == relayBits) return IO_CHECK_OK;
    // Lost power or was disturbed: set the commanded relays again, latch first.
    Serial.printf("Relay expander had config %02X output %02X, expected 00 %02X: setting again\n",
                  config, output, relayBits);
    if (writeReg(REG_OUTPUT, relayBits) && writeReg(REG_CONFIG, 0x00)) return IO_CHECK_FIXED;
    return IO_CHECK_FAIL;
}

bool io_relay(int ch) { return relayBits & (1 << ch); }

void io_poll() {
    uint32_t now = millis();
    for (int i = 0; i < NUM_CHANNELS; i++) {
        bool v = readInput(i);
        if (v != lastRead[i]) {
            lastRead[i] = v;
            lastChange[i] = now;
        } else if (v != sensed[i] && now - lastChange[i] >= DEBOUNCE_MS) {
            sensed[i] = v;
        }
    }
}

bool io_sensed(int ch) { return sensed[ch]; }

bool io_raw(int ch) { return digitalRead(PIN_DI[ch]); }

bool io_expander_ok() {
    Wire.beginTransmission(TCA9554_ADDR);
    return Wire.endTransmission() == 0;
}

uint8_t io_read_unit_id() {
    for (int b = 0; b < 3; b++) {
        pinMode(ID_SENSE_PINS[b], INPUT_PULLUP);
        pinMode(ID_DRIVE_PINS[b], OUTPUT);
        digitalWrite(ID_DRIVE_PINS[b], LOW);
    }
    delay(5);

    uint8_t bits = 0;
    for (int b = 0; b < 3; b++) {
        if (digitalRead(ID_SENSE_PINS[b]) == LOW) bits |= 1 << b;
    }

    // Leave nothing driven: the drive pins are strapping/TF lines.
    for (int b = 0; b < 3; b++) {
        pinMode(ID_DRIVE_PINS[b], INPUT);
        pinMode(ID_SENSE_PINS[b], INPUT);
    }
    return SWITCH_UNIT_ID_BASE + bits;
}

bool io_read_sense_off() {
    pinMode(PIN_SENSE_OFF, INPUT_PULLUP);
    delay(2);
    bool fitted = digitalRead(PIN_SENSE_OFF) == LOW;
    pinMode(PIN_SENSE_OFF, INPUT);
    return fitted;
}
