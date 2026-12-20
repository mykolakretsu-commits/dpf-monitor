#include "save_schedule.hpp"
#include <cassert>
#include <cstdio>

int main() {
    SaveSchedule schedule;
    assert(!schedule.due(0, false));
    schedule.event();
    assert(schedule.due(0, true));
    schedule.attempted(true, 0);
    assert(!schedule.due(1, true));
    // A quick completed cycle must be committed even just after the start write.
    schedule.event();
    assert(schedule.due(100, false));
    schedule.attempted(true, 100);
    assert(!schedule.due(14999, true));
    assert(schedule.due(15100, true));
    schedule.attempted(true, 15100);
    assert(!schedule.due(40000, false));

    schedule.settings_edited(40000);
    assert(!schedule.due(40999, false));
    schedule.settings_edited(40999);
    assert(!schedule.due(41998, false));
    assert(schedule.due(41999, false));
    schedule.attempted(false, 41999);
    assert(!schedule.due(43998, false));
    assert(schedule.due(43999, false));
    schedule.attempted(true, 43999);
    assert(!schedule.due(44000, false));

    // An urgent cycle edge is not held behind the settings debounce.
    schedule.settings_edited(45000);
    schedule.event();
    assert(schedule.due(45001, true));
    schedule.attempted(false, 45001);
    schedule.event();
    assert(!schedule.due(45002, false));
    assert(schedule.due(47001, false));
    schedule.attempted(true, 47001);
    std::puts("PASS: immediate cycle writes, settings debounce, checkpoints and failure retries");
}
