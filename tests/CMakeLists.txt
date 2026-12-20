cmake_minimum_required(VERSION 3.16)
project(dpf_ui_host LANGUAGES C CXX)
set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT DEFINED LVGL_DIR OR NOT EXISTS "${LVGL_DIR}/lvgl.h")
    message(FATAL_ERROR "Pass -DLVGL_DIR=/path/to/lvgl v9.3.0")
endif()
set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_LIST_DIR}/lv_conf.h" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
option(DPF_SANITIZE "Enable host address and undefined behavior sanitizers" OFF)
if(DPF_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
endif()
add_subdirectory("${LVGL_DIR}" lvgl)
add_executable(render_ui render_ui.cpp
    ../components/dpf_prefs/preferences.cpp
    ../components/dpf_core/core.cpp
    ../components/dpf_ui/ui.cpp)
target_include_directories(render_ui PRIVATE
    ../components/dpf_core/include ../components/dpf_ui/include
    ../components/dpf_ble/include ../components/dpf_prefs/include ../components/dpf_power/include
    ../components/dpf_audio/include)
target_compile_options(render_ui PRIVATE -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti)
target_link_libraries(render_ui PRIVATE lvgl)

add_executable(preferences_tests preferences_tests.cpp ../components/dpf_prefs/preferences.cpp)
target_include_directories(preferences_tests PRIVATE ../components/dpf_prefs/include)
target_compile_options(preferences_tests PRIVATE -Wall -Wextra -Wpedantic -Werror -fno-exceptions -fno-rtti)
enable_testing()
add_test(NAME preferences COMMAND preferences_tests)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/screens")
add_test(NAME ui_behavior COMMAND render_ui "${CMAKE_CURRENT_BINARY_DIR}/screens")
