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
};
