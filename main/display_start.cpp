#include "display_start.hpp"
#include "display_reveal.hpp"
#include "display_lock.hpp"
#include "panel_start.hpp"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "bsp/touch.h"
#include "esp_log.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_co5300.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
constexpr char tag[] = "monitor_display";
esp_lcd_panel_handle_t monitor_panel = nullptr;
esp_lcd_panel_io_handle_t monitor_io = nullptr;
lv_display_t* monitor_display = nullptr;
lv_indev_t* monitor_touch = nullptr;
// Preallocate two small internal DMA-capable strips. The BSP's PSRAM buffers
// require a temporary 48 KiB SPI bounce allocation per queued transfer, which
// fails once the BLE host and this UI share internal memory.
constexpr unsigned strip_height = 20;
void round_area(lv_event_t* event) {
    auto* area = static_cast<lv_area_t*>(lv_event_get_param(event));
    area->x1 &= ~1;
    area->y1 &= ~1;
    area->x2 |= 1;
    area->y2 |= 1;
}
bool success(esp_err_t result, const char* operation) {
    if (result == ESP_OK) return true;
    ESP_LOGE(tag, "%s: %s", operation, esp_err_to_name(result));
    return false;
}
bool redraw_monitor_frame() {
    auto* active = lv_display_get_screen_active(monitor_display);
    if (!active) return false;
    lv_obj_invalidate(active);
    lv_refr_now(monitor_display);
    return true;
}
} // namespace

lv_display_t* start_monitor_display() {
    esp_lv_adapter_config_t adapter_config{};
    adapter_config.task_stack_size = ESP_LV_ADAPTER_DEFAULT_STACK_SIZE;
    adapter_config.task_priority = ESP_LV_ADAPTER_DEFAULT_TASK_PRIORITY;
    adapter_config.task_core_id = ESP_LV_ADAPTER_DEFAULT_TASK_CORE_ID;
    adapter_config.tick_period_ms = ESP_LV_ADAPTER_DEFAULT_TICK_PERIOD_MS;
    adapter_config.task_min_delay_ms = ESP_LV_ADAPTER_DEFAULT_TASK_MIN_DELAY_MS;
    adapter_config.task_max_delay_ms = ESP_LV_ADAPTER_DEFAULT_TASK_MAX_DELAY_MS;
    adapter_config.auto_sleep.mode = ESP_LV_ADAPTER_AUTO_SLEEP_MODE_DISABLED;
    adapter_config.auto_sleep.idle_timeout_ms = ESP_LV_ADAPTER_DEFAULT_AUTO_SLEEP_TIMEOUT_MS;
    if (!success(esp_lv_adapter_init(&adapter_config), "LVGL adapter init")) return nullptr;
    esp_lcd_panel_handle_t panel = nullptr;
    esp_lcd_panel_io_handle_t io = nullptr;
    bsp_display_config_t panel_config{};
    panel_config.max_transfer_sz = BSP_LCD_H_RES * strip_height * BSP_LCD_BITS_PER_PIXEL / 8;
    if (!new_dark_monitor_panel(panel_config.max_transfer_sz, &panel, &io)) return nullptr;

    esp_lv_adapter_display_config_t display_config{};
    display_config.panel = panel;
    display_config.panel_io = io;
    display_config.profile.interface = ESP_LV_ADAPTER_PANEL_IF_OTHER;
    display_config.profile.rotation = ESP_LV_ADAPTER_ROTATE_0;
    display_config.profile.hor_res = BSP_LCD_H_RES;
    display_config.profile.ver_res = BSP_LCD_V_RES;
    display_config.profile.buffer_height = strip_height;
    display_config.profile.use_psram = false;
    display_config.profile.require_double_buffer = true;
    display_config.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE;
    auto* display = esp_lv_adapter_register_display(&display_config);
    if (!display) { ESP_LOGE(tag, "Internal display buffer allocation failed"); return nullptr; }
    // CO5300 requires even start / odd end coordinates, as in the pinned BSP.
    lv_display_add_event_cb(display, round_area, LV_EVENT_INVALIDATE_AREA, nullptr);
    bsp_display_cfg_t touch_config{};
    touch_config.touch_flags.swap_xy = 1;
    touch_config.touch_flags.mirror_y = 1;
    esp_lcd_touch_handle_t touch = nullptr;
    if (!success(bsp_touch_new(&touch_config, &touch), "Touch init")) return nullptr;
    esp_lv_adapter_touch_config_t touch_adapter{};
    touch_adapter.disp = display;
    touch_adapter.handle = touch;
    touch_adapter.scale.x = touch_adapter.scale.y = 1.0f;
    touch_adapter.multi_touch.mode = ESP_LV_ADAPTER_TOUCH_MODE_SINGLE;
    touch_adapter.multi_touch.pointers = 1;
    auto* touch_input = esp_lv_adapter_register_touch(&touch_adapter);
    if (!touch_input) {
        ESP_LOGE(tag, "Touch adapter registration failed");
        return nullptr;
    }
    if (!success(esp_lv_adapter_start(), "LVGL task start")) return nullptr;
    ESP_LOGI(tag, "Two internal DMA strips: %u bytes each", panel_config.max_transfer_sz);
    monitor_panel = panel;
    monitor_io = io; monitor_display = display;
    monitor_touch = touch_input;
    return display;
}

