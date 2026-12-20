#include "dpf/live_reader.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>

namespace {
unsigned checks = 0;
void check(bool ok, const char* message) {
    ++checks;
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::abort(); }
}
dpf::elm::Reply data(uint16_t did, std::initializer_list<uint8_t> bytes) {
    dpf::elm::Reply reply; reply.status = dpf::elm::ReplyStatus::Success;
    int used = std::snprintf(reply.text, sizeof(reply.text), "7E8%02X62%04X", static_cast<unsigned>(bytes.size() + 3), did);
    for (auto byte : bytes) used += std::snprintf(reply.text + used, sizeof(reply.text) - used, "%02X", byte);
    reply.length = static_cast<size_t>(used); return reply;
}
dpf::ecu::Snapshot identity() {
    dpf::ecu::Snapshot report; report.phase = dpf::ecu::Phase::Complete;
    report.identity_matched = true; report.record_count = 3;
    const dpf::elm::Command ids[] = {dpf::elm::Command::EcuPartNumber, dpf::elm::Command::EcuSoftwareVersion, dpf::elm::Command::EcuHardwareNumber};
    const char* raw[] = {
        "7E8100D62F18730344C\n7E82139303630323751",
        "7E80762F18939353030",
        "7E8100D62F19130344C\n7E82139303733303950"
    };
    for (size_t i = 0; i < 3; ++i) {
        report.records[i].command = ids[i]; report.records[i].status = dpf::elm::ReplyStatus::Success;
        std::strcpy(report.records[i].raw, raw[i]);
    }
    return report;
}

