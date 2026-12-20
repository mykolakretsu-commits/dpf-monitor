#pragma once

#include "dpf/audio.hpp"
#include "dpf/core.hpp"

namespace dpf {

class SoundPolicy {
public:
    // Every observation is consumed, including when alerts are disabled.
    SoundCue update(const Snapshot& snapshot, bool enabled);

private:
    RegenStatus previous_ = RegenStatus::Unknown;
    uint32_t last_record_id_ = 0;
};

} // namespace dpf
