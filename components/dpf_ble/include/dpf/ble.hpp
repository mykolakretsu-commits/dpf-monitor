#pragma once

#include "dpf/ble_model.hpp"

namespace dpf {

enum class BleTerminalGate : uint8_t {
    None, InvalidProfile, IdentityMismatch, Authentication, ProtocolRejected
};

// Nonblocking observations for the main-task watchdog, independent of the
// report mutex. Timestamps are uptime milliseconds modulo 2^32; compare ages
// with uint32_t subtraction. A heartbeat is host liveness, not ECU activity.
struct BleHealthSnapshot {
    bool host_running = false;
    bool host_synced = false;
    bool monitoring_requested = false;
    bool recovery_required = false;
    bool command_pending = false;
    uint32_t heartbeat_ms = 0;
    uint32_t progress_ms = 0;
    uint32_t pending_since_ms = 0;
    BleTerminalGate terminal_gate = BleTerminalGate::None;
};
void ble_health_snapshot(BleHealthSnapshot& out);

// Start initializes the backend; actions report queue acceptance, not completion.
bool ble_diagnostics_start();
// Main-task parking gate. Blocks new adapter writes and connection attempts
// independently of the asynchronous disconnect command.
void ble_allow_vehicle_radio(bool allowed);
bool ble_diagnostics_scan();
bool ble_diagnostics_inspect(const BleDevice& peer);
bool ble_diagnostics_disconnect();
// Main task only, outside all UI/snapshot locks. Retires polling and shuts down
// NimBLE/controller. Failure also requires restart (possibly a blocked SDK stop
// worker); never retry or resume radio use after calling this function.
bool ble_shutdown_for_sleep();
void ble_diagnostics_snapshot(BleSnapshot& out);

} // namespace dpf
