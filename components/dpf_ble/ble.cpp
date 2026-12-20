#include "dpf/ble.hpp"
#include "dpf/ble_elm.hpp"
#include "dpf/ble_elm_model.hpp"
#include "dpf/elm.hpp"
#include "dpf/ecu_probe.hpp"
#include "dpf/live_reader.hpp"
#include "esp_timer.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

extern "C" {
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "os/os_mbuf.h"
}

namespace dpf {
namespace {
constexpr char kTag[] = "dpf_ble";
constexpr int32_t kScanDurationMs = 15000;
constexpr int32_t kConnectTimeoutMs = 10000;
constexpr uint16_t kNoConnection = BLE_HS_CONN_HANDLE_NONE;

enum class Action : uint8_t { Scan, Inspect, Disconnect, ElmStart, ElmStop, EcuStart, LiveStart, Sleep };
struct Command {
    Action action = Action::Disconnect;
    BleDevice peer{};
    BleSerialProfile profile{};
};
enum class Pending : uint8_t { None, Scan, Inspect, Elm };
struct ServiceRange { uint16_t start = 0, end = 0; };

BleSnapshot snapshot;
BleElmSnapshot elm_snapshot;
ScanCatalog catalog(snapshot);
SemaphoreHandle_t snapshot_mutex = nullptr;
QueueHandle_t commands = nullptr;
TaskHandle_t control_task_handle = nullptr;
std::atomic<bool> started{false};
std::atomic<bool> sleep_requested{false}, sleep_quiesced{false};
bool nimble_initialized = false, port_stopped = false; // Main task only.
std::atomic<bool> stop_completed{false};
std::atomic<int> stop_result{0};
std::atomic_flag starting = ATOMIC_FLAG_INIT;
ble_npl_event command_event{};
Command staged_command;

// Separate atomics keep the watchdog readable if the host/report mutex stalls.
// Use native-width counters: 64-bit atomics require a lock on this ESP32 target.
std::atomic<bool> vehicle_radio_allowed{true};
std::atomic<bool> health_host_running{false}, health_host_synced{false};
std::atomic<bool> health_monitoring_requested{false}, health_recovery_required{false};
std::atomic<BleTerminalGate> health_terminal_gate{BleTerminalGate::None};
std::atomic<uint32_t> health_heartbeat_ms{0}, health_progress_ms{0};
std::atomic<uint32_t> health_pending_since_ms{0}, health_pending_commands{0};

// All fields below belong exclusively to the NimBLE host task. Public actions
// travel via the command worker and its host event, never through callbacks.
bool elm_enabled = false;
bool elm_failing = false;
bool ecu_mode = false;
ecu::Probe ecu_probe;
bool live_mode = false;
ecu::LiveReader live_reader;
uint32_t live_identity_generation = 0;
uint64_t live_poll_after_ms = 0;
constexpr uint64_t kLiveRetryPauseMs = 15000;
uint64_t live_retry_after_ms = 0;
BleSerialProfile elm_profile{};
ble_elm_detail::Channel elm_channel{};
enum class ElmStage : uint8_t { Idle, Discovering, Descriptors, Subscribing, Bootstrap, Ready, Retry };
ElmStage elm_stage = ElmStage::Idle;
ble_npl_callout heartbeat{};
elm::ReconnectBackoff elm_backoff({500, 8000, 6});
elm::FrameParser bootstrap_parser;
uint64_t elm_deadline_ms = 0, voltage_started_ms = 0;
uint16_t cccd_handle = 0;
unsigned cccd_count = 0;
uint8_t cccd_bytes[2]{};
bool tx_pending = false, transport_close_requested = false;
uint64_t tx_started_ms = 0;
uint8_t tx_owned[16]{};
enum class RetryMode : uint8_t { Never, Bounded, WhileMonitoring };
void elm_fail(const char* message, RetryMode retry = RetryMode::WhileMonitoring);
void elm_tick();
int transmit_event(uint16_t, const ble_gatt_error*, ble_gatt_attr*, void*);
class BleTransport final : public elm::Transport {
public:
    elm::WriteResult write(const uint8_t* bytes, size_t length) override;
    void close() override { transport_close_requested = true; }
};
BleTransport elm_transport;
elm::Session elm_session(elm_transport);
uint64_t now_ms() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000; }
void mark_progress() { health_progress_ms.store(static_cast<uint32_t>(now_ms()), std::memory_order_relaxed); }

bool synced = false;
bool scanning = false;
bool scan_completed = false;
bool connecting = false;
bool connect_cancel_in_flight = false;
bool terminating = false;
bool discovering = false;
uint32_t generation = 1;
uint32_t connect_generation = 0;
uint32_t connection_generation = 0;
uint16_t connection_handle = kNoConnection;
Pending pending = Pending::None;
BleDevice pending_peer{};
std::array<ServiceRange, kBleAttributeCapacity> services{};
size_t service_count = 0;
size_t service_index = 0;

class SnapshotLock {
public:
    SnapshotLock() { xSemaphoreTake(snapshot_mutex, portMAX_DELAY); }
    ~SnapshotLock() { xSemaphoreGive(snapshot_mutex); }
};

bool take_public_snapshot_lock() {
    if (xSemaphoreTake(snapshot_mutex, pdMS_TO_TICKS(20)) == pdTRUE) return true;
    health_recovery_required.store(true, std::memory_order_release);
    return false;
}

void set_phase(BlePhase phase, const char* message) {
    {
        SnapshotLock lock;
        snapshot.phase = phase;
        std::snprintf(snapshot.message, sizeof(snapshot.message), "%s", message);
        ++snapshot.revision;
    }
    ESP_LOGI(kTag, "%s", message);
}

void set_message(const char* message) {
    SnapshotLock lock;
    std::snprintf(snapshot.message, sizeof(snapshot.message), "%s", message);
    ++snapshot.revision;
}

bool authentication_required(int code) {
    return code == BLE_HS_EAUTHEN ||
        code == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHEN) ||
        code == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHOR) ||
        code == BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_ENC);
}

void sdk_error(const char* operation, int code, RetryMode retry = RetryMode::WhileMonitoring) {
    char message[sizeof(snapshot.message)];
    if (authentication_required(code)) {
        std::snprintf(message, sizeof(message), "%s: authentication required; pairing disabled", operation);
        retry = live_mode ? RetryMode::Never : RetryMode::Bounded;
        if (live_mode) health_terminal_gate.store(BleTerminalGate::Authentication, std::memory_order_release);
    } else {
        std::snprintf(message, sizeof(message), "%s failed (code %d)", operation, code);
    }
    ESP_LOGW(kTag, "%s", message);
    set_phase(BlePhase::Error, message);
    if (elm_enabled && !elm_failing) elm_fail(message, retry);
}

