# NMEA 2000 switch unit

[![Build and test](https://github.com/petegale/switch-bank-waveshare/actions/workflows/check.yml/badge.svg)](https://github.com/petegale/switch-bank-waveshare/actions/workflows/check.yml)

Firmware for the Waveshare ESP32-S3-ETH-8DI-8RO-C (the CAN version) that makes the board an NMEA 2000 digital switching bank.
It has 8 relays, and each relay's output is sensed by one digital input.
It's switched from the [touchscreen switch panel](https://github.com/petegale/switch-controller), or from any chart plotter that supports NMEA 2000 digital switching.

- **Switch unit ID 1–8**, set by jumpers on the internal header (see below), or any ID from 0 to 252 saved from the serial console. The ID is the switch bank instance, and the 8 relays are its channels 1–8.
- **Buzzer:** channel 9 is the board's buzzer, switched like any other. It beeps while it's on, and is off after a restart.
- **Fault alarm:** sounds for 30 seconds when a circuit is on but has no power, unless the fault is reset sooner. It's the buzzer, or a relay on any switch unit with a siren wired to it, chosen on the touchscreen's setup page. The units do this themselves, so it works with the touchscreen off.
- **Power-up:** all relays off, then the last saved state is restored. A siren used as the fault alarm stays off. If only the ESP32 restarts (a crash or flashing) the relays stay exactly as they were.
- **Control:** PGN 127502 (Switch Bank Control) and PGN 126208 Command Group Function for PGN 127501, which is what most MFDs send.
- **Status:** PGN 127501 (Binary Switch Bank Status), sent on every change and every 2 s, and when another device requests it.
- **No late switching:** a message nobody acknowledges within 2 s, such as with the network cable unplugged, is dropped, not sent later.
- **Settings:** the fault alarm's channel, set from the touchscreen over NMEA 2000 (PGN 61184, proprietary).
- **Fault reasons:** why each circuit has faulted, sent to the touchscreen in the same PGN.
- **Device:** class 30 (Electrical Distribution), function 140 (Load Controller). The claimed bus address is saved across restarts.

## Download and flash
Firmware, ready to flash: [switch-unit.bin](https://github.com/petegale/switch-bank-waveshare/releases/latest/download/switch-unit.bin) (version 0.6.0). What's only been tested on a computer so far is listed under [Not done yet](#not-done-yet).

All versions are on the [releases page](https://github.com/petegale/switch-bank-waveshare/releases).

No software to install: use Chrome or Edge on a computer.
1. Download the file for your board (above).
2. Plug the board into the computer with a USB-C cable.
3. Open the [ESP flasher](https://espressif.github.io/esptool-js/), click **Connect** and pick the board's port. It's usually called "USB JTAG/serial debug unit".
4. Set **Flash Address** to `0x0`, choose the downloaded file and click **Program**. It takes a minute or two.
5. When it finishes, press the board's RESET button, or unplug it and plug it back in.

If Connect doesn't find the board, hold BOOT, press and release RESET, let go of BOOT and try again.

Flashing resets the settings saved on the board: the unit ID override and the fault alarm's channel. A touchscreen (0.6.0 or newer) gives back the alarm's channel by itself, but set the ID again if you'd changed it. The relays stay as they were, and the unit saves them again straight after flashing, so the next power cycle restores them.

### Build it yourself
Open this folder in VS Code with the pioarduino extension, then Build and Upload. This keeps the saved settings.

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

If the relay board itself stops answering, at start-up or later, every relay channel is sent as unavailable until it's back. One or two missed answers are ignored.

Fault and Bypass only show once the mismatch has lasted 500 ms.

### Every circuit in use is sensed
There's no setting to turn sensing off for a channel. A circuit that couldn't show a fault would look the same as the ones that can, and people would trust it. A spare channel needs nothing: it's off with a dead input, so it reads Off.

The unit and the touchscreen exchange the fault alarm's channel and fault reasons in a proprietary NMEA 2000 message (PGN 61184), described in `include/config.h`.

### Sense-off jumper: bench use only
A board on the bench has no sense wires. To turn sensing off on all 8 channels, fit a jumper cap across the top row of the header, between GPIO21 and the G pin to its left. Every channel then reports its commanded state, so no fault can show, and the touchscreen has an alert saying so. Never leave it fitted on the boat. Fit or remove it with the power off, or restart the board afterwards. `status` in the serial console says when it's fitted.

## Wiring
![Wiring of one switch unit and its 16-way fuse box: the top-row fuses feed each relay, each relay output runs to the bottom-row screw in its column, and the load and sense wires leave from there](docs/wiring.svg)

Terminals are drawn where they sit on the case. `docs/wiring.html` is the same diagram with notes, for viewing in a browser.

- **Fuse box:** one 16-way dual-bus blade box per unit (Switch Electronics, "16 Way Dual Battery Standard Blade Fuse Box + Negative Busbar 100A"). Two rows of 8, a screw on every output and a negative busbar in the middle. Its two + buses each feed four columns, so link both studs to the +12V feed.
- **Top row, load fuses:** each fuse feeds its relay's COM terminal. The relays are rated 10 A at 30 V DC, so no fuse above 10 A, and size each fuse to its cable as well.
- **Bottom row, junction and bypass:** each relay's NO runs on one wire to the bottom-row screw in its column, and the load wire and sense wire leave from the same screw, so each relay terminal takes one wire.
  The bottom row's fuse holders are normally empty. They are the bypass, described below.
- **Negative busbar:** load negatives, the unit's input COM and the 40 A relay's terminal 85 all return here.
- **Sense:** DIn is wired to channel n's bottom-row screw. Crimp the thin sense wire into the load wire's ring and run it back with the NO wire. Connect the DI block's COM terminal to the negative busbar and leave DGND unconnected. The inputs accept 5–36 V.
  The sense wire must be able to carry its circuit's full fuse current. If it can't, fit a 1 A inline fuse at the end where it joins the circuit. If that fuse blows, the circuit shows as Fault while it's on, so it can't go unnoticed.
- **Heavy loads:** a channel can drive the coil of a 40 A automotive relay, as CH8 does in the diagram. Use the MAH-S-112-C-1R for all of them. The resistor built in across its coil protects the board relay's contacts, and it works either way round. Don't swap in one with a diode: fitted the wrong way round, it blows the coil's fuse.
  Terminal 86 goes to the channel, 85 to negative and 87 to the load. Leave 87a empty. Terminal 30 gets its own fuse straight from +12 V, sized for the circuit (30 A for an autopilot or 20 A for sockets, say) and no bigger than the cable's rating or the relay's 40 A.
  Sense terminal 87, so a blown main or coil fuse, or a failed relay, shows as Fault. That sense wire is on a bigger fuse than the others, so give it its own 1 A fuse, close to 87.
  To find which part failed, switch the circuit off and on and listen to the automotive relay. If it clicks, check the main fuse, then the relay and its connections. If it doesn't, check the coil's fuse and wiring, then swap in a spare relay.
- **Two-wire masthead light:** two ordinary channels and two of the same relays, [below](#two-wire-masthead-light).
- **NMEA 2000:** wire a drop cable to the CAN terminals: white to H, blue to L and black to the ground terminal beside them, as the port is isolated from the unit's own supply. Insulate the ends of the red wire and the bare screen. The unit has its own 12 V, so red must not join it.
  Units close together can share one drop cable and T-piece, wired in parallel. Keep the cable and the wires to the furthest unit under 6 m in total.
  Take the 120R jumper off every board, unless it's at the end of the backbone in place of a terminator. To check, turn the network off and measure between white and blue: about 60 Ω is right.

### Automotive relays: one row, all the same
Mount the relays in a row of holders and label each holder with its job. Every relay is a MAH-S-112-C-1R, so any spare fits any holder.

| Holder | Job |
|---|---|
| 1. Autopilot | on and off |
| 2. Sockets | on and off |
| 3. Masthead red wire | swaps + and − |
| 4. Masthead black wire | swaps + and − |

### Two-wire masthead light
The NASA Supernova Combi has two wires up the mast. Red + and black − lights the tricolour, and the other way round lights the anchor light. Two relays do the swapping.

Tricolour and Anchor are two ordinary channels, each with a 1 A fuse. "Screw" is the channel's bottom-row screw on the fuse box. They're at the bottom of [the diagram](docs/wiring.svg), which uses CH2 (Tri) and CH4 (Anchor).

| Pin | 3. Masthead red wire | 4. Masthead black wire |
|---|---|---|
| 86 | Tricolour screw | Tricolour screw |
| 85 | Negative | Negative |
| 30 | Red mast wire | Black mast wire |
| 87 | Tricolour screw | Negative |
| 87a | Negative | Anchor screw |

- **Tricolour on:** both relays pull in. **Anchor on:** neither does. With both on, only the tricolour lights.
- **Sense:** the tricolour's sense wire goes on the red mast wire, so it catches a failed red wire relay too. The anchor's goes on its screw, as usual. The 1 A fuses protect both.
- **On the touchscreen's setup page,** set each to switch the other off when it comes on.
- **Bypass:** both work as usual, one at a time, as long as the relays do.
- **Look up after switching on.** The screen shows that a circuit has power, not that the light is lit, and it can't tell if the black wire relay has failed.
- **Before connecting the mast,** check with a meter on the two mast wires that + and − swap between Tricolour and Anchor. This wiring hasn't been tried on a boat yet.

### Bypass fuses: the safety fallback
Every circuit can be powered without the switch unit, by moving one fuse.
This is a critical safety feature. The relay board, its power supply, the touchscreen and the NMEA 2000 bus can all fail, and nav lights, VHF, instruments or a bilge pump must still be switchable when they do.
The bypass needs no electronics, no tools and no rewiring.

How it works, for channel n:

```
Normal:    +12V ── top fuse An ── relay COM ─ relay ─ NO ── bottom screw Bn ── load
Bypassed:  +12V ── bottom fuse Bn ──────────────────────── bottom screw Bn ── load
                   (top fuse An removed, so the relay is out of the circuit)
```

The bottom-row holder in each column feeds the same screw the relay's output goes to.
Moving the fuse from An down to Bn feeds the load straight from the +12V bus.

**To bypass a circuit:** pull fuse An and push it into Bn, the slot directly below.
**To put it back:** move the fuse back up from Bn to An.
**To turn a bypassed circuit off:** pull its fuse. Nothing else switches it.

Rules:
- **Never fit both An and Bn.** With both in, the circuit has two fuses in parallel, so twice the current can flow before either blows and the cable is no longer protected. Always move the fuse; don't add a second one.
- **Use the same fuse rating in Bn as in An.** The fuse protects the cable, and that doesn't change when the relay is bypassed.
- **A relay stuck on** (welded contacts) can't be switched off from the screen. Pull fuse An to turn the circuit off.
- **A channel with an automotive relay (CH8 in the diagram)** is different: B8 only powers that relay's coil, so bypassing it doesn't help if the relay itself fails. Carry a spare relay for that circuit.

What the screen shows: a bypassed circuit's sense input still sees the load powered, so it stays green with BYPASS on it, and tapping it doesn't turn it off.
This is the Bypass state in the table above.

When commissioning, try the bypass on every essential circuit, and label the fuse box lid with which column is which circuit.

A board without sense wires, such as a bench demo, needs the sense-off jumper fitted.

On the bench, type `status` in the serial monitor.
It shows each input's raw GPIO level next to the relay state.
If an input reads ON when its relay is off (and the reverse), set `DI_ACTIVE_LOW` in `include/config.h` to `false`.

## Serial console (115200)
- `3 on`, `3 off`, `3 toggle`
- `9 on` sounds the buzzer
- `all off`: the relays
- `status`, or `s`: also shows which channel is the fault alarm
- `id 12` saves a unit ID override, `id auto` clears it, `id` shows it

## Board pins (Waveshare wiki)
| Function | GPIO |
|---|---|
| CAN TX / RX | 17 / 18 |
| DI1–DI8 | 4–11 |
| Relay expander TCA9554 (0x20), SDA / SCL | 42 / 41 |
| Buzzer | 46 |
| RGB LED | 38: see below |

The LED:
| Colour | Meaning |
|---|---|
| Green | working, with other devices on the network |
| Red | not on the network: the cable is unplugged, nothing else is on it, or a wiring fault |
| Amber | the relay board isn't answering |
| Purple | another switch unit has the same ID |

`status` in the serial console says which in words.

## Tests
The [touchscreen's project](https://github.com/petegale/switch-controller) has tests that run this firmware and the touchscreen's together on a computer: `test/run.sh` there. GitHub builds this firmware and runs those tests every time something is pushed to `main`.

## Releasing
To release a version, set `FW_VERSION` in `include/config.h`, write `release-notes/<version>.md`, update the version under [Download and flash](#download-and-flash) and push. Then on GitHub, open **Actions**, **Release**, **Run workflow** and type the version. It builds and tests everything before publishing.

## Not done yet
- The unit ID can't be set over the bus.
- On a boat, one lighting circuit has been switched, sensed and bypassed, and the alarm has sounded for a real fault. That was from the serial console: it hasn't been on a boat's NMEA 2000 network yet, or used with a chart plotter. It works with the touchscreens on the bench.
- These run on a board, but have only been tested on a computer: the fault alarm with a siren or more than one unit, reporting a relay board that stops answering while running, dropping messages nobody acknowledges, telling plotters when a relay couldn't be switched, the new LED colours, warning of another unit with the same ID, and claiming the network address again after a break.

Known problems are in the [issues](https://github.com/petegale/switch-bank-waveshare/issues).

## Files
- `include/config.h`: unit ID jumper pins, board pins, input polarity, timings
- `src/main.cpp`: NMEA 2000 set-up, the switch PGNs, the settings message, the buzzer, the fault alarm and the serial console
- `src/io.cpp`: relays (TCA9554), input debouncing and reading the ID and sense-off jumpers
- `src/n2k_twai.cpp`: NMEA 2000 library glue for the ESP32-S3's CAN controller
