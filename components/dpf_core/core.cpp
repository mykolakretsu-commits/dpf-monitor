#include "dpf/core.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

namespace dpf {
namespace {

bool fresh(uint64_t timestamp, uint64_t now) {
    return timestamp <= now && now - timestamp <= kMaxAgeMs;
}

RegenStatus status_at(const Sample& sample, uint64_t now) {
    if (!fresh(sample.timestamp_ms, now) || !sample.regeneration_fresh(now)) {
        return RegenStatus::Unknown;
    }
    switch (sample.regeneration) {
    case RegenStatus::Inactive:
    case RegenStatus::Active:
        return sample.regeneration;
    default:
        return RegenStatus::Unknown;
    }
}

std::optional<double> distance_at(const Sample& sample) {
    if (sample.connected &&
        sample.total_distance_km.quality(sample.timestamp_ms) == Quality::Valid &&
        sample.total_distance_km.value >= 0) {
        return sample.total_distance_km.value;
    }
    return std::nullopt;
}

constexpr uint16_t kVersion = 2;
constexpr std::size_t kLegacyHistoryCapacity = 10;
constexpr std::size_t kLegacyBlobBytes = 512;
// Frame, history metadata, up to 36 bytes per row, and pending checkpoint.
static_assert(16 + 16 + kHistoryCapacity * 36 + 20 <= kMaxHistoryBlobBytes);

uint32_t crc32(const uint8_t* bytes, std::size_t size) {
    uint32_t result = 0xffffffffU;
    for (std::size_t i = 0; i < size; ++i) {
        result ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            result = (result >> 1U) ^ ((result & 1U) ? 0xedb88320U : 0U);
        }
    }
    return ~result;
}

struct Writer {
    std::vector<uint8_t> bytes;
    void u8(uint8_t value) { bytes.push_back(value); }
    void u16(uint16_t value) {
        for (unsigned shift = 0; shift < 16; shift += 8) u8(static_cast<uint8_t>(value >> shift));
    }
    void u32(uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8) u8(static_cast<uint8_t>(value >> shift));
    }
    void u64(uint64_t value) {
        for (unsigned shift = 0; shift < 64; shift += 8) u8(static_cast<uint8_t>(value >> shift));
    }
    void number(double value) {
        static_assert(sizeof(double) == sizeof(uint64_t), "64-bit doubles required");
        static_assert(std::numeric_limits<double>::is_iec559, "IEEE-754 doubles required");
        uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        u64(bits);
    }
    void optional(std::optional<double> value) {
        u8(value.has_value() ? 1 : 0);
        if (value) number(*value);
    }
};

struct Reader {
    const uint8_t* bytes;
    std::size_t size;
    std::size_t offset = 0;
    bool valid = true;

    uint8_t u8() {
        if (offset >= size) {
            valid = false;
            return 0;
        }
        return bytes[offset++];
    }
    uint16_t u16() {
        uint16_t result = 0;
        for (unsigned shift = 0; shift < 16; shift += 8) result |= static_cast<uint16_t>(u8()) << shift;
        return result;
    }
    uint32_t u32() {
        uint32_t result = 0;
        for (unsigned shift = 0; shift < 32; shift += 8) result |= static_cast<uint32_t>(u8()) << shift;
        return result;
    }
    uint64_t u64() {
        uint64_t result = 0;
        for (unsigned shift = 0; shift < 64; shift += 8) result |= static_cast<uint64_t>(u8()) << shift;
        return result;
    }
    bool boolean() {
        const auto value = u8();
        if (value > 1) valid = false;
        return value == 1;
    }
    double number() {
        const uint64_t bits = u64();
        double result = 0;
        std::memcpy(&result, &bits, sizeof(result));
        if (!std::isfinite(result)) valid = false;
        return result;
    }
    std::optional<double> optional(bool nonnegative = false) {
        const bool present = boolean();
        if (!present) return std::nullopt;
        const auto value = number();
        if (nonnegative && value < 0) valid = false;
        return value;
    }
};

} // namespace

