#pragma once

#include "dpf/preferences.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>

namespace dpf::detail {
inline int16_t scale_pcm_sample(int16_t sample, uint8_t volume_percent) {
    constexpr int boost_start = 75;
    const int volume = volume_percent;
    // Keep the existing curve through 75%; ramp to twice the former peak at 100%.
    const int gain_percent = volume + 4 * std::max(0, volume - boost_start);
    const int scaled = sample * gain_percent / kMaxSoundVolumePercent;
    return static_cast<int16_t>(std::clamp(scaled, static_cast<int>(std::numeric_limits<int16_t>::min()),
                                           static_cast<int>(std::numeric_limits<int16_t>::max())));
}
} // namespace dpf::detail
