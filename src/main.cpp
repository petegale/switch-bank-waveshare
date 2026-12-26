// NMEA 2000 digital switch unit on a Waveshare ESP32-S3-ETH-8DI-8RO-C.
//
//  - Relays 1..8 are channels 1..8 of one switch bank, and the buzzer is channel 9. The bank instance is the
//    switch unit ID, set by header jumpers (see config.h) unless a saved
//    override is set from the serial console.
//  - All relays are off at power-up, then the last saved state is restored.
//    If only the ESP32 restarts (crash, watchdog, flashing), the relays are
//    left exactly as they were.
//  - Controlled by PGN 127502 (Switch Bank Control) and by PGN 126208
//    Command Group Function targeting PGN 127501 (what most MFDs send).
//  - Reports PGN 127501 (Binary Switch Bank Status) on change and every
//    STATUS_INTERVAL_MS. The reported state is what the digital inputs sense
//    on the relay outputs. Commanded on but not live for MISMATCH_FAULT_MS:
//    Error. Commanded off but live: Bypass, reported as On (the load is powered).
//  - Sensing per channel is saved on the board, set from the touchscreen (PGN
//    61184, see config.h) or the serial console. The sense-off jumper overrides it.
//  - Serial console at 115200: "3 on", "all off", "status", "id 4", "id auto",
//    "sense", "sense 3 off", "sense all on".

#include <Arduino.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <N2kMessages.h>
#include <N2kGroupFunction.h>
#include "config.h"
#include "io.h"
#include "n2k_twai.h"

static tNMEA2000_twai NMEA2000(PIN_CAN_TX, PIN_CAN_RX);
static Preferences prefs;
static uint8_t bankInstance = SWITCH_UNIT_ID_BASE;   // set in setup()
static uint8_t jumperId = SWITCH_UNIT_ID_BASE;
static bool senseOffJumper = false;   // set in setup()

static uint8_t senseMask = 0;          // saved; bit 0 = channel 1
static uint32_t settingsSentAt = 0;
static bool sendSettingsNow = true;    // report the settings at start-up

// The fault alarm, saved: this unit's own buzzer, or a relay on any unit (a siren, say)
static const uint8_t OWN_UNIT = 0xFF;
static uint8_t alarmUnit = OWN_UNIT, alarmCh = BUZZER + 1;   // the channel counted from 1
static uint8_t alarmCount = 0;   // goes up with each change, so units can tell which choice is newest
static bool alarmIsBuzzer() { return alarmCh == BUZZER + 1; }
static bool alarmIsHere() { return !alarmIsBuzzer() && alarmUnit == bankInstance; }   // a relay on this unit

static bool sensing(int ch) { return ((senseMask >> ch) & 1) && !senseOffJumper; }
static const uint8_t NO_OVERRIDE = 0xFF;

// Relay state is saved this long after the last change, to spare the flash.
static const uint32_t SAVE_DELAY_MS = 2000;
static uint32_t relaysChangedAt = 0;   // 0 = saved

static const unsigned long TransmitMessages[] = { 127501L, PGN_SETTINGS, 0 };
static const unsigned long ReceiveMessages[]  = { 127501L, 127502L, PGN_SETTINGS, 0 };

// A time to measure from later, where 0 means "not set". Never in the future: a stamp even
// 1 ms ahead makes "how long ago" come out as 49 days.
static uint32_t stamp(uint32_t t) { return t ? t : 0xFFFFFFFF; }

static uint32_t mismatchSince[NUM_CHANNELS];   // 0 = command and sense agree
static bool liveSinceOn[NUM_CHANNELS];   // output has been live since the relay was last switched on
static tN2kBinaryStatus lastSent = 0;
static uint32_t lastSentAt = 0;
static bool sendNow = true;

// ---------------------------------------------------------------------------
// Switching and status
// ---------------------------------------------------------------------------

static bool buzzing = false;

// False if the relay board didn't take it
static bool setChannel(int ch, bool on, const char *source) {
    if (ch == BUZZER) {
        if (on != buzzing) Serial.printf("Buzzer %s (%s)\n", on ? "ON" : "OFF", source);
        buzzing = on;
        return true;
    }
    if (ch < 0 || ch >= NUM_CHANNELS) return false;
    if (io_relay(ch) == on) return io_ready();   // while the board isn't answering, nobody knows
    if (!io_set_relay(ch, on)) return false;   // reason already printed; status still shows the old state
    if (on) liveSinceOn[ch] = false;
    Serial.printf("Relay %d %s (%s)\n", ch + 1, on ? "ON" : "OFF", source);
    relaysChangedAt = stamp(millis());
    return true;
}

