#pragma once
#include "bench_input.hpp"
#include "driver/usb_serial_jtag.h"

class BenchConsole {
public:
    bool open();
    // Main calls at most once per iteration, with a bounded64-byte work budget.
    template<class Handler> void poll(Handler handler) {
        if (!enabled_) return;
        char bytes[64];
        const auto count = usb_serial_jtag_read_bytes(bytes, sizeof(bytes), 0);
        for (int i = 0; i < count; ++i) {
            const auto command = input_.feed(bytes[i]);
            if (command != BenchCommand::None) handler(command);
        }
    }
private:
    bool enabled_ = false;
    BenchInput input_;
};
