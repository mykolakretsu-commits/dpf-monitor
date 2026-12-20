#pragma once
#include <cstdint>

// Real-time persistence deadlines; independent of the accelerated DEMO clock.
class SaveSchedule {
public:
    void event() { dirty_ = urgent_ = true; }
    void settings_edited(uint64_t now_ms) {
        dirty_ = true;
        last_edit_ms_ = now_ms;
    }
    bool due(uint64_t now_ms, bool pending_cycle) const {
        if (failed_ && !elapsed(now_ms, last_attempt_ms_, 2000)) return false;
        return urgent_ || (dirty_ && elapsed(now_ms, last_edit_ms_, 1000)) ||
               (pending_cycle && elapsed(now_ms, last_success_ms_, 15000));
    }
    void attempted(bool success, uint64_t now_ms) {
        last_attempt_ms_ = now_ms;
        failed_ = !success;
        if (success) {
            dirty_ = urgent_ = false;
            last_success_ms_ = now_ms;
        }
    }

private:
    static bool elapsed(uint64_t now, uint64_t then, uint64_t interval) {
        return now >= then && now - then >= interval;
    }
    bool dirty_ = false;
    bool urgent_ = false;
    bool failed_ = false;
    uint64_t last_edit_ms_ = 0;
    uint64_t last_attempt_ms_ = 0;
    uint64_t last_success_ms_ = 0;
};
