#include "dpf/battery.hpp"

namespace dpf {
BatterySnapshot read_axp2101(BatteryRegisterReader read, void* context) {
    uint8_t chip = 0, status[2]{}, control = 0, percent = 0;
    if (!read || !read(0x03, &chip, 1, context) || chip != 0x4A ||
        !read(0x00, status, sizeof(status), context)) return {};
    BatterySnapshot result;
    result.usb = (status[0] & 0x20) != 0; // VBUS good
    result.usb_valid = true;
    result.charging = (status[1] & 0x60) == 0x20;
    if (!(status[0] & 0x08)) { result.state = BatteryState::NoBattery; return result; }
    if (!read(0x18, &control, 1, context)) return result;
    if (!(control & 0x08)) { result.state = BatteryState::GaugeDisabled; return result; }
    if (!read(0xA4, &percent, 1, context)) return result;
    if (percent > 100) { result.state = BatteryState::Invalid; return result; }
    result.state = BatteryState::Ready;
    result.percent = percent;
    return result;
}
} // namespace dpf
