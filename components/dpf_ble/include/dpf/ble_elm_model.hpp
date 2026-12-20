#pragma once
#include "dpf/ble_elm.hpp"

namespace dpf::ble_elm_detail {
bool uuid_equal(const char* first, const char* second);
bool valid_profile(const BleSerialProfile& profile);
struct Channel {
    uint16_t service_start = 0, service_end = 0;
    uint16_t write_handle = 0, notify_handle = 0, notify_end = 0;
    uint8_t write_properties = 0, notify_properties = 0;
};
bool resolve_channel(const BleSerialProfile& profile, const BleSnapshot& report, Channel& channel);
bool valid_identity(const char* text);
bool parse_voltage(const char* text, double& voltage);
} // namespace dpf::ble_elm_detail
