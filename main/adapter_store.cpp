#include "adapter_store.hpp"
#include "cJSON.h"
#include "esp_log.h"
#include <cmath>
#include <cstdio>

namespace {
constexpr char tag[] = "adapter_profile";
constexpr char key[] = "serial_v1";
// Observed on the user's selected IOS-Vlink in the real GATT report27.11.2026.
// This is a candidate serial channel; only a valid actual ATI response proves it.
constexpr char observed_service[] = "0x18f0";
constexpr char observed_write[] = "0x2af1";
constexpr char observed_notify[] = "0x2af0";
bool number(const cJSON* object, const char* key_name, unsigned& value, unsigned maximum) {
    const auto* item = cJSON_GetObjectItemCaseSensitive(object, key_name);
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) || item->valuedouble < 0 ||
        item->valuedouble > maximum || std::floor(item->valuedouble) != item->valuedouble) return false;
    value = static_cast<unsigned>(item->valuedouble); return true;
}
const char* string(const cJSON* object, const char* key_name) {
    const auto* item = cJSON_GetObjectItemCaseSensitive(object, key_name);
    return cJSON_IsString(item) ? item->valuestring : nullptr;
}
}

AdapterStore::~AdapterStore() { if (opened_) nvs_close(handle_); }
bool AdapterStore::open() {
    const auto result = nvs_open("dpf_adapter", NVS_READWRITE, &handle_);
    if (result != ESP_OK) { error_ = "ADAPTER SETTINGS NVS UNAVAILABLE"; return false; }
    opened_ = true;
    char result_json[512]{};
    size_t size = sizeof(result_json);
    if (nvs_get_blob(handle_, "last_result", result_json, &size) == ESP_OK && size > 0 &&
        size <= sizeof(result_json) && result_json[size-1] == 0) {
        ESP_LOGI(tag, "SAVED_ADAPTER_RESULT_BEGIN");
        for (size_t offset=0; offset<size-1; offset+=180)
            ESP_LOGI(tag, "JSON %.*s", static_cast<int>(std::min<size_t>(180, size-1-offset)), result_json+offset);
        ESP_LOGI(tag, "SAVED_ADAPTER_RESULT_END");
    }
    return true;
}
bool AdapterStore::load(dpf::BleSerialProfile& out) {
    if (!opened_) return false;
    std::array<uint8_t, kAdapterProfileSize> bytes{};
    size_t size = bytes.size();
    const auto result = nvs_get_blob(handle_, key, bytes.data(), &size);
    if (result == ESP_ERR_NVS_NOT_FOUND) return false;
    if (result != ESP_OK || !decode_adapter_profile(bytes.data(), size, out)) {
        preserve_invalid_ = true; error_ = "ADAPTER SETTINGS INVALID / PRESERVED"; return false;
    }
    ESP_LOGI(tag, "Loaded explicitly bound adapter channel"); return true;
}
bool AdapterStore::save(const dpf::BleSerialProfile& profile) {
    if (!opened_ || preserve_invalid_) return false;
    const auto bytes = encode_adapter_profile(profile);
    if (bytes.empty()) { error_ = "ADAPTER PROFILE INVALID"; return false; }
    auto result = nvs_set_blob(handle_, key, bytes.data(), bytes.size());
    if (result == ESP_OK) result = nvs_commit(handle_);
    if (result != ESP_OK) { error_ = "ADAPTER PROFILE NOT SAVED"; return false; }
    error_ = nullptr; ESP_LOGI(tag, "Selected adapter channel saved; ATI validation still required"); return true;
}
bool AdapterStore::bind_observed_report(const char* json, dpf::BleSerialProfile& out) {
    if (!json) { error_ = "NO SAVED VGATE GATT REPORT"; return false; }
    cJSON* report = cJSON_ParseWithOpts(json, nullptr, true);
    if (!report) { error_ = "SAVED GATT REPORT INVALID"; return false; }
    dpf::BleSerialProfile candidate;
    bool valid = false;
    do {
        unsigned schema = 0, type = 0;
        if (!number(report, "schema", schema, 1) || schema != 1 ||
            !number(report, "address_type", type, 3)) break;
        const auto* mode = string(report, "mode");
        const auto* address = string(report, "address");
        const auto* name = string(report, "name");
        if (!mode || std::strcmp(mode, "BLE_DISCOVERY_ONLY") || !address || std::strlen(address) != 17 ||
            !name || std::strlen(name) >= sizeof(candidate.peer.name) ||
            !cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(report, "attributes_truncated"))) break;
        unsigned octets[6]{};
        bool address_valid = true;
        for (size_t i=0; i<17; ++i) {
            if (i%3 == 2) { if (address[i] != ':') address_valid = false; }
            else if (!((address[i]>='0' && address[i]<='9') || (address[i]>='a' && address[i]<='f') ||
                       (address[i]>='A' && address[i]<='F'))) address_valid = false;
        }
        if (!address_valid) break;
        if (std::sscanf(address, "%2x:%2x:%2x:%2x:%2x:%2x", &octets[5], &octets[4], &octets[3],
                        &octets[2], &octets[1], &octets[0]) != 6) break;
        for (size_t i=0; i<6; ++i) candidate.peer.address[i] = static_cast<uint8_t>(octets[i]);
        candidate.peer.address_type = static_cast<uint8_t>(type); candidate.peer.connectable = true;
        std::strcpy(candidate.peer.name, name);
        const auto* attributes = cJSON_GetObjectItemCaseSensitive(report, "attributes");
        if (!cJSON_IsArray(attributes) || cJSON_GetArraySize(attributes) > 64) break;
        unsigned start = 0, end = 0; int service_count = 0, writes = 0, notifications = 0;
        bool malformed_service = false;
        const cJSON* row = nullptr;
        cJSON_ArrayForEach(row, attributes) {
            const auto* kind = string(row, "kind"); const auto* uuid = string(row, "uuid");
            if (kind && uuid && !std::strcmp(kind,"svc") && !std::strcmp(uuid,observed_service)) {
                ++service_count;
                if (!number(row,"start",start,65535) || !number(row,"end",end,65535) || start == 0 || end <= start) malformed_service = true;
            }
        }
        if (service_count != 1 || malformed_service) break;
        cJSON_ArrayForEach(row, attributes) {
            const auto* kind = string(row,"kind"); const auto* uuid = string(row,"uuid");
            unsigned handle = 0, properties = 0;
            if (!kind || !uuid || std::strcmp(kind,"chr") || !number(row,"value",handle,65535) ||
                !number(row,"properties",properties,255) || handle <= start || handle > end) continue;
            if (!std::strcmp(uuid,observed_write) && (properties & 0x0c)) ++writes;
            if (!std::strcmp(uuid,observed_notify) && (properties & 0x30)) ++notifications;
        }
        if (writes != 1 || notifications != 1) break;
        std::strcpy(candidate.service_uuid, observed_service);
        std::strcpy(candidate.write_uuid, observed_write);
        std::strcpy(candidate.notify_uuid, observed_notify);
        valid = adapter_profile_valid(candidate);
    } while(false);
    cJSON_Delete(report);
    if (!valid) { error_ = "GATT DOES NOT MATCH OBSERVED VGATE CHANNEL"; return false; }
    if (!save(candidate)) return false;
    out = candidate; return true;
}

