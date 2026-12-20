#pragma once

// Test doubles for the ESP-IDF 5.5.5 API names/signatures used by dpf_ble.
// These structs are not ABI models. Tasks/timers never execute and the driver
// injects asynchronous completions itself. GAP calls count/capture their target;
// GATT records descriptor ranges and owned write bytes/callback tokens. Selected
// SDK calls assert that SnapshotLock is released. No radio or real scheduling is
// simulated, and passing these tests does not verify SDK ABI or physical GATT.
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cassert>
using esp_err_t = int;
using SemaphoreHandle_t = void*;
using QueueHandle_t = void*;
using TaskHandle_t = void*;
using TickType_t = unsigned;
#define ESP_OK 0
inline void stub_log(const char*, const char*, ...) {}
#define ESP_LOGI(...) stub_log(__VA_ARGS__)
#define ESP_LOGW(...) stub_log(__VA_ARGS__)
#define portMAX_DELAY 0xffffffff
#define pdTRUE 1
#define pdPASS 1
#define configMAX_PRIORITIES 25
#define NIMBLE_HS_STACK_SIZE 6144
#define NIMBLE_CORE 0
#define BLE_HS_CONN_HANDLE_NONE 0xffff
#define BLE_HS_EALREADY 2
#define BLE_HS_ENOTCONN 7
#define BLE_HS_EAUTHEN 23
#define BLE_HS_EDONE 14
#define BLE_HS_ETIMEOUT 13
#define BLE_HS_ATT_ERR(x) (0x100 + (x))
#define BLE_HS_HCI_ERR(x) (0x200 + (x))
#define BLE_ATT_ERR_INSUFFICIENT_AUTHEN 5
#define BLE_ATT_ERR_INSUFFICIENT_AUTHOR 8
#define BLE_ATT_ERR_INSUFFICIENT_ENC 15
#define BLE_ERR_REM_USER_CONN_TERM 19
#define BLE_HCI_ADV_RPT_EVTYPE_ADV_IND 0
#define BLE_HCI_ADV_RPT_EVTYPE_DIR_IND 1
#define BLE_GAP_EVENT_CONNECT 0
#define BLE_GAP_EVENT_DISCONNECT 1
#define BLE_GAP_EVENT_TERM_FAILURE 6
#define BLE_GAP_EVENT_DISC 7
#define BLE_GAP_EVENT_DISC_COMPLETE 8
#define BLE_GAP_EVENT_ENC_CHANGE 10
#define BLE_GAP_EVENT_PASSKEY_ACTION 11
#define BLE_GAP_EVENT_NOTIFY_RX 12
struct ble_addr_t { uint8_t type; uint8_t val[6]; };
struct ble_uuid_t { char text[37]{}; };
struct ble_uuid_any_t { ble_uuid_t u; };
struct ble_gatt_error { int status; };
struct ble_gatt_attr { uint16_t handle; uint16_t offset; void* om; };
struct ble_gatt_dsc { uint16_t handle; ble_uuid_any_t uuid; };
struct os_mbuf { const uint8_t* data; uint16_t length; };
#define OS_MBUF_PKTLEN(om) ((om)->length)
inline int os_mbuf_copydata(const os_mbuf* om, int offset, int length, void* out) {
    if (offset < 0 || length < 0 || offset + length > om->length) return -1;
    std::memcpy(out, om->data + offset, length); return 0;
}
struct ble_gatt_svc { uint16_t start_handle, end_handle; ble_uuid_any_t uuid; };
struct ble_gatt_chr { uint16_t def_handle, val_handle; uint8_t properties; ble_uuid_any_t uuid; };
struct ble_hs_adv_fields { const uint8_t* name; uint8_t name_len; };
struct ble_gap_disc_params { uint8_t passive, filter_duplicates; };
struct ble_gap_event {
    int type = 0;
    struct { os_mbuf* om; uint16_t attr_handle; uint16_t conn_handle; uint8_t indication; } notify_rx{};
    struct { ble_addr_t addr; int8_t rssi; uint8_t event_type; uint8_t* data; uint8_t length_data; } disc{};
    struct { int reason; } disc_complete{};
    struct { int status; uint16_t conn_handle; } connect{};
    struct { int reason; struct { uint16_t conn_handle; } conn; } disconnect{};
    struct { int status; uint16_t conn_handle; } enc_change{};
    struct { uint16_t conn_handle; } passkey{};
    struct { int status; uint16_t conn_handle; } term_failure{};
};
struct ble_npl_event {};
struct ble_npl_eventq {};
struct { void(*reset_cb)(int); void(*sync_cb)(); } ble_hs_cfg;
inline int cancel_calls = 0, terminate_calls = 0;
inline int stub_lock_depth = 0;
inline void sdk_unlocked() { assert(stub_lock_depth == 0); }
inline int connect_calls = 0;
inline ble_addr_t connected_address{};
inline unsigned descriptor_calls = 0, stub_write_count = 0;
inline uint16_t descriptor_start = 0, descriptor_end = 0, stub_mtu = 23;
inline int stub_write_result = 0, stub_queue_result = 1;
using AttrCallback = int(*)(uint16_t, const ble_gatt_error*, ble_gatt_attr*, void*);
using DescriptorCallback = int(*)(uint16_t, const ble_gatt_error*, uint16_t, const ble_gatt_dsc*, void*);
inline DescriptorCallback descriptor_callback = nullptr;
inline void* descriptor_arg = nullptr;
struct StubWrite { uint16_t handle; char bytes[16]; size_t length; AttrCallback callback; void* arg; };
inline StubWrite stub_writes[64]{};
struct ble_npl_callout {};
inline int ble_npl_callout_init(ble_npl_callout*, ble_npl_eventq*, void(*)(ble_npl_event*), void*) { return 0; }
inline int ble_npl_callout_reset(ble_npl_callout*, unsigned) { return 0; }
inline void ble_npl_callout_stop(ble_npl_callout*) {}
inline unsigned ble_npl_time_ms_to_ticks32(unsigned ms) { return ms; }
inline uint16_t ble_att_mtu(uint16_t) { sdk_unlocked(); return stub_mtu; }
inline int ble_gattc_disc_all_dscs(uint16_t, uint16_t start, uint16_t end, DescriptorCallback callback, void* arg) {
    sdk_unlocked(); ++descriptor_calls; descriptor_start = start; descriptor_end = end;
    descriptor_callback = callback; descriptor_arg = arg; return 0;
}
inline int ble_gattc_write_flat(uint16_t, uint16_t handle, const void* data, uint16_t length, AttrCallback callback, void* arg) {
    sdk_unlocked(); assert(stub_write_count < 64 && length <= sizeof(stub_writes[0].bytes));
    auto& write = stub_writes[stub_write_count++];
    write = {}; write.handle = handle; write.length = length; write.callback = callback; write.arg = arg;
    std::memcpy(write.bytes, data, length); return stub_write_result;
}
inline int ble_gattc_write_no_rsp_flat(uint16_t connection, uint16_t handle, const void* data, uint16_t length) {
    return ble_gattc_write_flat(connection, handle, data, length, nullptr, nullptr);
}
inline int xSemaphoreTake(SemaphoreHandle_t, unsigned) { ++stub_lock_depth; return 1; }
inline int xSemaphoreGive(SemaphoreHandle_t) { --stub_lock_depth; return 1; }
inline SemaphoreHandle_t xSemaphoreCreateMutex() { return reinterpret_cast<void*>(1); }
inline QueueHandle_t xQueueCreate(unsigned, unsigned) { return reinterpret_cast<void*>(1); }
inline int xQueueSend(QueueHandle_t, const void*, unsigned) { return stub_queue_result; }
inline int xQueueReceive(QueueHandle_t, void*, unsigned) { return 0; }
inline void xTaskNotifyGive(TaskHandle_t) {}
inline void ulTaskNotifyTake(int, unsigned) {}
inline void vTaskDelete(TaskHandle_t) {}
inline void vTaskDelay(unsigned);
#define pdMS_TO_TICKS(x) (x)
inline int xTaskCreate(void(*)(void*), const char*, unsigned, void*, unsigned, TaskHandle_t*) { return 1; }
inline int xTaskCreatePinnedToCore(void(*)(void*), const char*, unsigned, void*, unsigned, TaskHandle_t*, int) { return 1; }
inline int ble_gap_disc_cancel() { return 0; }
inline int ble_gap_conn_cancel() { ++cancel_calls; return 0; }
inline int ble_gap_terminate(uint16_t, uint8_t) { ++terminate_calls; return 0; }
inline int ble_hs_id_infer_auto(int, uint8_t*) { return 0; }
inline int ble_hs_util_ensure_addr(int) { return 0; }
inline int ble_gap_disc(uint8_t, int, const ble_gap_disc_params*, int(*)(ble_gap_event*, void*), void*) { return 0; }
inline int ble_gap_connect(uint8_t, const ble_addr_t* address, int, const void*, int(*)(ble_gap_event*, void*), void*) { sdk_unlocked(); ++connect_calls; connected_address = *address; return 0; }
inline int ble_gattc_disc_all_chrs(uint16_t, uint16_t, uint16_t, int(*)(uint16_t, const ble_gatt_error*, const ble_gatt_chr*, void*), void*) { return 0; }
inline int ble_gattc_disc_all_svcs(uint16_t, int(*)(uint16_t, const ble_gatt_error*, const ble_gatt_svc*, void*), void*) { return 0; }
inline int ble_hs_adv_parse_fields(ble_hs_adv_fields*, const uint8_t*, uint8_t) { return 1; }
inline void ble_uuid_to_str(const ble_uuid_t* uuid, char* out) { std::strcpy(out, uuid->text); }
inline void ble_npl_eventq_put(ble_npl_eventq*, ble_npl_event*) {}
inline void ble_npl_event_init(ble_npl_event*, void(*)(ble_npl_event*), void*) {}
inline ble_npl_eventq* nimble_port_get_dflt_eventq() { return nullptr; }
inline void nimble_port_run() {}
inline esp_err_t nimble_port_init() { return 0; }
inline esp_err_t nimble_port_deinit() { return 0; }
inline int nimble_port_stop() { return 0; }

inline int64_t stub_now_us = 0;
inline void vTaskDelay(unsigned ticks) { stub_now_us += ticks * 1000; }
inline int64_t esp_timer_get_time() { return stub_now_us; }
