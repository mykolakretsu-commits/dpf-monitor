#include "dpf/preferences.hpp"
#include <algorithm>

namespace dpf {
namespace {
constexpr size_t kLegacySize = 20, kSingleGridSize = 24, kSize = 30;
constexpr uint8_t kAutoRotateFlag = 1, kChimeFlag = 2, kLightThemeFlag = 4;
uint32_t crc32(const uint8_t* bytes, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
    }
    return ~crc;
}
}  // namespace
bool operator==(const Preferences& a, const Preferences& b) {
    return a.dashboard == b.dashboard && a.regeneration_sound == b.regeneration_sound &&
        a.sound_volume == b.sound_volume && a.sound_style == b.sound_style &&
        a.battery_sleep_seconds == b.battery_sleep_seconds &&
        a.no_data_sleep_minutes == b.no_data_sleep_minutes && a.auto_rotate == b.auto_rotate &&
        a.display_theme == b.display_theme && a.details == b.details;
}
bool valid_preferences(const Preferences& p) {
    const auto valid_tiles = [](const auto& tiles) {
        return std::all_of(tiles.begin(), tiles.end(), [](DashboardMetric metric) { return metric < DashboardMetric::Count; });
    };
    return p.sound_volume <= kMaxSoundVolumePercent && p.sound_style <= SoundStyle::Chime &&
        p.display_theme <= DisplayTheme::Light &&
        std::find(kBatterySleepSeconds.begin(), kBatterySleepSeconds.end(), p.battery_sleep_seconds) != kBatterySleepSeconds.end() &&
        std::find(kNoDataSleepMinutes.begin(), kNoDataSleepMinutes.end(), p.no_data_sleep_minutes) != kNoDataSleepMinutes.end() &&
        valid_tiles(p.dashboard) && valid_tiles(p.details);
}
std::vector<uint8_t> encode_preferences(const Preferences& p) {
    if (!valid_preferences(p)) return {};
    std::vector<uint8_t> bytes(kSize, 0);
    bytes[0] = 'D'; bytes[1] = 'P'; bytes[2] = 'F'; bytes[3] = 'P';
    bytes[4] = 6; // Little-endian format version.
    bytes[6] = 18; // Little-endian payload length.
    for (size_t i = 0; i < p.dashboard.size(); ++i) bytes[8 + i] = static_cast<uint8_t>(p.dashboard[i]);
    bytes[14] = p.regeneration_sound ? 1 : 0;
    bytes[15] = p.sound_volume;
    bytes[16] = static_cast<uint8_t>(p.battery_sleep_seconds);
    bytes[17] = static_cast<uint8_t>(p.battery_sleep_seconds >> 8);
    bytes[18] = p.no_data_sleep_minutes;
    bytes[19] = (p.auto_rotate ? kAutoRotateFlag : 0) | (p.sound_style == SoundStyle::Chime ? kChimeFlag : 0) |
        (p.display_theme == DisplayTheme::Light ? kLightThemeFlag : 0);
    for (size_t i = 0; i < p.details.size(); ++i) bytes[20 + i] = static_cast<uint8_t>(p.details[i]);
    const auto crc = crc32(bytes.data(), kSize - 4);
    for (unsigned i = 0; i < 4; ++i) bytes[kSize - 4 + i] = static_cast<uint8_t>(crc >> (i * 8));
    return bytes;
}
bool decode_preferences(const uint8_t* bytes, size_t size, Preferences& output) {
    if (!bytes || (size != kLegacySize && size != kSingleGridSize && size != kSize) || bytes[0] != 'D' || bytes[1] != 'P' ||
        bytes[2] != 'F' || bytes[3] != 'P' || bytes[5] != 0 || bytes[7] != 0 || bytes[14] > 1) return false;
    const bool legacy = size == kLegacySize;
    const auto version = bytes[4];
    if (bytes[6] != size - 12) return false;
    if (legacy ? version != 1 : size == kSingleGridSize ? version < 2 || version > 5 : version != 6) return false;
    uint8_t allowed_flags = 0;
    if (version >= 3) allowed_flags |= kAutoRotateFlag;
    if (version >= 4) allowed_flags |= kChimeFlag;
    if (version >= 5) allowed_flags |= kLightThemeFlag;
    if (!legacy && (bytes[19] & ~allowed_flags)) return false;
    uint32_t stored_crc = 0;
    for (unsigned i = 0; i < 4; ++i) stored_crc |= static_cast<uint32_t>(bytes[size - 4 + i]) << (i * 8);
    if (stored_crc != crc32(bytes, size - 4)) return false;
    Preferences candidate;
    for (size_t i = 0; i < candidate.dashboard.size(); ++i) {
        if (version < 6 && bytes[8 + i] >= static_cast<uint8_t>(DashboardMetric::SootLoad)) return false;
        candidate.dashboard[i] = static_cast<DashboardMetric>(bytes[8 + i]);
    }
    candidate.regeneration_sound = bytes[14] != 0;
    candidate.sound_volume = bytes[15];
    if (!legacy) {
        candidate.battery_sleep_seconds = static_cast<uint16_t>(bytes[16] | (bytes[17] << 8));
        candidate.no_data_sleep_minutes = bytes[18];
        if (version >= 3) candidate.auto_rotate = (bytes[19] & kAutoRotateFlag) != 0;
        if (version >= 4 && (bytes[19] & kChimeFlag)) candidate.sound_style = SoundStyle::Chime;
        if (version >= 5 && (bytes[19] & kLightThemeFlag)) candidate.display_theme = DisplayTheme::Light;
    }
    if (version == 6) {
        for (size_t i = 0; i < candidate.details.size(); ++i) candidate.details[i] = static_cast<DashboardMetric>(bytes[20 + i]);
    }
    if (!valid_preferences(candidate)) return false;
    output = candidate;
    return true;
}
}  // namespace dpf