Metric Metric::reading(double value, uint64_t timestamp_ms) {
    return {value, true, timestamp_ms};
}

Quality Metric::quality(uint64_t now_ms, uint64_t max_age_ms) const {
    if (!available) return Quality::Unavailable;
    if (!std::isfinite(value) || timestamp_ms > now_ms) return Quality::Invalid;
    return now_ms - timestamp_ms <= max_age_ms ? Quality::Valid : Quality::Stale;
}

void MetricRange::observe(double value) {
    if (!std::isfinite(value)) return;
    minimum = available ? std::min(minimum, value) : value;
    maximum = available ? std::max(maximum, value) : value;
    available = true;
}

const Metric& Sample::detail(DetailMetric metric) const {
    constexpr Metric Sample::* primary[] = {&Sample::soot_calculated_g, &Sample::soot_measured_g,
        &Sample::temperature_c, &Sample::differential_pressure_mbar, &Sample::distance_since_regen_km};
    static_assert(std::size(primary) == kPrimaryDetails);
    const auto index = static_cast<std::size_t>(metric);
    return index < kPrimaryDetails ? this->*primary[index] : additional_metrics[index - kPrimaryDetails];
}

Metric& Sample::detail(DetailMetric metric) {
    return const_cast<Metric&>(static_cast<const Sample&>(*this).detail(metric));
}

Metric Sample::soot_load(uint64_t now_ms) const {
    // Field reference at the start of the observed natural DFHA cycle.
    constexpr double observed_start_g = 24.0;
    if (!connected || soot_calculated_g.quality(now_ms) != Quality::Valid) return {};
    return Metric::reading(std::max(0.0, soot_calculated_g.value) * 100.0 / observed_start_g,
        soot_calculated_g.timestamp_ms);
}

bool Sample::regeneration_fresh(uint64_t now_ms) const {
    if (!connected || regeneration_timestamp_ms > now_ms) return false;
    if (!regeneration_raw_since_ms) return fresh(regeneration_timestamp_ms, now_ms);
    return *regeneration_raw_since_ms <= regeneration_timestamp_ms &&
        now_ms - *regeneration_raw_since_ms <= kRegenerationRawMaxAgeMs;
}

void Monitor::append(Record record) {
    // Preserve a strictly increasing local identifier even after four billion
    // records. It is a display sequence, not an ECU counter.
    if (next_id_ == std::numeric_limits<uint32_t>::max()) {
        for (std::size_t i = 0; i < history_.count; ++i) {
            history_.records[i].id = static_cast<uint32_t>(history_.count - i);
        }
        next_id_ = static_cast<uint32_t>(history_.count + 1);
    }
    record.id = next_id_++;
    const auto limit = std::min(history_.count, kHistoryCapacity - 1);
    for (std::size_t i = limit; i > 0; --i) history_.records[i] = history_.records[i - 1];
    history_.records[0] = record;
    history_.count = std::min(history_.count + 1, kHistoryCapacity);
}

void Monitor::close_cycle(Outcome outcome, const Sample* ending_sample) {
    Record record;
    record.outcome = outcome;
    record.duration_ms = pending_.duration_ms;
    if (ending_sample) {
        record.distance_at_end_km = distance_at(*ending_sample);
        const auto& odo = ending_sample->detail(DetailMetric::Odometer);
        if (ending_sample->connected && !record.distance_at_end_km &&
            odo.quality(ending_sample->timestamp_ms, kAdditionalMetricMaxAgeMs) == Quality::Valid &&
            odo.value >= 1 && odo.value <= kMaxOdometerKm && std::trunc(odo.value) == odo.value) {
            record.candidate_odometer_km = static_cast<uint32_t>(odo.value);
        }
    }
    if (outcome == Outcome::Complete && record.distance_at_end_km) {
        if (previous_complete_distance_km_ &&
            *record.distance_at_end_km >= *previous_complete_distance_km_) {
            record.interval_km = *record.distance_at_end_km - *previous_complete_distance_km_;
        }
        previous_complete_distance_km_ = record.distance_at_end_km;
    } else {
        previous_complete_distance_km_.reset();
        if (outcome == Outcome::Complete && ending_sample) {
            const auto& estimate = ending_sample->estimated_regeneration_interval_km;
            if (estimate.quality(ending_sample->timestamp_ms) == Quality::Valid && estimate.value > 0)
                record.interval_km = estimate.value;
        }
    }
    append(record);
    pending_ = {};
}