// Beep, beep, beep while it's on
static void updateBuzzer() {
    static bool sounding = false;
    static uint32_t changedAt = 0;
    bool want = buzzing && (!sounding ? millis() - changedAt >= BEEP_MS : millis() - changedAt < BEEP_MS);
    if (want == sounding) return;
    sounding = want;
    changedAt = millis();
    ledcWrite(PIN_BUZZER, sounding ? 512 : 0);   // half of 10 bits: loudest
}

static void saveRelaysWhenQuiet() {
    if (relaysChangedAt && millis() - relaysChangedAt >= SAVE_DELAY_MS) {
        relaysChangedAt = 0;
        uint8_t bits = io_relay_bits();
        if (alarmIsHere()) bits &= ~(1 << (alarmCh - 1));   // never comes back on after a power cut
        if (prefs.getUChar("relays", 0) != bits) prefs.putUChar("relays", bits);
    }
}

enum ChState { CH_OFF, CH_ON, CH_FAULT, CH_BYPASS };
static const char *STATE_NAMES[] = { "OFF", "ON", "FAULT", "BYPASS" };

static ChState lastState[NUM_CHANNELS];   // held while command and sense briefly disagree
static uint8_t faultReason[NUM_CHANNELS];   // FR_*, for the touchscreen's detail card

static ChState channelState(int ch) {
    bool cmd = io_relay(ch);
    ChState s;
    if (!io_ready()) {
        s = CH_FAULT;   // relay board not answering: the relays' state isn't known
    } else if (!sensing(ch)) {
        s = cmd ? CH_ON : CH_OFF;
    } else {
        bool live = io_sensed(ch);
        bool settled = mismatchSince[ch] != 0 && millis() - mismatchSince[ch] >= MISMATCH_FAULT_MS;
        if (cmd == live)  s = live ? CH_ON : CH_OFF;
        else if (settled) s = cmd ? CH_FAULT : CH_BYPASS;   // fuse blown / no supply / relay failed, or fed from elsewhere
        else              s = lastState[ch];   // relay still moving, or a flicker on the sense wire: no change yet
    }
    lastState[ch] = s;
    return s;
}

static tN2kOnOff channelStatus(int ch) {
    switch (channelState(ch)) {
        case CH_FAULT:  return N2kOnOff_Error;
        case CH_ON:
        case CH_BYPASS: return N2kOnOff_On;
        default:        return N2kOnOff_Off;
    }
}

static uint8_t loggedMismatch = 0;
static bool prevSensed[NUM_CHANNELS];
static uint32_t dropAt[NUM_CHANNELS];    // when the output last went dead while switched on

static const char *REASON_NAMES[] = { "", "blew while on", "no output", "no supply", "bypass", "relay board" };

// Why a channel just became Fault or Bypass
static uint8_t workOutReason(int i, uint32_t now) {
    if (!io_relay(i)) return FR_BYPASS;
    if (!liveSinceOn[i]) return FR_NO_OUTPUT;   // fuse missing or blown, relay not closing, sense wire off
    // Went dead while on. If another switched-on channel went dead at the same moment,
    // the supply to the fuse block was lost; mark both.
    bool together = false;
    for (int j = 0; j < NUM_CHANNELS; j++) {
        if (j == i || !io_relay(j) || !dropAt[j]) continue;
        uint32_t d = dropAt[i] > dropAt[j] ? dropAt[i] - dropAt[j] : dropAt[j] - dropAt[i];
        if (d <= 300) {
            together = true;
            if (faultReason[j] == FR_BLEW) faultReason[j] = FR_NO_SUPPLY;
        }
    }
    return together ? FR_NO_SUPPLY : FR_BLEW;
}

static void trackMismatch() {
    uint32_t now = millis();
    for (int i = 0; i < NUM_CHANNELS; i++) {
        bool sensedNow = io_sensed(i);
        if (io_relay(i) && sensedNow) liveSinceOn[i] = true;
        if (io_relay(i) && prevSensed[i] && !sensedNow) dropAt[i] = stamp(now);
        if (!io_relay(i)) dropAt[i] = 0;
        prevSensed[i] = sensedNow;
        if (!io_ready()) { faultReason[i] = FR_RELAY_BOARD; continue; }
        if (faultReason[i] == FR_RELAY_BOARD) {   // answering again: work the channel out afresh
            faultReason[i] = FR_NONE;
            mismatchSince[i] = 0;
            loggedMismatch &= ~(1 << i);
        }

        bool agree = !sensing(i) || io_sensed(i) == io_relay(i);
        if (agree) {
            if (mismatchSince[i] && now - mismatchSince[i] >= MISMATCH_FAULT_MS) {
                Serial.printf("Channel %d: back to normal\n", i + 1);
            }
            mismatchSince[i] = 0;
            faultReason[i] = FR_NONE;
        } else if (mismatchSince[i] == 0) {
            mismatchSince[i] = stamp(now);
        } else if (now - mismatchSince[i] >= MISMATCH_FAULT_MS && !(loggedMismatch & (1 << i))) {
            loggedMismatch |= 1 << i;
            faultReason[i] = workOutReason(i, now);
            if (io_relay(i)) Serial.printf("Channel %d: FAULT (%s), relay on but output not live\n", i + 1, REASON_NAMES[faultReason[i]]);
            else             Serial.printf("Channel %d: BYPASS, relay off but output live\n", i + 1);
        }
        if (mismatchSince[i] == 0) loggedMismatch &= ~(1 << i);
    }
}

