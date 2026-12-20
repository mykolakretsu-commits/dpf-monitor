#pragma once
#include "adapter_profile.hpp"
#include "nvs.h"

class AdapterStore {
public:
    ~AdapterStore();
    bool open();
    bool load(dpf::BleSerialProfile&);
    bool save(const dpf::BleSerialProfile&);
    // Explicit action only. Validates the selected peer's actual saved report
    // against the observed channel, not a device-name or property-only guess.
    bool bind_observed_report(const char* json, dpf::BleSerialProfile&);
    bool save_result(const dpf::BleElmSnapshot&, uint64_t uptime_ms);
    const char* error() const { return error_; }
private:
    nvs_handle_t handle_ = 0;
    bool opened_ = false;
    bool preserve_invalid_ = false;
    const char* error_ = nullptr;
};
