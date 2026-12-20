#pragma once
#include "dpf/ble_elm.hpp"

class AdapterResultSchedule {
public:
    bool due(dpf::BleElmPhase phase, bool voltage_available, uint64_t now) {
        if (phase != phase_) { reset(); phase_ = phase; }
        const bool terminal = phase == dpf::BleElmPhase::Error ||
            (phase == dpf::BleElmPhase::Ready && voltage_available);
        if (!terminal) { reset(); return false; }
        return !saved_ && (!attempted_ || now - attempted_ms_ >= 2000);
    }
    void attempted(bool success, uint64_t now) { saved_ = success; attempted_ = true; attempted_ms_ = now; }
    void reset() { saved_ = attempted_ = false; }
private:
    dpf::BleElmPhase phase_ = dpf::BleElmPhase::Unconfigured;
    bool saved_ = false, attempted_ = false;
    uint64_t attempted_ms_ = 0;
};
