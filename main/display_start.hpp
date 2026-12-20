#pragma once
#include "orientation.hpp"
#include "lvgl.h"

lv_display_t* start_monitor_display();
bool reveal_monitor_display(unsigned brightness);
bool set_monitor_brightness(unsigned brightness);
// Caller holds DisplayLock.
bool set_monitor_rotation(DisplayTurn turn, unsigned visible_brightness);
// Main task only, outside the LVGL lock. Prepare pauses/drains/detaches; cancel
// rebinds the existing live panel when persistence or USB confirmation fails.
bool blank_monitor_display();
bool prepare_monitor_display_sleep();
bool cancel_monitor_display_sleep();
bool sleep_monitor_display();