bool Monitor::ingest(const Sample& incoming) {
    if (have_sample_ && incoming.timestamp_ms < sample_.timestamp_ms) return false;
    auto current_status = status_at(incoming, incoming.timestamp_ms);
    if (current_status != RegenStatus::Unknown) {
        if (have_regeneration_timestamp_ &&
            (incoming.regeneration_timestamp_ms < latest_regeneration_timestamp_ms_ ||
             (incoming.regeneration_timestamp_ms == latest_regeneration_timestamp_ms_ &&
              current_status != latest_regeneration_status_))) {
            current_status = RegenStatus::Unknown;
        } else {
            latest_regeneration_timestamp_ms_ = incoming.regeneration_timestamp_ms;
            latest_regeneration_status_ = current_status;
            have_regeneration_timestamp_ = true;
        }
    }
    const auto elapsed = have_sample_ ? incoming.timestamp_ms - sample_.timestamp_ms : 0;
    const bool continuous = have_sample_ && elapsed <= kMaxAgeMs;
    bool changed = false;

    const auto current_distance = distance_at(incoming);
    const auto old_distance = have_sample_ ? distance_at(sample_) : std::nullopt;
    if (!continuous || current_status == RegenStatus::Unknown || !current_distance ||
        (old_distance && *current_distance < *old_distance)) {
        if (previous_complete_distance_km_) changed = true;
        previous_complete_distance_km_.reset();
    }

    if (pending_.active) {
        if (!continuous || !incoming.connected) pending_.continuity_lost = true;
        if (!continuous || current_status == RegenStatus::Unknown ||
            previous_status_ == RegenStatus::Unknown) {
            changed = changed || !pending_.uncertain;
            pending_.uncertain = true;
        }
        if (continuous && previous_status_ == RegenStatus::Active &&
            current_status != RegenStatus::Unknown) {
            if (elapsed <= std::numeric_limits<uint64_t>::max() - pending_.duration_ms) {
                pending_.duration_ms += elapsed;
            } else {
                pending_.uncertain = true;
                changed = true;
            }
        }
        if (current_status == RegenStatus::Inactive) {
            // A directly observed reset confirms the end even if an earlier
            // status value was unreadable. A break in observation can join
            // separate cycles, so retain the existing gap outcome in that case.
            const bool counter_confirmed = incoming.regeneration_end_confirmed &&
                incoming.regeneration_counter_reset_confirmed && !pending_.continuity_lost &&
                previous_status_ == RegenStatus::Active;
            const bool uncertain = pending_.uncertain && !counter_confirmed;
            close_cycle(uncertain ? Outcome::Uncertain : pending_.partial ? Outcome::Partial :
                        incoming.regeneration_end_confirmed ? Outcome::Complete : Outcome::Uncertain, &incoming);
            changed = true;
        }
    } else if (current_status == RegenStatus::Active) {
        pending_.active = true;
        pending_.partial = !(continuous && previous_status_ == RegenStatus::Inactive);
        if (incoming.soot_calculated_g.quality(incoming.timestamp_ms) == Quality::Valid) {
            pending_.soot_start_g = incoming.soot_calculated_g.value;
        }
        changed = true;
    }
    sample_ = incoming;
    sample_.regeneration = current_status;
    have_sample_ = true;
    previous_status_ = current_status;
    return changed;
}

