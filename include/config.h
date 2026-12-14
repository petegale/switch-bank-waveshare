#pragma once
#include <stdint.h>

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
// Demo board: DIs not wired to the relay outputs, so sensing is off. Set back to true when wired.
static const bool SENSE_ENABLED[NUM_CHANNELS] = { false, false, false, false, false, false, false, false };

// Input must be stable this long before a change is accepted.
static const uint32_t DEBOUNCE_MS = 30;

// If commanded and sensed state disagree for this long the channel changes state:
// on but not live = Fault (Error in PGN 127501), off but live = Bypass (On in
// PGN 127501, since the load is powered). Covers relay travel and debounce.
static const uint32_t MISMATCH_FAULT_MS = 500;

// ---------------------------------------------------------------------------
// NMEA 2000 timing
// ---------------------------------------------------------------------------

// PGN 127501 is sent on every change, and at least this often.
static const uint32_t STATUS_INTERVAL_MS = 2000;
