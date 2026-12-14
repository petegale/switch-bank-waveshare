#pragma once
#include <stdint.h>

// Relays (via the TCA9554) and the digital inputs that sense them.
// Channels are 0-based here; NMEA 2000 calls them 1..8.

enum IoStart {
    IO_POWER_UP,   // expander was just powered: all relays set off
    IO_KEPT,       // only the ESP32 restarted: relays left as they were
    IO_FAIL,       // expander doesn't answer
};
IoStart io_begin();
void io_set_relay(int ch, bool on);
bool io_relay(int ch);                // commanded state
uint8_t io_relay_bits();              // all 8, bit 0 = relay 1
void io_poll();                       // debounce the inputs; call often
bool io_sensed(int ch);               // debounced input state
bool io_raw(int ch);                  // raw GPIO level, for checking polarity

bool io_expander_ok();                // does the TCA9554 answer on I2C?
uint8_t io_read_unit_id();            // from the header jumpers; call once at start-up
bool io_read_sense_off();             // sense-off jumper fitted? call once at start-up
