#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dpf {
enum class DashboardMetric : uint8_t {
    CalculatedSoot, MeasuredSoot, Temperature, Pressure, Distance,
    Regeneration, Duration, AverageInterval, SootDelta, SootLoad,
    OutletTemperature, TimeSinceRegen, OilAsh, LowPressureEgr,
    PostInjection1, PostInjection2, PostInjection3, Odometer, SootRate, ResponseLatency, Count
};
enum class SoundStyle : uint8_t { Voice, Chime };
enum class DisplayTheme : uint8_t { Dark, Light };
inline constexpr std::array<uint16_t, 10> kBatterySleepSeconds{
    30, 60, 120, 180, 300, 600, 900, 1800, 3600, 7200};
inline constexpr std::array<uint8_t, 9> kNoDataSleepMinutes{2, 3, 4, 5, 10, 15, 30, 60, 120};
inline constexpr uint8_t kMaxSoundVolumePercent = 100;
struct Preferences {
    std::array<DashboardMetric, 6> dashboard{
        DashboardMetric::CalculatedSoot, DashboardMetric::MeasuredSoot,
        DashboardMetric::Temperature, DashboardMetric::Pressure,
        DashboardMetric::Distance, DashboardMetric::Regeneration};
    bool regeneration_sound = false;
    uint8_t sound_volume = 20;
    SoundStyle sound_style = SoundStyle::Voice;
    uint16_t battery_sleep_seconds = 30;
    uint8_t no_data_sleep_minutes = 3;
    bool auto_rotate = true;
    DisplayTheme display_theme = DisplayTheme::Dark;
    std::array<DashboardMetric, 6> details{
        DashboardMetric::SootLoad, DashboardMetric::OutletTemperature,
        DashboardMetric::TimeSinceRegen, DashboardMetric::SootRate,
        DashboardMetric::OilAsh, DashboardMetric::ResponseLatency};
};
bool operator==(const Preferences&, const Preferences&);
bool valid_preferences(const Preferences&);
std::vector<uint8_t> encode_preferences(const Preferences&);
bool decode_preferences(const uint8_t*, size_t, Preferences&);
}  // namespace dpf
