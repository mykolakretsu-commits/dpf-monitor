idf_component_register(SRCS "battery.cpp" "power.cpp" "power_policy.cpp" INCLUDE_DIRS "include"
    REQUIRES esp32_s3_touch_amoled_2_16 esp_driver_i2c)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
