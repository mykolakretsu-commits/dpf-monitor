#include "dpf/keys.hpp"

namespace dpf {
namespace {
constexpr uint64_t kDebounceMs = 30;
constexpr uint64_t kDoubleGapMs = 300;
constexpr uint64_t kHoldMs = 800;
} // namespace

void KeyPolicy::reset(bool pressed, uint64_t now_ms) {
    last_poll_ms_ = now_ms;
    raw_since_ms_ = now_ms;
    press_since_ms_ = now_ms;
    release_since_ms_ = now_ms;
    initialized_ = true;
    raw_pressed_ = pressed;
    stable_pressed_ = pressed;
    ignore_until_release_ = pressed;
    pending_short_ = false;
    second_press_ = false;
    hold_sent_ = false;
}

KeyAction KeyPolicy::poll(bool pressed, uint64_t now_ms) {
    // A clock discontinuity discards the incomplete gesture. In particular,
    // unsigned subtraction must never turn a backwards jump into a long hold.
    if (!initialized_ || now_ms < last_poll_ms_) {
        reset(pressed, now_ms);
        return KeyAction::None;
    }
    last_poll_ms_ = now_ms;
    if (pressed != raw_pressed_) {
        raw_pressed_ = pressed;
        raw_since_ms_ = now_ms;
    }

    KeyAction action = KeyAction::None;
    if (stable_pressed_ != raw_pressed_ && now_ms - raw_since_ms_ >= kDebounceMs) {
        stable_pressed_ = raw_pressed_;
        if (ignore_until_release_) {
            if (!stable_pressed_) ignore_until_release_ = false;
        } else if (immediate_action_ != KeyAction::None) {
            return stable_pressed_ ? immediate_action_ : KeyAction::None;
        } else if (stable_pressed_) {
            press_since_ms_ = raw_since_ms_;
            hold_sent_ = false;
            second_press_ = pending_short_ && press_since_ms_ - release_since_ms_ <= kDoubleGapMs;
            if (second_press_) pending_short_ = false;
        } else {
            if (!hold_sent_) {
                if (raw_since_ms_ - press_since_ms_ >= kHoldMs) {
                    action = KeyAction::Settings;
                } else if (second_press_) {
                    action = KeyAction::Previous;
                } else {
                    pending_short_ = true;
                    release_since_ms_ = raw_since_ms_;
                }
            }
            second_press_ = false;
        }
    }

    if (immediate_action_ != KeyAction::None) return KeyAction::None;

    // Use accepted edge onset times, so debounce does not add to the user's
    // hold duration or classify a 799 ms press as a hold during release debounce.
    if (!ignore_until_release_ && stable_pressed_ && raw_pressed_ && !hold_sent_ &&
        now_ms - press_since_ms_ >= kHoldMs) {
        hold_sent_ = true;
        second_press_ = false;
        pending_short_ = false;
        action = KeyAction::Settings;
    }

    if (pending_short_) {
        // A second press beginning inside the window may finish its debounce
        // after the deadline. A bounce only delays Next until it is rejected.
        const bool possible_second = raw_pressed_ && !stable_pressed_ &&
                                     raw_since_ms_ - release_since_ms_ <= kDoubleGapMs;
        if (!possible_second && now_ms - release_since_ms_ >= kDoubleGapMs) {
            pending_short_ = false;
            action = KeyAction::Next;
        }
    }
    return action;
}

} // namespace dpf
