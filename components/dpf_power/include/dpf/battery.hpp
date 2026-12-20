#pragma once
#include <cstddef>
#include <cstdint>

namespace dpf {
enum class BatteryState : uint8_t { Unavailable, NoBattery, GaugeDisabled, Invalid, Ready };
struct BatterySnapshot {
    BatteryState state = BatteryState::Unavailable;
    uint8_t percent = 0;
    bool usb = false;
    bool charging = false;
    bool usb_valid = false; // PMU status read succeeded, independent of fuel gauge.
};
using BatteryRegisterReader = bool (*)(uint8_t reg, uint8_t* data, size_t size, void* context);
// Read-only AXP2101 gauge. No voltage-to-percentage approximation or PMU writes.
BatterySnapshot read_axp2101(BatteryRegisterReader, void* context);
} // namespace dpf
