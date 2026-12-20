#include "adapter_result_schedule.hpp"
#include <cassert>
#include <iostream>
int main() {
    using Phase = dpf::BleElmPhase;
    AdapterResultSchedule schedule;
    assert(!schedule.due(Phase::Ready, false, 50));
    assert(schedule.due(Phase::Ready, true, 100));
    schedule.attempted(true,100);
    assert(!schedule.due(Phase::Ready, true,200));
    assert(schedule.due(Phase::Error, false,250)); // A final failure replaces earlier success.
    schedule.attempted(false,250);
    assert(!schedule.due(Phase::Error,false,2249));
    assert(schedule.due(Phase::Error,false,2250));
    schedule.attempted(true,2250);
    assert(!schedule.due(Phase::Error,false,3000));
    assert(!schedule.due(Phase::Connecting,false,3100));
    assert(schedule.due(Phase::Ready,true,3200));
    schedule.attempted(true,3200);
    schedule.reset();
    assert(schedule.due(Phase::Ready,true,3300));
    std::cout << "PASS: actual adapter results persist phase changes and bounded failure retries\n";
}
