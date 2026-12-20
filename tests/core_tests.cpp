#include "dpf/core.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

namespace {
int tests = 0;
void check(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expression);
        std::exit(1);
    }
}
#define CHECK(x) check(static_cast<bool>(x), #x, __LINE__)
#define TEST(name) void name()

dpf::Sample sample(uint64_t time, dpf::RegenStatus status,
                   double distance = 1000.0, double soot = 24.0) {
    dpf::Sample result;
    result.timestamp_ms = time;
    result.connected = true;
    result.regeneration = status;
    result.regeneration_timestamp_ms = time;
    result.soot_calculated_g = dpf::Metric::reading(soot, time);
    result.soot_measured_g = dpf::Metric::reading(soot - 0.5, time);
    result.temperature_c = dpf::Metric::reading(600.0, time);
    result.differential_pressure_mbar = dpf::Metric::reading(17.0, time);
    result.distance_since_regen_km = dpf::Metric::reading(250.0, time);
    result.total_distance_km = dpf::Metric::reading(distance, time);
    return result;
}

void cycle(dpf::Monitor& monitor, uint64_t time, double distance) {
    monitor.ingest(sample(time, dpf::RegenStatus::Inactive, distance));
    monitor.ingest(sample(time + 1000, dpf::RegenStatus::Active, distance));
    monitor.ingest(sample(time + 2000, dpf::RegenStatus::Active, distance + 0.5));
    monitor.ingest(sample(time + 3000, dpf::RegenStatus::Inactive, distance + 1.0));
}

TEST(metric_quality) {
    CHECK(dpf::Metric{}.quality(10) == dpf::Quality::Unavailable);
    const auto metric = dpf::Metric::reading(-1.2, 100);
    CHECK(metric.quality(100) == dpf::Quality::Valid);
    CHECK(metric.quality(5100) == dpf::Quality::Valid);
    CHECK(metric.quality(5101) == dpf::Quality::Stale);
    CHECK(metric.quality(99) == dpf::Quality::Invalid);
    CHECK(dpf::Metric::reading(std::numeric_limits<double>::quiet_NaN(), 0)
              .quality(0) == dpf::Quality::Invalid);
    CHECK(dpf::Metric::reading(std::numeric_limits<double>::infinity(), 0)
              .quality(0) == dpf::Quality::Invalid);
}

TEST(fully_observed_cycle) {
    dpf::Monitor monitor;
    CHECK(!monitor.ingest(sample(0, dpf::RegenStatus::Inactive)));
    CHECK(monitor.ingest(sample(1000, dpf::RegenStatus::Active)));
    CHECK(!monitor.ingest(sample(2000, dpf::RegenStatus::Active, 1000, 20)));
    const auto active = monitor.snapshot(2500);
    CHECK(active.regeneration == dpf::RegenStatus::Active);
    CHECK(active.pending && !active.partial && !active.uncertain);
    CHECK(active.duration_ms == 1500);
    CHECK(active.soot_delta_g && *active.soot_delta_g == -4.0);
    CHECK(monitor.ingest(sample(3000, dpf::RegenStatus::Inactive, 1001, 19)));
    const auto ended = monitor.snapshot(3000);
    CHECK(!ended.pending);
    CHECK(ended.history.count == 1);
    CHECK(ended.history.records[0].outcome == dpf::Outcome::Complete);
    CHECK(ended.history.records[0].duration_ms == 2000);
    CHECK(!ended.history.records[0].interval_km);
}

TEST(boot_active_is_partial) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Active));
    CHECK(monitor.snapshot(0).partial);
    monitor.ingest(sample(1000, dpf::RegenStatus::Inactive));
    CHECK(monitor.snapshot(1000).history.records[0].outcome == dpf::Outcome::Partial);
}