void* token() { return reinterpret_cast<void*>(static_cast<uintptr_t>(generation)); }
uint32_t token_generation(void* arg) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(arg)); }
void next_generation() { if (++generation == 0) ++generation; }

bool valid_discovery(uint16_t handle, void* arg) {
    return discovering && !terminating && handle == connection_handle &&
        token_generation(arg) == generation && connection_generation == generation;
}

void append_attribute(const BleAttribute& attribute) {
    SnapshotLock lock;
    if (snapshot.attribute_count < kBleAttributeCapacity) {
        snapshot.attributes[snapshot.attribute_count++] = attribute;
    } else {
        snapshot.attributes_truncated = true;
    }
    ++snapshot.revision;
}

void mark_attributes_truncated() {
    SnapshotLock lock;
    snapshot.attributes_truncated = true;
    ++snapshot.revision;
}

void set_elm_phase(BleElmPhase phase, const char* message) {
    SnapshotLock lock;
    elm_snapshot.phase = phase;
    std::snprintf(elm_snapshot.message, sizeof(elm_snapshot.message), "%s", message);
    ++elm_snapshot.revision;
}
void clear_elm_measurements(bool identity) {
    SnapshotLock lock;
    elm_snapshot.voltage_available = false;
    elm_snapshot.voltage_v = 0;
    if (identity) elm_snapshot.identity[0] = 0;
    ++elm_snapshot.revision;
}
void retire_elm_session() {
    elm_session.on_disconnected(connection_generation);
    elm::Reply ignored{};
    const bool has_reply = elm_session.take_reply(ignored);
    {
        SnapshotLock lock;
        if (ecu_mode && has_reply) ecu_probe.receive(ignored, now_ms());
        ecu_probe.cancel("ECU capture stopped; start ECU DIAGNOSTICS explicitly");
        live_reader.stop(now_ms(), "Monitoring disconnected / values unavailable");
        live_identity_generation = 0;
    }
    bootstrap_parser.reset();
    tx_pending = transport_close_requested = false;
    elm_channel = {};
    cccd_count = cccd_handle = 0;
    live_retry_after_ms = 0;
    elm_stage = ElmStage::Idle;
    clear_elm_measurements(true);
}
void begin_pending();
int gap_event(ble_gap_event* event, void* arg);
int service_event(uint16_t handle, const ble_gatt_error* error, const ble_gatt_svc* service, void* arg);
int characteristic_event(uint16_t handle, const ble_gatt_error* error, const ble_gatt_chr* chr, void* arg);

// Invalidating the generation happens before cancellation. Already queued GATT
// callbacks cannot publish into the retained report or a later scan/selection.
bool stop_active() {
    discovering = false;
    if (scanning) {
        const int rc = ble_gap_disc_cancel();
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            sdk_error("Cancel scan", rc);
            return false;
        }
        scanning = false;
    }
    if (connecting && !connect_cancel_in_flight) {
        const int rc = ble_gap_conn_cancel();
        if (rc == BLE_HS_EALREADY) {
            connecting = false;
            connect_cancel_in_flight = false;
        } else if (rc != 0) {
            sdk_error("Cancel connection", rc);
            return false;
        } else {
            connect_cancel_in_flight = true;
        }
        // Successful cancellation completes asynchronously in gap_event.
    }
    if (connection_handle != kNoConnection && !terminating) {
        const int rc = ble_gap_terminate(connection_handle, BLE_ERR_REM_USER_CONN_TERM);
        if (rc == BLE_HS_ENOTCONN) {
            connection_handle = kNoConnection;
        } else if (rc != 0) {
            sdk_error("Disconnect", rc);
            return false;
        } else {
            terminating = true;
        }
    }
    return true;
}

void begin_scan() {
    uint8_t own_address_type = 0;
    const int address_rc = ble_hs_id_infer_auto(0, &own_address_type);
    if (address_rc != 0) { sdk_error("Local BLE address", address_rc); return; }
    {
        SnapshotLock lock;
        catalog.reset();
        snapshot.attributes = {};
        snapshot.attribute_count = 0;
        snapshot.attributes_truncated = false;
    }
    scan_completed = false;
    set_phase(BlePhase::Scanning, "Active BLE scan (15 s)...");
    ble_gap_disc_params parameters{};
    parameters.passive = 0; // Obtain scan responses, including complete names.
    parameters.filter_duplicates = 0; // Merge advertisement and response ourselves.
    scanning = true;
    const int rc = ble_gap_disc(own_address_type, kScanDurationMs, &parameters, gap_event, token());
    if (rc != 0) {
        scanning = false;
        sdk_error("BLE scan", rc);
    }
}

void begin_inspection() {
    mark_progress();
    uint8_t own_address_type = 0;
    const int address_rc = ble_hs_id_infer_auto(0, &own_address_type);
    if (address_rc != 0) { sdk_error("Local BLE address", address_rc); return; }
    {
        SnapshotLock lock;
        snapshot.selected_index = catalog.find(pending_peer);
        snapshot.attributes = {};
        snapshot.attribute_count = 0;
        snapshot.attributes_truncated = false;
        ++snapshot.revision;
    }
    services = {};
    if (elm_enabled) {
        elm_stage = ElmStage::Discovering;
        elm_deadline_ms = now_ms() + 15000;
        set_elm_phase(BleElmPhase::Connecting, "Connecting to configured adapter...");
    }
    service_count = service_index = 0;
    ble_addr_t address{};
    address.type = pending_peer.address_type;
    std::memcpy(address.val, pending_peer.address.data(), sizeof(address.val));
    set_phase(BlePhase::Connecting, "Connecting to selected device (10 s timeout)...");
    connecting = true;
    connect_cancel_in_flight = false;
    connect_generation = generation;
    const int rc = ble_gap_connect(own_address_type, &address, kConnectTimeoutMs, nullptr, gap_event, token());
    if (rc != 0) {
        connecting = false;
        sdk_error("Connect", rc, RetryMode::WhileMonitoring);
    }
}

void begin_pending() {
    if (!vehicle_radio_allowed.load(std::memory_order_acquire)) return;
    if (scanning || connecting || connection_handle != kNoConnection) return;
    if (!synced) return;
    const auto action = pending;
    pending = Pending::None;
    if (action == Pending::Scan) begin_scan();
    else if (action == Pending::Inspect || action == Pending::Elm) begin_inspection();
}


bool valid_elm_callback(uint16_t handle, void* arg) {
    return elm_enabled && !terminating && handle == connection_handle &&
        connection_generation == generation && token_generation(arg) == generation;
}

