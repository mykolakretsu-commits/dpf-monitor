#include "esp_heap_caps.h"
#include "esp_heap_caps_init.h"

extern "C" esp_err_t __real_heap_caps_add_region_with_caps(const uint32_t[], intptr_t, intptr_t);

extern "C" esp_err_t __wrap_heap_caps_add_region_with_caps(const uint32_t caps[], intptr_t start, intptr_t end) {
    // IDF 5.5.5 tries to reclaim PSRAM page tails after mapped code and
    // constants. Tiny tails can be too small for TLSF metadata; its diagnostic
    // then calls printf before the startup locks exist. Tail reclaim is optional.
    if ((caps[0] & MALLOC_CAP_SPIRAM) && end > start && end - start < 4096) return ESP_ERR_INVALID_SIZE;
    return __real_heap_caps_add_region_with_caps(caps, start, end);
}