void observed_regeneration(bool canonical_end, bool connection_gap, bool soot_fell_at_end = true, int reset_order = 0, bool unknown_during_cycle = false) {
    using namespace dpf;
    ecu::LiveReader reader;
    Monitor monitor;
    uint64_t now = 100;
    check(reader.start(identity(), now), "confirmed field ECU starts");
    const auto feed = [&](const elm::Reply& reply) {
        check(reader.ready(now), "replay obeys live cadence");
        reader.sent(now); reader.receive(reply, now);
        monitor.ingest(reader.snapshot().sample);
        now += 400;
    };
    const auto sweep = [&](const elm::Reply& raw, uint16_t soot, uint16_t distance) {
        feed(data(0x2609, {static_cast<uint8_t>(soot >> 8), static_cast<uint8_t>(soot)}));
        feed(data(0x1abe, {0, 0}));
        feed(data(0x11b2, {0x22, 0x1b}));
        feed(data(0x14f5, {0, 20}));
        feed(data(0x1aba, {static_cast<uint8_t>(distance >> 8), static_cast<uint8_t>(distance)}));
        feed(raw);
        if (reader.command() == elm::Command::DpfOutletTemperature) feed(data(0x10f9, {0x1e, 0xe5}));
        if (reader.command() == elm::Command::DpfMqbTime) feed(data(0x1ac3, {0x0b, 0x6f}));
        if (reader.command() == elm::Command::EngineOdometer) feed(data(0x16a9, {0, 2, 0x70, 0xe3}));
        if (reader.command() == elm::Command::DpfMqbOilAsh) feed(data(0x1abd, {0x18, 0x39, 0x51, 0xe7}));
    };
    sweep(data(0x1ad4, {0, 0}), 2399, 1905);
    sweep(data(0x1ad3, {0}), 2399, 1905);
    check(monitor.snapshot(now).regeneration == RegenStatus::Inactive, "fresh baseline displays inactive");
    sweep(data(0x1ad4, {0, 0x87}), 2399, 1906);
    sweep(data(0x1ad3, {8}), 2399, 1907);
    check(!monitor.snapshot(now).pending, "warmup pair does not start regeneration");
    sweep(data(0x1ad4, {2, 0x87}), 2399, 1907);
    auto active = monitor.snapshot(now);
    check(active.pending && !active.partial && active.regeneration == RegenStatus::Active,
          "field active signature starts a complete observation after warmup");
    sweep(data(0x1ad3, {8}), 1560, 1930);
    active = monitor.snapshot(now);
    check(active.duration_ms > 0 && active.soot_delta_g && *active.soot_delta_g < 0,
          "active cycle times duration and soot loss");
    check(active.sample.regeneration_progress_percent.quality(now) == Quality::Valid &&
          std::abs(active.sample.regeneration_progress_percent.value - 50) < 1,
          "midpoint of captured soot range enables estimated progress");
    if (unknown_during_cycle) {
        sweep(data(0x1ad4, {2, 0x87}), 1400, 1930);
        sweep(data(0x1ad3, {3}), 1300, 1930);
        check(monitor.snapshot(now).uncertain, "an unrecognized mid-cycle pair marks the observed duration uncertain");
        sweep(data(0x1ad4, {2, 0x87}), 1250, 1930);
        sweep(data(0x1ad3, {8}), 1200, 1930);
        // Refresh the pre-reset distance after the active pair returns.
        sweep(data(0x1ad4, {2, 0x87}), 1000, 1930);
        sweep(data(0x1ad3, {8}), 900, 1930);
    }
    if (connection_gap) {
        now += 10001;
        check(monitor.snapshot(now).regeneration == RegenStatus::Unknown, "cached raw data expires");
        reader.stop(now, "field disconnect");
        monitor.ingest(reader.snapshot().sample);
        check(reader.start(identity(), now), "reconnect starts with empty raw values");
    }
    if (canonical_end) {
        sweep(data(0x1ad4, {2, 7}), 724, 1958);
        check(monitor.snapshot(now).pending, "mixed end pair cannot close an active cycle");
        sweep(data(0x1ad3, {0}), soot_fell_at_end ? 720 : 2399, 1958);
    } else {
        const uint16_t distance = reset_order == 1 ? 0 : 1958;
        sweep(data(0x1ad4, {0, 0}), 724, distance);
        sweep(data(0x1ad3, {0}), 720, distance);
        if (reset_order != 1 && !connection_gap) {
            check(monitor.snapshot(now).pending, "zero status leaves a bounded window for a later distance reply");
            // No reset uses the unchanged counter past the confirmation deadline.
            for (unsigned i = 0; i < (reset_order == 2 ? 1u : 6u); ++i) {
                const auto pair = i % 2 == 0 ? data(0x1ad4, {0, 0}) : data(0x1ad3, {0});
                sweep(pair, 720, reset_order == 2 ? 1 : 1958);
            }
        }
        if (reset_order == 3) {
            sweep(data(0x1ad4, {0, 0}), 720, 0);
            check(monitor.snapshot(now).history.count == 1, "late reset cannot reopen the closed cycle");
        }
    }
    const auto ended = monitor.snapshot(now);
    check(ended.regeneration == RegenStatus::Inactive && !ended.pending && ended.history.count == 1,
          "return to inactive closes observation once");
    const bool complete = !connection_gap && ((canonical_end && soot_fell_at_end) || reset_order == 1 || reset_order == 2);
    check(ended.history.records[0].outcome == (complete ? Outcome::Complete : Outcome::Uncertain),
          "only uninterrupted captured end pattern completes a cycle");
    check(!ended.sample.regeneration_progress_percent.available, "no progress outside the active phase");
    if (complete) {
        const auto expected_interval = reset_order == 1 ? 193.0 : 195.8;
        check(ended.average_interval_km && std::abs(*ended.average_interval_km - expected_interval) < 1e-9,
              "fresh in-cycle distance contributes to estimated average");
        check(ended.history.records[0].candidate_odometer_km == 159971 &&
              !ended.history.records[0].distance_at_end_km, "odometer candidate is stored separately from trusted distance");
        const auto blob = monitor.encode();
        Monitor restarted;
        check(restarted.restore(blob.data(), blob.size()) == RestoreResult::Restored &&
              restarted.snapshot(0).average_interval_km == ended.average_interval_km &&
              restarted.snapshot(0).history.records[0].candidate_odometer_km == 159971,
              "odometer candidate and estimated interval survive reboot separately");
    } else {
        check(!ended.average_interval_km, "uncertain cycles do not affect average");
    }
}

