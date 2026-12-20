#include "field_state.hpp"
#include <cassert>
#include <iostream>

int main() {
    dpf::Monitor legacy;
    dpf::DemoSource fixture;
    legacy.set_settings({47, true});
    legacy.ingest(fixture.sample(0));
    legacy.ingest(fixture.sample(60000));
    legacy.ingest(fixture.sample(420000));
    assert(legacy.snapshot(420000).history.count == 1);
    const auto bytes = legacy.encode();
    dpf::Monitor live;
    assert(migrate_display_settings(bytes.data(), bytes.size(), live));
    auto state = live.snapshot(0);
    assert(state.settings.brightness == 47 && state.settings.night_mode);
    assert(state.history.count == 0 && !state.pending);
    for (uint64_t now = 0; now < 3600000; now += 1000) {
        live.ingest(unavailable_field_sample(now));
    }
    state = live.snapshot(3600000);
    assert(state.history.count == 0 && !state.pending);
    assert(state.regeneration == dpf::RegenStatus::Unknown);
    assert(!state.sample.connected && !state.sample.soot_calculated_g.available);
    auto broken = bytes;
    broken.back() ^= 1;
    assert(!migrate_display_settings(broken.data(), broken.size(), live));
    state = live.snapshot(3600000);
    assert(state.settings.brightness == 47 && state.settings.night_mode);
    assert(state.history.count == 0);
    std::cout << "PASS: field source stays unknown; legacy import keeps display settings only\n";
}
