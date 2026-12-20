#include "display_reveal.hpp"
#include <cassert>
#include <vector>
#include <cstdio>

struct Display {
    std::vector<int> events;
    int fail = -1;
    bool draw_first_frame() { events.push_back(200); return fail != 200; }
    bool set_brightness(unsigned value) { events.push_back(static_cast<int>(value)); return fail != static_cast<int>(value); }
    bool turn_on() { events.push_back(300); return fail != 300; }
    bool rotate() { events.push_back(500); return fail != 500; }
    void wait() { events.push_back(400); }
};
int main() {
    for (unsigned brightness : {1u, 20u, 42u, 100u}) {
        Display d;
        assert(reveal_first_frame(d, brightness));
        assert(d.events[0] == 200 && d.events[1] == 0 && d.events[2] == 300);
        unsigned previous=0;
        for (size_t i=3; i<d.events.size(); i+=2) {
            assert(static_cast<unsigned>(d.events[i]) >= previous && static_cast<unsigned>(d.events[i]) <= brightness);
            assert(d.events[i+1] == 400); previous = d.events[i];
        }
        assert(previous == brightness);
    }
    for (int failure : {200, 0, 300, 6}) {
        Display d; d.fail=failure;
        assert(!reveal_first_frame(d, 42));
        assert(d.events.back() == failure);
    }
    for (unsigned invalid : {0u, 101u}) { Display d; assert(!reveal_first_frame(d, invalid) && d.events.empty()); }
    for (unsigned brightness : {1u, 20u, 42u, 100u}) {
        Display d;
        assert(animate_screen_rotation(d, brightness));
        for (size_t i = 0; i < d.events.size(); ++i) {
            if (d.events[i] != 500) continue;
            assert(i > 0 && d.events[i - 1] == 0 && d.events[i + 1] == 200);
        }
        assert(d.events.back() == static_cast<int>(brightness));
        for (const auto event : d.events) assert(event != 300);
    }
    Display dark;
    assert(animate_screen_rotation(dark, 0));
    assert((dark.events == std::vector<int>{500}));
    for (int failure : {0, 500, 200, 7}) {
        Display d; d.fail = failure;
        assert(!animate_screen_rotation(d, 42));
        assert(d.events.back() == 42);
    }
    std::puts("PASS: render before emission, bounded brightness fade and fail-dark reveal");
}
