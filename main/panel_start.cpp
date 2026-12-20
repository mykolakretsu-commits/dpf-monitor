#include "panel_start.hpp"
#include "panel_profile.hpp"
#include "bsp/esp-bsp.h"
#include "esp_lcd_co5300.h"
#include "driver/spi_master.h"
#include "esp_log.h"

bool new_dark_monitor_panel(unsigned transfer_size, esp_lcd_panel_handle_t* panel, esp_lcd_panel_io_handle_t* io) {
    // Exact BSP2.0.1 QSPI wiring/configuration. Keep owned handles so brightness
    // calls use the checked CO5300 API, without BSP's full-bright init behavior.
    spi_bus_config_t bus{};
    bus.sclk_io_num = BSP_LCD_PCLK;
    bus.data0_io_num = BSP_LCD_DATA0; bus.data1_io_num = BSP_LCD_DATA1;
    bus.data2_io_num = BSP_LCD_DATA2; bus.data3_io_num = BSP_LCD_DATA3;
    bus.data4_io_num = bus.data5_io_num = bus.data6_io_num = bus.data7_io_num = -1;
    bus.max_transfer_sz = static_cast<int>(transfer_size);
    esp_err_t result = spi_bus_initialize(BSP_LCD_SPI_NUM, &bus, SPI_DMA_CH_AUTO);
    if (result != ESP_OK) return false;
    esp_lcd_panel_io_spi_config_t config{};
    config.cs_gpio_num = BSP_LCD_CS; config.dc_gpio_num = -1;
    config.spi_mode = 0; config.pclk_hz = 40 * 1000 * 1000;
    config.lcd_cmd_bits = 32; config.lcd_param_bits = 8;
    config.flags.quad_mode = 1;
    config.trans_queue_depth = 3;
    esp_lcd_panel_io_handle_t local_io = nullptr;
    esp_lcd_panel_handle_t local_panel = nullptr;
    result = esp_lcd_new_panel_io_spi(static_cast<esp_lcd_spi_bus_handle_t>(BSP_LCD_SPI_NUM), &config, &local_io);
    static std::array<co5300_lcd_init_cmd_t, monitor_panel_profile.size()> commands;
    for (size_t i=0; i<commands.size(); ++i) {
        const auto& item = monitor_panel_profile[i];
        commands[i] = {item.command, item.data.data(), item.size, item.delay_ms};
    }
    co5300_vendor_config_t vendor{};
    vendor.init_cmds = commands.data(); vendor.init_cmds_size = commands.size();
    vendor.flags.use_qspi_interface = 1;
    esp_lcd_panel_dev_config_t device{};
    device.reset_gpio_num = BSP_LCD_RST;
    device.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    device.bits_per_pixel = BSP_LCD_BITS_PER_PIXEL;
    device.vendor_config = &vendor;
    if (result == ESP_OK) result = esp_lcd_new_panel_co5300(local_io, &device, &local_panel);
    if (result == ESP_OK) result = esp_lcd_panel_reset(local_panel);
    if (result == ESP_OK) result = esp_lcd_panel_init(local_panel);
    if (result == ESP_OK) result = esp_lcd_panel_disp_on_off(local_panel, false);
    if (result == ESP_OK) { *panel = local_panel; *io = local_io; return true; }
    ESP_LOGE("monitor_panel", "Dark panel init failed: %s", esp_err_to_name(result));
    if (local_panel) esp_lcd_panel_del(local_panel);
    if (local_io) esp_lcd_panel_io_del(local_io);
    spi_bus_free(BSP_LCD_SPI_NUM);
    return false;
}
