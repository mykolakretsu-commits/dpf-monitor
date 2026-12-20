#include "dpf/live_reader.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
namespace dpf::ecu {
namespace {
using C = elm::Command;
constexpr C commands[] = {C::DpfMqbSootCalculated, C::DpfMqbSootMeasured,
    C::DpfInletTemperature, C::DpfPressure, C::DpfMqbDistance};
constexpr C raw_commands[] = {C::DpfRegenStatusRaw, C::DpfRegenLevelRaw};
constexpr C detail_commands[] = {C::DpfOutletTemperature, C::DpfMqbTime, C::EngineOdometer, C::DpfMqbOilAsh};
constexpr DetailMetric extra_metrics[] = {DetailMetric::OutletTemperature, DetailMetric::TimeSinceRegen, DetailMetric::Odometer, DetailMetric::OilAsh};
constexpr uint64_t kOilAshPollIntervalMs = 60000;
static_assert(std::size(detail_commands) == kPolledDetailCount && std::size(extra_metrics) == kPolledDetailCount);
// Matches the observed pairs for 04L906027Q / 9500, documented in docs/regen-recording.md.
constexpr uint32_t idle_pair = 0x000000;
constexpr uint32_t active_pair = 0x028708;
constexpr uint32_t completed_pair = 0x020700;
constexpr double observed_end_soot_g = 7.20;
constexpr auto kEndConfirmationMs = kRegenerationRawMaxAgeMs;
constexpr double kResetDistanceMaxKm = 1.0;
constexpr double kResetDistanceMinDropKm = 1.0;

bool preparing(uint32_t pair) {
    switch (pair) {
    case 0x000008: case 0x008508: case 0x008500: case 0x000500:
    case 0x008700: case 0x008708: case 0x028700: return true;
    default: return false;
    }
}

}
Metric decode_candidate(C command, const elm::Reply& reply, uint64_t now) {
    const bool supported = command == C::DpfSootCalculated || command == C::DpfSootMeasured ||
        command == C::DpfInletTemperature || command == C::DpfPressure || command == C::DpfDistance ||
        command == C::DpfMqbSootCalculated || command == C::DpfMqbSootMeasured || command == C::DpfMqbDistance ||
        command == C::DpfOutletTemperature || command == C::DpfMqbTime || command == C::EngineOdometer || command == C::DpfMqbOilAsh;
    if (!supported) return {};
    const auto parsed = parse_can_reply(reply, command_did(command));
    const size_t expected = (command == C::DpfDistance || command == C::EngineOdometer || command == C::DpfMqbOilAsh) ? 4 : 2;
    if (parsed.kind != ReplyKind::Positive || parsed.length != expected) return {};
    uint32_t number = 0;
    for (size_t i = 0; i < expected; ++i) number = (number << 8) | parsed.bytes[i];
    const uint32_t low16 = number & 0xffff;
    const int32_t signed16 = low16 >= 32768 ? static_cast<int32_t>(low16) - 65536 : static_cast<int32_t>(low16);
    double value;
    // Sources and exact payload widths: docs/live-test.md. None of these
    // coefficients is yet validated for the user's ODX/software version.
    switch (command) {
    case C::DpfSootCalculated: value = number / 100.0; break;
    case C::DpfSootMeasured: value = signed16 / 100.0; break;
    case C::DpfMqbSootCalculated:
    case C::DpfMqbSootMeasured: value = signed16 / 100.0; break;
    case C::DpfInletTemperature:
    case C::DpfOutletTemperature: value = number / 10.0 - 273.1; break;
    case C::DpfPressure: value = signed16; break; // hPa equals mbar exactly.
    case C::DpfDistance: value = number / 1000.0; break;
    case C::DpfMqbDistance: value = number / 10.0; break;
    case C::DpfMqbTime: value = number * (127.998 * 60.0 / 65535.0); break;
    case C::DpfMqbOilAsh:
        // OBDb Passat MQB 1ABD. Grams are provisional until checked against
        // a contemporaneous reference reading on this ECU.
        value = number * (0.0011921 / 10000.0);
        break;
    case C::EngineOdometer:
        if (number == 0 || number > kMaxOdometerKm) return {};
        value = number; // OBDb Passat 16A9 is a 32-bit kilometre count.
        break;
    default: return {};
    }
    return Metric::reading(value, now);
}
LiveReader::LiveReader() { stop(0, "Waiting for vehicle data"); }
bool LiveReader::start(const Snapshot& identity, uint64_t now) {
    stop(now, "ECU identity not confirmed");
    if (!identity_confirmed(identity)) return false;
    snapshot_.latest = {}; snapshot_.regen_raw = {}; snapshot_.detail_raw = {}; ++snapshot_.connection_id;
    snapshot_.active = true; snapshot_.sample.connected = true;
    next_ms_ = now; index_ = raw_next_ = 0; raw_slot_ = -1; raw_retry_after_.fill(now);
    detail_next_ = 0;
    detail_retry_after_.fill(now + 10000);
    for (size_t i = 0; i < detail_retry_after_.size(); ++i) {
        if (omit_after_reconnect_[i]) detail_retry_after_[i] = UINT64_MAX;
    }
    std::snprintf(snapshot_.message, sizeof(snapshot_.message), "Vehicle data / calibration pending");
    ++snapshot_.revision; return true;
}
void LiveReader::stop(uint64_t now, const char* message) {
    snapshot_.active = false; snapshot_.sample = {}; snapshot_.sample.experimental = true;
    snapshot_.sample.timestamp_ms = now;
    regeneration_fields_ = {};
    regeneration_start_soot_g_.reset();
    last_active_distance_ = {};
    distance_reset_at_.reset();
    idle_transition_at_.reset();
    awaiting_ = false; raw_slot_ = detail_slot_ = -1;
    first_soot_ = soot_count_ = timed_replies_ = 0;
    std::snprintf(snapshot_.message, sizeof(snapshot_.message), "%s", message ? message : "Monitoring stopped");
    ++snapshot_.revision;
}

void LiveReader::schedule_detail(uint64_t now) {
    for (size_t offset = 0; offset < detail_retry_after_.size(); ++offset) {
        const auto slot = (detail_next_ + offset) % detail_retry_after_.size();
        if (now < detail_retry_after_[slot]) continue;
        detail_slot_ = static_cast<int>(slot);
        detail_next_ = (slot + 1) % detail_retry_after_.size();
        break;
    }
}

void LiveReader::observe_soot(const Metric& current) {
    auto& rate = snapshot_.sample.soot_rate_g_per_min;
    rate = {};
    const auto at = [&](size_t offset) -> Metric& { return soot_window_[(first_soot_ + offset) % soot_window_.size()]; };
    if (!current.available || (soot_count_ && at(soot_count_ - 1).quality(current.timestamp_ms) != Quality::Valid)) {
        first_soot_ = soot_count_ = 0;
    }
    if (!current.available) return;
    const auto drop_first = [&] { first_soot_ = (first_soot_ + 1) % soot_window_.size(); --soot_count_; };
    if (soot_count_ == soot_window_.size()) drop_first();
    at(soot_count_++) = current;
    constexpr uint64_t minute_ms = 60000;
    if (current.timestamp_ms < minute_ms || soot_count_ < 2) return;
    const auto target = current.timestamp_ms - minute_ms;
    while (soot_count_ > 2 && at(1).timestamp_ms <= target) drop_first();
    const auto& older = at(0);
    const auto& newer = at(1);
    if (older.timestamp_ms > target || newer.timestamp_ms <= older.timestamp_ms) return;
    const double position = static_cast<double>(target - older.timestamp_ms) / (newer.timestamp_ms - older.timestamp_ms);
    const double previous_soot = older.value + (newer.value - older.value) * position;
    rate = Metric::reading(current.value - previous_soot, current.timestamp_ms);
}

void LiveReader::observe_detail(DetailMetric kind, const Metric& reading, uint64_t now) {
    auto& sample = snapshot_.sample;
    sample.detail(kind) = reading;
    if (kind == DetailMetric::CalculatedSoot) observe_soot(reading);
    if (!reading.available) return;
    sample.detail_ranges[static_cast<size_t>(kind)].observe(reading.value);
    if (now < sent_at_ms_) return;
    auto& latency = sample.mean_response_ms;
    if (timed_replies_ < UINT32_MAX) ++timed_replies_;
    const double duration = static_cast<double>(now - sent_at_ms_);
    latency = Metric::reading(latency.value + (duration - latency.value) / timed_replies_, now);
}

void LiveReader::update_regeneration(uint64_t now) {
    auto& sample = snapshot_.sample;
    const auto previous = sample.regeneration_fresh(now) ? sample.regeneration : RegenStatus::Unknown;
    const auto& [status, level] = regeneration_fields_;
    const bool paired = status.quality(now, kRegenerationRawMaxAgeMs) == Quality::Valid &&
        level.quality(now, kRegenerationRawMaxAgeMs) == Quality::Valid;
    const auto pair = (static_cast<uint32_t>(status.value) << 8) | static_cast<uint32_t>(level.value);
    auto next = RegenStatus::Unknown;
    bool idle_reset_confirmed = false;
    if (paired) {
        // Both replies are fresh, but they arrive on different sweeps. Allow
        // either half of the transition to zero to arrive first.
        const bool idle_transition = pair == idle_pair || pair == 0x000008 || pair == 0x028700;
        if (previous == RegenStatus::Active && idle_transition) {
            if (!idle_transition_at_) idle_transition_at_ = now;
            const bool waiting = now - *idle_transition_at_ < kEndConfirmationMs;
            const auto& distance = sample.distance_since_regen_km;
            idle_reset_confirmed = waiting && pair == idle_pair && distance_reset_at_ &&
                now - *distance_reset_at_ <= kEndConfirmationMs &&
                distance.quality(now, kEndConfirmationMs) == Quality::Valid && distance.value <= kResetDistanceMaxKm;
            if (idle_reset_confirmed || (pair == idle_pair && !waiting)) next = RegenStatus::Inactive;
            else if (waiting) next = RegenStatus::Active;
        } else {
            idle_transition_at_.reset();
            // Legacy end pattern: wait for the other half without renewing
            // the prior observation.
            if (previous == RegenStatus::Active && pair == 0x020708) return;
            if (pair == active_pair) next = RegenStatus::Active;
            else if (pair == idle_pair || pair == completed_pair ||
                     (previous == RegenStatus::Inactive && preparing(pair))) next = RegenStatus::Inactive;
        }
    }
    sample.estimated_regeneration_interval_km = {};
    sample.regeneration_end_confirmed = false;
    sample.regeneration_counter_reset_confirmed = idle_reset_confirmed;
    const auto& soot = sample.soot_calculated_g;
    if (next != RegenStatus::Active) {
        const bool soot_fell = regeneration_start_soot_g_ && soot.quality(now) == Quality::Valid &&
            soot.value < *regeneration_start_soot_g_;
        sample.regeneration_end_confirmed = next == RegenStatus::Inactive && previous == RegenStatus::Active &&
            (idle_reset_confirmed || (pair == completed_pair && soot_fell));
        if (idle_reset_confirmed) {
            // The interval is derived at confirmation from the fresh reading
            // captured before the counter reset, not the new near-zero value.
            sample.estimated_regeneration_interval_km = Metric::reading(last_active_distance_.value, now);
        } else if (sample.regeneration_end_confirmed) {
            sample.estimated_regeneration_interval_km = last_active_distance_;
        }
        regeneration_start_soot_g_.reset();
        last_active_distance_ = {};
        distance_reset_at_.reset();
        idle_transition_at_.reset();
    } else if (previous != RegenStatus::Active) {
        regeneration_start_soot_g_.reset();
        last_active_distance_ = {};
        distance_reset_at_.reset();
        idle_transition_at_.reset();
        if (previous == RegenStatus::Inactive && soot.quality(now) == Quality::Valid)
            regeneration_start_soot_g_ = soot.value;
    }
    sample.regeneration = next;
    // A distance reply (or expiration of the window) can resolve a pair
    // whose raw timestamps have not changed. Publish the decision time so
    // Monitor can distinguish this transition from a contradictory duplicate.
    const bool resolved_idle = pair == idle_pair && previous == RegenStatus::Active && next == RegenStatus::Inactive;
    sample.regeneration_timestamp_ms = resolved_idle ? now : std::max(status.timestamp_ms, level.timestamp_ms);
    sample.regeneration_raw_since_ms = std::min(status.timestamp_ms, level.timestamp_ms);
}

void LiveReader::update_regeneration_metrics(uint64_t now) {
    auto& sample = snapshot_.sample;
    sample.regeneration_progress_percent = {};
    if (sample.regeneration != RegenStatus::Active || !sample.regeneration_fresh(now)) return;
    const auto& soot = sample.soot_calculated_g;
    if (regeneration_start_soot_g_ && *regeneration_start_soot_g_ > observed_end_soot_g &&
        soot.quality(now) == Quality::Valid) {
        const auto percent = 100 * (*regeneration_start_soot_g_ - soot.value) /
            (*regeneration_start_soot_g_ - observed_end_soot_g);
        sample.regeneration_progress_percent = Metric::reading(std::clamp(percent, 0.0, 99.0), soot.timestamp_ms);
    }
}
void LiveReader::observe_regeneration_distance(const Metric& distance, uint64_t now) {
    const auto& sample = snapshot_.sample;
    if (sample.regeneration != RegenStatus::Active || !sample.regeneration_fresh(now) ||
        distance.quality(now) != Quality::Valid) return;
    if (distance_reset_at_ && now - *distance_reset_at_ <= kEndConfirmationMs &&
        distance.value <= kResetDistanceMaxKm) return;
    distance_reset_at_.reset();
    if (last_active_distance_.quality(now, kEndConfirmationMs) == Quality::Valid &&
        distance.value <= kResetDistanceMaxKm &&
        last_active_distance_.value - distance.value >= kResetDistanceMinDropKm) {
        distance_reset_at_ = now;
        return;
    }
    if (distance.value > 0) last_active_distance_ = distance;
}
bool LiveReader::ready(uint64_t now) const { return snapshot_.active && !awaiting_ && now >= next_ms_; }
C LiveReader::command() const {
    if (!snapshot_.active) return static_cast<C>(255);
    if (raw_slot_ >= 0) return raw_commands[raw_slot_];
    if (detail_slot_ >= 0) return detail_commands[detail_slot_];
    return commands[index_];
}
void LiveReader::sent(uint64_t now) {
    if (!snapshot_.active) return;
    awaiting_ = true;
    sent_at_ms_ = now;
}
void LiveReader::omit_unfinished_optional_detail() {
    if (!awaiting_ || detail_slot_ < 0) return;
    const auto detail = command();
    if (detail == C::EngineOdometer || detail == C::DpfMqbOilAsh)
        omit_after_reconnect_[detail_slot_] = true;
}

void LiveReader::receive(const elm::Reply& reply, uint64_t now) {
    if (!snapshot_.active || !awaiting_) return;
    const int raw_slot = raw_slot_;
    const int detail_slot = detail_slot_;
    auto& raw = raw_slot >= 0 ? snapshot_.regen_raw[raw_slot] :
        detail_slot >= 0 ? snapshot_.detail_raw[detail_slot] : snapshot_.latest[index_];
    raw.command = command(); raw.status = reply.status; raw.timestamp_ms = now;
    const auto length = std::min(reply.length, elm::kMaxReplyBytes);
    std::memcpy(raw.raw, reply.text, length); raw.raw[length] = 0;
    const auto parsed = parse_can_reply(reply, command_did(command()));
    if (parsed.kind == ReplyKind::Pending) {
        omit_unfinished_optional_detail();
        stop(now, "ECU pending (78) without final reply; reconnect to Vgate");
        return;
    }
    if (raw_slot >= 0) {
        const bool valid_width = parsed.kind == ReplyKind::Positive && parsed.length == (raw_slot == 0 ? 2u : 1u);
        regeneration_fields_[raw_slot] = valid_width ? Metric::reading(
            raw_slot == 0 ? (parsed.bytes[0] << 8) | parsed.bytes[1] : parsed.bytes[0], now) : Metric{};
        update_regeneration(now);
        raw_retry_after_[raw_slot] = now + (valid_width ? 0 : 60000);
        raw_slot_ = -1;
        schedule_detail(now);
    } else if (detail_slot >= 0) {
        const auto reading = decode_candidate(command(), reply, now);
        const auto metric = extra_metrics[detail_slot];
        observe_detail(metric, reading, now);
        const auto delay = metric == DetailMetric::OilAsh ? kOilAshPollIntervalMs : reading.available ? 0 : 60000;
        detail_retry_after_[detail_slot] = now + delay;
        if (metric == DetailMetric::Odometer && !reading.available) {
            // An unsupported odometer stays unavailable for this BLE link.
            detail_retry_after_[detail_slot] = UINT64_MAX;
        }
        detail_slot_ = -1;
    } else {
        const auto metric = static_cast<DetailMetric>(index_);
        const auto reading = decode_candidate(command(), reply, now);
        observe_detail(metric, reading, now);
        if (metric == DetailMetric::Distance) observe_regeneration_distance(reading, now);
        index_ = (index_ + 1) % snapshot_.latest.size();
        if (!index_) for (size_t offset = 0; offset < 2; ++offset) {
            const size_t slot = (raw_next_ + offset) % 2;
            if (now >= raw_retry_after_[slot]) {
                raw_slot_ = static_cast<int>(slot); raw_next_ = (slot + 1) % 2; break;
            }
        }
        if (!index_ && raw_slot_ < 0) schedule_detail(now);
    }
    if (raw_slot < 0 && idle_transition_at_) update_regeneration(now);
    snapshot_.sample.timestamp_ms = now;
    update_regeneration_metrics(now);
    ++snapshot_.revision; awaiting_ = false; next_ms_ = now + 250;
}
}