static tN2kBinaryStatus bankStatus() {
    tN2kBinaryStatus s;
    N2kResetBinaryStatus(s);   // channels 10..28: unavailable
    N2kSetStatusBinaryOnStatus(s, buzzing ? N2kOnOff_On : N2kOnOff_Off, BUZZER + 1);
    // Relay board not answering: the relays' state isn't known, so they stay unavailable
    // (the touchscreen would run its rules on a made-up state). The fault report says why.
    if (!io_ready()) return s;
    for (int i = 0; i < NUM_CHANNELS; i++) {
        N2kSetStatusBinaryOnStatus(s, channelStatus(i), i + 1);
    }
    return s;
}

// False if it couldn't go out, such as in the first half second while the unit claims its
// address. Then it isn't marked as sent, and the next loop tries again.
static bool sendStatus(tN2kBinaryStatus s) {
    tN2kMsg msg;
    SetN2kPGN127501(msg, bankInstance, s);
    if (!NMEA2000.SendMsg(msg)) return false;
    lastSent = s;
    lastSentAt = millis();
    return true;
}

static void updateStatus() {
    tN2kBinaryStatus s = bankStatus();
    if (sendNow || s != lastSent || millis() - lastSentAt >= STATUS_INTERVAL_MS) {
        if (sendStatus(s)) sendNow = false;
    }
}

// ---------------------------------------------------------------------------
// PGN 127502 Switch Bank Control
// ---------------------------------------------------------------------------

static void sendSettings() {
    tN2kMsg msg;
    msg.SetPGN(PGN_SETTINGS);
    msg.Priority = 6;
    msg.Destination = 0xFF;
    msg.Add2ByteUInt(SETTINGS_PREFIX);
    msg.AddByte(SETTINGS_REPORT);
    msg.AddByte(bankInstance);
    msg.AddByte(senseMask);
    msg.AddByte((senseOffJumper ? 1 : 0) | alarmCount << 1);
    msg.AddByte(alarmUnit);
    msg.AddByte(alarmCh);
    if (!NMEA2000.SendMsg(msg)) return;   // the next loop tries again
    sendSettingsNow = false;
    settingsSentAt = millis();
}

static void sendFaults() {
    static uint8_t lastSentReasons[NUM_CHANNELS];
    static uint32_t lastFaultSentAt = 0;
    bool changed = memcmp(lastSentReasons, faultReason, sizeof(faultReason)) != 0;
    bool any = false;
    for (int i = 0; i < NUM_CHANNELS; i++) any |= faultReason[i] != FR_NONE;
    if (!changed && !(any && millis() - lastFaultSentAt >= STATUS_INTERVAL_MS)) return;
    if (!NMEA2000.busOk()) return;
    tN2kMsg msg;
    msg.SetPGN(PGN_SETTINGS);
    msg.Priority = 6;
    msg.Destination = 0xFF;
    msg.Add2ByteUInt(SETTINGS_PREFIX);
    msg.AddByte(FAULT_REPORT);
    msg.AddByte(bankInstance);
    for (int i = 0; i < NUM_CHANNELS; i += 2) msg.AddByte((faultReason[i] & 0x0F) | (faultReason[i + 1] << 4));
    if (!NMEA2000.SendMsg(msg)) return;
    memcpy(lastSentReasons, faultReason, sizeof(faultReason));
    lastFaultSentAt = millis();
}

static void setSenseMask(uint8_t mask, const char *why) {
    if (mask == senseMask) { sendSettingsNow = true; return; }
    senseMask = mask;
    prefs.putUChar("sense", mask);
    Serial.printf("Sensing now %02X (%s)%s\n", mask, why,
                  senseOffJumper ? ", but the sense-off jumper is fitted" : "");
    sendSettingsNow = true;
    sendNow = true;
}