TEST(disconnect_does_not_complete) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Inactive));
    monitor.ingest(sample(1000, dpf::RegenStatus::Active));
    monitor.ingest(sample(2000, dpf::RegenStatus::Active));
    auto dropped = sample(3000, dpf::RegenStatus::Inactive);
    dropped.connected = false;
    CHECK(monitor.ingest(dropped));
    auto view = monitor.snapshot(3000);
    CHECK(view.regeneration == dpf::RegenStatus::Unknown);
    CHECK(view.pending && view.uncertain && view.history.count == 0);
    CHECK(view.duration_ms == 1000);
    monitor.ingest(sample(10000, dpf::RegenStatus::Active));
    monitor.ingest(sample(11000, dpf::RegenStatus::Inactive));
    view = monitor.snapshot(11000);
    CHECK(view.history.count == 1);
    CHECK(view.history.records[0].outcome == dpf::Outcome::Uncertain);
    CHECK(view.history.records[0].duration_ms == 2000);
}

TEST(stale_and_missing_status_are_unknown) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Inactive));
    monitor.ingest(sample(1000, dpf::RegenStatus::Active));
    CHECK(monitor.snapshot(6001).regeneration == dpf::RegenStatus::Unknown);
    CHECK(!monitor.snapshot(6001).soot_delta_g);
    auto stale = sample(7000, dpf::RegenStatus::Inactive);
    stale.regeneration_timestamp_ms = 1000;
    monitor.ingest(stale);
    CHECK(monitor.snapshot(7000).pending);
    monitor.ingest(sample(8000, dpf::RegenStatus::Inactive));
    CHECK(monitor.snapshot(8000).history.records[0].outcome == dpf::Outcome::Uncertain);
}

TEST(unobserved_gap_is_uncertain) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Inactive));
    monitor.ingest(sample(1000, dpf::RegenStatus::Active));
    monitor.ingest(sample(9000, dpf::RegenStatus::Inactive));
    const auto view = monitor.snapshot(9000);
    CHECK(view.history.records[0].outcome == dpf::Outcome::Uncertain);
    CHECK(view.history.records[0].duration_ms == 0);
}

TEST(nonfinite_soot_never_produces_delta) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Inactive));
    monitor.ingest(sample(1000, dpf::RegenStatus::Active, 1000,
                          std::numeric_limits<double>::quiet_NaN()));
    monitor.ingest(sample(2000, dpf::RegenStatus::Active, 1000, 10));
    CHECK(!monitor.snapshot(2000).soot_delta_g);
    dpf::Monitor second;
    second.ingest(sample(0, dpf::RegenStatus::Inactive));
    second.ingest(sample(1000, dpf::RegenStatus::Active));
    second.ingest(sample(2000, dpf::RegenStatus::Active, 1000,
                         std::numeric_limits<double>::infinity()));
    CHECK(!second.snapshot(2000).soot_delta_g);
}

TEST(intervals_and_average) {
    dpf::Monitor monitor;
    cycle(monitor, 0, 1000);
    cycle(monitor, 5000, 1300);
    cycle(monitor, 10000, 1700);
    const auto view = monitor.snapshot(13000);
    CHECK(view.history.count == 3);
    CHECK(view.history.records[0].interval_km == 400.0);
    CHECK(view.history.records[1].interval_km == 300.0);
    CHECK(view.average_interval_km == 350.0);
}

TEST(reset_and_missing_distance_do_not_invent_intervals) {
    dpf::Monitor monitor;
    cycle(monitor, 0, 1000);
    cycle(monitor, 10000, 20);
    CHECK(!monitor.snapshot(13000).history.records[0].interval_km);
    monitor.ingest(sample(20000, dpf::RegenStatus::Inactive, 100));
    monitor.ingest(sample(21000, dpf::RegenStatus::Active, 100));
    auto end = sample(22000, dpf::RegenStatus::Inactive, 100);
    end.total_distance_km.available = false;
    monitor.ingest(end);
    CHECK(!monitor.snapshot(22000).history.records[0].interval_km);
    cycle(monitor, 30000, 400);
    CHECK(!monitor.snapshot(33000).history.records[0].interval_km);
}

