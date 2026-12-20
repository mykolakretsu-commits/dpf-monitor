#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace dpf {

inline constexpr char kDemoNamespace[] = "dpf_demo";
inline constexpr char kLiveNamespace[] = "dpf_live";
inline constexpr uint64_t kMaxAgeMs = 5000;
inline constexpr uint64_t kRegenerationRawMaxAgeMs = 10000;
inline constexpr std::size_t kHistoryCapacity = 50;
inline constexpr std::size_t kMaxHistoryBlobBytes = 2048;
inline constexpr uint32_t kMaxOdometerKm = 9999999;

enum class Quality : uint8_t { Unavailable, Valid, Stale, Invalid };
enum class RegenStatus : uint8_t { Unknown, Inactive, Active };
enum class Outcome : uint8_t { Complete, Partial, Uncertain, Interrupted };
enum class Scenario : uint8_t { Automatic, Normal, Regeneration, Disconnected, Recovery };
enum class DetailMetric : std::size_t {
    CalculatedSoot, MeasuredSoot, InletTemperature, Pressure, Distance,
    OutletTemperature, TimeSinceRegen, OilAsh, LowPressureEgr,
    PostInjection1, PostInjection2, PostInjection3, Odometer, Count
};
inline constexpr std::size_t kPrimaryDetails = static_cast<std::size_t>(DetailMetric::OutletTemperature);
inline constexpr std::size_t kDetailCount = static_cast<std::size_t>(DetailMetric::Count);
inline constexpr uint64_t kAdditionalMetricMaxAgeMs = 10000;
inline constexpr uint64_t kOilAshMaxAgeMs = 90000;

struct Metric {
    double value = 0;
    bool available = false;
    uint64_t timestamp_ms = 0;

    static Metric reading(double value, uint64_t timestamp_ms);
    Quality quality(uint64_t now_ms, uint64_t max_age_ms = kMaxAgeMs) const;
};

struct MetricRange {
    double minimum = 0, maximum = 0;
    bool available = false;
    void observe(double value);
};

struct Sample {
    uint64_t timestamp_ms = 0;
    bool connected = false;
    Metric soot_calculated_g;
    Metric soot_measured_g;
    Metric temperature_c;
    Metric differential_pressure_mbar;
    Metric distance_since_regen_km;
    // The DEMO uses synthetic cumulative distance. A live source is unverified.
    Metric total_distance_km;
    RegenStatus regeneration = RegenStatus::Unknown;
    uint64_t regeneration_timestamp_ms = 0;
    // Candidate decoding is visible as TEST; this flag is never persisted as
    // validation evidence or used to infer regeneration.
    bool experimental = false;
    // The UI labels model-based progress as estimated.
    Metric regeneration_progress_percent;
    std::optional<uint64_t> regeneration_raw_since_ms; // Oldest reply supporting the state.
    bool regeneration_end_confirmed = true;
    bool regeneration_counter_reset_confirmed = false;
    Metric estimated_regeneration_interval_km;

    std::array<Metric, kDetailCount - kPrimaryDetails> additional_metrics{};
    std::array<MetricRange, kDetailCount> detail_ranges{};
    Metric soot_rate_g_per_min;
    Metric mean_response_ms;

    Metric& detail(DetailMetric metric);
    const Metric& detail(DetailMetric metric) const;
    Metric soot_load(uint64_t now_ms) const;

    bool regeneration_fresh(uint64_t now_ms) const;
};

struct Settings {
    uint8_t brightness = 70;
    bool night_mode = false;
};

struct Record {
    uint32_t id = 0;
    Outcome outcome = Outcome::Partial;
    uint64_t duration_ms = 0;
    std::optional<double> distance_at_end_km;
    std::optional<double> interval_km;
    std::optional<uint32_t> candidate_odometer_km = std::nullopt;
};

struct History {
    std::array<Record, kHistoryCapacity> records{};
    std::size_t count = 0; // Most recent record at index zero.
};

struct Snapshot {
    Sample sample;
    RegenStatus regeneration = RegenStatus::Unknown;
    bool pending = false;
    bool partial = false;
    bool uncertain = false;
    uint64_t duration_ms = 0;
    std::optional<double> soot_delta_g;
    std::optional<double> average_interval_km;
    History history;
    Settings settings;
};

enum class RestoreResult : uint8_t { Invalid, Restored, RestoredInterrupted };

class Monitor {
public:
    // Returns true on a change worth persisting immediately (not every sample).
    bool ingest(const Sample& sample);
    Snapshot snapshot(uint64_t now_ms) const;
    void snapshot(uint64_t now_ms, Snapshot& result) const;
    Settings settings() const { return settings_; }
    bool set_settings(Settings settings);
    std::vector<uint8_t> encode() const;
    // Transactional: invalid input leaves this instance unchanged.
    RestoreResult restore(const uint8_t* bytes, std::size_t size);

private:
    struct Pending {
        bool active = false;
        bool partial = false;
        bool uncertain = false;
        bool continuity_lost = false;
        uint64_t duration_ms = 0;
        std::optional<double> soot_start_g;
    };

    Sample sample_;
    bool have_sample_ = false;
    bool have_regeneration_timestamp_ = false;
    uint64_t latest_regeneration_timestamp_ms_ = 0;
    RegenStatus latest_regeneration_status_ = RegenStatus::Unknown;
    RegenStatus previous_status_ = RegenStatus::Unknown;
    Pending pending_;
    History history_;
    Settings settings_;
    uint32_t next_id_ = 1;
    std::optional<double> previous_complete_distance_km_;

    void append(Record record);
    void close_cycle(Outcome outcome, const Sample* ending_sample);
};

class DemoSource {
public:
    void set_scenario(Scenario scenario, uint64_t now_ms);
    Scenario scenario() const { return scenario_; }
    Sample sample(uint64_t simulated_now_ms) const;

private:
    Scenario scenario_ = Scenario::Automatic;
    uint64_t scenario_started_ms_ = 0;
};

} // namespace dpf