void elm_fail(const char* message, RetryMode retry) {
    if (!elm_enabled || elm_failing) return;
    if (live_mode && health_terminal_gate.load(std::memory_order_acquire) != BleTerminalGate::None)
        retry = RetryMode::Never;
    mark_progress();
    elm_failing = true;
    retire_elm_session();
    next_generation();
    pending = Pending::None;
    const bool stopped = stop_active();
    if (!stopped && live_mode) health_recovery_required.store(true, std::memory_order_release);
    const auto now = now_ms();
    const bool can_retry = stopped && retry != RetryMode::Never && (!ecu_mode || live_mode);
    const bool fast_retry = can_retry && elm_backoff.schedule(now);
    const bool delayed_retry = can_retry && !fast_retry && live_mode && retry == RetryMode::WhileMonitoring;
    if (fast_retry || delayed_retry) {
        // The adapter can wake after the fast retries are exhausted. Keep a
        // single delayed attempt scheduled in monitor mode. Sleep and manual
        // diagnostics retire it together with the rest of the ELM session.
        if (delayed_retry) live_retry_after_ms = now + kLiveRetryPauseMs;
        elm_stage = ElmStage::Retry;
        char retry_message[sizeof(snapshot.message)]{};
        std::snprintf(retry_message, sizeof(retry_message), "%s%.76s",
            delayed_retry ? "Retry in 15 s: " : "Retry pending: ", message);
        set_elm_phase(BleElmPhase::RetryWait, delayed_retry ? retry_message : message);
        set_phase(BlePhase::Starting, retry_message);
    } else {
        elm_enabled = false;
        char terminal_message[sizeof(snapshot.message)]{};
        if (stopped && retry != RetryMode::Never) {
            std::snprintf(terminal_message, sizeof(terminal_message), "%.76s; retries exhausted", message);
        } else {
            std::snprintf(terminal_message, sizeof(terminal_message), "%s", message);
        }
        set_elm_phase(BleElmPhase::Error, terminal_message);
        set_phase(BlePhase::Error, terminal_message);
    }
    elm_failing = false;
}

void elm_protocol_fail(const char* message, BleTerminalGate gate = BleTerminalGate::ProtocolRejected) {
    if (live_mode) health_terminal_gate.store(gate, std::memory_order_release);
    elm_fail(message);
}

elm::WriteResult BleTransport::write(const uint8_t* bytes, size_t length) {
    if (!vehicle_radio_allowed.load(std::memory_order_acquire) || !elm_enabled ||
        connection_handle == kNoConnection || terminating ||
        connection_generation != generation) return {elm::WriteState::Disconnected, 0};
    if (tx_pending) return {elm::WriteState::WouldBlock, 0};
    // Probe mode permits exactly its current step, including identity gating.
    const bool live_active = live_mode && live_reader.snapshot().active;
    const char* current = elm::command_text(live_active ? live_reader.command() : ecu_probe.command());
    const bool identity_current = !live_active || live_identity_generation == generation;
    const bool probe_allowed = ecu_mode && identity_current && ecu::allowed_wire(bytes, length) && current &&
        std::strlen(current) + 1 == length && std::memcmp(current, bytes, length - 1) == 0;
    const bool allowed = probe_allowed || (bytes &&
        ((length == 4 && std::memcmp(bytes, "ATI\r", 4) == 0) ||
         (length == 5 && std::memcmp(bytes, "ATRV\r", 5) == 0)));
    if (!allowed || length > sizeof(tx_owned) || !elm_channel.write_handle || ble_att_mtu(connection_handle) < length + 3)
        return {elm::WriteState::Error, 0};
    std::memcpy(tx_owned, bytes, length);
    const bool response = (elm_channel.write_properties & 0x08) != 0;
    tx_pending = response;
    tx_started_ms = now_ms();
    const int rc = response ? ble_gattc_write_flat(connection_handle, elm_channel.write_handle,
        tx_owned, static_cast<uint16_t>(length), transmit_event, token()) :
        ble_gattc_write_no_rsp_flat(connection_handle, elm_channel.write_handle,
            tx_owned, static_cast<uint16_t>(length));
    if (rc != 0) {
        tx_pending = false;
        if (live_mode && authentication_required(rc))
            health_terminal_gate.store(BleTerminalGate::Authentication, std::memory_order_release);
        return {elm::WriteState::Error, 0};
    }
    return {elm::WriteState::Accepted, length};
}

int transmit_event(uint16_t handle, const ble_gatt_error* error, ble_gatt_attr* attr, void* arg) {
    if (!valid_elm_callback(handle, arg) || !tx_pending) return 0;
    // A callback without the submitted attribute cannot complete this write.
    if (attr && attr->handle != elm_channel.write_handle) return 0;
    if (!error || error->status != 0 || !attr) {
        if (error && error->status != 0) sdk_error("Adapter write", error->status);
        else elm_fail("Adapter write failed; stream discarded");
        return 0;
    }
    tx_pending = false;
    mark_progress();
    return 0;
}

void begin_bootstrap() {
    mark_progress();
    if (live_mode) {
        SnapshotLock lock;
        live_reader.stop(now_ms(), "Confirming ECU identity for monitoring...");
        live_identity_generation = 0;
        ecu_probe.start(now_ms(), true);
    }
    elm_session.on_connected(generation);
    bootstrap_parser.begin(elm::Command::Identify);
    elm_stage = ElmStage::Bootstrap;
    elm_deadline_ms = now_ms() + 3000;
    set_elm_phase(BleElmPhase::Synchronizing, "Requesting explicit ATI; awaiting actual prompt...");
    // ELM327DSJ: a bare CR can repeat the previous command. Send explicit ATI,
    // then synchronize Session only using the actual prompt from that response.
    const auto result = elm_transport.write(reinterpret_cast<const uint8_t*>("ATI\r"), 4);
    if (result.state != elm::WriteState::Accepted || result.accepted != 4) {
        elm_fail("Cannot send ATI; stream discarded");
    } else {
        set_elm_phase(BleElmPhase::Identifying, "Awaiting framed ELM327 identity...");
    }
}

int subscription_event(uint16_t handle, const ble_gatt_error* error, ble_gatt_attr* attr, void* arg) {
    if (!valid_elm_callback(handle, arg) || elm_stage != ElmStage::Subscribing) return 0;
    if (attr && attr->handle != cccd_handle) return 0;
    if (!error || error->status != 0 || !attr) {
        if (error && error->status != 0) sdk_error("CCCD subscription", error->status);
        else elm_fail("CCCD subscription failed; no adapter commands sent");
    } else {
        begin_bootstrap();
    }
    return 0;
}

