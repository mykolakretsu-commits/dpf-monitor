idf_component_register(SRCS "key_policy.cpp" "board_keys.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES driver freertos esp_timer)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
