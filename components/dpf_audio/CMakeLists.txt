idf_component_register(SRCS "audio.cpp" "sound_policy.cpp"
    INCLUDE_DIRS "include"
    REQUIRES dpf_core dpf_prefs
    EMBED_FILES "assets/regen_start.pcm" "assets/regen_complete.pcm"
        "assets/regen_start_chime.pcm" "assets/regen_complete_chime.pcm"
    PRIV_REQUIRES freertos esp_driver_i2s esp_driver_gpio esp_driver_i2c
        esp_codec_dev waveshare__esp32_s3_touch_amoled_2_16)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
