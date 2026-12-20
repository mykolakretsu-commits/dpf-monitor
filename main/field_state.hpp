#pragma once
#include "dpf/core.hpp"

// No decoder/profile has been validated for this ECU yet. A BLE/ELM connection
// alone never marks DPF telemetry valid or invents regeneration transitions.
inline dpf::Sample unavailable_field_sample(uint64_t now_ms) {
    dpf::Sample sample;
    sample.timestamp_ms = now_ms;
    sample.regeneration_timestamp_ms = now_ms;
    return sample;
}

inline bool migrate_display_settings(const uint8_t* bytes, size_t length, dpf::Monitor& target) {
    dpf::Monitor legacy;
    if (legacy.restore(bytes, length) == dpf::RestoreResult::Invalid) return false;
    target.set_settings(legacy.settings());
    return true;
}