// ---------------------------------------------------------------------------
// Fault alarm
// ---------------------------------------------------------------------------
// Each unit sounds its own buzzer for its own faults. With a relay as the alarm, the unit that
// has it listens to every unit's fault reports and sounds it for all of them. The others stay
// quiet, unless that unit isn't on the network: then they use their buzzers.

struct OtherUnit { bool used; uint8_t id, dead; uint32_t at; };   // dead: channels that are on with no power
static OtherUnit others[16];
static uint8_t ownDead = 0;
static int alarmOut = -1;               // the channel sounding, from 0; -1 = quiet
static uint32_t alarmSince = 0;
static uint32_t alarmUnitHeardAt = 0;   // 0 = never
static const uint32_t UNIT_LOST_MS = 10000;
static uint32_t startedAt = 0;
static bool heardAll = false;           // running long enough to have heard every unit

// On, but with no power: whether it went dead or never came on
static bool isDead(uint8_t reason) { return reason == FR_BLEW || reason == FR_NO_SUPPLY || reason == FR_NO_OUTPUT; }

static void stopAlarm() {
    int ch = alarmOut;
    alarmOut = -1;
    if (ch >= 0) setChannel(ch, false, "alarm over");
}

static void startAlarm(int ch) {
    alarmSince = millis();
    if (alarmOut >= 0) return;   // already sounding: 30 seconds more
    if (!setChannel(ch, true, "fault alarm")) setChannel(ch = BUZZER, true, "fault alarm, relay not answering");
    alarmOut = ch;
}

static void setAlarm(uint8_t unit, uint8_t ch, uint8_t count) {
    sendSettingsNow = true;
    alarmCount = count;
    prefs.putUChar("alarmCount", count);
    if (unit == alarmUnit && ch == alarmCh) return;
    stopAlarm();
    alarmUnit = unit;
    alarmCh = ch;
    alarmUnitHeardAt = stamp(millis());   // time for it to be heard
    prefs.putUShort("alarm", unit << 8 | ch);
    if (alarmIsBuzzer()) Serial.println("Fault alarm: the buzzer");
    else Serial.printf("Fault alarm: unit %u channel %u\n", unit, ch);
    if (alarmIsHere()) setChannel(ch - 1, false, "now the fault alarm");
}

// Chosen on the touchscreen, which tells every unit it can hear
static void chooseAlarm(uint8_t unit, uint8_t ch) {
    if (ch < 1 || ch > BUZZER + 1) return;
    if (ch == BUZZER + 1) unit = OWN_UNIT;
    if (alarmCount && unit == alarmUnit && ch == alarmCh) sendSettingsNow = true;
    else setAlarm(unit, ch, alarmCount % 127 + 1);
}

// Another unit's choice. A new unit, or one that was off when the alarm was changed, takes the
// newer one. The first to hear an older one sends its own.
static void onOtherAlarm(uint8_t id, uint8_t unit, uint8_t ch, uint8_t count) {
    if (id == bankInstance || ch < 1 || ch > BUZZER + 1) return;   // two with one ID: sort that out first
    if (count == alarmCount && unit == alarmUnit && ch == alarmCh) return;
    int ahead = !count ? -1 : !alarmCount ? 1 : (count - alarmCount + 127) % 127;   // 1-63 = newer
    if (ahead == 0) ahead = (unit << 8 | ch) > (alarmUnit << 8 | alarmCh) ? 1 : -1;   // any rule will do, if all use it
    if (ahead > 0 && ahead < 64) setAlarm(unit, ch, count);
    else if (alarmCount) sendSettingsNow = true;
}

// Another unit's fault report. It's repeated every 2 s while there are any.
static void onOtherFaults(uint8_t id, const uint8_t *b) {
    if (id == bankInstance) return;
    uint8_t dead = 0;
    for (int i = 0; i < NUM_CHANNELS; i++) if (isDead(i & 1 ? b[i / 2] >> 4 : b[i / 2] & 0x0F)) dead |= 1 << i;
    OtherUnit *o = nullptr;
    for (OtherUnit &k : others) if (k.used && k.id == id) o = &k;
    if (!o) for (OtherUnit &k : others) if (!k.used) { o = &k; break; }
    if (!o) return;
    if (!o->used) *o = { true, id, 0, 0 };
    bool isNew = dead & ~o->dead;
    o->dead = dead;
    o->at = millis();
    // Just after start-up, these are old faults being repeated
    if (isNew && alarmIsHere() && heardAll) startAlarm(alarmCh - 1);
}

