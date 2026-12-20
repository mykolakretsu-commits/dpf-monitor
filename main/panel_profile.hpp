#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

struct MonitorPanelCommand {
    uint8_t command;
    std::array<uint8_t,4> data;
    size_t size;
    unsigned delay_ms;
};
// Waveshare BSP2.0.1 lcd_init_cmds, preserving timing/orientation/address range.
// Only changes:0x51 starts at0 and0x29 is omitted until a complete UI frame exists.
inline constexpr std::array<MonitorPanelCommand,14> monitor_panel_profile{{
    {0x11, {}, 0, 600},
    {0xFE, {0x20}, 1, 0}, {0x19, {0x10}, 1, 0}, {0x1C, {0xA0}, 1, 0},
    {0xFE, {0x00}, 1, 0}, {0xC4, {0x80}, 1, 0}, {0x3A, {0x55}, 1, 0},
    {0x35, {0x00}, 1, 0}, {0x53, {0x20}, 1, 0}, {0x51, {0x00}, 1, 0},
    {0x63, {0xFF}, 1, 0}, {0x2A, {0,0,1,0xDF}, 4, 0},
    {0x2B, {0,0,1,0xDF}, 4, 0}, {0x36, {0xA0}, 1, 0}
}};
