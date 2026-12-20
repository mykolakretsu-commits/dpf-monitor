#include "panel_profile.hpp"
#include <cassert>
#include <cstdio>

int main() {
    bool zero_brightness = false, columns = false, rows = false;
    for (const auto& command : monitor_panel_profile) {
        assert(command.command != 0x29); // No emission before the first UI frame.
        if (command.command == 0x51) {
            assert(command.size == 1 && command.data[0] == 0);
            zero_brightness = true;
        }
        if (command.command == 0x2A) columns = command.size == 4 && command.data[2] == 1 && command.data[3] == 0xDF;
        if (command.command == 0x2B) rows = command.size == 4 && command.data[2] == 1 && command.data[3] == 0xDF;
    }
    assert(zero_brightness && columns && rows);
    std::puts("PASS: board panel initializes dark with full480x480 address range");
}