static void updateAlarm() {
    uint32_t now = millis();
    if (now - startedAt > UNIT_LOST_MS) heardAll = true;
    uint8_t dead = 0;
    for (int i = 0; i < NUM_CHANNELS; i++)
        if (isDead(faultReason[i]) && !(alarmIsHere() && i == alarmCh - 1)) dead |= 1 << i;
    bool isNew = dead & ~ownDead;
    ownDead = dead;
    if (isNew) {
        if (alarmIsHere()) startAlarm(alarmCh - 1);
        else if (alarmIsBuzzer() || !NMEA2000.busOk() || !alarmUnitHeardAt || now - alarmUnitHeardAt > UNIT_LOST_MS) startAlarm(BUZZER);
    }
    bool any = dead;
    for (OtherUnit &o : others) {
        if (o.used && now - o.at > UNIT_LOST_MS) o.used = false;
        if (o.used && o.dead && alarmIsHere()) any = true;
    }
    if (alarmOut < 0) return;
    // Switched off by hand counts as silenced
    bool on = alarmOut == BUZZER ? buzzing : io_relay(alarmOut);
    if (!any || !on || now - alarmSince >= ALARM_MS) stopAlarm();
}

static void onSettingsMessage(const tN2kMsg &msg) {
    int i = 0;
    if (msg.DataLen < 4 || msg.Get2ByteUInt(i) != SETTINGS_PREFIX) return;
    uint8_t type = msg.GetByte(i);
    uint8_t instance = msg.GetByte(i);
    if (type == FAULT_REPORT && msg.DataLen >= 8) onOtherFaults(instance, msg.Data + i);
    if (type == SETTINGS_REPORT && msg.DataLen >= 8) onOtherAlarm(instance, msg.Data[6], msg.Data[7], msg.Data[5] >> 1);
    if (instance != bankInstance) return;
    if (type == SET_ALARM && msg.DataLen >= 6) {
        uint8_t unit = msg.GetByte(i);
        chooseAlarm(unit, msg.GetByte(i));
        return;
    }
    if (type == SET_SENSING && msg.DataLen >= 5) setSenseMask(msg.GetByte(i), "touchscreen");
    else if (type == GET_SETTINGS) sendSettingsNow = true;
}

// Another device reporting our unit ID: a jumper fallen off, say, so this unit started as
// someone else. The touchscreen won't switch either one, but a chart plotter would switch both.
static bool dupId = false;
static uint32_t dupHeardAt = 0;
static uint8_t dupAddr = 0;
static const uint32_t DUP_CLEAR_MS = 10000;

static void onOtherStatus(const tN2kMsg &msg) {
    unsigned char instance;
    tN2kBinaryStatus s;
    if (!ParseN2kPGN127501(msg, instance, s)) return;
    if (instance == alarmUnit) alarmUnitHeardAt = stamp(millis());
    if (instance != bankInstance || msg.Source == NMEA2000.GetN2kSource()) return;
    if (!dupId) Serial.printf("WARNING: another device, at N2K address %u, is also switch unit %u. Check the ID jumpers on both\n", msg.Source, bankInstance);
    dupId = true;
    dupAddr = msg.Source;
    dupHeardAt = millis();
}

static void checkDuplicate() {
    if (!dupId || millis() - dupHeardAt < DUP_CLEAR_MS) return;
    dupId = false;
    Serial.printf("No other device is switch unit %u now\n", bankInstance);
}

static void onMessage(const tN2kMsg &msg) {
    if (msg.PGN == PGN_SETTINGS) { onSettingsMessage(msg); return; }
    if (msg.PGN == 127501L) { onOtherStatus(msg); return; }
    if (msg.PGN != 127502L) return;
    unsigned char instance;
    tN2kBinaryStatus cmd;
    if (!ParseN2kPGN127502(msg, instance, cmd) || instance != bankInstance) return;
    for (int i = 0; i <= BUZZER; i++) {
        tN2kOnOff v = N2kGetStatusOnBinaryStatus(cmd, i + 1);
        if (v == N2kOnOff_On || v == N2kOnOff_Off) setChannel(i, v == N2kOnOff_On, "127502");
    }
}

// ---------------------------------------------------------------------------
// PGN 126208 Command Group Function for PGN 127501
// Field 1 is the bank instance, fields 2..29 are indicators 1..28.
// Each field value takes one byte in the command.
// ---------------------------------------------------------------------------

