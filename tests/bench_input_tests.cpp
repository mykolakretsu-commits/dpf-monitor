#include "bench_input.hpp"
#include <cassert>
#include <iostream>

BenchCommand feed(BenchInput& input, const char* text) {
    BenchCommand result = BenchCommand::None;
    for (; *text; ++text) {
        const auto next = input.feed(*text);
        if (next != BenchCommand::None) result = next;
    }
    return result;
}
int main() {
    BenchInput input;
    assert(feed(input, "status\r\n") == BenchCommand::Status);
    assert(feed(input, "  adapter  \n") == BenchCommand::Adapter);
    assert(feed(input, "selftest\n") == BenchCommand::Unknown);
    assert(feed(input, "bind\n") == BenchCommand::Bind);
    assert(feed(input, "ecu\n") == BenchCommand::Ecu);
    assert(feed(input, "live\n") == BenchCommand::Live);
    assert(feed(input, "report\n") == BenchCommand::Report);
    assert(feed(input, "trace\n") == BenchCommand::Trace);
    assert(feed(input, "ref_active\n") == BenchCommand::ReferenceActive);
    assert(feed(input, "ref_inactive\n") == BenchCommand::ReferenceInactive);
    assert(feed(input, "221AD4\n") == BenchCommand::Unknown);
    assert(feed(input, "22114F\n") == BenchCommand::Unknown);
    assert(feed(input, "disconnect\n") == BenchCommand::Disconnect);
    assert(feed(input, "next\n") == BenchCommand::Next);
    assert(feed(input, "prev\n") == BenchCommand::Previous);
    assert(feed(input, "settings\n") == BenchCommand::Settings);
    assert(feed(input, "sound\n") == BenchCommand::Sound);
    assert(feed(input, "restart\n") == BenchCommand::Restart);
    assert(feed(input, "sleep\n") == BenchCommand::Sleep);
    assert(feed(input, "sleep_probe\n") == BenchCommand::SleepProbe);
    assert(feed(input, "help\n") == BenchCommand::Help);
    assert(feed(input, "\r\n") == BenchCommand::None);
    assert(feed(input, "ATZ\n") == BenchCommand::Unknown);
    assert(feed(input, "status;restart\n") == BenchCommand::Unknown);
    assert(feed(input, "so") == BenchCommand::None);
    assert(feed(input, "und\r") == BenchCommand::Sound);
    for (int i=0; i<200; ++i) assert(input.feed('x') == BenchCommand::None);
    assert(input.feed('\n') == BenchCommand::Overflow);
    assert(feed(input, "status\n") == BenchCommand::Status);
    assert(feed(input, "sound\033\n") == BenchCommand::Unknown);
    assert(feed(input, "restart\n") == BenchCommand::Restart);
    std::cout << "PASS: bounded USB bench commands, fragments, CRLF, invalid input and recovery\n";
}