TEST(uncertain_cycle_breaks_distance_anchor) {
    dpf::Monitor monitor;
    cycle(monitor, 0, 1000);
    monitor.ingest(sample(10000, dpf::RegenStatus::Inactive, 1100));
    monitor.ingest(sample(11000, dpf::RegenStatus::Active, 1100));
    auto gap = sample(12000, dpf::RegenStatus::Unknown, 1100);
    gap.connected = false;
    monitor.ingest(gap);
    monitor.ingest(sample(13000, dpf::RegenStatus::Inactive, 1101));
    cycle(monitor, 20000, 1400);
    CHECK(!monitor.snapshot(23000).history.records[0].interval_km);
}

TEST(retains_last_fifty) {
    dpf::Monitor monitor;
    for (uint64_t index = 0; index < 52; ++index) {
        cycle(monitor, index * 5000, 1000.0 + static_cast<double>(index) * 100);
    }
    const auto view = monitor.snapshot(258000);
    CHECK(view.history.count == 50);
    CHECK(view.history.records.front().id == 52);
    CHECK(view.history.records.back().id == 3);
    CHECK(view.average_interval_km == 100.0);
    const auto bytes = monitor.encode();
    CHECK(bytes.size() > 1024);
    dpf::Monitor target;
    CHECK(target.restore(bytes.data(), bytes.size()) == dpf::RestoreResult::Restored);
    CHECK(target.snapshot(0).history.records.back().id == 3);
    CHECK(target.encode() == bytes);
}

TEST(persistence_roundtrip_and_namespace) {
    CHECK(std::strcmp(dpf::kDemoNamespace, dpf::kLiveNamespace) != 0);
    dpf::Monitor source;
    cycle(source, 0, 1000);
    cycle(source, 5000, 1400);
    CHECK(source.set_settings({35, true}));
    const auto bytes = source.encode();
    CHECK(bytes.size() < 2048);
    dpf::Monitor target;
    CHECK(target.restore(bytes.data(), bytes.size()) == dpf::RestoreResult::Restored);
    const auto view = target.snapshot(0);
    CHECK(view.history.count == 2);
    CHECK(view.history.records[0].interval_km == 400.0);
    CHECK(view.settings.brightness == 35 && view.settings.night_mode);
    CHECK(!view.pending && view.regeneration == dpf::RegenStatus::Unknown);
    CHECK(target.encode() == bytes);
}

TEST(restores_legacy_history_without_inventing_odometer) {
    constexpr uint8_t legacy[] = {
        0x44,0x50,0x46,0x44,0x01,0x00,0x00,0x00,0x20,0x00,0x00,0x00,
        0x25,0x00,0x02,0x00,0x00,0x00,0x00,0x01,0x01,0x00,0x00,0x00,
        0x00,0x50,0xf8,0x0c,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x9a,
        0x99,0x99,0x99,0x99,0x79,0x68,0x40,0x00,0x67,0xfe,0x45,0x03,
    };
    dpf::Monitor monitor;
    CHECK(monitor.restore(legacy, sizeof(legacy)) == dpf::RestoreResult::Restored);
    dpf::Snapshot view;
    monitor.snapshot(0, view);
    CHECK(view.history.count == 1 && view.settings.brightness == 37);
    CHECK(view.history.records[0].interval_km == 195.8);
    CHECK(!view.history.records[0].candidate_odometer_km);
    CHECK(!view.history.records[0].distance_at_end_km);
    const auto migrated = monitor.encode();
    CHECK(monitor.restore(migrated.data(), migrated.size()) == dpf::RestoreResult::Restored);
    CHECK(monitor.snapshot(0).history.records[0].interval_km == 195.8);
}

TEST(persistence_rejects_corruption_transactionally) {
    dpf::Monitor monitor;
    cycle(monitor, 0, 1000);
    const auto pristine = monitor.encode();
    for (std::size_t index = 0; index < pristine.size(); ++index) {
        auto damaged = pristine;
        damaged[index] ^= 0x40;
        CHECK(monitor.restore(damaged.data(), damaged.size()) == dpf::RestoreResult::Invalid);
        CHECK(monitor.encode() == pristine);
    }
    for (std::size_t size = 0; size < pristine.size(); ++size) {
        CHECK(monitor.restore(pristine.data(), size) == dpf::RestoreResult::Invalid);
    }
    auto extra = pristine;
    extra.push_back(0);
    CHECK(monitor.restore(extra.data(), extra.size()) == dpf::RestoreResult::Invalid);
    CHECK(monitor.restore(nullptr, pristine.size()) == dpf::RestoreResult::Invalid);
}