Snapshot Monitor::snapshot(uint64_t now_ms) const {
    Snapshot result;
    snapshot(now_ms, result);
    return result;
}

void Monitor::snapshot(uint64_t now_ms, Snapshot& result) const {
    result.sample = sample_;
    result.regeneration = have_sample_ ? status_at(sample_, now_ms) : RegenStatus::Unknown;
    result.pending = pending_.active;
    result.partial = pending_.partial;
    result.uncertain = pending_.uncertain ||
                       (pending_.active && result.regeneration == RegenStatus::Unknown);
    result.duration_ms = pending_.duration_ms;
    result.soot_delta_g.reset();
    result.average_interval_km.reset();
    if (pending_.active && result.regeneration == RegenStatus::Active &&
        now_ms >= sample_.timestamp_ms &&
        now_ms - sample_.timestamp_ms <= std::numeric_limits<uint64_t>::max() - result.duration_ms) {
        result.duration_ms += now_ms - sample_.timestamp_ms;
    }
    if (pending_.active && result.regeneration == RegenStatus::Active && pending_.soot_start_g &&
        sample_.soot_calculated_g.quality(now_ms) == Quality::Valid) {
        const double delta = sample_.soot_calculated_g.value - *pending_.soot_start_g;
        if (std::isfinite(delta)) result.soot_delta_g = delta;
    }
    result.history = history_;
    result.settings = settings_;
    std::size_t count = 0;
    double average = 0;
    for (std::size_t i = 0; i < history_.count; ++i) {
        const auto& record = history_.records[i];
        if (record.outcome == Outcome::Complete && record.interval_km) {
            ++count;
            average += (*record.interval_km - average) / static_cast<double>(count);
        }
    }
    if (count > 0 && std::isfinite(average)) result.average_interval_km = average;
}

bool Monitor::set_settings(Settings settings) {
    if (settings.brightness < 1 || settings.brightness > 100) return false;
    if (settings.brightness == settings_.brightness && settings.night_mode == settings_.night_mode) {
        return false;
    }
    settings_ = settings;
    return true;
}

std::vector<uint8_t> Monitor::encode() const {
    Writer payload;
    payload.u8(settings_.brightness);
    payload.u8(settings_.night_mode ? 1 : 0);
    payload.u32(next_id_);
    payload.optional(previous_complete_distance_km_);
    payload.u8(static_cast<uint8_t>(history_.count));
    for (std::size_t i = 0; i < history_.count; ++i) {
        const auto& record = history_.records[i];
        payload.u32(record.id);
        payload.u8(static_cast<uint8_t>(record.outcome));
        payload.u64(record.duration_ms);
        payload.optional(record.distance_at_end_km);
        payload.optional(record.interval_km);
        payload.u8(record.candidate_odometer_km.has_value() ? 1 : 0);
        if (record.candidate_odometer_km) payload.u32(*record.candidate_odometer_km);
    }
    payload.u8(pending_.active ? 1 : 0);
    if (pending_.active) {
        payload.u8(pending_.partial ? 1 : 0);
        payload.u8(pending_.uncertain ? 1 : 0);
        payload.u64(pending_.duration_ms);
        payload.optional(pending_.soot_start_g);
    }
    Writer frame;
    frame.u8('D'); frame.u8('P'); frame.u8('F'); frame.u8('D');
    frame.u16(kVersion);
    frame.u16(0);
    frame.u32(static_cast<uint32_t>(payload.bytes.size()));
    frame.bytes.insert(frame.bytes.end(), payload.bytes.begin(), payload.bytes.end());
    frame.u32(crc32(frame.bytes.data(), frame.bytes.size()));
    return frame.bytes;
}