int descriptor_event(uint16_t handle, const ble_gatt_error* error, uint16_t characteristic,
    const ble_gatt_dsc* descriptor, void* arg) {
    if (!valid_elm_callback(handle, arg) || elm_stage != ElmStage::Descriptors ||
        characteristic != elm_channel.notify_handle) return 0;
    if (!error) { elm_fail("Invalid descriptor completion"); return 0; }
    if (error->status == BLE_HS_EDONE) {
        if (cccd_count != 1) {
            elm_protocol_fail("RX must have exactly one discovered CCCD", BleTerminalGate::InvalidProfile); return 0;
        }
        cccd_bytes[0] = (elm_channel.notify_properties & 0x10) ? 1 : 2;
        cccd_bytes[1] = 0;
        elm_stage = ElmStage::Subscribing;
        elm_deadline_ms = now_ms() + 5000;
        set_elm_phase(BleElmPhase::Subscribing, "Subscribing to discovered RX descriptor...");
        const int rc = ble_gattc_write_flat(connection_handle, cccd_handle, cccd_bytes, 2,
            subscription_event, token());
        if (rc != 0) sdk_error("Queue CCCD subscription", rc);
    } else if (error->status != 0) {
        sdk_error("Descriptor discovery", error->status);
    } else if (descriptor) {
        if (descriptor->handle <= elm_channel.notify_handle || descriptor->handle > elm_channel.notify_end) {
            elm_fail("Descriptor outside configured RX range"); return 0;
        }
        char uuid[37]{};
        ble_uuid_to_str(&descriptor->uuid.u, uuid);
        if (ble_elm_detail::uuid_equal(uuid, "0x2902")) {
            ++cccd_count;
            cccd_handle = descriptor->handle;
        }
    }
    return 0;
}

void begin_elm_channel() {
    bool resolved;
    {
        SnapshotLock lock;
        resolved = ble_elm_detail::resolve_channel(elm_profile, snapshot, elm_channel);
    }
    if (!resolved) {
        elm_protocol_fail("Configured GATT channel absent, ambiguous or truncated", BleTerminalGate::InvalidProfile); return;
    }
    cccd_handle = 0;
    cccd_count = 0;
    elm_stage = ElmStage::Descriptors;
    elm_deadline_ms = now_ms() + 5000;
    set_elm_phase(BleElmPhase::Subscribing, "Discovering actual RX CCCD...");
    const int rc = ble_gattc_disc_all_dscs(connection_handle, elm_channel.notify_handle,
        elm_channel.notify_end, descriptor_event, token());
    if (rc != 0) sdk_error("Discover RX descriptors", rc);
}

void receive_elm(const uint8_t* bytes, size_t length) {
    if (elm_stage != ElmStage::Bootstrap && elm_stage != ElmStage::Ready) return;
    const uint32_t epoch = generation;
    const uint64_t now = now_ms();
    mark_progress();
    if (elm_stage == ElmStage::Bootstrap) {
        if (now >= elm_deadline_ms) { elm_fail("ATI identity timed out", RetryMode::WhileMonitoring); return; }
        // Feed actual received bytes to both parsers. No fabricated prompt is
        // ever injected into Session and no initial blank CR is transmitted.
        elm_session.receive(epoch, now, bytes, length);
        for (size_t i = 0; i < length; ++i) {
            if (!bootstrap_parser.feed(bytes[i])) continue;
            const auto& reply = bootstrap_parser.reply();
            if (reply.status != elm::ReplyStatus::Success || !ble_elm_detail::valid_identity(reply.text)) {
                if (reply.status == elm::ReplyStatus::Success || reply.status == elm::ReplyStatus::Rejected)
                    elm_protocol_fail("ATI response is not a validated ELM327 identity");
                else elm_fail("ATI response is not a validated ELM327 identity");
                return;
            }
            // Trailing non-padding after the prompt would desynchronize Session.
            for (size_t tail = i + 1; tail < length; ++tail) {
                if (bytes[tail] != '\r' && bytes[tail] != '\n' && bytes[tail] != ' ' && bytes[tail] != '\t') {
                    elm_fail("Unexpected bytes after ATI prompt"); return;
                }
            }
            {
                SnapshotLock lock;
                std::snprintf(elm_snapshot.identity, sizeof(elm_snapshot.identity), "%.95s", reply.text);
                ++elm_snapshot.revision;
            }
            elm_stage = ElmStage::Ready;
            voltage_started_ms = now - 2000;
            set_elm_phase(BleElmPhase::Ready, ecu_mode ? "ELM327 identified; confirming ECU identity..." :
                "ELM327 identified; reading adapter voltage only");
            return;
        }
    } else {
        elm_session.receive(epoch, now, bytes, length);
        if (transport_close_requested) elm_fail("ELM stream failed; connection discarded");
    }
}

