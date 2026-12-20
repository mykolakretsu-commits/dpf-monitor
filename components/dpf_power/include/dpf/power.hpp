#pragma once
#include "dpf/battery.hpp"

namespace dpf {
struct PmuBootStatus { uint8_t power_on, power_off; };

// Main-task only. Uses the BSP's existing I2C master.
BatterySnapshot board_battery_read();
bool board_pmu_boot_status(PmuBootStatus&);
// Rechecks VBUS before requesting the documented AXP2101 software power-off.
bool board_request_battery_power_off();
} // namespace dpf
