idf_component_register(SRCS "ble_model.cpp" "ble.cpp"
    INCLUDE_DIRS "include"
    REQUIRES dpf_ecu
    PRIV_REQUIRES bt freertos esp_timer dpf_elm)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