void elm_tick() {
    if (!vehicle_radio_allowed.load(std::memory_order_acquire) || !elm_enabled) return;
    const uint64_t now = now_ms();
    if (elm_stage == ElmStage::Retry) {
        if (!synced || connecting || connection_handle != kNoConnection || scanning) return;
        const bool due = live_retry_after_ms ? now >= live_retry_after_ms : elm_backoff.take_attempt(now);
        if (due) {
            live_retry_after_ms = 0;
            pending_peer = elm_profile.peer;
            pending = Pending::Elm;
            begin_pending();
        }
        return;
    }
    if (elm_stage != ElmStage::Ready && elm_stage != ElmStage::Idle && now >= elm_deadline_ms) {
        const char* message = elm_stage == ElmStage::Bootstrap ? "ATI identity timed out" :
            elm_stage == ElmStage::Discovering ? "BLE connection or service discovery timed out" :
            "GATT notification setup timed out";
        elm_fail(message, RetryMode::WhileMonitoring); return;
    }
    if (tx_pending && now - tx_started_ms >= 3000) {
        elm_fail("Adapter write completion timed out", RetryMode::WhileMonitoring); return;
    }
    if (elm_stage != ElmStage::Ready) return;
    elm_session.pump(now);
    if (transport_close_requested) {
        if (live_mode) { SnapshotLock lock; live_reader.omit_unfinished_optional_detail(); }
        elm_fail("ELM timeout / transport failure; stream discarded");
        return;
    }
    elm::Reply reply{};
    if (ecu_mode) {
        if (elm_session.take_reply(reply)) {
            bool incomplete_uds_reply = false;
            bool optional_detail = false;
            ecu::ReplyKind preflight_kind = ecu::ReplyKind::Invalid;
            {
                SnapshotLock lock;
                if (live_mode && live_reader.snapshot().active) {
                    const auto command = live_reader.command();
                    optional_detail = command == elm::Command::EngineOdometer || command == elm::Command::DpfMqbOilAsh;
                    live_reader.receive(reply, now);
                    incomplete_uds_reply = !live_reader.snapshot().active;
                } else {
                    const auto did = ecu::command_did(ecu_probe.command());
                    preflight_kind = did ? ecu::parse_can_reply(reply, did).kind : ecu::ReplyKind::Invalid;
                    incomplete_uds_reply = did && preflight_kind == ecu::ReplyKind::Pending;
                    ecu_probe.receive(reply, now);
                }
            }
            if (incomplete_uds_reply) {
                if (optional_detail) {
                    elm_fail("Optional reading did not finish; reconnecting without it", RetryMode::WhileMonitoring);
                } else {
                    elm_fail("UDS pending without final response; retiring transport before retry");
                }
                return;
            }
            if (live_mode && ecu_probe.snapshot().phase == ecu::Phase::Mismatch) {
                const bool valid_unmatched_identity = preflight_kind == ecu::ReplyKind::Positive ||
                    preflight_kind == ecu::ReplyKind::Negative;
                if (valid_unmatched_identity) {
                    health_terminal_gate.store(BleTerminalGate::IdentityMismatch, std::memory_order_release);
                    elm_fail("ECU identity mismatch; monitoring blocked", RetryMode::Never);
                } else {
                    elm_fail("ECU did not answer identity request");
                }
                return;
            }
            if (live_mode && ecu_probe.snapshot().phase == ecu::Phase::Error) {
                const bool rejected = reply.status == elm::ReplyStatus::Rejected;
                if (rejected) health_terminal_gate.store(BleTerminalGate::ProtocolRejected, std::memory_order_release);
                elm_fail(rejected ? "ELM setup rejected; monitoring blocked" : "Invalid ECU response; retiring transport",
                    rejected ? RetryMode::Never : RetryMode::WhileMonitoring);
                return;
            }
        }
        const auto& state = ecu_probe.snapshot(); // Host task owns all mutations.
        if (live_mode && state.phase == ecu::Phase::Complete && !live_reader.snapshot().active) {
            bool active;
            { SnapshotLock lock; active = live_reader.start(state, now); }
            if (!active) {
                health_terminal_gate.store(BleTerminalGate::IdentityMismatch, std::memory_order_release);
                elm_fail("Monitoring identity gate rejected", RetryMode::Never); return;
            }
            live_identity_generation = generation; live_poll_after_ms = now + 250;
            elm_backoff.reset();
        }
        if (live_mode && live_reader.snapshot().active) {
            set_elm_phase(BleElmPhase::Ready, live_reader.snapshot().message);
            if (now >= live_poll_after_ms && live_reader.ready(now)) {
                const auto result = elm_session.start(live_reader.command(), now, 5000);
                if (result != elm::StartResult::Started) { elm_fail("Monitoring session lost synchronization"); return; }
                { SnapshotLock lock; live_reader.sent(now); }
                elm_session.pump(now);
                if (transport_close_requested) elm_fail("Monitoring write failed; stream discarded");
            }
            return;
        }
        set_elm_phase(BleElmPhase::Ready, state.message);
        if (ecu_probe.ready(now)) {
            const auto result = elm_session.start(ecu_probe.command(), now, 5000);
            if (result != elm::StartResult::Started) { elm_fail("ECU session lost synchronization"); return; }
            { SnapshotLock lock; ecu_probe.sent(); }
            elm_session.pump(now);
            if (transport_close_requested) elm_fail("ECU write failed; run stopped");
        }
        return;
    }
    if (elm_session.take_reply(reply)) {
        if (reply.status != elm::ReplyStatus::Success) { elm_fail("ATRV failed; stream discarded"); return; }
        double voltage = 0;
        const bool available = ble_elm_detail::parse_voltage(reply.text, voltage);
        {
            SnapshotLock lock;
            elm_snapshot.voltage_available = available;
            elm_snapshot.voltage_v = available ? voltage : 0;
            ++elm_snapshot.revision;
        }
        set_elm_phase(BleElmPhase::Ready, available ? "Actual ATRV voltage; DPF data unavailable" :
            "Invalid ATRV voltage; DPF data unavailable");
    }
    if (!elm_session.pending() && now - voltage_started_ms >= 2000) {
        const auto result = elm_session.start(elm::Command::Voltage, now, 3000);
        if (result != elm::StartResult::Started) { elm_fail("Adapter session lost synchronization"); return; }
        voltage_started_ms = now;
        elm_session.pump(now);
        if (transport_close_requested) elm_fail("ATRV write failed; stream discarded");
    }
}

void heartbeat_event(ble_npl_event*) {
    if (sleep_requested.load(std::memory_order_acquire)) return;
    health_heartbeat_ms.store(static_cast<uint32_t>(now_ms()), std::memory_order_relaxed);
    elm_tick();
    ble_npl_callout_reset(&heartbeat, ble_npl_time_ms_to_ticks32(100));
}

void finish_discovery() {
    discovering = false;
    if (elm_enabled) {
        // This diagnostic phase describes completed GATT discovery, not a
        // verified serial identity. Manual scan/disconnect can now stop testing.
        set_phase(BlePhase::Ready, "GATT discovery complete / checking adapter");
        begin_elm_channel();
        return;
    }
    bool truncated;
    {
        SnapshotLock lock;
        truncated = snapshot.attributes_truncated;
    }
    set_phase(BlePhase::Ready, truncated ? "Discovery complete; attribute list truncated (64 rows)" :
        "Read-only discovery complete; connected to selected device");
}

void discover_next_service() {
    if (service_index >= service_count) { finish_discovery(); return; }
    const auto range = services[service_index];
    const int rc = ble_gattc_disc_all_chrs(connection_handle, range.start, range.end,
        characteristic_event, token());
    if (rc != 0) { discovering = false; sdk_error("Characteristic discovery", rc); }
}

int service_event(uint16_t handle, const ble_gatt_error* error, const ble_gatt_svc* service, void* arg) {
    if (!valid_discovery(handle, arg)) return 0;
    if (error->status == BLE_HS_EDONE) {
        service_index = 0;
        discover_next_service();
    } else if (error->status != 0) {
        discovering = false;
        sdk_error("Service discovery", error->status);
    } else if (service) {
        BleAttribute row{};
        row.kind = BleAttributeKind::Service;
        row.start_handle = service->start_handle;
        row.end_handle = service->end_handle;
        ble_uuid_to_str(&service->uuid.u, row.uuid);
        append_attribute(row);
        if (service_count < services.size()) {
            services[service_count++] = {service->start_handle, service->end_handle};
        } else {
            mark_attributes_truncated();
        }
    }
    return 0;
}

