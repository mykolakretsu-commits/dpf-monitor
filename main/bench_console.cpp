#include "bench_console.hpp"
#include "sdkconfig.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"

bool BenchConsole::open() {
#if !CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG && !CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG
    ESP_LOGW("bench", "USB console disabled in configuration");
    return false;
#endif
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG
    // Use the public interrupt-backed reader. IDF's basic nonblocking VFS read
    // does not report hardware FIFO bytes without this driver's RX ring buffer.
    if (!usb_serial_jtag_is_driver_installed()) {
        usb_serial_jtag_driver_config_t config{};
        config.tx_buffer_size = 1024;
        config.rx_buffer_size = 256;
        const auto result = usb_serial_jtag_driver_install(&config);
        if (result != ESP_OK) {
            ESP_LOGW("bench", "USB driver: %s; on-screen controls remain available", esp_err_to_name(result));
            return false;
        }
    }
    // Route console output through the same driver's TX path instead of mixing
    // direct FIFO writes with its interrupt handler. Polling RX always uses0ticks.
    usb_serial_jtag_vfs_use_driver();
    enabled_ = true;
    ESP_LOGI("field", "USB field commands: status / live / adapter / ecu / report / bind / disconnect / sound / restart / sleep / next / prev / settings");
    return true;
#endif
}
