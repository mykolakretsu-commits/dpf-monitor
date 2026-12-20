#include "display_lock.hpp"
#include <cassert>
#include <cstdio>
#include <type_traits>

namespace {
esp_err_t lock_result = ESP_OK;
int locks = 0;
int unlocks = 0;
int32_t last_timeout = 0;
}

extern "C" esp_err_t esp_lv_adapter_lock(int32_t timeout_ms) {
    ++locks;
    last_timeout = timeout_ms;
    return lock_result;
}
extern "C" void esp_lv_adapter_unlock(void) { ++unlocks; }

int main() {
    static_assert(!std::is_copy_constructible_v<DisplayLock>);
    static_assert(!std::is_move_constructible_v<DisplayLock>);
    {
        DisplayLock lock(1000);
        assert(lock.acquired());  // ESP_OK is zero, not a false acquisition.
        assert(locks == 1 && unlocks == 0 && last_timeout == 1000);
    }
    assert(unlocks == 1);

    lock_result = 1;  // Synthetic nonzero SDK error.
    {
        DisplayLock lock(20);
        assert(!lock.acquired());
        assert(last_timeout == 20);
    }
    assert(unlocks == 1);  // Never release a lock that was not acquired.

    lock_result = ESP_OK;
    const auto early_return = [] {
        DisplayLock lock(20);
        assert(lock.acquired());
        return;
    };
    early_return();
    assert(locks == 3 && unlocks == 2);
    std::puts("PASS: ESP_OK lock semantics, failed acquisition and scope cleanup");
}