int characteristic_event(uint16_t handle, const ble_gatt_error* error, const ble_gatt_chr* chr, void* arg) {
    if (!valid_discovery(handle, arg)) return 0;
    if (error->status == BLE_HS_EDONE) {
        ++service_index;
        discover_next_service();
    } else if (error->status != 0) {
        discovering = false;
        sdk_error("Characteristic discovery", error->status);
    } else if (chr) {
        BleAttribute row{};
        row.kind = BleAttributeKind::Characteristic;
        row.start_handle = chr->def_handle;
        row.end_handle = services[service_index].end;
        row.value_handle = chr->val_handle;
        row.properties = chr->properties;
        ble_uuid_to_str(&chr->uuid.u, row.uuid);
        append_attribute(row);
    }
    return 0;
}

int gap_event(ble_gap_event* event, void* arg) {
    const auto event_generation = token_generation(arg);
    switch (event->type) {
    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (!valid_elm_callback(event->notify_rx.conn_handle, arg) ||
            event->notify_rx.attr_handle != elm_channel.notify_handle || !event->notify_rx.om ||
            event->notify_rx.indication != (cccd_bytes[0] == 2)) return 0;
        const size_t length = OS_MBUF_PKTLEN(event->notify_rx.om);
        if (length > 1024) { elm_fail("Oversized RX notification"); return 0; }
        uint8_t chunk[64];
        for (size_t offset = 0; offset < length; offset += sizeof(chunk)) {
            const size_t count = std::min(sizeof(chunk), length - offset);
            if (os_mbuf_copydata(event->notify_rx.om, static_cast<int>(offset), static_cast<int>(count), chunk) != 0) {
                elm_fail("Cannot copy RX notification"); return 0;
            }
            receive_elm(chunk, count);
            if (event_generation != generation) break;
        }
        return 0;
    }
    case BLE_GAP_EVENT_DISC: {
        if (!scanning || event_generation != generation) return 0;
        BleDevice device{};
        std::memcpy(device.address.data(), event->disc.addr.val, device.address.size());
        device.address_type = event->disc.addr.type;
        device.rssi = event->disc.rssi;
        device.connectable = event->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND ||
            event->disc.event_type == BLE_HCI_ADV_RPT_EVTYPE_DIR_IND;
        ble_hs_adv_fields fields{};
        if (ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data) == 0 && fields.name) {
            const size_t length = std::min(static_cast<size_t>(fields.name_len), sizeof(device.name) - 1);
            std::memcpy(device.name, fields.name, length);
        }
        { SnapshotLock lock; catalog.upsert(device); }
        return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (!scanning || event_generation != generation) return 0;
        scanning = false;
        if (event->disc_complete.reason != 0) {
            sdk_error("Scan completion", event->disc_complete.reason);
        } else {
            scan_completed = true;
            bool truncated;
            size_t count;
            {
                SnapshotLock lock;
                truncated = snapshot.devices_truncated;
                count = snapshot.device_count;
            }
            ESP_LOGI(kTag, "Scan complete: %u devices%s", static_cast<unsigned>(count),
                truncated ? " (catalog truncated)" : "");
            set_phase(BlePhase::Idle, truncated ? "Scan complete; device list truncated (24 rows)" :
                "Scan complete; select a connectable device to inspect");
        }
        return 0;
    case BLE_GAP_EVENT_CONNECT:
        if (!connecting || event_generation != connect_generation) {
            if (event->connect.status == 0) {
                const int rc = ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
                if (rc != 0) ESP_LOGW(kTag, "Stale connection termination failed: %d", rc);
            }
            return 0;
        }
        connecting = false;
        mark_progress();
        connect_cancel_in_flight = false;
        if (event->connect.status != 0) {
            if (event_generation == generation) sdk_error("Connect", event->connect.status, RetryMode::WhileMonitoring);
            begin_pending();
            return 0;
        }
        connection_handle = event->connect.conn_handle;
        connection_generation = event_generation;
        terminating = false;
        if (event_generation != generation) {
            if (!stop_active()) pending = Pending::None;
            begin_pending();
            return 0;
        }
        discovering = true;
        set_phase(BlePhase::Discovering, "Discovering actual GATT services and characteristics...");
        {
            const int rc = ble_gattc_disc_all_svcs(connection_handle, service_event, token());
            if (rc != 0) { discovering = false; sdk_error("Service discovery", rc); }
        }
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        if (event_generation != connection_generation ||
            event->disconnect.conn.conn_handle != connection_handle) return 0;
        connection_handle = kNoConnection;
        mark_progress();
        discovering = false;
        if (event_generation == generation && !terminating) {
            sdk_error("Connection lost", event->disconnect.reason, RetryMode::WhileMonitoring);
        }
        terminating = false;
        begin_pending();
        return 0;
    case BLE_GAP_EVENT_TERM_FAILURE:
        if (!terminating || event_generation != connection_generation ||
            event->term_failure.conn_handle != connection_handle) return 0;
        // The link remains established. Drop a waiting scan/selection and let
        // the user retry termination explicitly instead of waiting forever.
        terminating = false;
        discovering = false;
        pending = Pending::None;
        {
            const bool adapter_was_enabled = elm_enabled;
            elm_enabled = false; // Do not turn this failure into automatic termination retries.
            if (adapter_was_enabled) {
                retire_elm_session();
                set_elm_phase(BleElmPhase::Error, "Disconnect failed; restart adapter check explicitly");
            }
            if (live_mode && health_monitoring_requested.load(std::memory_order_acquire))
                health_recovery_required.store(true, std::memory_order_release);
            sdk_error("Disconnect", event->term_failure.status);
        }
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (event_generation == generation && event->enc_change.conn_handle == connection_handle &&
            event->enc_change.status != 0) {
            discovering = false;
            sdk_error("Authentication", event->enc_change.status);
        }
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event_generation == generation && event->passkey.conn_handle == connection_handle) {
            discovering = false;
            sdk_error("Discovery", BLE_HS_EAUTHEN);
        }
        return 0;
    default:
        return 0;
    }
}

