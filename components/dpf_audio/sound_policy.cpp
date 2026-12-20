#include "dpf/sound_policy.hpp"

namespace dpf {

SoundCue SoundPolicy::update(const Snapshot& snapshot, bool enabled) {
    const auto status = snapshot.regeneration;
    const auto* latest = snapshot.history.count ? &snapshot.history.records.front() : nullptr;
    auto cue = SoundCue::None;
    if (enabled && previous_ == RegenStatus::Inactive && status == RegenStatus::Active) {
        cue = SoundCue::RegenStart;
    } else if (enabled && previous_ == RegenStatus::Active && status == RegenStatus::Inactive &&
               latest && latest->outcome == Outcome::Complete && latest->id != last_record_id_) {
        // A gap, partial cycle, or end from restored history is not a completion.
        cue = SoundCue::RegenComplete;
    }
    previous_ = status;
    last_record_id_ = latest ? latest->id : 0;
    return cue;
}

} // namespace dpf
