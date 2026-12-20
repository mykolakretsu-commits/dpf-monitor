#include "dpf/keys.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>

namespace {
using Action = dpf::KeyAction;

struct Sample {
    uint64_t time_ms;
    bool pressed;
    Action expected = Action::None;
};

unsigned checks = 0;
unsigned failures = 0;

void sequence(const char* name, bool initial_pressed, uint64_t initial_time_ms,
              std::initializer_list<Sample> samples, Action immediate = Action::None) {
    dpf::KeyPolicy policy(immediate);
    policy.reset(initial_pressed, initial_time_ms);
    unsigned index = 0;
    for (const auto& sample : samples) {
        const Action actual = policy.poll(sample.pressed, sample.time_ms);
        ++checks;
        if (actual != sample.expected) {
            ++failures;
            std::fprintf(stderr, "FAIL %s sample %u at %llu ms: expected %u, got %u\n",
                         name, index, static_cast<unsigned long long>(sample.time_ms),
                         static_cast<unsigned>(sample.expected), static_cast<unsigned>(actual));
        }
        ++index;
    }
}
} // namespace

int main() {
    sequence("BOOT opens REGEN on debounced press, with no repeat while held", false, 0, {
        {10, true}, {39, true}, {40, true, Action::Regeneration}, {850, true},
        {880, false}, {910, false}, {950, true}, {980, true, Action::Regeneration},
        {1040, false}, {1070, false}}, Action::Regeneration);

    sequence("BOOT ignores startup hold and bounce", true, 0, {
        {500, true}, {600, false}, {629, false}, {630, false}, {700, true},
        {720, false}, {750, false}, {800, true}, {830, true, Action::Regeneration}}, Action::Regeneration);

    sequence("short press waits for the 300 ms double window", false, 0, {
        {10, true}, {39, true}, {40, true}, {100, false}, {129, false},
        {130, false}, {399, false}, {400, false, Action::Next}, {1000, false}});

    sequence("two short presses produce only previous", false, 0, {
        {10, true}, {40, true}, {100, false}, {130, false},
        {200, true}, {230, true}, {260, false},
        {290, false, Action::Previous}, {560, false}, {1000, false}});

    sequence("second press starts at the inclusive double boundary", false, 0, {
        {10, true}, {40, true}, {100, false}, {130, false}, {399, false},
        {400, true}, {429, true}, {430, true}, {500, false},
        {530, false, Action::Previous}, {1000, false}});

    sequence("second press can release after the double window", false, 0, {
        {10, true}, {40, true}, {100, false}, {130, false},
        {350, true}, {380, true}, {400, true}, {700, false},
        {730, false, Action::Previous}, {1500, false}});

    sequence("press after the double window starts another single", false, 0, {
        {10, true}, {40, true}, {100, false}, {130, false},
        {401, true, Action::Next}, {431, true}, {500, false}, {530, false},
        {799, false}, {800, false, Action::Next}, {1000, false}});

    sequence("hold emits settings at 800 ms and never repeats", false, 0, {
        {10, true}, {40, true}, {809, true}, {810, true, Action::Settings},
        {811, true}, {2000, true}, {3000, false}, {3030, false}, {4000, false}});

    sequence("long release is recognized after a sampling gap", false, 0, {
        {10, true}, {40, true}, {900, false}, {929, false},
        {930, false, Action::Settings}, {1300, false}});

    sequence("release before 800 ms is short despite release debounce", false, 0, {
        {10, true}, {40, true}, {809, false}, {810, false}, {838, false},
        {839, false}, {1108, false}, {1109, false, Action::Next}, {2000, false}});

    sequence("long second press suppresses both short actions", false, 0, {
        {10, true}, {40, true}, {100, false}, {130, false},
        {200, true}, {230, true}, {400, true}, {999, true},
        {1000, true, Action::Settings}, {2000, true}, {2100, false},
        {2130, false}, {2600, false}});

    sequence("long press followed by short remains usable", false, 0, {
        {10, true}, {40, true}, {810, true, Action::Settings},
        {900, false}, {930, false}, {950, true}, {980, true},
        {1000, false}, {1030, false}, {1300, false, Action::Next}});

    sequence("startup held key is ignored until debounced release", true, 0, {
        {800, true}, {10000, true}, {10010, false}, {10039, false},
        {10040, false}, {11000, false}, {11010, true}, {11040, true},
        {11100, false}, {11130, false}, {11400, false, Action::Next}});

    sequence("release bounce does not arm startup held key", true, 0, {
        {1000, false}, {1029, false}, {1030, true}, {1060, true},
        {2000, true}, {2010, false}, {2040, false}, {2050, true},
        {2080, true}, {2100, false}, {2130, false},
        {2400, false, Action::Next}});

    sequence("press shorter than debounce has no action", false, 0, {
        {10, true}, {39, true}, {40, false}, {70, false}, {1000, false},
        {1100, true}, {1130, true}, {1200, false}, {1230, false},
        {1500, false, Action::Next}});

    sequence("bouncing edges produce one short action", false, 0, {
        {10, true}, {20, false}, {30, true}, {59, true}, {60, true},
        {100, false}, {110, true}, {120, false}, {149, false},
        {150, false}, {419, false}, {420, false, Action::Next}, {1000, false}});

    sequence("false second press bounce does not consume single", false, 0, {
        {10, true}, {40, true}, {100, false}, {130, false},
        {395, true}, {400, true}, {410, false, Action::Next},
        {440, false}, {1000, false}});

    sequence("clock moving backwards cancels pending short", false, 1000, {
        {1010, true}, {1040, true}, {1100, false}, {1130, false},
        {100, false}, {1000, false}, {1010, true}, {1040, true},
        {1100, false}, {1130, false}, {1400, false, Action::Next}});

    sequence("clock moving backwards while held requires release", false, 1000, {
        {1010, true}, {1040, true}, {100, true}, {5000, true},
        {5010, false}, {5040, false}, {5400, false},
        {5410, true}, {5440, true}, {6210, true, Action::Settings},
        {7000, true}});

    constexpr uint64_t max = std::numeric_limits<uint64_t>::max();
    sequence("large clock values do not overflow deadline arithmetic", false, max - 2000, {
        {max - 1900, true}, {max - 1870, true},
        {max - 1800, false}, {max - 1770, false},
        {max - 1501, false}, {max - 1500, false, Action::Next}, {max, false}});

    sequence("clock rollover cancels pending gesture and recovers", false, max - 300, {
        {max - 290, true}, {max - 260, true},
        {max - 200, false}, {max - 170, false},
        {0, false}, {1000, false}, {1010, true}, {1040, true},
        {1100, false}, {1130, false}, {1400, false, Action::Next}});

    dpf::KeyPolicy initial;
    ++checks;
    if (initial.poll(true, 1000) != Action::None || initial.poll(true, 2000) != Action::None) {
        ++failures;
        std::fprintf(stderr, "FAIL default policy treats the first poll as startup\n");
    }

    std::printf("key policy: %u checks, %u failures\n", checks, failures);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