class tGroupFunction127501 : public tN2kGroupFunctionHandler {
public:
    explicit tGroupFunction127501(tNMEA2000 *n2k) : tN2kGroupFunctionHandler(n2k, 127501L) {}

protected:
    bool HandleCommand(const tN2kMsg &msg, uint8_t /*PrioritySetting*/, uint8_t pairs, int iDev) override {
        static const int MAX_PAIRS = 32;
        uint8_t field[MAX_PAIRS], value[MAX_PAIRS];
        int n = pairs > MAX_PAIRS ? MAX_PAIRS : pairs;
        int Index;
        StartParseCommandPairParameters(msg, Index);

        int parsed = 0;
        for (; parsed < n; parsed++) {
            field[parsed] = msg.GetByte(Index);
            if (field[parsed] < 1 || field[parsed] > 29) break;   // unknown field: size unknown, stop
            value[parsed] = msg.GetByte(Index);
        }

        // Field 1 (the bank instance) must be there and be ours: a command without it
        // could be meant for any bank.
        bool instanceOk = false;
        for (int i = 0; i < parsed; i++) {
            if (field[i] == 1) instanceOk = (value[i] == bankInstance);
        }

        tN2kMsg ack;
        SetStartAcknowledge(ack, msg.Source, PGN, N2kgfPGNec_Acknowledge, N2kgfTPec_Acknowledge, pairs);
        for (int i = 0; i < pairs; i++) {
            tN2kGroupFunctionParameterErrorCode ec = N2kgfpec_Acknowledge;
            if (i >= parsed) {
                ec = N2kgfpec_InvalidRequestOrCommandParameterField;
            } else if (!instanceOk) {
                ec = N2kgfpec_RequestOrCommandParameterOutOfRange;
            } else if (field[i] >= 2) {
                int ch = field[i] - 2;   // indicator 1 is field 2
                uint8_t v = value[i] & 0x03;
                if (ch > BUZZER || v > N2kOnOff_On) {
                    ec = N2kgfpec_RequestOrCommandParameterOutOfRange;
                } else if (!setChannel(ch, v == N2kOnOff_On, "126208")) {
                    ec = N2kgfpec_TemporarilyUnableToComply;   // the relay board didn't take it
                }
            }
            AddAcknowledgeParameter(ack, i, ec);
        }
        if (!tNMEA2000::IsBroadcast(msg.Destination)) pNMEA2000->SendMsg(ack, iDev);
        return true;
    }
};

static tGroupFunction127501 gf127501(&NMEA2000);

static bool onIsoRequest(unsigned long pgn, unsigned char /*requester*/, int /*iDev*/) {
    if (pgn != 127501L) return false;
    sendStatus(bankStatus());
    return true;
}

// ---------------------------------------------------------------------------
// Unit ID: jumpers, unless an override is saved
// ---------------------------------------------------------------------------

static void applyUnitId(uint8_t id) {
    bankInstance = id;
    dupId = false;
    // Device instance follows the unit ID, so MFD device lists tell the units apart.
    NMEA2000.SetDeviceInformationInstances(id & 0x07, id >> 3, 0);
    char desc[24];
    snprintf(desc, sizeof(desc), "Switch unit %u", id);
    NMEA2000.SetInstallationDescription1(desc);
    sendNow = true;
}

static void setIdOverride(const char *arg) {
    if (!strcmp(arg, "auto")) {
        prefs.remove("id");
        applyUnitId(jumperId);
        Serial.printf("ID override cleared: switch unit %u from jumpers\n", jumperId);
        return;
    }
    int id = atoi(arg);
    if (!isdigit((unsigned char)arg[0]) || id > 252) {
        Serial.println("Usage: id <0-252> | id auto");
        return;
    }
    prefs.putUChar("id", id);
    applyUnitId(id);
    Serial.printf("ID override saved: switch unit %d\n", id);
}

// ---------------------------------------------------------------------------
// Serial console
// ---------------------------------------------------------------------------

static void printStatus() {
    Serial.printf("Switch unit %u (%s), N2K address %u, CAN %s, relay expander %s\n", bankInstance,
                  prefs.getUChar("id", NO_OVERRIDE) == NO_OVERRIDE ? "from jumpers" : "saved override",
                  NMEA2000.GetN2kSource(), !NMEA2000.busOk() ? "DOWN" : NMEA2000.alone() ? "running, but nobody else is on the network: check the cable" : "running",
                  io_expander_ok() ? "OK" : "NOT RESPONDING");
    if (dupId) Serial.printf("WARNING: another device, at N2K address %u, has this unit's ID\n", dupAddr);
    Serial.printf("Sensing %02X%s\n", senseMask,
                  senseOffJumper ? ", overridden: sense-off jumper fitted, all channels report their commanded state" : "");
    for (int i = 0; i < NUM_CHANNELS; i++) {
        Serial.printf("  %d: relay %-3s  input %-3s (GPIO%d raw %s)%s  -> %s\n", i + 1,
                      io_relay(i) ? "on" : "off", io_sensed(i) ? "on" : "off", PIN_DI[i],
                      io_raw(i) ? "HIGH" : "LOW", sensing(i) ? "" : " [not sensed]",
                      STATE_NAMES[channelState(i)]);
        if (faultReason[i]) Serial.printf("     reason: %s\n", REASON_NAMES[faultReason[i]]);
    }
    Serial.printf("  %d: buzzer %s\n", BUZZER + 1, buzzing ? "on" : "off");
    if (alarmIsBuzzer()) Serial.printf("Fault alarm: the buzzer%s\n", alarmOut >= 0 ? ", sounding" : "");
    else Serial.printf("Fault alarm: unit %u channel %u%s\n", alarmUnit, alarmCh, alarmOut >= 0 ? ", sounding" : "");
}

