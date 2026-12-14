# NMEA 2000 switch unit

Firmware for the Waveshare ESP32-S3-ETH-8DI-8RO-C (the CAN version) that makes the board an NMEA 2000 digital switching bank.
It has 8 relays, and each relay's output is sensed by one digital input.
It's switched from the [touchscreen switch panel](https://github.com/petegale/switch-controller), or from any chart plotter that supports NMEA 2000 digital switching.

- **Switch unit ID 1–8**, set by jumpers on the internal header (see below), or any ID from 0 to 252 saved from the serial console. The ID is the switch bank instance, and the 8 relays are its channels 1–8.
- **Power-up:** all relays off, then the last saved state is restored. If only the ESP32 restarts (a crash or flashing) the relays stay exactly as they were.
- **Control:** PGN 127502 (Switch Bank Control) and PGN 126208 Command Group Function for PGN 127501, which is what most MFDs send.
- **Status:** PGN 127501 (Binary Switch Bank Status), sent on every change and every 2 s, and when another device requests it.
- **Settings:** sensing per channel, set from the touchscreen over NMEA 2000 (PGN 61184, proprietary) or from the serial console.
- **Device:** class 30 (Electrical Distribution), function 140 (Load Controller). The claimed bus address is saved across restarts.

## Download and flash
Firmware, ready to flash (version 0.2.0): [switch-unit.bin](https://github.com/petegale/switch-bank-waveshare/releases/latest/download/switch-unit.bin) (all versions are on the [releases page](https://github.com/petegale/switch-bank-waveshare/releases)).

No software to install: use Chrome or Edge on a computer.
1. Download the file for your board (above).
2. Plug the board into the computer with a USB-C cable.
3. Open the [ESP flasher](https://espressif.github.io/esptool-js/), click **Connect** and pick the board's port. It's usually called "USB JTAG/serial debug unit".
4. Set **Flash Address** to `0x0`, choose the downloaded file and click **Program**. It takes a minute or two.
5. When it finishes, press the board's RESET button, or unplug it and plug it back in.

If Connect doesn't find the board, hold BOOT, press and release RESET, let go of BOOT and try again.

Flashing resets the settings saved on the board: the unit ID override, sensing per channel and the saved relay states. The relays come up off. Set the ID and sensing again afterwards if you'd changed them.

To build it yourself, open this folder in VS Code with the pioarduino extension, then Build and Upload.

## Setting the switch unit ID
The ID is read from the last three columns of the 2×14 header, once at power-up.
Change the jumpers with the power off, or restart the board after changing them.

```
                                                         sense off
                                                         ┌────┐
top row     5V   5V   G    G    3V3  G    SCL  SDA  3V3  G    21   45   47   48
bottom row  Vbus G    DP   DN   3V3  G    Tx   Rx   3V3  G    0    1    2    3
                                                                   +1   +2   +4
```

A jumper cap across a column (45–1, 47–2 or 48–3) adds that column's value to 1.
A wire from GPIO1, 2 or 3 to any G pin works the same way.

| Jumpers | Unit |
|---|---|
| none | 1 |
| 45–1 | 2 |
| 47–2 | 3 |
| 45–1 + 47–2 | 4 |
| 48–3 | 5 |
| 45–1 + 48–3 | 6 |
| 47–2 + 48–3 | 7 |
| all three | 8 |

- To override the jumpers type `id 12` in the serial console. It is saved and takes effect at once. `id auto` goes back to the jumpers.
- The NMEA 2000 device instance and installation description ("Switch unit N") follow the ID, so the units can be told apart in an MFD's device list.
- The [G 21] pair is the sense-off jumper, described below. It goes across the top row, not down a column.
- Don't put a jumper on the 21–0 column. GPIO0 is the BOOT pin, and pulling it low at reset stops the board from starting.
- Leave the TF card slot empty, because GPIO45, 47 and 48 are also its data lines.
- The header labels come from Waveshare's photo, which shows the PoE board. Check that the print on your board matches. The serial console shows the unit ID at start-up.

## The reported state comes from the inputs
Each channel reports what its digital input reads on the relay output, not what was commanded.

| Relay | Output live | State | Sent on NMEA 2000 |
|---|---|---|---|
| On | Yes | On | On |
| Off | No | Off | Off |
| On | No | Fault: fuse blown, no supply or relay failed | Error |
| Off | Yes | Bypass: the load is fed from elsewhere | On |

Fault and Bypass only show once the mismatch has lasted 500 ms.
A spare channel with nothing wired to its input would sit in Fault, so turn its sensing off. It then reports its commanded state.

### Sensing on or off per channel
Sensing is set for each channel and saved on the board, so it survives restarts and reflashing. Change it from:
- the touchscreen's setup page (gear, then Set up circuits): the Sensed column for each channel
- the serial console: `sense 3 off`, `sense all on`, or `sense` to show it

`SENSE_ENABLED` in `include/config.h` is only the setting a new board starts with.
The unit and the touchscreen exchange this setting in a proprietary NMEA 2000 message (PGN 61184), described in `include/config.h`.

### Sense-off jumper
To turn sensing off on all 8 channels at once, whatever the saved setting, fit a jumper cap across the top row of the header, between GPIO21 and the G pin to its left. Every channel then reports its commanded state, as on a board with no sense wires fitted. Fit or remove it with the power off, or restart the board afterwards. `status` in the serial console says when it's fitted.

## Wiring
![Wiring of one switch unit and its 16-way fuse box: the top-row fuses feed each relay, each relay output runs to the bottom-row screw in its column, and the load and sense wires leave from there](docs/wiring.svg)

Terminals are drawn where they sit on the case. `docs/wiring.html` is the same diagram with notes, for viewing in a browser.

- **Fuse box:** one 16-way dual-bus blade box per unit (Switch Electronics, "16 Way Dual Battery Standard Blade Fuse Box + Negative Busbar 100A"). Two rows of 8, a screw on every output and a negative busbar in the middle. Its two + buses each feed four columns, so link both studs to the +12V feed.
- **Top row, load fuses:** each fuse feeds its relay's COM terminal. The relays are rated 10 A at 30 V DC, so no fuse above 10 A, and size each fuse to its cable as well.
- **Bottom row, junction and bypass:** each relay's NO runs on one wire to the bottom-row screw in its column, and the load wire and sense wire leave from the same screw, so each relay terminal takes one wire.
  The bottom row is normally empty. To bypass a relay, move its fuse down one row. Never fit both: two fuses in parallel no longer protect the cable.
- **Negative busbar:** load negatives, the unit's input COM and the 25 A relay's terminal 85 all return here.
- **Sense:** DIn is wired to channel n's bottom-row screw. Crimp the thin sense wire into the load wire's ring and run it back with the NO wire. Connect the DI block's COM terminal to the negative busbar and leave DGND unconnected. The inputs accept 5–36 V.
- **Heavy loads:** a channel can drive the coil of a 25 A automotive relay (CH8 in the diagram). Terminal 30 gets its own 25 A fuse straight from +12 V. Use a relay with a built-in diode, or fit one across 85–86 with the band to 86, to protect the board relay's contacts. Sense terminal 87, so a failed 25 A relay shows as Fault.
- **CAN:** connect CANH and CANL to the backbone through a drop cable. Fit the board's 120R jumper only if it is at the end of the backbone.

A board without sense wires, such as a bench demo, needs the sense-off jumper fitted.

On the bench, type `status` in the serial monitor.
It shows each input's raw GPIO level next to the relay state.
If an input reads ON when its relay is off (and the reverse), set `DI_ACTIVE_LOW` in `include/config.h` to `false`.

## Serial console (115200)
- `3 on`, `3 off`, `3 toggle`
- `all off`
- `status`, or `s`
- `id 12` saves a unit ID override, `id auto` clears it, `id` shows it
- `sense 3 off`, `sense all on` change sensing, `sense` shows it

## Board pins (Waveshare wiki)
| Function | GPIO |
|---|---|
| CAN TX / RX | 17 / 18 |
| DI1–DI8 | 4–11 |
| Relay expander TCA9554 (0x20), SDA / SCL | 42 / 41 |
| RGB LED | 38: dim green while CAN runs, red when the bus is down |

## Not done yet
- The unit ID can't be set over the bus.
- The firmware hasn't been tested on a live NMEA 2000 bus yet.
- Saved sensing and the settings message (PGN 61184) build but haven't been flashed to a board yet. The bench board still runs the version with only the sense-off jumper.

## Files
- `include/config.h`: unit ID jumper pins, board pins, input polarity, timings
- `src/main.cpp`: NMEA 2000 set-up, the switch PGNs, the settings message, saved sensing and the serial console
- `src/io.cpp`: relays (TCA9554), input debouncing and reading the ID and sense-off jumpers
- `src/n2k_twai.cpp`: NMEA 2000 library glue for the ESP32-S3's CAN controller
