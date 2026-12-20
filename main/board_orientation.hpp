#pragma once
#include "orientation.hpp"
#include "driver/i2c_master.h"

class BoardOrientation {
public:
    std::optional<DisplayTurn> update(bool enabled, uint64_t now_ms);
    void stop();
private:
    bool start();
    bool write_register(uint8_t reg, uint8_t value);
    bool read_register(uint8_t reg, uint8_t* data, size_t size);
    i2c_master_dev_handle_t device_ = nullptr;
    uint64_t next_sample_ms_ = 0;
    bool sampling_ = false;
    bool sample_received_ = false;
    OrientationFilter filter_;
};
