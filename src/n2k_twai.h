#pragma once
#include <NMEA2000.h>

// tNMEA2000 on the ESP32-S3's TWAI (CAN) controller, through the ESP-IDF driver.
// NMEA2000_esp32 drives the classic ESP32's CAN registers directly and doesn't
// work on the S3, so this uses the driver instead.
class tNMEA2000_twai : public tNMEA2000 {
public:
    tNMEA2000_twai(int txPin, int rxPin);

    // Call from loop(): restarts the controller after bus-off.
    void checkBus();
    bool busOk() const { return state_ == RUNNING; }
    // Nothing heard, and nothing we sent acknowledged, for a few seconds: the cable is
    // unplugged, or there's nothing else on the network. Only for showing: sending goes on,
    // as that's how the network is found again. Only means something if we send often.
    bool alone() const { return alone_; }

protected:
    bool CANOpen() override;
    bool CANSendFrame(unsigned long id, unsigned char len, const unsigned char *buf, bool wait_sent = true) override;
    bool CANGetFrame(unsigned long &id, unsigned char &len, unsigned char *buf) override;

private:
    enum State { CLOSED, RUNNING, RECOVERING };
    int txPin_, rxPin_;
    State state_ = CLOSED;
    bool stuck_ = false;        // a frame is waiting with nobody acknowledging it
    uint32_t stuckAt_ = 0;
    static const uint32_t ALONE_MS = 5000;
    void heard();
    uint32_t heardAt_ = 0;
    bool alone_ = false;
    bool cutOff_ = false;       // was off the network: claim the address again once it's back
};
