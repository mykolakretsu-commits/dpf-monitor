#pragma once
#include "ble_report.hpp"
#include "nvs.h"
#include <array>

class BleReportStore {
public:
    ~BleReportStore();
    bool open();
    bool save(const dpf::BleSnapshot&);
    const char* error() const { return error_; }
    const char* saved_report() const { return report_valid_ ? report_.data() : nullptr; }
private:
    nvs_handle_t handle_ = 0;
    bool opened_ = false;
    bool report_valid_ = false;
    const char* error_ = nullptr;
    // The owner is static: this buffer never occupies app_main's stack.
    std::array<char, kBleReportCapacity> report_{};
};
