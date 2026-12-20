#pragma once
#include "esp_lv_adapter.h"
#include <type_traits>

// BSP 2.0.1 returns esp_lv_adapter_lock() as bool, inverting ESP_OK (zero).
// Use the adapter's explicit error-code contract and release only an acquired lock.
class DisplayLock {
public:
    explicit DisplayLock(int32_t timeout_ms)
        : acquired_(esp_lv_adapter_lock(timeout_ms) == ESP_OK) {}
    ~DisplayLock() { if (acquired_) esp_lv_adapter_unlock(); }
    DisplayLock(const DisplayLock&) = delete;
    DisplayLock& operator=(const DisplayLock&) = delete;
    bool acquired() const { return acquired_; }

private:
    static_assert(std::is_same_v<decltype(esp_lv_adapter_lock(0)), esp_err_t>,
                  "Review the LVGL adapter error-code contract before upgrading");
    bool acquired_;
};