bool set_monitor_brightness(unsigned brightness) {
    return monitor_panel && brightness <= 100 &&
        success(esp_lcd_panel_co5300_set_brightness(monitor_panel, brightness), "Panel brightness");
}

bool set_monitor_rotation(DisplayTurn turn, unsigned visible_brightness) {
    // The base panel uses MADCTL 0xA0. Compose the inverse of LVGL's touch
    // transform with that panel orientation. Square coordinates need no gaps.
    constexpr lv_display_rotation_t rotation[]{LV_DISPLAY_ROTATION_0, LV_DISPLAY_ROTATION_90,
        LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270};
    constexpr uint8_t madctl[]{0xA0, 0xC0, 0x60, 0x00};
    const auto index = static_cast<unsigned>(turn);
    if (lv_display_get_rotation(monitor_display) == rotation[index] ||
        lv_indev_get_state(monitor_touch) == LV_INDEV_STATE_PRESSED) return true;
    struct Display {
        lv_display_rotation_t rotation;
        uint8_t madctl;
        bool rotate() {
            // The QSPI parameter transfer drains preceding pixel writes.
            if (!success(esp_lcd_panel_io_tx_param(monitor_io, 0x02003600, &madctl, 1), "Panel rotation")) return false;
            lv_display_set_rotation(monitor_display, rotation);
            lv_obj_invalidate(lv_display_get_screen_active(monitor_display));
            return true;
        }
        bool draw_first_frame() { return redraw_monitor_frame(); }
        bool set_brightness(unsigned value) { return set_monitor_brightness(value); }
        void wait() { vTaskDelay(pdMS_TO_TICKS(16)); }
    } display{rotation[index], madctl[index]};
    const bool rotated = animate_screen_rotation(display, visible_brightness);
    if (visible_brightness != 0) lv_indev_wait_release(monitor_touch);
    if (rotated) ESP_LOGI(tag, "Screen rotation=%u animated=%u", index * 90, visible_brightness != 0);
    return rotated;
}

bool reveal_monitor_display(unsigned brightness) {
    // Keep the worker and touch callbacks out of the SPI transaction pool for
    // the entire reveal, including the fade and any fail-dark cleanup.
    DisplayLock lock(1000);
    if (!lock.acquired() || !monitor_panel || !monitor_display) return false;
    struct Display {
        bool draw_first_frame() { return redraw_monitor_frame(); }
        bool set_brightness(unsigned value) {
            // Synchronous parameter transfer drains preceding queued SPI pixel
            // transfers, including the final partial strip of the first frame.
            return set_monitor_brightness(value);
        }
        bool turn_on() { return success(esp_lcd_panel_disp_on_off(monitor_panel, true), "Reveal display"); }
        void wait() { vTaskDelay(pdMS_TO_TICKS(20)); }
    } display;
    const bool shown = reveal_first_frame(display, brightness);
    if (!shown && monitor_panel) {
        esp_lcd_panel_disp_on_off(monitor_panel, false);
        set_monitor_brightness(0);
    }
    if (shown) ESP_LOGI(tag, "First frame revealed from0 to%u%%; no full-bright startup", brightness);
    return shown;
}

bool blank_monitor_display() {
    DisplayLock lock(1000);
    if (!lock.acquired() || !monitor_panel) return false;
    const bool dimmed=set_monitor_brightness(0);
    const bool off=success(esp_lcd_panel_disp_on_off(monitor_panel,false), "Blank display");
    return dimmed && off;
}
bool prepare_monitor_display_sleep() {
    if (!monitor_panel || !monitor_display) return false;
    // This adapter API pauses LVGL and drains pending SPI flushes before detach.
    // Panel remains allocated and can receive its driver's documented sleep call.
    return success(esp_lv_adapter_sleep_prepare(), "Prepare display sleep");
}
bool cancel_monitor_display_sleep() {
    return monitor_display && success(esp_lv_adapter_sleep_recover(monitor_display, monitor_panel, monitor_io), "Cancel display sleep");
}
bool sleep_monitor_display() {
    return monitor_panel && success(esp_lcd_panel_disp_on_off(monitor_panel, false), "Display off") &&
        success(esp_lcd_panel_disp_sleep(monitor_panel, true), "Panel sleep");
}
