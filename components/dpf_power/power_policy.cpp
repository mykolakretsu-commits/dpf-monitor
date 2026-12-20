#include "dpf/power_policy.hpp"

namespace dpf {
SleepReason PowerPolicy::update(UsbPower usb, uint64_t now, std::optional<uint64_t> last_data,
                                uint64_t battery_delay, uint64_t no_data_delay) {
    if (!initialized_ || now < last_update_) {
        initialized_ = true;
        supply_since_ = data_since_ = now;
        retry_after_ = 0;
    }
    last_update_ = now;
    usb_ = usb;
    if (last_data && *last_data > data_since_ && *last_data <= now) data_since_ = *last_data;
    no_data_deadline_ = data_since_ + no_data_delay;
    deadline_ = no_data_deadline_;
    auto reason = usb == UsbPower::Absent ? SleepReason::BatteryNoData : SleepReason::NoData;
    (void)battery_delay; // Legacy preference retained for migration only.
    return now >= deadline_ && now >= retry_after_ ? reason : SleepReason::None;
}
void PowerPolicy::defer(uint64_t now) { retry_after_ = now + 10000; }
unsigned PowerPolicy::remaining_seconds(uint64_t now) const {
    if (!initialized_ || now < supply_since_) return 0;
    const auto deadline = retry_after_ > deadline_ ? retry_after_ : deadline_;
    return now < deadline ? static_cast<unsigned>((deadline - now + 999) / 1000) : 0;
}

WakeAction WakePolicy::update(UsbPower usb, bool key, uint64_t slept_ms) {
    (void)slept_ms;
    if (key) return WakeAction::Resume;
    if (usb == UsbPower::Absent) saw_unplug_ = true;
    if (usb == UsbPower::Present && saw_unplug_) {
        saw_unplug_ = false;
        return WakeAction::Resume;
    }
    return WakeAction::Wait;
}
} // namespace dpf