TEST(reboot_interrupts_active_without_joining_clocks) {
    dpf::Monitor source;
    source.ingest(sample(1000000, dpf::RegenStatus::Inactive));
    source.ingest(sample(1001000, dpf::RegenStatus::Active));
    source.ingest(sample(1003000, dpf::RegenStatus::Active));
    const auto bytes = source.encode();
    dpf::Monitor restored;
    CHECK(restored.restore(bytes.data(), bytes.size()) == dpf::RestoreResult::RestoredInterrupted);
    auto view = restored.snapshot(0);
    CHECK(!view.pending);
    CHECK(view.history.count == 1);
    CHECK(view.history.records[0].outcome == dpf::Outcome::Interrupted);
    CHECK(view.history.records[0].duration_ms == 2000);
    restored.ingest(sample(1000, dpf::RegenStatus::Active));
    CHECK(restored.snapshot(1000).partial);
    const auto persisted = restored.encode();
    dpf::Monitor again;
    CHECK(again.restore(persisted.data(), persisted.size()) == dpf::RestoreResult::RestoredInterrupted);
    CHECK(again.snapshot(0).history.count == 2);
}

TEST(settings_are_bounded_and_change_detected) {
    dpf::Monitor monitor;
    CHECK(!monitor.set_settings({70, false}));
    CHECK(!monitor.set_settings({0, false}));
    CHECK(!monitor.set_settings({101, false}));
    CHECK(monitor.set_settings({5, true}));
    CHECK(monitor.snapshot(0).settings.brightness == 5);
    CHECK(!monitor.set_settings({5, true}));
}

TEST(backwards_samples_do_not_close_cycle) {
    dpf::Monitor monitor;
    monitor.ingest(sample(10000, dpf::RegenStatus::Inactive));
    monitor.ingest(sample(11000, dpf::RegenStatus::Active));
    CHECK(!monitor.ingest(sample(1000, dpf::RegenStatus::Inactive)));
    CHECK(monitor.snapshot(11000).pending);
    CHECK(monitor.snapshot(11000).history.count == 0);
}

TEST(regeneration_flag_timestamp_cannot_go_backwards) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Inactive));
    monitor.ingest(sample(1000, dpf::RegenStatus::Active));
    auto older_flag = sample(2000, dpf::RegenStatus::Inactive);
    older_flag.regeneration_timestamp_ms = 500;
    monitor.ingest(older_flag);
    const auto view = monitor.snapshot(2000);
    CHECK(view.pending && view.history.count == 0);
    CHECK(view.regeneration == dpf::RegenStatus::Unknown);
    monitor.ingest(sample(3000, dpf::RegenStatus::Inactive));
    CHECK(monitor.snapshot(3000).history.records[0].outcome == dpf::Outcome::Uncertain);
}

TEST(equal_timestamp_contradictory_flag_is_unknown) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Inactive));
    monitor.ingest(sample(1000, dpf::RegenStatus::Active));
    auto contradictory = sample(2000, dpf::RegenStatus::Inactive);
    contradictory.regeneration_timestamp_ms = 1000;
    monitor.ingest(contradictory);
    auto view = monitor.snapshot(2000);
    CHECK(view.regeneration == dpf::RegenStatus::Unknown);
    CHECK(view.pending && view.uncertain && view.history.count == 0);
    // Reject it again after previous_status has become Unknown: remember the
    // last accepted flag independently of the current connection/status view.
    contradictory.timestamp_ms = 2500;
    monitor.ingest(contradictory);
    view = monitor.snapshot(2500);
    CHECK(view.regeneration == dpf::RegenStatus::Unknown);
    CHECK(view.pending && view.history.count == 0);
    monitor.ingest(sample(3000, dpf::RegenStatus::Inactive));
    view = monitor.snapshot(3000);
    CHECK(view.history.count == 1);
    CHECK(view.history.records[0].outcome == dpf::Outcome::Uncertain);
}