void process_command(const Command& command) {
    mark_progress();
    if (command.action == Action::Sleep) {
        sleep_requested.store(true, std::memory_order_release);
        elm_enabled = false;
        retire_elm_session();
        pending = Pending::None;
        next_generation();
        ble_npl_callout_stop(&heartbeat);
        stop_active();
        sleep_quiesced.store(true, std::memory_order_release);
        return;
    }
    if (sleep_requested.load(std::memory_order_acquire)) return;
    if (command.action == Action::ElmStart || command.action == Action::EcuStart || command.action == Action::LiveStart) {
        retire_elm_session();
        live_mode = command.action == Action::LiveStart;
        health_monitoring_requested.store(live_mode, std::memory_order_release);
        health_terminal_gate.store(BleTerminalGate::None, std::memory_order_release);
        ecu_mode = command.action == Action::EcuStart || live_mode;
        if (ecu_mode) { SnapshotLock lock; ecu_probe.start(now_ms(), live_mode); }
        elm_profile = command.profile;
        elm_enabled = ble_elm_detail::valid_profile(elm_profile);
        if (!elm_enabled && live_mode) health_terminal_gate.store(BleTerminalGate::InvalidProfile, std::memory_order_release);
        if (!elm_enabled && ecu_mode) { SnapshotLock lock; ecu_probe.cancel("Invalid adapter profile"); }
        elm_backoff.reset();
        next_generation();
        pending = elm_enabled ? Pending::Elm : Pending::None;
        pending_peer = elm_profile.peer;
        set_elm_phase(elm_enabled ? BleElmPhase::Connecting : BleElmPhase::Unconfigured,
            elm_enabled ? "Preparing configured adapter connection..." : "Adapter profile is empty or invalid; writes disabled");
        if (stop_active()) begin_pending();
        else if (elm_enabled) elm_fail("Cannot retire previous BLE operation");
        return;
    }
    const bool was_elm = elm_enabled;
    health_monitoring_requested.store(false, std::memory_order_release);
    health_terminal_gate.store(BleTerminalGate::None, std::memory_order_release);
    elm_enabled = false;
    retire_elm_session();
    if (was_elm || command.action == Action::ElmStop)
        set_elm_phase(BleElmPhase::Unconfigured, "Adapter check stopped; writes disabled");
    if (command.action == Action::ElmStop) {
        next_generation();
        pending = Pending::None;
        stop_active();
        return;
    }
    // Inspection may be rejected because the retained scan is stale. Retire
    // the active adapter link even in that case: a manual action ends polling.
    if (was_elm && command.action == Action::Inspect) {
        next_generation();
        pending = Pending::None;
        if (!stop_active()) return;
    }
    if (!synced) { set_phase(BlePhase::Error, "Bluetooth host unavailable; wait for initialization"); return; }
    if (command.action == Action::Inspect) {
        if (!scan_completed || scanning || connecting || discovering || pending != Pending::None) {
            set_message("Finish a scan before selecting a connectable device");
            return;
        }
        int index;
        {
            SnapshotLock lock;
            index = catalog.find(command.peer);
            if (index >= 0 && snapshot.devices[index].connectable) pending_peer = snapshot.devices[index];
            else index = -1;
        }
        if (index < 0) { set_message("Selected device is unavailable or not connectable; rescan"); return; }
    }
    next_generation();
    pending = command.action == Action::Scan ? Pending::Scan :
        command.action == Action::Inspect ? Pending::Inspect : Pending::None;
    if (command.action == Action::Disconnect) {
        set_phase(BlePhase::Idle, "Disconnected / canceled; last results retained");
    } else {
        set_phase(BlePhase::Starting, "Preparing BLE action; canceling previous operation...");
    }
    if (!stop_active()) { pending = Pending::None; return; }
    begin_pending();
}

void command_event_handler(ble_npl_event*) {
    const Command command = staged_command;
    process_command(command);
    health_pending_commands.fetch_sub(1, std::memory_order_acq_rel);
    xTaskNotifyGive(control_task_handle);
}

void control_task(void*) {
    for (;;) {
        if (xQueueReceive(commands, &staged_command, portMAX_DELAY) != pdTRUE) continue;
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &command_event);
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

void host_reset(int reason) {
    synced = false;
    health_host_synced.store(false, std::memory_order_release);
    mark_progress();
    next_generation();
    scanning = connecting = connect_cancel_in_flight = discovering = terminating = false;
    scan_completed = false; // Retain the report, but require a fresh scan after a reset.
    connection_handle = kNoConnection;
    pending = Pending::None;
    sdk_error("Bluetooth host reset", reason);
}

void host_sync() {
    const int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) { sdk_error("Bluetooth identity", rc); return; }
    synced = true;
    health_host_running.store(true, std::memory_order_release);
    health_host_synced.store(true, std::memory_order_release);
    mark_progress();
    set_phase(BlePhase::Idle, "Bluetooth ready; start a scan");
    begin_pending();
    ble_npl_callout_reset(&heartbeat, ble_npl_time_ms_to_ticks32(100));
}

void host_task(void*) {
    health_host_running.store(true, std::memory_order_release);
    nimble_port_run();
    health_host_running.store(false, std::memory_order_release);
    health_host_synced.store(false, std::memory_order_release);
    if (!sleep_requested.load(std::memory_order_acquire))
        health_recovery_required.store(true, std::memory_order_release);
    set_phase(BlePhase::Error, "Bluetooth host stopped");
    if (elm_enabled) { elm_enabled = false; retire_elm_session();
        set_elm_phase(BleElmPhase::Error, "Bluetooth host stopped"); }
    started.store(false, std::memory_order_release);
    vTaskDelete(nullptr);
}

bool submit_command(const Command& command) {
    if (health_pending_commands.load(std::memory_order_acquire) == 0)
        health_pending_since_ms.store(static_cast<uint32_t>(now_ms()), std::memory_order_relaxed);
    health_pending_commands.fetch_add(1, std::memory_order_acq_rel);
    if (xQueueSend(commands, &command, 0) == pdTRUE) return true;
    health_pending_commands.fetch_sub(1, std::memory_order_acq_rel);
    ESP_LOGW(kTag, "BLE command queue full; try again");
    return false;
}
bool queue_command(const Command& command) {
    if (!started.load(std::memory_order_acquire) || sleep_requested.load(std::memory_order_acquire)) return false;
    return submit_command(command);
}
bool enqueue(Action action, const BleDevice& peer = {}) { return queue_command({action, peer}); }

void stop_host_worker(void*) {
    // SDK stop contains unbounded semaphore waits. Isolate them so main can
    // recover by restart on deadline; never delete a blocked SDK worker.
    stop_result.store(nimble_port_stop(), std::memory_order_relaxed);
    stop_completed.store(true, std::memory_order_release);
    vTaskDelete(nullptr);
}
} // namespace

