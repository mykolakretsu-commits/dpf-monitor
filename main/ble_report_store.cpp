#include "ble_report_store.hpp"
#include "esp_log.h"
#include <algorithm>
#include <cstring>

namespace {
constexpr char tag[] = "ble_report";
constexpr char key[] = "report_v1";
}

BleReportStore::~BleReportStore() { if (opened_) nvs_close(handle_); }

bool BleReportStore::open() {
    // HistoryStore initializes NVS once. An error never triggers a flash erase.
    auto result = nvs_open("dpf_ble_diag", NVS_READWRITE, &handle_);
    if (result != ESP_OK) {
        error_ = "BLE REPORT NVS UNAVAILABLE";
        ESP_LOGE(tag, "Open failed: %s", esp_err_to_name(result));
        return false;
    }
    opened_ = true;
    size_t size = report_.size();
    result = nvs_get_blob(handle_, key, report_.data(), &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) return true;
    if (result != ESP_OK || size == 0 || size > report_.size() || report_[size - 1] != '\0') {
        error_ = "SAVED BLE REPORT UNREADABLE";
        ESP_LOGE(tag, "Saved report cannot be read; preserving it (%s)", esp_err_to_name(result));
        return true;
    }
    report_valid_ = true;
    // Export only; adopting a channel requires the separate explicit bind/test
    // action, validated profile codec and a new actual GATT discovery.
    ESP_LOGI(tag, "SAVED_BLE_REPORT_BEGIN");
    for (size_t offset = 0; offset < size - 1; offset += 180) {
        ESP_LOGI(tag, "JSON %.*s", static_cast<int>(std::min<size_t>(180, size - 1 - offset)),
                 report_.data() + offset);
    }
    ESP_LOGI(tag, "SAVED_BLE_REPORT_END");
    return true;
}

bool BleReportStore::save(const dpf::BleSnapshot& snapshot) {
    if (!opened_) return false;
    if (!format_ble_report(snapshot, report_.data(), report_.size())) {
        error_ = "BLE REPORT TOO LARGE / INVALID";
        return false;
    }
    // NVS strings are limited to one page (~4 KiB); blobs support this 8 KiB cap.
    auto result = nvs_set_blob(handle_, key, report_.data(), std::strlen(report_.data()) + 1);
    if (result == ESP_OK) result = nvs_commit(handle_);
    if (result != ESP_OK) {
        error_ = "BLE REPORT NOT SAVED / NVS ERROR";
        ESP_LOGE(tag, "Save failed: %s", esp_err_to_name(result));
        return false;
    }
    error_ = nullptr;
    report_valid_ = true;
    ESP_LOGI(tag, "Selected-peer report saved (%u bytes); export available after restart",
             static_cast<unsigned>(std::strlen(report_.data())));
    return true;
}
