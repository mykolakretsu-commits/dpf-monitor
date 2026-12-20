#include "board_orientation.hpp"
#include "bsp/esp-bsp.h"
#include "esp_log.h"

namespace {
constexpr char tag[] = "orientation";
constexpr uint8_t who_am_i = 0x00, ctrl1 = 0x02, ctrl2 = 0x03, ctrl7 = 0x08, ax_low = 0x35;
constexpr int timeout_ms = 20;
int reading(const uint8_t* bytes) {
    const int value = bytes[0] | (bytes[1] << 8);
    return value < 32768 ? value : value - 65536;
}
}

bool BoardOrientation::read_register(uint8_t reg, uint8_t* data, size_t size) {
    return i2c_master_transmit_receive(device_, &reg, 1, data, size, timeout_ms) == ESP_OK;
}

bool BoardOrientation::write_register(uint8_t reg, uint8_t value) {
    const uint8_t data[]{reg, value};
    return i2c_master_transmit(device_, data, sizeof(data), timeout_ms) == ESP_OK;
}

bool BoardOrientation::start() {
    if (!device_) {
        const auto bus = bsp_i2c_get_handle();
        i2c_device_config_t config{};
        config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        config.device_address = 0x6b; // U5 SA0 is tied high on the 2.16-inch board.
        config.scl_speed_hz = 100000;
        if (!bus || i2c_master_bus_add_device(bus, &config, &device_) != ESP_OK) return false;
    }
    uint8_t id = 0, control = 0;
    if (!read_register(who_am_i, &id, 1) || id != 0x05 || !read_register(ctrl1, &control, 1)) return false;
    // Enable sequential register reads and only the accelerometer, ±2 g at 62.5 Hz.
    return write_register(ctrl7, 0) && write_register(ctrl1, control | 0x40) &&
        write_register(ctrl2, 7) && write_register(ctrl7, 1);
}

std::optional<DisplayTurn> BoardOrientation::update(bool enabled, uint64_t now_ms) {
    if (!enabled) {
        stop();
        return DisplayTurn::Upright;
    }
    if (now_ms < next_sample_ms_) return std::nullopt;
    next_sample_ms_ = now_ms + 100;
    if (!sampling_) {
        sampling_ = start();
        if (sampling_) ESP_LOGI(tag, "QMI8658 accelerometer available");
        else {
            ESP_LOGW(tag, "QMI8658 unavailable; retrying");
            next_sample_ms_ = now_ms + 10000;
        }
        return std::nullopt;
    }
    uint8_t bytes[6];
    if (!read_register(ax_low, bytes, sizeof(bytes))) return filter_.update(std::nullopt, now_ms);
    const Acceleration sensor{reading(bytes), reading(bytes + 2), reading(bytes + 4)};
    // Waveshare's front board diagram shows +X right and +Y toward the keys.
    // Negate specific force and use screen coordinates, with +Y toward USB-C.
    const Acceleration gravity{-sensor.x, sensor.y, sensor.z};
    if (!sample_received_) {
        ESP_LOGI(tag, "QMI8658 sample x=%d y=%d z=%d", sensor.x, sensor.y, sensor.z);
        sample_received_ = true;
    }
    return filter_.update(gravity_turn(gravity), now_ms);
}

void BoardOrientation::stop() {
    if (!sampling_) return;
    if (!write_register(ctrl7, 0)) ESP_LOGW(tag, "Could not stop QMI8658 accelerometer");
    sampling_ = false;
    sample_received_ = false;
    next_sample_ms_ = 0;
    filter_ = {};
}