void extended_readings() {
    using namespace dpf;
    ecu::LiveReader reader;
    check(reader.start(identity(), 0), "detail schedule requires a confirmed identity");
    unsigned odometer_attempts = 0, oil_ash_attempts = 0;
    for (uint64_t now = 0; now <= 65000; now += 400) {
        const auto did = ecu::command_did(reader.command());
        if (did == 0x16a9) ++odometer_attempts;
        if (did == 0x1abd) ++oil_ash_attempts;
        check(reader.ready(now), "detailed poll stays within the guarded cadence");
        reader.sent(now);
        const auto soot = static_cast<uint16_t>(2400 - now / 100);
        const auto reply = did == 0x2609 ? data(did, {static_cast<uint8_t>(soot >> 8), static_cast<uint8_t>(soot)}) :
            did == 0x1ad3 ? data(did, {0}) : did == 0x10f9 ? data(did, {0x1e, 0xe5}) :
            did == 0x1ac3 ? data(did, {0x0b, 0x6f}) :
            did == 0x1abd ? data(did, {0x18, 0x39, 0x51, 0xe7}) : data(did, {0, 0});
        reader.receive(reply, now + 120);
    }
    const auto& sample = reader.snapshot().sample;
    check(std::abs(sample.detail(DetailMetric::OutletTemperature).value - 517.8) < .001,
          "outlet field uses the source-backed EGT decoder");
    check(std::abs(sample.detail(DetailMetric::TimeSinceRegen).value - 343.01) < .01,
          "time since regeneration is measured independently of cycle timer");
    check(std::abs(sample.soot_rate_g_per_min.value + 6.0) < .011 && sample.soot_rate_g_per_min.available,
          "one-minute window yields signed soot rate");
    check(sample.detail_ranges[0].minimum < 18 && sample.detail_ranges[0].maximum == 24,
          "extrema use fresh ECU readings for the entire session");
    check(sample.mean_response_ms.available && sample.mean_response_ms.value == 120,
          "latency measures send-to-answer time excluding request spacing");
    const auto& ash = sample.detail(DetailMetric::OilAsh);
    check(oil_ash_attempts == 1 && ash.available && std::abs(ash.value - 48.4481) < .001,
          "captured DFHA Oil Ash is polled and decoded as an estimate");
    check(odometer_attempts == 1 && !sample.detail(DetailMetric::Odometer).available,
        "bad odometer payload stays unavailable and is not polled again on the same connection");
    reader.stop(66000, "disconnect");
    check(!reader.snapshot().sample.detail_ranges[0].available && !reader.snapshot().sample.soot_rate_g_per_min.available,
          "disconnect clears running extrema and rate window");
}

void unfinished_optional_detail_does_not_repeat_after_reconnect(dpf::elm::Command optional) {
    using namespace dpf;
    ecu::LiveReader reader;
    check(reader.start(identity(), 0), "start for optional detail reconnect test");
    const auto feed_other = [&](uint64_t now) {
        const auto did = ecu::command_did(reader.command());
        reader.sent(now);
        reader.receive(did == 0x1ad3 ? data(did, {0}) : data(did, {0, 0}), now);
    };
    uint64_t now = 0;
    while (reader.command() != optional && now < 30000) {
        feed_other(now);
        now += 400;
    }
    check(reader.command() == optional, "optional detail is scheduled");
    elm::Reply pending{};
    pending.status = elm::ReplyStatus::Success;
    std::strcpy(pending.text, "7E8037F2278");
    pending.length = std::strlen(pending.text);
    reader.sent(now);
    reader.receive(pending, now);
    check(!reader.snapshot().active, "unfinished optional detail discards the old stream");
    now += 400;
    check(reader.start(identity(), now), "monitoring can reconnect after optional detail pending");
    const auto until = now + 30000;
    for (; now < until; now += 400) {
        check(reader.command() != optional, "reconnected reader skips unfinished candidate");
        feed_other(now);
    }
    check(reader.snapshot().sample.soot_calculated_g.available, "regular DPF data continues after reconnect");
}
}

