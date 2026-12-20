#include "dpf/power.hpp"
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"

namespace {
i2c_master_dev_handle_t pmu = nullptr;
bool read_register(uint8_t reg, uint8_t* data, size_t size, void*) {
    // One register-pointer byte followed by repeated-start read, no register data
    // writes. The IDF driver serializes access with touch/audio on the shared bus.
    return i2c_master_transmit_receive(pmu, &reg, 1, data, size, 40) == ESP_OK;
}
}
namespace dpf {
BatterySnapshot board_battery_read() {
    if (!pmu) {
        const auto bus = bsp_i2c_get_handle();
        if (!bus) return {};
        i2c_device_config_t config{};
        config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        config.device_address = 0x34;
        config.scl_speed_hz = 100000;
        i2c_master_dev_handle_t device = nullptr;
        if (i2c_master_bus_add_device(bus, &config, &device) != ESP_OK) return {};
        pmu = device;
    }
    return read_axp2101(read_register, nullptr);
}

bool board_pmu_boot_status(PmuBootStatus& result) {
    uint8_t status[2]{};
    if (!pmu || !read_register(0x20, status, sizeof(status), nullptr)) return false;
    result = {status[0], status[1]};
    return true;
}

bool board_request_battery_power_off() {
    constexpr uint8_t pmu_control = 0x10;
    constexpr uint8_t vbus_good = 0x20, battery_present = 0x08;
    constexpr uint8_t soft_power_off = 0x01, system_reset = 0x02;
    uint8_t control = 0, status = 0;
    if (!pmu || !read_register(pmu_control, &control, 1, nullptr) ||
        !read_register(0x00, &status, 1, nullptr) || (status & vbus_good) ||
        !(status & battery_present)) return false;
    const uint8_t request[] = {pmu_control, static_cast<uint8_t>((control & ~system_reset) | soft_power_off)};
    return i2c_master_transmit(pmu, request, sizeof(request), 40) == ESP_OK;
}
} // namespace dpf
