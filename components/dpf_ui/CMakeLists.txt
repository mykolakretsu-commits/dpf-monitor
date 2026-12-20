idf_component_register(SRCS "ui.cpp" INCLUDE_DIRS "include" REQUIRES dpf_prefs dpf_core dpf_ble dpf_power dpf_audio lvgl)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