static void handleSerial() {
    static char line[32];
    static int len = 0;
    while (Serial.available()) {
        char c = Serial.read();
        if (c != '\n' && c != '\r') {
            if (len < (int)sizeof(line) - 1) line[len++] = tolower(c);
            continue;
        }
        if (len == 0) continue;
        line[len] = 0;
        len = 0;

        char target[8] = "", action[8] = "", arg[8] = "";
        sscanf(line, "%7s %7s %7s", target, action, arg);
        if (!strcmp(target, "sense")) {
            if (!action[0]) { Serial.printf("Sensing %02X\n", senseMask); continue; }
            bool on = !strcmp(arg, "on");
            if (!on && strcmp(arg, "off") != 0) { Serial.println("Usage: sense <1-8|all> <on|off>"); continue; }
            uint8_t bits = 0xFF;
            if (strcmp(action, "all") != 0) {
                int ch = atoi(action);
                if (ch < 1 || ch > NUM_CHANNELS) { Serial.println("Channel must be 1-8 or all"); continue; }
                bits = 1 << (ch - 1);
            }
            setSenseMask(on ? (senseMask | bits) : (senseMask & ~bits), "serial");
            continue;
        }
        if (!strcmp(target, "s") || !strcmp(target, "status")) {
            printStatus();
            continue;
        }
        if (!strcmp(target, "id")) {
            if (action[0]) setIdOverride(action);
            else Serial.printf("Switch unit %u (jumpers say %u)\n", bankInstance, jumperId);
            continue;
        }
        bool on = !strcmp(action, "on");
        bool toggle = !strcmp(action, "toggle") || !strcmp(action, "t");
        if (!on && !toggle && strcmp(action, "off") != 0) {
            Serial.println("Commands: <1-9|all> <on|off|toggle>, status, id <0-252|auto>, sense <1-8|all> <on|off>");
            continue;
        }
        int first = 0, last = NUM_CHANNELS - 1;
        if (strcmp(target, "all") != 0) {
            int ch = atoi(target);
            if (ch < 1 || ch > BUZZER + 1) { Serial.println("Channel must be 1-9 or all"); continue; }
            first = last = ch - 1;
        }
        for (int i = first; i <= last; i++) setChannel(i, toggle ? !(i == BUZZER ? buzzing : io_relay(i)) : on, "serial");
    }
}

// ---------------------------------------------------------------------------

static void setLed() {
    static int shown = -1;
    int want = !io_ready() ? 2 : !NMEA2000.busOk() || NMEA2000.alone() ? 0 : dupId ? 3 : 1;
    if (want == shown) return;
    shown = want;
    if (want == 1)      rgbLedWrite(PIN_STATUS_LED, 0, 12, 0);    // dim green: on the bus
    else if (want == 0) rgbLedWrite(PIN_STATUS_LED, 20, 0, 0);    // red: CAN down, or the network cable unplugged
    else if (want == 3) rgbLedWrite(PIN_STATUS_LED, 14, 0, 14);   // purple: another device has this unit's ID
    else                rgbLedWrite(PIN_STATUS_LED, 20, 10, 0);   // amber: relay expander not working
}

// Once a second, check the relay expander still holds what was commanded.
static void checkExpander() {
    static uint32_t lastCheck = 0;
    if (millis() - lastCheck < 1000) return;
    lastCheck = millis();
    IoCheck c = io_check();
    if (c == IO_CHECK_STARTED) {
        Serial.println("Relay expander answering now: restoring saved relays");
        uint8_t saved = prefs.getUChar("relays", 0);
        for (int i = 0; i < NUM_CHANNELS; i++) if (saved & (1 << i)) setChannel(i, true, "restored");
        relaysChangedAt = 0;
    } else if (c == IO_CHECK_KEPT) {
        Serial.println("Relay expander answering now: it had kept its relays");
        relaysChangedAt = stamp(millis());   // save them, if the saved copy differs
    }
}

// Restart if loop() stops running for 15 s. Crashes already restart; this catches hangs.
// Relays are kept through the restart (the expander holds them).
static void startWatchdog() {
    esp_task_wdt_config_t wdt = { .timeout_ms = 15000, .idle_core_mask = 1 << 0, .trigger_panic = true };
    esp_task_wdt_reconfigure(&wdt);
    enableLoopWDT();
}

