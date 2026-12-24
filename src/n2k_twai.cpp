#include "n2k_twai.h"
#include <Arduino.h>
#include "driver/twai.h"

tNMEA2000_twai::tNMEA2000_twai(int txPin, int rxPin) : tNMEA2000(), txPin_(txPin), rxPin_(rxPin) {}

bool tNMEA2000_twai::CANOpen() {
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)txPin_, (gpio_num_t)rxPin_, TWAI_MODE_NORMAL);
    g.tx_queue_len = 40;   // a fast-packet PGN is up to 32 frames
    g.rx_queue_len = 64;
    g.alerts_enabled = TWAI_ALERT_TX_SUCCESS;   // someone acknowledged a frame: see checkBus()
    twai_timing_config_t t = TWAI_TIMING_CONFIG_250KBITS();   // NMEA 2000 is 250 kbit/s
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g, &t, &f) != ESP_OK) {
        Serial.println("CAN: driver install failed");
        return false;
    }
    if (twai_start() != ESP_OK) {
        Serial.println("CAN: start failed");
        twai_driver_uninstall();   // so the next try can install it again
        return false;
    }
    state_ = RUNNING;
    heard();
    return true;
}

void tNMEA2000_twai::heard() {
    heardAt_ = millis();
    alone_ = false;
}

bool tNMEA2000_twai::CANSendFrame(unsigned long id, unsigned char len, const unsigned char *buf, bool /*wait_sent*/) {
    // One hardware TX queue, so frame order is kept without waiting.
    if (state_ != RUNNING) return true;   // dropped: see below

    // Nobody acknowledging (cable unplugged, or alone on the bus): the controller goes
    // error-passive and would retry its queue for ever, and the library would buffer
    // more behind it. All of that would go out, minutes old, when the cable is plugged
    // back in. So while error-passive keep at most one frame queued, as a probe that
    // brings the bus back when it's acknowledged, and drop the rest. checkBus() throws
    // that one away too if it waits 2 s. Returning true stops the library buffering them. Status repeats every 2 s, so nothing is lost
    // that matters.
    twai_status_info_t s;
    if (twai_get_status_info(&s) == ESP_OK && s.tx_error_counter >= 128) {
        if (s.msgs_to_tx > 1) twai_clear_transmit_queue();
        if (s.msgs_to_tx > 0) return true;
    }

    twai_message_t m = {};
    m.extd = 1;
    m.identifier = id;
    m.data_length_code = len > 8 ? 8 : len;
    memcpy(m.data, buf, m.data_length_code);
    return twai_transmit(&m, 0) == ESP_OK;
}

bool tNMEA2000_twai::CANGetFrame(unsigned long &id, unsigned char &len, unsigned char *buf) {
    if (state_ != RUNNING) return false;
    twai_message_t m;
    while (twai_receive(&m, 0) == ESP_OK) {
        heard();
        if (!m.extd || m.rtr) continue;   // NMEA 2000 is 29-bit data frames only
        id = m.identifier;
        len = m.data_length_code > 8 ? 8 : m.data_length_code;
        memcpy(buf, m.data, len);
        return true;
    }
    return false;
}

void tNMEA2000_twai::checkBus() {
    if (state_ == CLOSED) return;
    twai_status_info_t s;
    if (twai_get_status_info(&s) != ESP_OK) return;

    uint32_t alerts;
    if (twai_read_alerts(&alerts, 0) == ESP_OK && (alerts & TWAI_ALERT_TX_SUCCESS)) heard();
    if (millis() - heardAt_ >= ALONE_MS) alone_ = true;
    // Back on the network after a break: another device may have taken our address meanwhile.
    // Claim it again, which settles who keeps it.
    if (cutOff_ && !alone_ && state_ == RUNNING && IsOpen()) {
        cutOff_ = false;
        Restart();
    }

    // The frame being retried can't be taken back, and it may be a switch command: delivered
    // whenever the cable is plugged back in, it would switch a circuit by itself. So if
    // nobody has acknowledged it for 2 s, restart the controller, which throws it away.
    bool stuck = state_ == RUNNING && s.state == TWAI_STATE_RUNNING && s.tx_error_counter >= 128 && s.msgs_to_tx > 0;
    if (!stuck) stuck_ = false;
    else if (!stuck_) { stuck_ = true; stuckAt_ = millis(); }
    else if (millis() - stuckAt_ >= 2000) {
        stuck_ = false;
        cutOff_ = alone_ = true;
        if (twai_stop() == ESP_OK) {
            twai_clear_transmit_queue();
            if (twai_start() != ESP_OK) state_ = RECOVERING;   // started again below
        }
        return;
    }

    if (s.state == TWAI_STATE_BUS_OFF && state_ == RUNNING) {
        Serial.println("CAN: bus-off, recovering");
        state_ = RECOVERING;
        cutOff_ = alone_ = true;
        twai_initiate_recovery();
    } else if (s.state == TWAI_STATE_STOPPED && state_ == RECOVERING) {
        if (twai_start() == ESP_OK) {
            Serial.println("CAN: recovered");
            state_ = RUNNING;
        }
    }
}
