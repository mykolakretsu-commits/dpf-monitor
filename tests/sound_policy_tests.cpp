#include "dpf/sound_policy.hpp"
#include "dpf/audio_gain.hpp"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {
struct Observation {
    dpf::RegenStatus status;
    bool enabled;
    bool alert;
};

unsigned checks = 0;

void require(bool condition, const char* name) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", name);
        std::exit(EXIT_FAILURE);
    }
}

void sequence(const char* name, std::initializer_list<Observation> observations) {
    dpf::SoundPolicy policy;
    unsigned index = 0;
    for (const Observation& observation : observations) {
        ++checks;
        dpf::Snapshot state;
        state.regeneration = observation.status;
        const auto expected = observation.alert ? dpf::SoundCue::RegenStart : dpf::SoundCue::None;
        if (policy.update(state, observation.enabled) != expected) {
            std::fprintf(stderr, "FAIL %s at observation %u\n", name, index);
            std::exit(EXIT_FAILURE);
        }
        ++index;
    }
}
} // namespace

int main() {
    using Status = dpf::RegenStatus;
    sequence("one alert per observed start", {
        {Status::Inactive, true, false}, {Status::Active, true, true},
        {Status::Active, true, false}, {Status::Active, true, false},
        {Status::Inactive, true, false}, {Status::Active, true, true}});
    sequence("boot active is silent", {
        {Status::Active, true, false}, {Status::Active, true, false},
        {Status::Inactive, true, false}, {Status::Active, true, true}});
    sequence("unknown breaks observed transition", {
        {Status::Unknown, true, false}, {Status::Active, true, false},
        {Status::Inactive, true, false}, {Status::Unknown, true, false},
        {Status::Active, true, false}, {Status::Inactive, true, false},
        {Status::Active, true, true}});
    sequence("disabled transition is consumed", {
        {Status::Inactive, false, false}, {Status::Active, false, false},
        {Status::Active, true, false}, {Status::Active, false, false},
        {Status::Active, true, false}, {Status::Inactive, true, false},
        {Status::Active, true, true}});
    sequence("enable before next observed start", {
        {Status::Inactive, false, false}, {Status::Inactive, true, false},
        {Status::Active, true, true}});
    sequence("disabled observations still establish baseline", {
        {Status::Inactive, false, false}, {Status::Active, true, true}});
    sequence("disabled unknown cannot establish inactive baseline", {
        {Status::Inactive, true, false}, {Status::Unknown, false, false},
        {Status::Active, true, false}});
    sequence("new policy has no carried state", {{Status::Active, true, false}});

    using Cue = dpf::SoundCue;
    using Outcome = dpf::Outcome;
    for (const auto outcome : {Outcome::Complete, Outcome::Partial, Outcome::Uncertain, Outcome::Interrupted}) {
        dpf::SoundPolicy policy;
        dpf::Snapshot snapshot;
        snapshot.regeneration = Status::Active;
        require(policy.update(snapshot, true) == Cue::None, "active at boot is silent");
        snapshot.regeneration = Status::Inactive;
        snapshot.history.count = 1;
        snapshot.history.records[0].id = 1;
        snapshot.history.records[0].outcome = outcome;
        const auto expected = outcome == Outcome::Complete ? Cue::RegenComplete : Cue::None;
        require(policy.update(snapshot, true) == expected, "only a newly complete cycle is announced");
        require(policy.update(snapshot, true) == Cue::None, "completion is never repeated");
        snapshot.regeneration = Status::Active;
        require(policy.update(snapshot, true) == Cue::RegenStart, "observed start");
        snapshot.regeneration = Status::Inactive;
        require(policy.update(snapshot, true) == Cue::None, "previous record is not a new completion");
    }
    dpf::SoundPolicy policy;
    dpf::Snapshot snapshot;
    snapshot.regeneration = Status::Active;
    policy.update(snapshot, true);
    snapshot.regeneration = Status::Unknown;
    policy.update(snapshot, true);
    snapshot.regeneration = Status::Inactive;
    snapshot.history.count = 1;
    snapshot.history.records[0].id = 1;
    snapshot.history.records[0].outcome = Outcome::Complete;
    require(policy.update(snapshot, true) == Cue::None, "unknown state breaks continuity");

    snapshot.regeneration = Status::Active;
    policy.update(snapshot, true);
    snapshot.regeneration = Status::Inactive;
    snapshot.history.records[0].id = 2;
    require(policy.update(snapshot, false) == Cue::None, "disable completion speech");
    require(policy.update(snapshot, true) == Cue::None, "disabled completion is consumed");

    using dpf::detail::scale_pcm_sample;
    for (uint8_t volume = 0; volume <= 75; ++volume) {
        require(scale_pcm_sample(6144, volume) == 6144 * volume / 100, "preserve existing levels through 75 percent");
    }
    require(scale_pcm_sample(6144, 100) == 12288, "boost doubles the previous maximum sample");
    require(scale_pcm_sample(-6144, 100) == -12288, "negative peak gains equally");
    require(scale_pcm_sample(32767, 100) == 32767 && scale_pcm_sample(-32768, 100) == -32768,
            "full-scale samples saturate without wrapping");
    std::printf("sound policy: %u checks passed\n", checks);
    return EXIT_SUCCESS;
}
