#include "ecu_store.hpp"
#include "esp_log.h"
#include "cJSON.h"
#include <algorithm>
namespace { constexpr char tag[] = "ecu_report"; }
EcuStore::~EcuStore() { if (opened_) nvs_close(handle_); }
bool EcuStore::open() {
    if (nvs_open("dpf_ecu", NVS_READWRITE, &handle_) != ESP_OK) {
        error_ = "ECU REPORT NVS UNAVAILABLE"; return false;
    }
    opened_ = true; has_report_ = read();
    if (has_report_) dump();
    return true;
}
bool EcuStore::read() {
    size_t size = sizeof(json_);
    const auto result = nvs_get_blob(handle_, "report_v1", json_, &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) return false;
    if (result != ESP_OK || !size || size > sizeof(json_) || json_[size - 1] != 0) {
        error_ = "SAVED ECU REPORT INVALID / PRESERVED"; return false;
    }
    auto* object = cJSON_ParseWithOpts(json_, nullptr, true);
    const auto* schema = cJSON_GetObjectItemCaseSensitive(object, "schema");
    const auto* mode = cJSON_GetObjectItemCaseSensitive(object, "mode");
    const bool valid = cJSON_IsNumber(schema) && schema->valuedouble == 1 && cJSON_IsString(mode) &&
        std::strcmp(mode->valuestring, "ECU_READ_ONLY_CAPTURE") == 0;
    cJSON_Delete(object);
    if (!valid) error_ = "SAVED ECU REPORT INVALID / PRESERVED";
    return valid;
}
bool EcuStore::save(const dpf::ecu::Snapshot& state, uint64_t uptime) {
    if (!opened_) return false;
    if (!format_ecu_report(state, uptime, json_, sizeof(json_))) { error_ = "ECU REPORT ENCODING FAILED"; return false; }
    auto result = nvs_set_blob(handle_, "report_v1", json_, std::strlen(json_) + 1);
    if (result == ESP_OK) result = nvs_commit(handle_);
    if (result != ESP_OK) { error_ = "ECU REPORT NOT SAVED"; return false; }
    has_report_ = true; error_ = nullptr;
    ESP_LOGI(tag, "ECU_REPORT_SAVED identity_matched=%u records=%u; DPF decoding unverified",
        static_cast<unsigned>(state.identity_matched), static_cast<unsigned>(state.record_count));
    return true;
}
void EcuStore::dump() {
    if (!opened_ || !read()) { ESP_LOGI(tag, "NO_SAVED_ECU_REPORT"); return; }
    ESP_LOGI(tag, "SAVED_ECU_REPORT_BEGIN");
    const size_t length = std::strlen(json_);
    for (size_t offset = 0; offset < length; offset += 180)
        ESP_LOGI(tag, "JSON %.*s", static_cast<int>(std::min<size_t>(180, length - offset)), json_ + offset);
    ESP_LOGI(tag, "SAVED_ECU_REPORT_END");
}
