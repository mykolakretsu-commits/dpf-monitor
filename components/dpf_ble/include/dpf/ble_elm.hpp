#pragma once

#include "dpf/ble_model.hpp"

namespace dpf {
namespace ecu { struct Snapshot; struct LiveSnapshot; }

// Explicitly provisioned from the selected peer's actual GATT report. Empty or
// malformed fields disable the adapter path; there are no UUID defaults.
struct BleSerialProfile {
    BleDevice peer;
    char service_uuid[37]{};
    char write_uuid[37]{};
    char notify_uuid[37]{};
};

enum class BleElmPhase : uint8_t {
    Unconfigured, Connecting, Subscribing, Synchronizing, Identifying,
    Ready, RetryWait, Error
};

struct BleElmSnapshot {
    BleElmPhase phase = BleElmPhase::Unconfigured;
    uint32_t revision = 0;
    bool voltage_available = false;
    double voltage_v = 0;
    char identity[96]{};
    char message[96]{};
};

// Bool reports queue acceptance only. Calls never send arbitrary adapter or ECU
// requests. Manual diagnostic actions stop this path before proceeding.
bool ble_elm_start(const BleSerialProfile& profile);
// Manual single-run capture; ordinary adapter startup never activates it.
bool ble_ecu_start(const BleSerialProfile& profile);
// Explicit experimental display mode. Every reconnection confirms ECU identity.
bool ble_live_start(const BleSerialProfile& profile);
void ble_live_snapshot(ecu::LiveSnapshot& out);
void ble_ecu_snapshot(ecu::Snapshot& out);
bool ble_elm_stop();
void ble_elm_snapshot(BleElmSnapshot& out);

} // namespace dpf