RestoreResult Monitor::restore(const uint8_t* bytes, std::size_t size) {
    if (!bytes || size < 16 || size > kMaxHistoryBlobBytes) return RestoreResult::Invalid;
    Reader crc_reader{bytes + size - 4, 4};
    if (crc32(bytes, size - 4) != crc_reader.u32()) return RestoreResult::Invalid;
    Reader reader{bytes, size - 4};
    if (reader.u8() != 'D' || reader.u8() != 'P' || reader.u8() != 'F' || reader.u8() != 'D')
        return RestoreResult::Invalid;
    const auto version = reader.u16();
    if ((version != 1 && version != kVersion) || (version == 1 && size > kLegacyBlobBytes) ||
        reader.u16() != 0 || reader.u32() != size - 16) {
        return RestoreResult::Invalid;
    }
    // Keep the 50-record transaction off the embedded caller's stack.
    const std::unique_ptr<Monitor> restored(new (std::nothrow) Monitor);
    if (!restored) return RestoreResult::Invalid;
    auto& decoded = *restored;
    decoded.settings_.brightness = reader.u8();
    decoded.settings_.night_mode = reader.boolean();
    decoded.next_id_ = reader.u32();
    decoded.previous_complete_distance_km_ = reader.optional(true);
    decoded.history_.count = reader.u8();
    if (decoded.settings_.brightness < 1 || decoded.settings_.brightness > 100 ||
        decoded.next_id_ == 0 || decoded.history_.count > (version == 1 ? kLegacyHistoryCapacity : kHistoryCapacity)) {
        return RestoreResult::Invalid;
    }
    uint32_t previous_id = decoded.next_id_;
    for (std::size_t i = 0; i < decoded.history_.count; ++i) {
        auto& record = decoded.history_.records[i];
        record.id = reader.u32();
        const auto outcome = reader.u8();
        record.outcome = static_cast<Outcome>(outcome);
        record.duration_ms = reader.u64();
        record.distance_at_end_km = reader.optional(true);
        record.interval_km = reader.optional(true);
        if (version >= 2 && reader.boolean()) {
            const auto odometer = reader.u32();
            if (record.distance_at_end_km || odometer == 0 || odometer > kMaxOdometerKm) return RestoreResult::Invalid;
            record.candidate_odometer_km = odometer;
        }
        if (record.id == 0 || record.id >= previous_id || outcome > static_cast<uint8_t>(Outcome::Interrupted) ||
            (record.interval_km && (record.outcome != Outcome::Complete ||
                                    (record.distance_at_end_km && *record.interval_km > *record.distance_at_end_km)))) {
            return RestoreResult::Invalid;
        }
        previous_id = record.id;
    }
    decoded.pending_.active = reader.boolean();
    if (decoded.pending_.active) {
        decoded.pending_.partial = reader.boolean();
        decoded.pending_.uncertain = reader.boolean();
        decoded.pending_.duration_ms = reader.u64();
        decoded.pending_.soot_start_g = reader.optional();
    }
    if (!reader.valid || reader.offset != reader.size) return RestoreResult::Invalid;
    const bool interrupted = decoded.pending_.active;
    if (interrupted) decoded.close_cycle(Outcome::Interrupted, nullptr);
    *this = decoded;
    return interrupted ? RestoreResult::RestoredInterrupted : RestoreResult::Restored;
}

void DemoSource::set_scenario(Scenario scenario, uint64_t now_ms) {
    switch (scenario) {
    case Scenario::Automatic:
    case Scenario::Normal:
    case Scenario::Regeneration:
    case Scenario::Disconnected:
    case Scenario::Recovery:
        scenario_ = scenario;
        scenario_started_ms_ = now_ms;
        break;
    }
}