void setup() {
    // The relay expander first, before anything slow, so the relays are settled at once
    IoStart start = io_begin();
    setCpuFrequencyMhz(80);   // plenty for this job, and saves power (240 is the default)
    Serial.begin(115200);
    ledcAttach(PIN_BUZZER, BUZZER_HZ, 10);
    delay(200);

    prefs.begin("n2k", false);

    if (start == IO_FAIL) Serial.println("TCA9554 relay expander not responding at 0x20");
    if (start == IO_POWER_UP) {
        // Off at power-up, then restore the last saved state.
        uint8_t saved = prefs.getUChar("relays", 0);
        for (int i = 0; i < NUM_CHANNELS; i++) {
            if (saved & (1 << i)) setChannel(i, true, "restored");
        }
        relaysChangedAt = 0;
    } else if (start == IO_KEPT) {
        // The relays held through the restart. Save them if the saved copy differs (it's
        // wiped by a full reflash), so the next power cycle restores them.
        if (!prefs.isKey("relays") || prefs.getUChar("relays", 0) != io_relay_bits()) prefs.putUChar("relays", io_relay_bits());
    }

    jumperId = io_read_unit_id();
    senseOffJumper = io_read_sense_off();
    uint8_t defaultMask = 0;
    for (int i = 0; i < NUM_CHANNELS; i++) if (SENSE_ENABLED[i]) defaultMask |= 1 << i;
    senseMask = prefs.getUChar("sense", defaultMask);
    uint16_t alarm = prefs.getUShort("alarm", OWN_UNIT << 8 | (BUZZER + 1));
    alarmUnit = alarm >> 8;
    alarmCh = alarm & 0xFF;
    alarmCount = prefs.getUChar("alarmCount", prefs.isKey("alarm") ? 1 : 0);
    uint8_t idOverride = prefs.getUChar("id", NO_OVERRIDE);
    uint8_t addr = prefs.getUChar("addr", 40);
    uint32_t unique = (uint32_t)(ESP.getEfuseMac() >> 24) & 0x1FFFFF;   // 21 bits from the MAC's last 3 bytes: the first 3 are the maker's
    char serial[16];
    snprintf(serial, sizeof(serial), "%06lX", (unsigned long)unique);

    NMEA2000.SetN2kCANSendFrameBufSize(150);
    NMEA2000.SetN2kCANReceiveFrameBufSize(150);
    NMEA2000.SetProductInformation(serial, 1001, "8-ch Switch Unit", FW_VERSION, "ESP32-S3-ETH-8DI-8RO-C", 1);
    // Class 30 Electrical Distribution, function 140 Load Controller; 2046 = no registered manufacturer
    NMEA2000.SetDeviceInformation(unique, 140, 30, 2046);
    applyUnitId(idOverride == NO_OVERRIDE ? jumperId : idOverride);
    if (alarmIsHere()) setChannel(alarmCh - 1, false, "alarm quiet after restart");
    NMEA2000.SetMode(tNMEA2000::N2km_ListenAndNode, addr);
    NMEA2000.EnableForward(false);
    NMEA2000.ExtendTransmitMessages(TransmitMessages);
    NMEA2000.ExtendReceiveMessages(ReceiveMessages);
    NMEA2000.SetMsgHandler(onMessage);
    NMEA2000.SetISORqstHandler(onIsoRequest);
    NMEA2000.AddGroupFunctionHandler(&gf127501);

    if (!NMEA2000.Open()) Serial.println("NMEA 2000 open failed");

    Serial.printf("NMEA 2000 switch unit %u, serial %s, relays %s\n", bankInstance, serial,
                  start == IO_KEPT ? "kept from before restart" : "restored from saved state");
    printStatus();
    startedAt = millis();
    startWatchdog();
}

void loop() {
    NMEA2000.ParseMessages();
    NMEA2000.checkBus();
    if (NMEA2000.ReadResetAddressChanged()) {
        prefs.putUChar("addr", NMEA2000.GetN2kSource());
        Serial.printf("N2K address now %u\n", NMEA2000.GetN2kSource());
    }

    checkExpander();
    io_poll();
    trackMismatch();
    checkDuplicate();
    updateAlarm();
    updateBuzzer();
    updateStatus();
    sendFaults();
    if ((sendSettingsNow || millis() - settingsSentAt >= SETTINGS_INTERVAL_MS) && NMEA2000.busOk()) sendSettings();
    handleSerial();
    setLed();
    saveRelaysWhenQuiet();
    // Let the processor rest. At most about 4 CAN frames can arrive meanwhile; the queue holds 64.
    delay(2);
}
