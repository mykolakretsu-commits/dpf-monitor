#include "sleep_control.hpp"
#include "display_start.hpp"
#include "dpf/power.hpp"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_attr.h"
#include "esp_timer.h"
namespace {
constexpr uint32_t trace_magic=0x44504654;
RTC_NOINIT_ATTR SleepTrace trace;
RTC_NOINIT_ATTR uint32_t pause_cookie;
bool retained() { return esp_reset_reason()!=ESP_RST_POWERON; }
}
SleepTrace monitor_sleep_trace() { return trace.magic==trace_magic?trace:SleepTrace{}; }
bool monitor_was_parked() {
    return retained() && trace.magic==trace_magic && (trace.phase==7 || trace.phase==5);
}
void mark_monitor_reconnect_complete() { if(trace.magic==trace_magic)trace.phase=6; }
bool monitor_automation_paused() { return retained() && pause_cookie==0x50415553; }
void set_monitor_automation_paused(bool paused) { pause_cookie=paused?0x50415553:0; }
void set_monitor_parked(bool parked,dpf::UsbPower usb) {
    if (trace.magic != trace_magic) trace = {trace_magic, 0, 0, 0, 0, 0, 0};
    trace.phase=parked?7:4;
    trace.usb=static_cast<uint32_t>(usb);
}
void monitor_recovery_sleep(dpf::UsbPower usb) {
    // A half-stopped radio cannot be reused. Restart parked, with no timer
    // permission to reconnect. Main then enters ordinary local-PMU standby.
    set_monitor_parked(true,usb);
    gpio_set_level(BSP_POWER_AMP_IO,0);
    esp_restart();
}
bool enter_monitor_sleep(dpf::SleepReason reason,dpf::UsbPower initial_usb) {
    trace={trace_magic,7,0,0,0,static_cast<uint32_t>(initial_usb),static_cast<uint32_t>(reason)};
    if(esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL)!=ESP_OK ||
       esp_sleep_enable_ext1_wakeup_io(1ULL<<GPIO_NUM_18,ESP_EXT1_WAKEUP_ANY_LOW)!=ESP_OK ||
       esp_sleep_enable_timer_wakeup(1000000)!=ESP_OK)return false;
    if(gpio_set_direction(BSP_POWER_AMP_IO,GPIO_MODE_OUTPUT)!=ESP_OK ||
       gpio_set_level(BSP_POWER_AMP_IO,0)!=ESP_OK || !sleep_monitor_display())return false;
    ESP_LOGI("field","SLEEP_ENTER mode=LIGHT poll_ms=1000 parked=1 radio_retry=0");
    usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));
    dpf::WakePolicy wake(initial_usb);dpf::LowBatteryPolicy low;
    const auto start=esp_timer_get_time();
    for(;;){
        const auto began=esp_timer_get_time();
        const auto result=esp_light_sleep_start();
        trace.elapsed_ms=static_cast<uint32_t>((esp_timer_get_time()-began)/1000);
        ++trace.cycles;trace.cause=static_cast<uint32_t>(esp_sleep_get_wakeup_cause());
        if(result!=ESP_OK)return false;
        const auto battery=dpf::board_battery_read();const auto usb=dpf::usb_power(battery);
        trace.usb=static_cast<uint32_t>(usb);
        const bool key=esp_sleep_get_wakeup_cause()==ESP_SLEEP_WAKEUP_EXT1;
        if(wake.update(usb,key,static_cast<uint64_t>((esp_timer_get_time()-start)/1000))==dpf::WakeAction::Resume){
            set_monitor_parked(false,usb);
            ESP_LOGI("field","SLEEP_WAKE reason=%s",key?"KEY3":"USB_EDGE");
            usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(100));esp_restart();
        }
        if(low.update(battery,static_cast<uint64_t>(esp_timer_get_time()/1000))) {
            if(dpf::board_request_battery_power_off())vTaskDelay(pdMS_TO_TICKS(250));
        }
        // Timer checks board PMU only. No BLE initialization, connection or CAN.
    }
}
