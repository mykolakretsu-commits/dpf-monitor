#pragma once

#include <cstdint>

namespace dpf {

enum class KeyAction : uint8_t { None, Next, Previous, Settings, Regeneration };

// Pure key timing policy. Input is true while the active-low key is pressed.
class KeyPolicy {
public:
    // An immediate action fires once on a debounced press, without KEY3 gestures.
    explicit KeyPolicy(KeyAction immediate_action = KeyAction::None) : immediate_action_(immediate_action) {}
    void reset(bool pressed, uint64_t now_ms);
    KeyAction poll(bool pressed, uint64_t now_ms);

private:
    const KeyAction immediate_action_;
    uint64_t last_poll_ms_ = 0;
    uint64_t raw_since_ms_ = 0;
    uint64_t press_since_ms_ = 0;
    uint64_t release_since_ms_ = 0;
    bool initialized_ = false;
    bool raw_pressed_ = false;
    bool stable_pressed_ = false;
    bool ignore_until_release_ = false;
    bool pending_short_ = false;
    bool second_press_ = false;
    bool hold_sent_ = false;
};

// Starts sampling KEY3/GPIO18 and, when available, BOOT/GPIO0 at runtime.
// False means KEY3 initialization failed or
// another caller is starting it. Repeated calls after successful start are safe.
bool board_keys_start();
// Nonblocking; returns None when no action is queued or the worker is unavailable.
KeyAction board_keys_poll();

} // namespace dpf
