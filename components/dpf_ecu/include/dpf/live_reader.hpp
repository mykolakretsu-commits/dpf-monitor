#pragma once
#include "dpf/ecu_probe.hpp"
#include "dpf/core.hpp"

namespace dpf::ecu {
inline constexpr size_t kPolledDetailCount = 4;
// These formulas have published sources, but are NOT verified for this ECU.
Metric decode_candidate(elm::Command, const elm::Reply&, uint64_t now);
struct LiveSnapshot {
    bool active = false;
    uint32_t revision = 0;
    Sample sample;
    std::array<Record, 5> latest{};
    std::array<Record, 2> regen_raw{}; // Original 1AD4 / 1AD3 replies.
    std::array<Record, kPolledDetailCount> detail_raw{}; // Outlet temperature, time since regen, odometer, and Oil Ash.
    uint32_t connection_id = 0;
    char message[96]{};
};
class LiveReader {
public:
    LiveReader();
    bool start(const Snapshot& current_connection_identity, uint64_t now);
    void stop(uint64_t now, const char* message);
    bool ready(uint64_t now) const;
    elm::Command command() const;
    void sent(uint64_t now);
    void receive(const elm::Reply&, uint64_t now);
    void omit_unfinished_optional_detail();
    const LiveSnapshot& snapshot() const { return snapshot_; }
private:
    void update_regeneration(uint64_t now);
    void update_regeneration_metrics(uint64_t now);
    void observe_regeneration_distance(const Metric& distance, uint64_t now);
    void schedule_detail(uint64_t now);
    void observe_detail(DetailMetric, const Metric&, uint64_t now);
    void observe_soot(const Metric&);

    LiveSnapshot snapshot_{};
    std::array<Metric, 2> regeneration_fields_{};
    std::optional<double> regeneration_start_soot_g_;
    Metric last_active_distance_;
    std::optional<uint64_t> distance_reset_at_;
    std::optional<uint64_t> idle_transition_at_;
    uint64_t next_ms_ = 0;
    size_t index_ = 0;
    int raw_slot_ = -1;
    size_t raw_next_ = 0;
    std::array<uint64_t, 2> raw_retry_after_{};
    int detail_slot_ = -1;
    size_t detail_next_ = 0;
    std::array<uint64_t, kPolledDetailCount> detail_retry_after_{};
    uint64_t sent_at_ms_ = 0;
    uint32_t timed_replies_ = 0;
    // At most one calculated-soot sample per five 250 ms-spaced requests.
    std::array<Metric, 50> soot_window_{};
    size_t first_soot_ = 0, soot_count_ = 0;
    bool awaiting_ = false;
    std::array<bool, kPolledDetailCount> omit_after_reconnect_{};
};
}
