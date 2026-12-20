#pragma once
#include <cstdint>
#include <optional>

enum class DisplayTurn : uint8_t { Upright, Rotate90, Inverted, Rotate270 };
struct Acceleration { int x, y, z; };

// Gravity in the coordinates of the original display, positive right and down.
inline std::optional<DisplayTurn> gravity_turn(Acceleration gravity) {
    constexpr int g = 16384; // QMI8658 at ±2 g.
    const auto x = gravity.x >= 0 ? gravity.x : -gravity.x;
    const auto y = gravity.y >= 0 ? gravity.y : -gravity.y;
    const auto z = gravity.z >= 0 ? gravity.z : -gravity.z;
    const auto square = [](int value) { return int64_t{value} * value; };
    const auto magnitude_squared = square(x) + square(y) + square(z);
    if (magnitude_squared < square(g * 3 / 4) || magnitude_squared > square(g * 5 / 4)) return std::nullopt;
    if (x >= g * 3 / 5 && x - y >= g / 5 && x > z)
        return gravity.x > 0 ? DisplayTurn::Rotate90 : DisplayTurn::Rotate270;
    if (y >= g * 3 / 5 && y - x >= g / 5 && y > z)
        return gravity.y < 0 ? DisplayTurn::Inverted : DisplayTurn::Upright;
    return std::nullopt;
}

class OrientationFilter {
public:
    std::optional<DisplayTurn> update(std::optional<DisplayTurn> detected, uint64_t now_ms) {
        if (detected != candidate_ || now_ms - last_ms_ > 250) {
            candidate_ = detected;
            stable_since_ms_ = now_ms;
        }
        last_ms_ = now_ms;
        return now_ms - stable_since_ms_ >= 600 ? candidate_ : std::nullopt;
    }
private:
    std::optional<DisplayTurn> candidate_;
    uint64_t stable_since_ms_ = 0;
    uint64_t last_ms_ = 0;
};
