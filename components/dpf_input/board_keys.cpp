#include "dpf/keys.hpp"

#include <atomic>

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

namespace dpf {
namespace {
constexpr char kTag[] = "dpf_keys";
// Waveshare ESP32-S3-Touch-AMOLED-2.16 KEY3: GPIO18, active-low,
// external 10 kOhm pull-up and a switch to ground. GPIO0 is only sampled
// once the application is running; its reset strap and PWR are unchanged.
constexpr gpio_num_t kKeyGpio = GPIO_NUM_18;
constexpr gpio_num_t kBootGpio = GPIO_NUM_0;
constexpr UBaseType_t kActionQueueLength = 8;
constexpr TickType_t kPollTicks = pdMS_TO_TICKS(10);
static_assert(kPollTicks > 0, "KEY3 sampling requires a tick period of at most 10 ms");

QueueHandle_t actions = nullptr;
bool boot_available = false;
std::atomic<bool> started{false};
std::atomic_flag starting = ATOMIC_FLAG_INIT;

uint64_t now_ms() {
    return static_cast<uint64_t>(esp_timer_get_time() / 1000);
}

void worker(void* argument) {
    const auto queue = static_cast<QueueHandle_t>(argument);
    KeyPolicy policy;
    KeyPolicy boot_policy(KeyAction::Regeneration);
    const auto initial_time = now_ms();
    policy.reset(gpio_get_level(kKeyGpio) == 0, initial_time);
    if (boot_available) boot_policy.reset(gpio_get_level(kBootGpio) == 0, initial_time);
    const auto enqueue = [queue](KeyAction action) {
        if (action != KeyAction::None && xQueueSend(queue, &action, 0) != pdTRUE)
            ESP_LOGW(kTag, "Hardware key action queue full; action dropped");
    };
    TickType_t next_sample = xTaskGetTickCount();
    for (;;) {
        const auto now = now_ms();
        enqueue(policy.poll(gpio_get_level(kKeyGpio) == 0, now));
        if (boot_available) enqueue(boot_policy.poll(gpio_get_level(kBootGpio) == 0, now));
        vTaskDelayUntil(&next_sample, kPollTicks);
    }
}
} // namespace

bool board_keys_start() {
    if (started.load(std::memory_order_acquire)) return true;
    if (starting.test_and_set(std::memory_order_acquire)) return false;

    const auto queue = xQueueCreate(kActionQueueLength, sizeof(KeyAction));
    if (queue == nullptr) {
        ESP_LOGE(kTag, "KEY3 queue allocation failed");
        starting.clear(std::memory_order_release);
        return false;
    }

    gpio_config_t config{};
    config.pin_bit_mask = 1ULL << kKeyGpio;
    config.mode = GPIO_MODE_INPUT;
    config.pull_up_en = GPIO_PULLUP_ENABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;
    // A software restart following Light-sleep can leave the wake pad in RTC mode.
    const esp_err_t rtc_result = rtc_gpio_deinit(kKeyGpio);
    const esp_err_t gpio_result = rtc_result == ESP_OK ? gpio_config(&config) : rtc_result;
    if (gpio_result != ESP_OK) {
        ESP_LOGE(kTag, "KEY3 GPIO configuration failed: %s", esp_err_to_name(gpio_result));
        vQueueDelete(queue);
        starting.clear(std::memory_order_release);
        return false;
    }

    config.pin_bit_mask = 1ULL << kBootGpio;
    const auto boot_result = gpio_config(&config);
    boot_available = boot_result == ESP_OK;
    if (!boot_available)
        ESP_LOGW(kTag, "BOOT shortcut unavailable: %s", esp_err_to_name(boot_result));

    if (xTaskCreate(worker, "dpf_keys", 3072, queue, 2, nullptr) != pdPASS) {
        ESP_LOGE(kTag, "KEY3 worker allocation failed");
        vQueueDelete(queue);
        starting.clear(std::memory_order_release);
        return false;
    }
    actions = queue;
    started.store(true, std::memory_order_release);
    starting.clear(std::memory_order_release);
    return true;
}

KeyAction board_keys_poll() {
    if (!started.load(std::memory_order_acquire)) return KeyAction::None;
    KeyAction action = KeyAction::None;
    return xQueueReceive(actions, &action, 0) == pdTRUE ? action : KeyAction::None;
}

} // namespace dpf
