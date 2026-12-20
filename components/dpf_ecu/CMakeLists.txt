idf_component_register(SRCS "ecu_probe.cpp" "live_reader.cpp" "regen_log.cpp" INCLUDE_DIRS "include" REQUIRES dpf_elm dpf_core)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)
