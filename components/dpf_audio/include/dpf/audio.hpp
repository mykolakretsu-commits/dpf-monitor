#pragma once

#include "dpf/preferences.hpp"
#include <cstdint>

namespace dpf {

enum class SoundCue : uint8_t { None, RegenStart, RegenComplete };

struct AudioSnapshot {
    bool busy = false;
    uint32_t revision = 0;
    char message[96]{};
};

// Starts the command worker only. No codec, I2S, or startup sound is created.
bool audio_start();
// Nonblocking queue acceptance, not playback success. Volume is bounded to 0–100.
bool audio_play(SoundCue cue, SoundStyle style, uint8_t volume_percent);
void audio_snapshot(AudioSnapshot& out);

} // namespace dpf
