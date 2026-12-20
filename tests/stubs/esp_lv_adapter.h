#pragma once
#include <cstdint>
using esp_err_t = int;
inline constexpr esp_err_t ESP_OK = 0;
extern "C" esp_err_t esp_lv_adapter_lock(int32_t timeout_ms);
extern "C" void esp_lv_adapter_unlock(void);