TEST(equal_timestamp_same_flag_is_accepted) {
    dpf::Monitor monitor;
    monitor.ingest(sample(0, dpf::RegenStatus::Inactive));
    auto repeated_idle = sample(500, dpf::RegenStatus::Inactive);
    repeated_idle.regeneration_timestamp_ms = 0;
    monitor.ingest(repeated_idle);
    CHECK(monitor.snapshot(500).regeneration == dpf::RegenStatus::Inactive);
    monitor.ingest(sample(1000, dpf::RegenStatus::Active));
    auto repeated_active = sample(2000, dpf::RegenStatus::Active);
    repeated_active.regeneration_timestamp_ms = 1000;
    monitor.ingest(repeated_active);
    auto view = monitor.snapshot(2000);
    CHECK(view.regeneration == dpf::RegenStatus::Active);
    CHECK(view.pending && !view.uncertain && !view.partial);
    CHECK(view.duration_ms == 1000);
    monitor.ingest(sample(3000, dpf::RegenStatus::Inactive));
    view = monitor.snapshot(3000);
    CHECK(view.history.count == 1);
    CHECK(view.history.records[0].outcome == dpf::Outcome::Complete);
}

void repair_crc(std::vector<uint8_t>& bytes) {
    uint32_t result = 0xffffffffU;
    for (std::size_t i = 0; i + 4 < bytes.size(); ++i) {
        result ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            result = (result >> 1U) ^ ((result & 1U) ? 0xedb88320U : 0U);
        }
    }
    result = ~result;
    for (unsigned byte = 0; byte < 4; ++byte) {
        bytes[bytes.size() - 4 + byte] = static_cast<uint8_t>(result >> (byte * 8));
    }
}

TEST(persistence_rejects_crc_valid_malformed_values) {
    dpf::Monitor monitor;
    cycle(monitor, 0, 1000);
    const auto pristine = monitor.encode();
    // Offsets below are the current little-endian wire layout.
    // Recompute CRC so these tests reach the parser's semantic validation.
    for (const auto offset : {std::size_t{4}, std::size_t{12}, std::size_t{13},
                              std::size_t{18}, std::size_t{27}, std::size_t{32},
                              std::size_t{41}, std::size_t{50}, std::size_t{51}, std::size_t{52}}) {
        auto forged = pristine;
        forged[offset] = 255;
        repair_crc(forged);
        CHECK(monitor.restore(forged.data(), forged.size()) == dpf::RestoreResult::Invalid);
        CHECK(monitor.encode() == pristine);
    }
    for (const auto offset : {std::size_t{19}, std::size_t{42}}) {
        auto forged = pristine;
        // IEEE-754 quiet NaN, little endian.
        for (unsigned byte = 0; byte < 8; ++byte) forged[offset + byte] = 0;
        forged[offset + 6] = 0xf8;
        forged[offset + 7] = 0x7f;
        repair_crc(forged);
        CHECK(monitor.restore(forged.data(), forged.size()) == dpf::RestoreResult::Invalid);
    }
    auto zero_id = pristine;
    for (std::size_t index = 28; index < 32; ++index) zero_id[index] = 0;
    repair_crc(zero_id);
    CHECK(monitor.restore(zero_id.data(), zero_id.size()) == dpf::RestoreResult::Invalid);
}

