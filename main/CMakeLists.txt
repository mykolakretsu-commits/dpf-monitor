idf_component_register(SRCS "main.cpp" "panel_start.cpp" "sleep_control.cpp" "power_log.cpp" "history_store.cpp" "adapter_store.cpp" "ecu_store.cpp" "regen_raw_store.cpp" "ble_report_store.cpp" "display_start.cpp" "preferences_store.cpp" "bench_console.cpp" "board_orientation.cpp" "psram_heap.cpp"
    INCLUDE_DIRS "."
    REQUIRES dpf_core dpf_ui dpf_ble dpf_prefs dpf_elm dpf_audio dpf_input dpf_power json nvs_flash esp_timer esp_hw_support esp_driver_usb_serial_jtag esp_driver_spi esp_driver_i2c esp_lcd_co5300 esp32_s3_touch_amoled_2_16 esp_lvgl_adapter)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=heap_caps_add_region_with_caps")
