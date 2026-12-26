#pragma once
#include <stdint.h>

#define FW_VERSION "0.4.0"   // sent to other devices on the network

// ---------------------------------------------------------------------------
// Switch unit identity
// ---------------------------------------------------------------------------

// The switch unit ID is the NMEA 2000 switch bank instance: carried in PGN 127501
// (status) and matched in PGN 127502 (control) and 126208 commands to 127501.
//
// It is set with jumper caps on the last three columns of the 2x14 header,
// read once at power-up:
//
//   top row     ... 21  45  47  48
//   bottom row  ...  0   1   2   3
//                       +1  +2  +4
//
// The firmware drives the top pin of each column low and reads the bottom pin,
// so a cap across a column (or a wire from GPIO1/2/3 to any G pin) sets that bit.
// Unit ID = SWITCH_UNIT_ID_BASE + bits: no caps = unit 1, all three = unit 8.
// A saved override (serial: "id 12", cleared with "id auto") takes precedence.
// Leave the TF card slot empty: GPIO45/47/48 are also its data lines.
static const uint8_t SWITCH_UNIT_ID_BASE = 1;
static const int ID_DRIVE_PINS[3] = { 45, 47, 48 };
static const int ID_SENSE_PINS[3] = { 1, 2, 3 };

static const uint8_t NUM_CHANNELS = 8;

// ---------------------------------------------------------------------------
// Board pins: Waveshare ESP32-S3-ETH-8DI-8RO-C (from the Waveshare wiki)
// ---------------------------------------------------------------------------

static const int PIN_CAN_TX = 17;
static const int PIN_CAN_RX = 18;

// DI1..DI8
static const int PIN_DI[NUM_CHANNELS] = { 4, 5, 6, 7, 8, 9, 10, 11 };

// Relays are on a TCA9554 I/O expander, EXIO1..EXIO8 = P0..P7
static const int PIN_I2C_SDA = 42;
static const int PIN_I2C_SCL = 41;
static const uint8_t TCA9554_ADDR = 0x20;

static const int PIN_STATUS_LED = 38;

// The board's buzzer is one more channel after the relays. It beeps while it's on, isn't
// sensed or saved, and is off after a restart.
static const int PIN_BUZZER = 46;
static const int BUZZER = NUM_CHANNELS;   // counted from 0, so channel 9
static const uint32_t BUZZER_HZ = 2700, BEEP_MS = 250;

// ---------------------------------------------------------------------------
// Sensing
// ---------------------------------------------------------------------------

// The digital inputs are wired to the relay outputs, so each DI reads back
// whether its relay's load is actually powered. The reported switch state is
// what the DI sees, not what was commanded.
//
// The opto inputs pull the GPIO low when energised. If your readings come out
// inverted (the serial "status" command shows raw levels), flip this.
static const bool DI_ACTIVE_LOW = true;

// Per channel: is the DI wired to sense this relay? A channel with sensing off
// reports its commanded state instead (use for spare relays with nothing wired
// to their DI, so they don't sit in Fault).
// This is only the default for a new board: the setting is saved on the board and
// changed from the touchscreen's setup page or the serial console ("sense 3 off").
static const bool SENSE_ENABLED[NUM_CHANNELS] = { true, true, true, true, true, true, true, true };

// Sense-off jumper: a cap across GPIO21 and the G pin to its left (top row of
// the header, horizontal) turns sensing off on every channel, so each channel
// reports its commanded state. For a board with no sense wires fitted.
// Read once at power-up, like the unit ID.
static const int PIN_SENSE_OFF = 21;

// Input must be stable this long before a change is accepted.
static const uint32_t DEBOUNCE_MS = 30;

// If commanded and sensed state disagree for this long the channel changes state:
// on but not live = Fault (Error in PGN 127501), off but live = Bypass (On in
// PGN 127501, since the load is powered). Covers relay travel and debounce.
static const uint32_t MISMATCH_FAULT_MS = 500;

// ---------------------------------------------------------------------------
// Fault alarm
// ---------------------------------------------------------------------------

// Sounds this long when a circuit that's on has no power, unless the fault clears first
// (resetting it on the touchscreen switches the circuit off, which clears it).
static const uint32_t ALARM_MS = 30000;

// ---------------------------------------------------------------------------
// NMEA 2000 timing
// ---------------------------------------------------------------------------

// PGN 127501 is sent on every change, and at least this often.
static const uint32_t STATUS_INTERVAL_MS = 2000;

// ---------------------------------------------------------------------------
// Settings message between the touchscreen and the switch units
// ---------------------------------------------------------------------------
// PGN 61184 (proprietary, single frame). Bytes:
//   0-1  0x9FFE: manufacturer 2046 (none registered), industry 4 (marine)
//   2    type: 1 = set sensing, 2 = request settings, 0x81 = settings report
//   3    switch unit ID (bank instance)
//   4    sensing, bit 0 = channel 1 (set and report)
//   5    report only: bit 0 = sense-off jumper fitted, bits 1-7 = the fault alarm's change count
//   6-7  report only: the fault alarm's switch unit ID and channel. Channel 9 is the unit's own buzzer
// Type 3 = set the fault alarm: 4 = its switch unit ID, 5 = its channel.
// A unit sends a report to everyone at start-up, when its settings change,
// when asked and every 10 s. The same layout is in the touchscreen's src/unit_msg.h.
// The units agree on the fault alarm by its change count: each takes the newest it hears.
// It goes 1 to 127, then back to 1. 0 = never set.
//
// Fault report (type 0x82), sent by a unit when any channel's fault reason changes
// and every 2 s while any channel has one:
//   3    switch unit ID
//   4-7  reason per channel, 4 bits each: byte 4 low nibble = channel 1, high = 2, ...
// Reasons: 0 none, 1 blew while on (was live, went dead), 2 no output (never went
// live), 3 no supply (several went dead at once), 4 bypass (off but live),
// 5 relay board not answering.
static const uint32_t PGN_SETTINGS = 61184;
static const uint32_t SETTINGS_INTERVAL_MS = 10000;
static const uint16_t SETTINGS_PREFIX = 0x9FFE;
enum { SET_SENSING = 1, GET_SETTINGS = 2, SET_ALARM = 3, SETTINGS_REPORT = 0x81, FAULT_REPORT = 0x82 };
enum { FR_NONE = 0, FR_BLEW = 1, FR_NO_OUTPUT = 2, FR_NO_SUPPLY = 3, FR_BYPASS = 4, FR_RELAY_BOARD = 5 };