TEST(demo_scenarios_and_complete_cycle) {
    dpf::DemoSource source;
    CHECK(source.scenario() == dpf::Scenario::Automatic);
    CHECK(source.sample(0).regeneration == dpf::RegenStatus::Inactive);
    source.set_scenario(dpf::Scenario::Regeneration, 1000);
    CHECK(source.sample(2000).regeneration == dpf::RegenStatus::Active);
    source.set_scenario(dpf::Scenario::Disconnected, 3000);
    CHECK(!source.sample(4000).connected);
    source.set_scenario(dpf::Scenario::Recovery, 4000);
    CHECK(source.sample(5000).connected);
    source.set_scenario(dpf::Scenario::Normal, 5000);
    CHECK(source.sample(6000).regeneration == dpf::RegenStatus::Inactive);
    source.set_scenario(dpf::Scenario::Automatic, 10000);
    dpf::Monitor monitor;
    bool saw_active = false;
    bool saw_dropout = false;
    for (uint64_t time = 10000; time <= 2000000; time += 1000) {
        const auto reading = source.sample(time);
        saw_active = saw_active || reading.regeneration == dpf::RegenStatus::Active;
        saw_dropout = saw_dropout || !reading.connected;
        monitor.ingest(reading);
    }
    const auto view = monitor.snapshot(2000000);
    CHECK(saw_active && saw_dropout);
    CHECK(view.history.count > 0);
    bool saw_complete = false;
    for (std::size_t index = 0; index < view.history.count; ++index) {
        saw_complete = saw_complete || view.history.records[index].outcome == dpf::Outcome::Complete;
    }
    CHECK(saw_complete);
}

TEST(automatic_demo_exposes_average_before_dropout) {
    dpf::DemoSource source;
    dpf::Monitor monitor;
    for (uint64_t time = 0; time <= 1000000; time += 1000) {
        const auto reading = source.sample(time);
        CHECK(reading.connected);
        monitor.ingest(reading);
    }
    const auto view = monitor.snapshot(1000000);
    CHECK(view.history.count == 2);
    CHECK(view.history.records[0].outcome == dpf::Outcome::Complete);
    CHECK(view.history.records[1].outcome == dpf::Outcome::Complete);
    CHECK(view.history.records[0].interval_km.has_value());
    CHECK(*view.history.records[0].interval_km > 0);
    CHECK(view.average_interval_km == view.history.records[0].interval_km);
    CHECK(!view.history.records[1].interval_km);
    // Both completed cycles reduce the illustrative soot reading continuously.
    for (const auto start : {uint64_t{60000}, uint64_t{600000}}) {
        const auto beginning = source.sample(start);
        const auto middle = source.sample(start + 180000);
        const auto ending = source.sample(start + 360000);
        CHECK(beginning.soot_calculated_g.value > middle.soot_calculated_g.value);
        CHECK(middle.soot_calculated_g.value > ending.soot_calculated_g.value);
        CHECK(ending.distance_since_regen_km.value == 0);
    }
}

using Test = void (*)();
void run(const char* name, Test test) {
    test();
    ++tests;
    std::printf("PASS %s\n", name);
}
} // namespace

int main() {
#define RUN(name) run(#name, name)
    RUN(metric_quality);
    RUN(fully_observed_cycle);
    RUN(boot_active_is_partial);
    RUN(disconnect_does_not_complete);
    RUN(stale_and_missing_status_are_unknown);
    RUN(unobserved_gap_is_uncertain);
    RUN(nonfinite_soot_never_produces_delta);
    RUN(intervals_and_average);
    RUN(reset_and_missing_distance_do_not_invent_intervals);
    RUN(uncertain_cycle_breaks_distance_anchor);
    RUN(retains_last_fifty);
    RUN(persistence_roundtrip_and_namespace);
    RUN(restores_legacy_history_without_inventing_odometer);
    RUN(persistence_rejects_corruption_transactionally);
    RUN(reboot_interrupts_active_without_joining_clocks);
    RUN(settings_are_bounded_and_change_detected);
    RUN(backwards_samples_do_not_close_cycle);
    RUN(regeneration_flag_timestamp_cannot_go_backwards);
    RUN(equal_timestamp_contradictory_flag_is_unknown);
    RUN(equal_timestamp_same_flag_is_accepted);
    RUN(persistence_rejects_crc_valid_malformed_values);
    RUN(demo_scenarios_and_complete_cycle);
    RUN(automatic_demo_exposes_average_before_dropout);
    std::printf("%d tests passed\n", tests);
}
