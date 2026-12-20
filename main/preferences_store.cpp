#include "preferences_store.hpp"
#include "esp_log.h"
#include <array>

namespace { constexpr char tag[] = "ui_preferences"; constexpr char key[] = "prefs_v1"; }

PreferencesStore::~PreferencesStore() { if (opened_) nvs_close(handle_); }

bool PreferencesStore::open(dpf::Preferences& preferences) {
    // HistoryStore initializes NVS first. Separate namespace preserves preferences.
    auto result = nvs_open("dpf_ui", NVS_READWRITE, &handle_);
    if (result != ESP_OK) {
        error_ = "UI SETTINGS NVS UNAVAILABLE";
        ESP_LOGE(tag, "Open: %s", esp_err_to_name(result));
        return false;
    }
    opened_ = true;
    size_t size = 0;
    result = nvs_get_blob(handle_, key, nullptr, &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) { ESP_LOGI(tag, "Using default tile/sound preferences"); return true; }
    std::array<uint8_t, 64> bytes{};
    if (result == ESP_OK && size > 0 && size <= bytes.size()) {
        result = nvs_get_blob(handle_, key, bytes.data(), &size);
        if (result == ESP_OK && dpf::decode_preferences(bytes.data(), size, preferences)) {
            ESP_LOGI(tag, "Loaded saved tile/sound preferences (%u bytes)", static_cast<unsigned>(size));
            return true;
        }
    }
    preserve_invalid_ = true;
    error_ = "SAVED UI SETTINGS INVALID / PRESERVED";
    ESP_LOGE(tag, "Read/decode failed; original blob preserved");
    return false;
}

bool PreferencesStore::save(const dpf::Preferences& preferences) {
    if (!writable()) return false;
    const auto bytes = dpf::encode_preferences(preferences);
    if (bytes.empty()) { error_ = "UI SETTINGS INVALID / NOT SAVED"; return false; }
    auto result = nvs_set_blob(handle_, key, bytes.data(), bytes.size());
    if (result == ESP_OK) result = nvs_commit(handle_);
    if (result != ESP_OK) {
        error_ = "UI SETTINGS NOT SAVED / NVS ERROR";
        ESP_LOGE(tag, "Save: %s", esp_err_to_name(result));
        return false;
    }
    error_ = nullptr;
    ESP_LOGI(tag, "Tile/sound preferences saved (%u bytes)", static_cast<unsigned>(bytes.size()));
    return true;
}