bool ble_diagnostics_start() {
    if (sleep_requested.load(std::memory_order_acquire)) return false;
    if (started.load(std::memory_order_acquire)) return true;
    if (starting.test_and_set(std::memory_order_acq_rel)) return false;
    // Main initializes NVS. This component never erases NVS or retries by erasing.
    snapshot_mutex = xSemaphoreCreateMutex();
    if (!snapshot_mutex) return false;
    set_phase(BlePhase::Starting, "Initializing Bluetooth...");
    commands = xQueueCreate(8, sizeof(Command));
    if (!commands) { set_phase(BlePhase::Error, "Cannot allocate BLE control queue"); return false; }
    const esp_err_t rc = nimble_port_init();
    if (rc != ESP_OK) { sdk_error("NimBLE initialization", rc); return false; }
    nimble_initialized = true;
    ble_hs_cfg.reset_cb = host_reset;
    ble_hs_cfg.sync_cb = host_sync;
    ble_npl_event_init(&command_event, command_event_handler, nullptr);
    ble_npl_callout_init(&heartbeat, nimble_port_get_dflt_eventq(), heartbeat_event, nullptr);
    if (xTaskCreate(control_task, "dpf_ble_control", 4096, nullptr, 4, &control_task_handle) != pdPASS) {
        set_phase(BlePhase::Error, "Cannot create BLE control task");
        const esp_err_t deinit_rc = nimble_port_deinit();
        nimble_initialized = deinit_rc != ESP_OK;
        if (deinit_rc != ESP_OK) ESP_LOGW(kTag, "NimBLE cleanup failed: %d", deinit_rc);
        return false;
    }
    TaskHandle_t host_handle = nullptr;
    if (xTaskCreatePinnedToCore(host_task, "dpf_ble_host", NIMBLE_HS_STACK_SIZE, nullptr,
        configMAX_PRIORITIES - 4, &host_handle, NIMBLE_CORE) != pdPASS) {
        vTaskDelete(control_task_handle);
        control_task_handle = nullptr;
        set_phase(BlePhase::Error, "Cannot create Bluetooth host task");
        const esp_err_t deinit_rc = nimble_port_deinit();
        nimble_initialized = deinit_rc != ESP_OK;
        if (deinit_rc != ESP_OK) ESP_LOGW(kTag, "NimBLE cleanup failed: %d", deinit_rc);
        return false;
    }
    started.store(true, std::memory_order_release);
    return true;
}

void ble_allow_vehicle_radio(bool allowed) {
    vehicle_radio_allowed.store(allowed, std::memory_order_release);
}

bool ble_diagnostics_scan() { return enqueue(Action::Scan); }
bool ble_diagnostics_inspect(const BleDevice& peer) { return enqueue(Action::Inspect, peer); }
bool ble_diagnostics_disconnect() { return enqueue(Action::Disconnect); }

bool ble_shutdown_for_sleep() {
    if (!nimble_initialized) return true;
    if (!sleep_requested.exchange(true, std::memory_order_acq_rel)) {
        const Command command{Action::Sleep, {}};
        if (!started.load(std::memory_order_acquire) || !submit_command(command)) {
            sleep_requested.store(false, std::memory_order_release);
            return false;
        }
    }
    const uint64_t deadline = now_ms() + 2000;
    while (!sleep_quiesced.load(std::memory_order_acquire) && now_ms() < deadline) vTaskDelay(pdMS_TO_TICKS(10));
    if (!sleep_quiesced.load(std::memory_order_acquire)) return false;
    if (!port_stopped) {
        stop_completed.store(false, std::memory_order_release);
        if (xTaskCreate(stop_host_worker, "ble_sleep_stop", 3072, nullptr, 4, nullptr) != pdPASS) return false;
        const uint64_t stop_deadline = now_ms() + 5000;
        while (!stop_completed.load(std::memory_order_acquire) && now_ms() < stop_deadline) vTaskDelay(pdMS_TO_TICKS(10));
        if (!stop_completed.load(std::memory_order_acquire) || stop_result.load(std::memory_order_relaxed) != ESP_OK) return false;
        port_stopped = true;
    }
    const uint64_t host_deadline = now_ms() + 1000;
    while (started.load(std::memory_order_acquire) && now_ms() < host_deadline) vTaskDelay(pdMS_TO_TICKS(10));
    if (started.load(std::memory_order_acquire)) return false;
    if (control_task_handle) { vTaskDelete(control_task_handle); control_task_handle = nullptr; }
    if (nimble_port_deinit() != ESP_OK) return false;
    nimble_initialized = false;
    ESP_LOGI(kTag, "BLE host and controller stopped for sleep");
    return true;
}

bool ble_elm_start(const BleSerialProfile& profile) {
    Command command{};
    command.action = Action::ElmStart;
    command.profile = profile;
    return queue_command(command);
}
bool ble_elm_stop() { return enqueue(Action::ElmStop); }
bool ble_live_start(const BleSerialProfile& profile) {
    Command command{}; command.action = Action::LiveStart; command.profile = profile;
    return queue_command(command);
}
void ble_live_snapshot(ecu::LiveSnapshot& out) {
    if (!snapshot_mutex) { out = {}; return; }
    if (!take_public_snapshot_lock()) return;
    out = live_reader.snapshot();
    xSemaphoreGive(snapshot_mutex);
}
bool ble_ecu_start(const BleSerialProfile& profile) {
    Command command{}; command.action = Action::EcuStart; command.profile = profile;
    return queue_command(command);
}
void ble_ecu_snapshot(ecu::Snapshot& out) {
    if (!snapshot_mutex) { out = {}; return; }
    if (!take_public_snapshot_lock()) return;
    out = ecu_probe.snapshot();
    xSemaphoreGive(snapshot_mutex);
}
void ble_elm_snapshot(BleElmSnapshot& out) {
    if (!snapshot_mutex) { out = {}; return; }
    if (!take_public_snapshot_lock()) return;
    out = elm_snapshot;
    xSemaphoreGive(snapshot_mutex);
}

void ble_diagnostics_snapshot(BleSnapshot& out) {
    if (!snapshot_mutex) { out = BleSnapshot{}; return; }
    if (!take_public_snapshot_lock()) return;
    out = snapshot;
    xSemaphoreGive(snapshot_mutex);
}

void ble_health_snapshot(BleHealthSnapshot& out) {
    out.host_running = health_host_running.load(std::memory_order_acquire);
    out.host_synced = health_host_synced.load(std::memory_order_acquire);
    out.monitoring_requested = health_monitoring_requested.load(std::memory_order_acquire);
    out.recovery_required = health_recovery_required.load(std::memory_order_acquire);
    out.command_pending = health_pending_commands.load(std::memory_order_acquire) != 0;
    out.heartbeat_ms = health_heartbeat_ms.load(std::memory_order_relaxed);
    out.progress_ms = health_progress_ms.load(std::memory_order_relaxed);
    out.pending_since_ms = out.command_pending ? health_pending_since_ms.load(std::memory_order_relaxed) : 0;
    out.terminal_gate = health_terminal_gate.load(std::memory_order_acquire);
}

} // namespace dpf