int main() {
    using namespace dpf;
    using C = elm::Command;
    observed_regeneration(true, false);
    observed_regeneration(false, false);
    observed_regeneration(false, false, true, 1);
    observed_regeneration(false, false, true, 1, true);
    observed_regeneration(false, false, true, 2);
    observed_regeneration(false, false, true, 3);
    observed_regeneration(false, true, true, 1);
    observed_regeneration(true, true);
    observed_regeneration(true, false, false);
    extended_readings();
    unfinished_optional_detail_does_not_repeat_after_reconnect(C::EngineOdometer);
    unfinished_optional_detail_does_not_repeat_after_reconnect(C::DpfMqbOilAsh);
    check(!ecu::decode_candidate(C::DpfMqbOilAsh, data(0x1abd, {0x18, 0x39}), 100).available,
          "oil ash rejects incomplete payload rather than displaying zero");
    // Exact two-byte payloads captured in the user's manual0.8.2 run.
    auto captured = ecu::decode_candidate(C::DpfMqbSootCalculated, data(0x2609, {0x07,0x37}), 100);
    check(captured.available && std::abs(captured.value - 18.47) < 1e-9, "captured2609 candidate signed16 /100");
    captured = ecu::decode_candidate(C::DpfMqbSootMeasured, data(0x1abe, {0xff,0xcf}), 100);
    check(captured.available && std::abs(captured.value + 0.49) < 1e-9, "captured1ABE candidate signed16 /100");
    captured = ecu::decode_candidate(C::DpfMqbDistance, data(0x1aba, {0x05,0x89}), 100);
    check(captured.available && std::abs(captured.value - 141.7) < 1e-9, "captured1ABA candidate unsigned16 /10");
    for (auto command : {C::DpfMqbSootCalculated, C::DpfMqbSootMeasured, C::DpfMqbDistance}) {
        check(!ecu::decode_candidate(command, data(ecu::command_did(command), {0,0,0,1}), 100).available,
              "MQB widths are exactly2, never the old four-byte distance width");
        check(!ecu::decode_candidate(command, data(0x114f, {0,1}), 100).available, "legacy DID cannot satisfy an MQB metric");
    }
    captured = ecu::decode_candidate(C::DpfMqbSootCalculated, data(0x2609, {0xff,0x9c}), 100);
    check(captured.available && captured.value == -1, "MQB calculated soot follows published signedness");
    captured = ecu::decode_candidate(C::DpfMqbDistance, data(0x1aba, {0xff,0xff}), 100);
    check(captured.available && captured.value == 6553.5, "MQB distance upper unsigned16 boundary");
    auto value = ecu::decode_candidate(C::DpfSootCalculated, data(0x114f, {0x09,0x60}), 100);
    check(value.available && std::abs(value.value - 24.0) < 1e-9 && value.timestamp_ms == 100, "source-backed calculated soot /100");
    value = ecu::decode_candidate(C::DpfSootMeasured, data(0x114e, {0xff,0x38}), 100);
    check(value.available && value.value == -2.0, "measured soot signed negative retained");
    value = ecu::decode_candidate(C::DpfInletTemperature, data(0x11b2, {0x22,0x1b}), 100);
    check(value.available && std::abs(value.value - 600.0) < 1e-9, "temperature source offset273.1");
    value = ecu::decode_candidate(C::DpfPressure, data(0x14f5, {0xff,0xff}), 100);
    check(value.available && value.value == -1.0, "pressure signed16 hPa/mbar candidate");
    value = ecu::decode_candidate(C::DpfDistance, data(0x1156, {0x01,0x12,0xd6,0x87}), 100);
    check(value.available && std::abs(value.value - 18011.783) < 1e-9, "all32 distance bits retained");
    value = ecu::decode_candidate(C::DpfDistance, data(0x1156, {0x80,0,0,0}), 100);
    check(value.available && value.value == 2147483.648, "32bit unsigned upper boundary has no signed overflow");
    for (auto reply : {data(0x114f, {0x01}), data(0x114f, {0,0,1}), data(0x114e, {0,1})})
        check(!ecu::decode_candidate(C::DpfSootCalculated, reply, 100).available, "no guessing payload width or DID");
    auto no_data = data(0x114f, {0,1}); no_data.status = elm::ReplyStatus::NoData;
    check(!ecu::decode_candidate(C::DpfSootCalculated, no_data, 100).available, "NO DATA never becomes numeric zero");

    ecu::LiveReader reader;
    auto report = identity(); report.records[1].raw[15] = '1';
    check(!reader.start(report, 0) && !reader.ready(0), "raw identity mismatch cannot start live poller");
    report = identity(); report.identity_matched = false;
    check(!reader.start(report, 0), "identity flag also required");
    report = identity();
    check(reader.start(report, 100) && reader.ready(100), "fresh confirmed identity starts poller");
    check(reader.command() == C::DpfMqbSootCalculated, "fixed first query");
    reader.sent(100); check(!reader.ready(10000), "one outstanding query");
    reader.receive(data(0x2609, {0x09,0x60}), 150);
    check(!reader.ready(399) && reader.ready(400), "250ms minimum spacing after response");
    check(reader.snapshot().sample.experimental && reader.snapshot().sample.connected, "explicit experimental live sample");
    check(reader.snapshot().sample.soot_load(150).value == 100, "24 grams equals the field load reference");
    check(!reader.snapshot().sample.soot_load(150 + kMaxAgeMs + 1).available, "no load from stale soot");
    uint64_t now = 400;
    const C commands[] = {C::DpfMqbSootMeasured, C::DpfInletTemperature, C::DpfPressure, C::DpfMqbDistance};
    const auto replies = {data(0x1abe, {0xff,0x38}), data(0x11b2, {0x22,0x1b}), data(0x14f5, {0,20}), data(0x1aba, {0x03,0xe8})};
    size_t index = 0;
    for (const auto& reply : replies) {
        check(reader.command() == commands[index++], "fixed five metric list");
        reader.sent(now); reader.receive(reply, now); now += 250;
    }
    check(reader.command() == C::DpfRegenStatusRaw, "first5metric sweep ends with one raw status read");
    reader.sent(now); reader.receive(data(0x1ad4, {0,0}), now); now += 250;
    check(reader.snapshot().regen_raw[0].raw[0] && reader.snapshot().sample.regeneration == RegenStatus::Unknown,
          "zero raw status retained without inferring inactive");
    check(reader.command() == C::DpfMqbSootCalculated, "raw read returns to normal5metrics");
    for (unsigned i=0;i<5;++i) { reader.sent(now); reader.receive(no_data, now); now+=250; }
    check(reader.command() == C::DpfRegenLevelRaw, "second sweep alternates to raw level");
    reader.sent(now); reader.receive(data(0x1ad3, {0xff}), now); now+=250;
    check(reader.snapshot().sample.regeneration == RegenStatus::Unknown, "nonzero level never starts regeneration");
    check(!ecu::decode_candidate(C::DpfRegenStatusRaw, data(0x1ad4,{0,1}), now).available,
          "raw status has no numerical or automatic regen decoder");
    // Restore the5metric fixture after the diagnostic cadence test.
    reader.stop(now, "test"); reader.start(identity(),now);
    const auto cycle = {data(0x2609,{0x09,0x60}),data(0x1abe,{0xff,0x38}),data(0x11b2,{0x22,0x1b}),data(0x14f5,{0,20}),data(0x1aba,{0x03,0xe8})};
    for(const auto& r:cycle) {reader.sent(now);reader.receive(r,now);now+=250;}
    reader.sent(now);reader.receive(data(0x1ad4,{0,0}),now);now+=250;

    check(reader.snapshot().sample.distance_since_regen_km.value == 100, "distance updated in km");
    Monitor monitor;
    check(!monitor.ingest(reader.snapshot().sample), "candidate measurements create no cycle event");
    reader.sent(now); reader.receive(no_data, now);
    check(!reader.snapshot().sample.soot_calculated_g.available, "failed next read clears previous value");
    check(reader.snapshot().sample.soot_measured_g.available, "other metric remains independent");
    check(reader.snapshot().sample.soot_measured_g.quality(now + kMaxAgeMs + 1) == Quality::Stale, "old values expire by original receive time");
    monitor.ingest(reader.snapshot().sample);
    const auto state = monitor.snapshot(now);
    check(state.regeneration == RegenStatus::Unknown && state.history.count == 0 && !state.pending && state.duration_ms == 0, "no inferred regeneration, timer or fake history");
    reader.stop(now + 1, "Disconnected");
    check(!reader.ready(now + 10000) && !reader.snapshot().active && !reader.snapshot().sample.connected, "disconnect stops all polling");
    check(!reader.snapshot().sample.soot_measured_g.available, "disconnect clears cached numbers");
    const auto revision = reader.snapshot().revision;
    reader.receive(data(0x114e, {0,1}), now + 2);
    check(reader.snapshot().revision == revision, "late reply cannot revive disconnected values");
    check(reader.start(identity(), now), "new confirmed live fixture");
    auto rejected = no_data;
    rejected.status = elm::ReplyStatus::Success;
    std::strcpy(rejected.text, "7E8037F2278\n7E8037F2231"); rejected.length = std::strlen(rejected.text);
    reader.sent(now); reader.receive(rejected, now);
    check(reader.snapshot().active && !reader.snapshot().sample.soot_calculated_g.available,
          "final NRC31 clears only the rejected value and permits next metric");
    check(reader.command() == C::DpfMqbSootMeasured, "negative final reply completes the outstanding request");
    std::strcpy(rejected.text, "7E8037F2278"); rejected.length = std::strlen(rejected.text);
    reader.sent(now); reader.receive(rejected, now+250);
    check(!reader.snapshot().active && !reader.ready(now+10000), "pending without final reply stops live polling");
    check(!reader.snapshot().sample.connected && reader.snapshot().latest[1].raw[0], "stop clears numbers but retains diagnostic bytes");
    // Both raw candidates are temporarily unavailable: back off independently,
    // while repeated5metric sweeps continue without polling the rejected DID.
    check(reader.start(identity(),now),"fresh connection resets raw scheduling");
    for(unsigned sweep=0;sweep<2;++sweep){
        for(const auto& r:cycle){reader.sent(now);reader.receive(r,now);now+=250;}
        check(reader.command()==(sweep?C::DpfRegenLevelRaw:C::DpfRegenStatusRaw),"raw candidates alternate");
        std::strcpy(rejected.text,"7E8037F2231");rejected.length=std::strlen(rejected.text);
        reader.sent(now);reader.receive(rejected,now);now+=250;
    }
    for(unsigned sweep=0;sweep<5;++sweep){
        for(const auto& r:cycle){check(ecu::command_did(reader.command())!=0x1ad4&&ecu::command_did(reader.command())!=0x1ad3,"60s raw failure backoff preserves normal polling");reader.sent(now);reader.receive(r,now);now+=250;}
        check(reader.command()==C::DpfMqbSootCalculated,"both failed candidates skipped until retry deadline");
    }
    now+=60000;
    for(const auto& r:cycle){reader.sent(now);reader.receive(r,now);now+=250;}
    check(reader.command()==C::DpfRegenStatusRaw,"raw candidate becomes eligible after bounded retry interval");
    std::strcpy(rejected.text,"7E8037F2278");rejected.length=std::strlen(rejected.text);
    reader.sent(now);reader.receive(rejected,now);
    check(!reader.snapshot().active && reader.snapshot().regen_raw[0].raw[0],"pending-only raw read stops link and retains evidence");
    std::printf("Live TEST reader: %u checks passed (synthetic fixtures)\n", checks);
}
