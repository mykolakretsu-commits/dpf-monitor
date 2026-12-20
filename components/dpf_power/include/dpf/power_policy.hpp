#pragma once
#include "dpf/battery.hpp"
#include <optional>

namespace dpf {
enum class UsbPower : uint8_t { Unknown, Absent, Present };
enum class SleepReason : uint8_t { None, Battery, NoData, Bench, BatteryNoData };
enum class WakeAction : uint8_t { Wait, Resume };
inline UsbPower usb_power(const BatterySnapshot& battery) {
    return !battery.usb_valid ? UsbPower::Unknown : battery.usb ? UsbPower::Present : UsbPower::Absent;
}
class PowerPolicy {
public:
    SleepReason update(UsbPower, uint64_t now_ms, std::optional<uint64_t> last_data_ms,
                       uint64_t battery_delay_ms, uint64_t no_data_delay_ms);
    void defer(uint64_t now_ms);
    unsigned remaining_seconds(uint64_t now_ms) const;
    uint64_t no_data_deadline_ms() const { return no_data_deadline_; }
private:
    bool initialized_ = false;
    UsbPower usb_ = UsbPower::Unknown;
    uint64_t supply_since_ = 0, data_since_ = 0, last_update_ = 0;
    uint64_t deadline_ = 0, no_data_deadline_ = 0, retry_after_ = 0;
};
class WakePolicy {
public:
    explicit WakePolicy(UsbPower initial) : saw_unplug_(initial==UsbPower::Absent) {}
    WakeAction update(UsbPower, bool key, uint64_t slept_ms);
private:
    bool saw_unplug_;
};
// A radio budget, independent of the screen inactivity timer. Only an explicit
// wake opens it; late/cached data can never reopen an expired/parked window.
class CommunicationWindow {
public:
    void resume(uint64_t now, uint64_t budget=60000) { enabled_=true;last_=now;deadline_=now+budget; }
    void park() { enabled_=false; }
    bool allowed(uint64_t now) const { return enabled_ && now<deadline_; }
    void observe(std::optional<uint64_t> data,uint64_t now) {
        if(allowed(now) && data && *data>last_ && *data<=now) { last_=*data;deadline_=last_+15000; }
    }
    uint64_t last_data_ms() const { return last_; }
private:
    bool enabled_=false;
    uint64_t last_=0,deadline_=0;
};
// Confirmation counts distinct fresh response timestamps, not numerical changes.
class FreshConfirmation {
public:
    bool update(std::optional<uint64_t> sample, uint64_t now) {
        if (!sample || *sample > now || now - *sample > 10000) { count_ = 0; last_ = 0; return false; }
        if (last_ && *sample > last_ && *sample-last_ > 10000) count_ = 0;
        if (*sample > last_) { last_ = *sample; if (count_ < 3) ++count_; }
        return count_ >= 3;
    }
private:
    uint64_t last_ = 0;
    unsigned count_ = 0;
};
class LowBatteryPolicy {
public:
    bool update(const BatterySnapshot& b, uint64_t now) {
        if (!b.usb_valid || b.usb || b.state != BatteryState::Ready || b.percent > 10) {
            since_.reset(); return false;
        }
        if (!since_ || now < *since_) since_ = now;
        return now - *since_ >= 10000;
    }
private:
    std::optional<uint64_t> since_;
};
} // namespace dpf
