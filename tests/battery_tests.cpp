#include "dpf/battery.hpp"
#include <array>
#include <cassert>
#include <cstdio>

namespace {
struct Registers {
    std::array<uint8_t, 256> data{};
    int failed = -1;
    unsigned reads = 0;
    Registers() { data[3] = 0x4A; data[0] = 0x28; data[1] = 0x20; data[0x18] = 8; data[0xA4] = 73; }
};
bool read(uint8_t reg, uint8_t* data, size_t size, void* context) {
    auto& fixture = *static_cast<Registers*>(context);
    ++fixture.reads;
    assert((reg == 3 && size == 1) || (reg == 0 && size == 2) ||
           (reg == 0x18 && size == 1) || (reg == 0xA4 && size == 1));
    if (fixture.failed == reg) return false;
    for (size_t i = 0; i < size; ++i) data[i] = fixture.data[reg + i];
    return true;
}
}
int main() {
    using dpf::BatteryState;
    Registers regs;
    auto result = dpf::read_axp2101(read, &regs);
    assert(result.state == BatteryState::Ready && result.percent == 73 && result.usb && result.charging);
    assert(result.usb_valid);
    for (unsigned percent = 0; percent < 256; ++percent) {
        regs.data[0xA4] = percent;
        result = dpf::read_axp2101(read, &regs);
        assert(result.state == (percent <= 100 ? BatteryState::Ready : BatteryState::Invalid));
        assert(result.percent == (percent <= 100 ? percent : 0));
    }
    regs = {};
    regs.data[0] = 0x08; regs.data[1] = 0x40;
    result = dpf::read_axp2101(read, &regs);
    assert(result.state == BatteryState::Ready && !result.usb && !result.charging);
    for (int failed : {0, 1, 2, 3}) {
        regs = {}; regs.failed = std::array<int,4>{3, 0, 0x18, 0xA4}[failed];
        result = dpf::read_axp2101(read, &regs);
        assert(result.state == BatteryState::Unavailable && result.percent == 0);
    }
    regs = {}; regs.data[3] = 0x47;
    result = dpf::read_axp2101(read, &regs);
    assert(result.state == BatteryState::Unavailable && regs.reads == 1);
    regs = {}; regs.data[0] = 0x20;
    result = dpf::read_axp2101(read, &regs);
    assert(result.state == BatteryState::NoBattery && result.percent == 0 && result.usb && regs.reads == 2);
    regs = {}; regs.data[0x18] = 0;
    result = dpf::read_axp2101(read, &regs);
    assert(result.state == BatteryState::GaugeDisabled && result.percent == 0 && regs.reads == 3);
    assert(dpf::read_axp2101(nullptr, nullptr).state == BatteryState::Unavailable);
    regs = {}; regs.failed = 0xA4;
    result = dpf::read_axp2101(read, &regs);
    assert(result.usb_valid && result.usb); // Gauge failure cannot masquerade as USB removal.
    regs = {}; regs.failed = 0;
    assert(!dpf::read_axp2101(read, &regs).usb_valid);
    std::puts("PASS: AXP2101 percentage, power status and unavailable/error cases");
}
