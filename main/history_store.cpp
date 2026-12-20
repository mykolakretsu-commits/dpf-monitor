#include "history_store.hpp"
#include "field_state.hpp"
#include "esp_log.h"
#include "nvs_flash.h"
#include <array>

namespace { constexpr char tag[] = "field_history"; constexpr char key[] = "state_v1"; }

HistoryStore::~HistoryStore() { if (opened_) nvs_close(handle_); }

bool HistoryStore::open() {
    auto result = nvs_flash_init();
    if (result == ESP_OK) result = nvs_open(dpf::kLiveNamespace, NVS_READWRITE, &handle_);
    if (result != ESP_OK) {
        error_ = "HISTORY NVS UNAVAILABLE";
        ESP_LOGE(tag, "Open failed: %s; no flash erase", esp_err_to_name(result));
        return false;
    }
    opened_ = true;
    return true;
}

dpf::RestoreResult HistoryStore::load(dpf::Monitor& monitor) {
    if (!opened_) return dpf::RestoreResult::Invalid;
    std::array<uint8_t, dpf::kMaxHistoryBlobBytes> bytes{};
    size_t size = bytes.size();
    auto result = nvs_get_blob(handle_, key, bytes.data(), &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) {
        // Preserve user brightness/night settings, never old demo cycles or
        // checkpoints. The legacy namespace remains untouched/read-only.
        nvs_handle_t legacy = 0;
        if (nvs_open(dpf::kDemoNamespace, NVS_READONLY, &legacy) == ESP_OK) {
            size = bytes.size();
            if (nvs_get_blob(legacy, key, bytes.data(), &size) == ESP_OK &&
                size > 0 && size <= bytes.size()) {
                imported_ = migrate_display_settings(bytes.data(), size, monitor);
            }
            nvs_close(legacy);
        }
        ESP_LOGI(tag, "New dpf_live history; display settings imported=%u; old cycles excluded", imported_);
        return dpf::RestoreResult::Restored;
    }
    auto restored = dpf::RestoreResult::Invalid;
    if (result == ESP_OK && size > 0 && size <= bytes.size()) restored = monitor.restore(bytes.data(), size);
    if (restored == dpf::RestoreResult::Invalid) {
        preserve_invalid_ = true;
        error_ = "SAVED HISTORY INVALID / PRESERVED";
        ESP_LOGE(tag, "Live history read/decode failed; original blob preserved");
    } else {
        ESP_LOGI(tag, "Loaded dpf_live history");
    }
    return restored;
}

bool HistoryStore::save(const dpf::Monitor& monitor) {
    if (!writable()) return false;
    const auto bytes = monitor.encode();
    auto result = nvs_set_blob(handle_, key, bytes.data(), bytes.size());
    if (result == ESP_OK) result = nvs_commit(handle_);
    if (result != ESP_OK) {
        error_ = "HISTORY NOT SAVED / NVS ERROR";
        ESP_LOGE(tag, "Save failed: %s", esp_err_to_name(result));
        return false;
    }
    error_ = nullptr;
    return true;
}
