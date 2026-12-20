#pragma once
#include "dpf/power_policy.hpp"
#include <cstdint>
struct SleepTrace { uint32_t magic, phase, cycles, elapsed_ms, cause, usb, reason; };
SleepTrace monitor_sleep_trace();
// True means a retained parked reboot; it never authorizes a radio probe.
bool monitor_was_parked();
void mark_monitor_reconnect_complete();
bool monitor_automation_paused();
void set_monitor_automation_paused(bool paused);
void set_monitor_parked(bool parked, dpf::UsbPower usb);
bool enter_monitor_sleep(dpf::SleepReason reason, dpf::UsbPower initial_usb);
void monitor_recovery_sleep(dpf::UsbPower usb);