Sample DemoSource::sample(uint64_t now_ms) const {
    const auto elapsed = now_ms >= scenario_started_ms_ ? now_ms - scenario_started_ms_ : 0;
    // All values and timings below are fabricated UI scenarios, not vehicle
    // specifications, ECU conversion formulas or regeneration thresholds.
    constexpr uint64_t loop_ms = 1800000;
    const uint64_t phase = elapsed % loop_ms;
    bool active = false;
    bool connected = true;
    uint64_t active_elapsed = elapsed;
    uint64_t active_duration = 600000;
    double idle_soot = 18.5;
    uint64_t metric_time = now_ms;
    switch (scenario_) {
    case Scenario::Automatic:
        // Two complete cycles make the interval/average visible before the
        // third cycle demonstrates a connection gap and uncertain outcome.
        active = (phase >= 60000 && phase < 420000) ||
                 (phase >= 600000 && phase < 960000) ||
                 (phase >= 1080000 && phase < 1560000);
        connected = !(phase >= 1260000 && phase < 1320000);
        if (phase >= 1080000 && phase < 1560000) {
            active_elapsed = phase - 1080000;
            active_duration = 480000;
        } else if (phase >= 600000 && phase < 960000) {
            active_elapsed = phase - 600000;
            active_duration = 360000;
        } else if (phase >= 60000 && phase < 420000) {
            active_elapsed = phase - 60000;
            active_duration = 360000;
        } else if (phase < 60000) {
            idle_soot = 18.5 + 6.0 * static_cast<double>(phase) / 60000.0;
        } else if (phase < 600000) {
            idle_soot = 6.5 + 18.0 * static_cast<double>(phase - 420000) / 180000.0;
        } else if (phase < 1080000) {
            idle_soot = 6.5 + 18.0 * static_cast<double>(phase - 960000) / 120000.0;
        } else {
            idle_soot = 6.5 + 12.0 * static_cast<double>(phase - 1560000) / 240000.0;
        }
        if (!connected) metric_time = now_ms - (phase - 1260000);
        break;
    case Scenario::Normal:
        break;
    case Scenario::Regeneration:
    case Scenario::Recovery:
        active = true;
        break;
    case Scenario::Disconnected:
        connected = false;
        metric_time = scenario_started_ms_;
        break;
    }
    const double progress = std::min(1.0, static_cast<double>(active_elapsed) /
                                         static_cast<double>(active_duration));
    const double motion = std::sin(static_cast<double>(now_ms) / 12000.0);
    const double soot = active ? 24.5 - progress * 18.0 :
                        scenario_ == Scenario::Automatic ? idle_soot : idle_soot + motion * 0.2;
    Sample result;
    result.timestamp_ms = now_ms;
    result.connected = connected;
    result.regeneration = connected ? (active ? RegenStatus::Active : RegenStatus::Inactive) : RegenStatus::Unknown;
    result.regeneration_timestamp_ms = metric_time;
    result.soot_calculated_g = Metric::reading(soot, metric_time);
    result.soot_measured_g = Metric::reading(soot - 0.8 + motion * 0.3, metric_time);
    result.temperature_c = Metric::reading(active ? 612.0 + motion * 18.0 : 268.0 + motion * 12.0, metric_time);
    result.differential_pressure_mbar = Metric::reading(active ? 21.0 + motion * 2.0 : 12.0 + motion, metric_time);
    double since_regen = 287.0 + static_cast<double>(now_ms) / 60000.0;
    if (scenario_ == Scenario::Automatic) {
        if (phase >= 1560000) {
            since_regen = static_cast<double>(phase - 1560000) / 60000.0;
        } else if (phase >= 960000) {
            since_regen = static_cast<double>(phase - 960000) / 60000.0;
        } else if (phase >= 420000) {
            since_regen = static_cast<double>(phase - 420000) / 60000.0;
        } else if (elapsed >= loop_ms) {
            since_regen = static_cast<double>(phase + loop_ms - 1560000) / 60000.0;
        } else {
            since_regen = 287.0 + static_cast<double>(phase) / 60000.0;
        }
    }
    result.distance_since_regen_km = Metric::reading(since_regen, metric_time);
    result.total_distance_km = Metric::reading(100000.0 + static_cast<double>(now_ms) / 60000.0, metric_time);
    return result;
}

} // namespace dpf
