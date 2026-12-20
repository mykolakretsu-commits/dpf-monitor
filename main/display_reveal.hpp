#pragma once

template<class Display>
bool reveal_first_frame(Display& display, unsigned brightness) {
    if (brightness < 1 || brightness > 100) return false;
    if (!display.draw_first_frame() || !display.set_brightness(0) || !display.turn_on()) return false;
    for (unsigned step=1; step<=8; ++step) {
        if (!display.set_brightness((brightness * step + 7) / 8)) return false;
        display.wait();
    }
    return true;
}

template<class Display>
bool animate_screen_rotation(Display& display, unsigned brightness) {
    if (brightness > 100) return false;
    // A background reconnection probe keeps the display dark until reveal.
    if (brightness == 0) return display.rotate();
    const auto restore = [&] {
        display.set_brightness(brightness);
        return false;
    };
    for (unsigned step = 4; step-- > 0;) {
        if (!display.set_brightness((brightness * step + 3) / 4)) return restore();
        if (step != 0) display.wait();
    }
    if (!display.rotate() || !display.draw_first_frame()) return restore();
    for (unsigned step = 1; step <= 6; ++step) {
        if (!display.set_brightness((brightness * step + 5) / 6)) return restore();
        if (step != 6) display.wait();
    }
    return true;
}
