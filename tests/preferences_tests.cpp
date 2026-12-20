#include "dpf/preferences.hpp"
#include <cassert>
#include <cstdio>
#include <limits>

namespace {
void repair_crc(std::vector<uint8_t>& bytes) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < bytes.size() - 4; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
    }
    crc = ~crc;
    for (unsigned i = 0; i < 4; ++i) bytes[bytes.size() - 4 + i] = static_cast<uint8_t>(crc >> (i * 8));
}
}

int main() {
    const dpf::Preferences defaults;
    assert(dpf::valid_preferences(defaults));
    assert(!defaults.regeneration_sound && defaults.sound_volume == 20);
    assert(defaults.sound_style == dpf::SoundStyle::Voice);
    assert(defaults.display_theme == dpf::DisplayTheme::Dark);
    assert(defaults.auto_rotate);
    for (size_t i = 0; i < defaults.dashboard.size(); ++i)
        assert(static_cast<size_t>(defaults.dashboard[i]) == i);
    auto source = defaults;
    source.dashboard.fill(dpf::DashboardMetric::SootDelta); // Duplicates are intentional.
    source.regeneration_sound = true;
    source.sound_volume = 50;
    source.sound_style = dpf::SoundStyle::Chime;
    source.battery_sleep_seconds = 300;
    source.no_data_sleep_minutes = 4;
    source.auto_rotate = false;
    source.display_theme = dpf::DisplayTheme::Light;
    source.details[0] = dpf::DashboardMetric::PostInjection2;
    auto bytes = dpf::encode_preferences(source);
    assert(!bytes.empty() && bytes.size() <= 64);
    auto decoded = defaults;
    assert(dpf::decode_preferences(bytes.data(), bytes.size(), decoded));
    assert(decoded == source);
    auto long_timers = source;
    long_timers.battery_sleep_seconds = 7200;
    long_timers.no_data_sleep_minutes = 120;
    const auto long_bytes = dpf::encode_preferences(long_timers);
    assert(dpf::decode_preferences(long_bytes.data(), long_bytes.size(), decoded) && decoded == long_timers);
    auto loud = source;
    loud.sound_volume = 100;
    const auto loud_bytes = dpf::encode_preferences(loud);
    assert(dpf::decode_preferences(loud_bytes.data(), loud_bytes.size(), decoded) && decoded == loud);
    // v1 fixture, using the original header and payload with a v1 CRC.
    auto legacy = bytes;
    legacy.resize(20);
    legacy[4] = 1;
    legacy[6] = 8;
    repair_crc(legacy);
    assert(dpf::decode_preferences(legacy.data(), legacy.size(), decoded));
    assert(decoded.dashboard == source.dashboard && decoded.sound_volume == 50 && decoded.regeneration_sound);
    assert(decoded.battery_sleep_seconds == 30 && decoded.no_data_sleep_minutes == 3);
    assert(decoded.auto_rotate && decoded.sound_style == dpf::SoundStyle::Voice);
    auto v2 = bytes;
    v2.resize(24);
    v2[4] = 2;
    v2[6] = 12;
    v2[19] = 0;
    repair_crc(v2);
    assert(dpf::decode_preferences(v2.data(), v2.size(), decoded));
    auto migrated = source;
    migrated.auto_rotate = true;
    migrated.sound_style = dpf::SoundStyle::Voice;
    migrated.display_theme = dpf::DisplayTheme::Dark;
    migrated.details = defaults.details;
    assert(decoded == migrated);
    auto v3 = bytes;
    v3.resize(24);
    v3[4] = 3;
    v3[6] = 12;
    v3[19] = 0;
    repair_crc(v3);
    assert(dpf::decode_preferences(v3.data(), v3.size(), decoded));
    migrated.auto_rotate = false;
    assert(decoded == migrated);
    auto v4 = bytes;
    v4.resize(24);
    v4[4] = 4;
    v4[6] = 12;
    v4[19] = 2;
    repair_crc(v4);
    assert(dpf::decode_preferences(v4.data(), v4.size(), decoded));
    migrated.sound_style = dpf::SoundStyle::Chime;
    assert(decoded == migrated);
    v4[4] = 5;
    v4[19] = 6;
    repair_crc(v4);
    migrated.display_theme = dpf::DisplayTheme::Light;
    assert(dpf::decode_preferences(v4.data(), v4.size(), decoded) && decoded == migrated);
    for (size_t size = 0; size < bytes.size(); ++size) {
        decoded = defaults;
        assert(!dpf::decode_preferences(bytes.data(), size, decoded));
        assert(decoded == defaults);
    }
    for (size_t i = 0; i < bytes.size(); ++i) {
        auto corrupt = bytes;
        corrupt[i] ^= 0x80;
        decoded = defaults;
        assert(!dpf::decode_preferences(corrupt.data(), corrupt.size(), decoded));
        assert(decoded == defaults);
    }
    // A valid checksum never makes unsupported versions or invalid fields acceptable.
    const size_t fields[] = {4, 5, 6, 7, 8, 14, 15, 16, 18, 19, 20};
    const auto invalid_tile = static_cast<uint8_t>(dpf::DashboardMetric::Count);
    const uint8_t invalid[] = {7, 1, 9, 1, invalid_tile, 2, 101, 255, 6, 8, invalid_tile};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        auto corrupt = bytes;
        corrupt[fields[i]] = invalid[i];
        repair_crc(corrupt);
        decoded = defaults;
        assert(!dpf::decode_preferences(corrupt.data(), corrupt.size(), decoded));
        assert(decoded == defaults);
    }
    bytes.push_back(0);
    assert(!dpf::decode_preferences(bytes.data(), bytes.size(), decoded));
    assert(!dpf::decode_preferences(nullptr, 0, decoded));
    assert(!dpf::decode_preferences(nullptr, std::numeric_limits<size_t>::max(), decoded));
    source.sound_volume = 101;
    assert(!dpf::valid_preferences(source) && dpf::encode_preferences(source).empty());
    source = defaults;
    source.sound_style = static_cast<dpf::SoundStyle>(2);
    assert(!dpf::valid_preferences(source) && dpf::encode_preferences(source).empty());
    source = defaults;
    source.display_theme = static_cast<dpf::DisplayTheme>(2);
    assert(!dpf::valid_preferences(source) && dpf::encode_preferences(source).empty());
    source = defaults;
    source.dashboard[0] = dpf::DashboardMetric::Count;
    assert(!dpf::valid_preferences(source) && dpf::encode_preferences(source).empty());
    source.dashboard[0] = static_cast<dpf::DashboardMetric>(255);
    assert(!dpf::valid_preferences(source));
    std::puts("PASS: preferences defaults, duplicates, roundtrip, CRC, bounded lengths and transactional rejection");
}