bool AdapterStore::save_result(const dpf::BleElmSnapshot& state, uint64_t uptime) {
    if (!opened_ || (state.phase != dpf::BleElmPhase::Ready && state.phase != dpf::BleElmPhase::Error)) return false;
    cJSON* object = cJSON_CreateObject();
    if (!object) { error_ = "ADAPTER REPORT ALLOCATION FAILED"; return false; }
    bool fields = cJSON_AddNumberToObject(object, "schema", 1) &&
        cJSON_AddNumberToObject(object, "phase", static_cast<unsigned>(state.phase)) &&
        cJSON_AddStringToObject(object, "identity", state.identity);
    const bool voltage_valid = state.phase == dpf::BleElmPhase::Ready && state.voltage_available &&
        std::isfinite(state.voltage_v) && state.voltage_v >= 0 && state.voltage_v <= 36;
    fields = fields && cJSON_AddBoolToObject(object, "voltage_available", voltage_valid);
    if (voltage_valid) fields = fields && cJSON_AddNumberToObject(object, "voltage_v", state.voltage_v);
    fields = fields && cJSON_AddStringToObject(object, "message", state.message) &&
        cJSON_AddNumberToObject(object, "uptime_ms", static_cast<double>(uptime)) &&
        cJSON_AddBoolToObject(object, "ecu_validated", false);
    if (!fields) { cJSON_Delete(object); error_ = "ADAPTER REPORT ALLOCATION FAILED"; return false; }
    char json[512]{};
    const bool encoded = cJSON_PrintPreallocated(object, json, sizeof(json), false);
    cJSON_Delete(object);
    if (!encoded) { error_ = "ADAPTER REPORT TOO LARGE"; return false; }
    auto result = nvs_set_blob(handle_, "last_result", json, std::strlen(json)+1);
    if (result == ESP_OK) result = nvs_commit(handle_);
    if (result != ESP_OK) { error_ = "ADAPTER REPORT NOT SAVED"; return false; }
    error_ = nullptr;
    ESP_LOGI(tag, "Actual adapter test result saved; ECU mapping remains unverified");
    return true;
}
