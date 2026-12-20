#include "orientation.hpp"
#include <cassert>
#include <cstdio>

int main() {
    constexpr int g = 16384;
    using Turn = DisplayTurn;
    assert(gravity_turn({0, g, 0}) == Turn::Upright);
    assert(gravity_turn({g, 0, 0}) == Turn::Rotate90);
    assert(gravity_turn({0, -g, 0}) == Turn::Inverted);
    assert(gravity_turn({-g, 0, 0}) == Turn::Rotate270);
    assert(!gravity_turn({0, 0, g}));
    assert(!gravity_turn({g * 7 / 10, g * 7 / 10, 0}));
    assert(!gravity_turn({g, g, g}));
    assert(!gravity_turn({0, 0, 0}));

    OrientationFilter filter;
    for (uint64_t now = 0; now < 600; now += 100)
        assert(!filter.update(Turn::Rotate90, now));
    assert(filter.update(Turn::Rotate90, 600) == Turn::Rotate90);
    assert(!filter.update(Turn::Rotate270, 700));
    assert(!filter.update(std::nullopt, 800));
    assert(!filter.update(Turn::Rotate270, 900));
    assert(!filter.update(Turn::Rotate270, 1500));
    assert(!filter.update(Turn::Rotate90, 1600));
    for (uint64_t now = 1700; now < 2200; now += 100)
        assert(!filter.update(Turn::Rotate90, now));
    assert(filter.update(Turn::Rotate90, 2200) == Turn::Rotate90);
    std::puts("PASS: quarter turns, ambiguous angles, acceleration rejection and stable samples");
}
