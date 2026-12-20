// Compile the production implementation directly so these tests exercise its
// private control/event transitions without adding firmware-only test hooks.
// ble_stubs replaces ESP-IDF/NimBLE calls: no tasks or radio run here, and the
// test driver injects the chosen asynchronous completions explicitly. These
// regressions do not validate SDK ABI, scheduling, GATT traffic, or real devices.
#include "ble_stubs/sdk_stub.hpp"
namespace {
bool test_lock_available = true;
unsigned test_lock_wait = 0;
int test_snapshot_take(SemaphoreHandle_t mutex, unsigned wait) {
    test_lock_wait = wait;
    return test_lock_available ? xSemaphoreTake(mutex, wait) : 0;
}
}
#define xSemaphoreTake test_snapshot_take
#include "../components/dpf_ble/ble.cpp"
#undef xSemaphoreTake

#include <cassert>
#include <cstring>

namespace {
void reset_state() {
    using namespace dpf;
    snapshot_mutex = reinterpret_cast<void*>(1);
    retire_elm_session();
    elm_backoff = elm::ReconnectBackoff({500, 8000, 6});
    elm_failing = false;
    ecu_mode = live_mode = false;
    elm_profile = {};
    connected_address = {};
    connect_calls = 0;
    synced = true;
    elm_enabled = false;
    elm_snapshot = {};
    stub_now_us = 0;
    stub_write_count = descriptor_calls = 0;
    stub_write_result = 0;
    stub_mtu = 23;
    stub_queue_result = 1;
    scanning = connecting = connect_cancel_in_flight = terminating = discovering = false;
    snapshot = {};
    snapshot_mutex = reinterpret_cast<void*>(1);
    connection_handle = kNoConnection;
    pending = Pending::None;
    generation = 5;
    connect_generation = connection_generation = 0;
    cancel_calls = terminate_calls = 0;
    health_host_running.store(false);
    health_host_synced.store(false);
    health_monitoring_requested.store(false);
    health_recovery_required.store(false);
    health_terminal_gate.store(BleTerminalGate::None);
    health_heartbeat_ms.store(0);
    health_progress_ms.store(0);
    health_pending_since_ms.store(0);
    health_pending_commands.store(0);
}

void repeated_actions_wait_for_async_connect_cancel() {
    using namespace dpf;
    reset_state();
    connecting = true;
    connect_generation = generation;
    // A user can rescan then close before the controller completes cancellation.
    // IDF ble_gap_conn_cancel sends HCI cancel on each call until completion;
    // issue only one request and ignore the old completion when it finally comes.
    process_command({Action::Scan, {}});
    process_command({Action::Disconnect, {}});
    assert(cancel_calls == 1);
    assert(connect_cancel_in_flight);

    ble_gap_event complete{};
    complete.type = BLE_GAP_EVENT_CONNECT;
    complete.connect.status = BLE_HS_ETIMEOUT;
    gap_event(&complete, reinterpret_cast<void*>(static_cast<uintptr_t>(5)));
    assert(!connecting);
    assert(!connect_cancel_in_flight);
    assert(snapshot.phase == BlePhase::Idle);

    connect_cancel_in_flight = true;
    host_reset(42);
    assert(!connect_cancel_in_flight);
    connect_cancel_in_flight = true;
    begin_inspection();
    assert(!connect_cancel_in_flight); // A new attempt clears old cancel state.
}

void termination_failure_preserves_report_and_allows_explicit_retry() {
    using namespace dpf;
    reset_state();
    connection_handle = 23;
    connection_generation = 4; // We are retiring an earlier selection for a scan.
    snapshot.selected_index = 2;
    snapshot.attribute_count = 1;
    pending = Pending::Scan;
    assert(stop_active());
    assert(terminating);

    // IDF ble_gap_rx_disconn_complete emits TERM_FAILURE and keeps the link
    // when an accepted disconnect later fails. No DISCONNECT event is promised.
    ble_gap_event failure{};
    failure.type = BLE_GAP_EVENT_TERM_FAILURE;
    failure.term_failure.conn_handle = connection_handle;
    failure.term_failure.status = BLE_HS_HCI_ERR(0x04);
    gap_event(&failure, reinterpret_cast<void*>(static_cast<uintptr_t>(3)));
    assert(terminating); // A different generation cannot alter this operation.
    failure.term_failure.conn_handle = 999;
    gap_event(&failure, reinterpret_cast<void*>(static_cast<uintptr_t>(4)));
    assert(terminating); // A different handle cannot alter this operation.

    failure.term_failure.conn_handle = 23;
    gap_event(&failure, reinterpret_cast<void*>(static_cast<uintptr_t>(4)));
    assert(!terminating);
    assert(pending == Pending::None);
    assert(connection_handle == 23);
    assert(snapshot.phase == BlePhase::Error);
    assert(snapshot.selected_index == 2 && snapshot.attribute_count == 1);
    assert(std::strstr(snapshot.message, "Disconnect"));

    assert(stop_active());
    assert(terminate_calls == 2); // The user can retry termination explicitly.
}
} // namespace

void configured_adapter_connects_without_scan_catalog(bool probe = false, bool live = false) {
    using namespace dpf;
    reset_state();
    Command command{};
    command.action = live ? Action::LiveStart : probe ? Action::EcuStart : Action::ElmStart;
    command.profile.peer.address[0] = 7;
    command.profile.peer.address_type = 1;
    std::strcpy(command.profile.service_uuid, "0x18f0");
    std::strcpy(command.profile.write_uuid, "0x2af1");
    std::strcpy(command.profile.notify_uuid, "0x2af0");
    process_command(command);
    assert(connecting);
    assert(elm_snapshot.phase == BleElmPhase::Connecting);
    assert(pending_peer.address == command.profile.peer.address);
    assert(pending_peer.address_type == 1);
}

void actual_cccd_required_before_adapter_requests(bool probe = false, bool live = false) {
    using namespace dpf;
    configured_adapter_connects_without_scan_catalog(probe, live);
    connecting = false;
    connection_handle = 23;
    connection_generation = generation;
    discovering = true;
    snapshot.phase = BlePhase::Discovering;
    snapshot.attribute_count = 3;
    snapshot.attributes[0] = {BleAttributeKind::Service, 9, 14, 0, 0, "0x18f0"};
    snapshot.attributes[1] = {BleAttributeKind::Characteristic, 10, 14, 11, 48, "0x2af0"};
    snapshot.attributes[2] = {BleAttributeKind::Characteristic, 13, 14, 14, 12, "0x2af1"};
    finish_discovery();
    assert(descriptor_calls == 1);
    assert(descriptor_start == 11 && descriptor_end == 12);
    assert(stub_write_count == 0);
}

void descriptor(uint16_t handle = 12, const char* uuid = "0x2902") {
    ble_gatt_error ok{};
    ble_gatt_dsc dsc{};
    dsc.handle = handle;
    std::strcpy(dsc.uuid.u.text, uuid);
    descriptor_callback(23, &ok, 11, &dsc, descriptor_arg);
}
void descriptors_done() {
    ble_gatt_error done{BLE_HS_EDONE};
    descriptor_callback(23, &done, 11, nullptr, descriptor_arg);
}
void complete_write(unsigned index, int status = 0) {
    const auto write = stub_writes[index];
    assert(write.callback);
    ble_gatt_error error{status};
    ble_gatt_attr attr{write.handle, 0, nullptr};
    write.callback(23, &error, &attr, write.arg);
}
void notify(const char* text, uint16_t attr = 11, uint32_t epoch = 0, uint16_t handle = 23) {
    using namespace dpf;
    os_mbuf payload{reinterpret_cast<const uint8_t*>(text), static_cast<uint16_t>(std::strlen(text))};
    ble_gap_event event{};
    event.type = BLE_GAP_EVENT_NOTIFY_RX;
    event.notify_rx.om = &payload;
    event.notify_rx.attr_handle = attr;
    event.notify_rx.conn_handle = handle;
    event.notify_rx.indication = cccd_bytes[0] == 2;
    gap_event(&event, reinterpret_cast<void*>(static_cast<uintptr_t>(epoch ? epoch : generation)));
}
void subscribe_and_identify(bool probe = false, bool live = false) {
    using namespace dpf;
    actual_cccd_required_before_adapter_requests(probe, live);
    descriptor();
    descriptors_done();
    assert(stub_write_count == 1);
    assert(stub_writes[0].handle == 12 && stub_writes[0].length == 2);
    assert(stub_writes[0].bytes[0] == 1 && stub_writes[0].bytes[1] == 0);
    complete_write(0);
    assert(stub_write_count == 2);
    assert(stub_writes[1].handle == 14 && stub_writes[1].length == 4);
    assert(std::memcmp(stub_writes[1].bytes, "ATI\r", 4) == 0);
    complete_write(1);
    notify("ATI\rELM");
    assert(elm_snapshot.phase == BleElmPhase::Identifying);
    notify("327 v1.5\r>");
    assert(elm_snapshot.phase == BleElmPhase::Ready);
    assert(std::strcmp(elm_snapshot.identity, "ELM327 v1.5") == 0);
    assert(!elm_snapshot.voltage_available);
}
void missing_or_duplicate_cccd_never_sends_adapter_request() {
    using namespace dpf;
    actual_cccd_required_before_adapter_requests();
    descriptors_done();
    assert(stub_write_count == 0 && elm_snapshot.phase == BleElmPhase::RetryWait);
    actual_cccd_required_before_adapter_requests();
    descriptor();
    descriptor();
    descriptors_done();
    assert(stub_write_count == 0 && elm_snapshot.phase == BleElmPhase::RetryWait);
}
void only_actual_valid_voltage_is_published_and_polled_every_two_seconds() {
    using namespace dpf;
    subscribe_and_identify();
    elm_tick();
    assert(stub_write_count == 3 && stub_writes[2].length == 5);
    assert(std::memcmp(stub_writes[2].bytes, "ATRV\r", 5) == 0);
    complete_write(2);
    notify("12.6V\r>", 999);
    notify("12.6V\r>", 11, generation - 1);
    notify("12.6V\r>", 11, generation, 999);
    elm_tick();
    assert(!elm_snapshot.voltage_available);
    notify("ATRV\r12.");
    notify("6V\r>");
    elm_tick();
    assert(elm_snapshot.voltage_available && elm_snapshot.voltage_v == 12.6);
    stub_now_us = 1999000;
    elm_tick();
    assert(stub_write_count == 3);
    stub_now_us = 2000000;
    elm_tick();
    assert(stub_write_count == 4);
    complete_write(3);
    notify("NaNV\r>");
    elm_tick();
    assert(!elm_snapshot.voltage_available && elm_snapshot.voltage_v == 0);
}
void rejected_identity_timeout_and_async_write_failure_discard_link() {
    using namespace dpf;
    actual_cccd_required_before_adapter_requests();
    descriptor(); descriptors_done(); complete_write(0); complete_write(1);
    notify("ATI\rOK\r>");
    assert(elm_snapshot.phase == BleElmPhase::RetryWait && terminate_calls == 1);
    assert(stub_write_count == 2);
    subscribe_and_identify();
    elm_tick();
    const uint32_t epoch = generation;
    complete_write(2, BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHEN));
    assert(elm_snapshot.phase == BleElmPhase::RetryWait && !elm_session.connected());
    notify("12.6V\r>", 11, epoch);
    elm_tick();
    assert(!elm_snapshot.voltage_available && stub_write_count == 3);
    subscribe_and_identify();
    elm_tick(); complete_write(2);
    stub_now_us = 3000000;
    elm_tick();
    assert(elm_snapshot.phase == BleElmPhase::RetryWait && !elm_session.connected());
    assert(stub_write_count == 3); // Timed-out command is never replayed.
}
void invalid_profile_and_manual_actions_disable_commands() {
    using namespace dpf;
    subscribe_and_identify();
    Command invalid{};
    invalid.action = Action::ElmStart;
    process_command(invalid);
    assert(!elm_enabled && elm_snapshot.phase == BleElmPhase::Unconfigured);
    stub_now_us = 10000000;
    elm_tick();
    assert(stub_write_count == 2);
    subscribe_and_identify();
    process_command({Action::Scan, {}});
    assert(!elm_enabled && elm_snapshot.phase == BleElmPhase::Unconfigured);
    elm_tick();
    assert(stub_write_count == 2);
}
void subscription_and_write_completions_require_matching_generation_and_handle() {
    using namespace dpf;
    actual_cccd_required_before_adapter_requests();
    descriptor(); descriptors_done();
    const auto write = stub_writes[0];
    ble_gatt_error ok{};
    ble_gatt_attr wrong{999, 0, nullptr};
    write.callback(23, &ok, &wrong, write.arg);
    assert(stub_write_count == 1);
    ble_gatt_attr right{12, 0, nullptr};
    write.callback(999, &ok, &right, write.arg);
    write.callback(23, &ok, &right, reinterpret_cast<void*>(static_cast<uintptr_t>(generation - 1)));
    assert(stub_write_count == 1);
    complete_write(0);
    assert(stub_write_count == 2);
    const auto tx = stub_writes[1];
    tx.callback(23, &ok, &wrong, tx.arg);
    assert(tx_pending);
    complete_write(1);
    assert(!tx_pending);
}
void retry_is_bounded_and_only_connects_explicit_peer() {
    using namespace dpf;
    configured_adapter_connects_without_scan_catalog();
    const auto peer = pending_peer;
    for (unsigned failure = 0; failure < 7; ++failure) {
        ble_gap_event event{};
        event.type = BLE_GAP_EVENT_CONNECT;
        event.connect.status = BLE_HS_ETIMEOUT;
        gap_event(&event, token());
        assert(!connecting);
        if (failure == 6) break;
        assert(elm_snapshot.phase == BleElmPhase::RetryWait);
        stub_now_us += static_cast<int64_t>(elm_backoff.delay_ms()) * 1000;
        elm_tick();
        assert(connecting);
        assert(std::memcmp(connected_address.val, peer.address.data(), 6) == 0);
        assert(connected_address.type == peer.address_type);
    }
    assert(elm_snapshot.phase == BleElmPhase::Error && !elm_enabled);
    const int calls = connect_calls;
    stub_now_us += 60000000;
    elm_tick();
    assert(connect_calls == calls && calls == 7);
}

void monitoring_waits_for_late_adapter_after_the_initial_retries() {
    using namespace dpf;
    configured_adapter_connects_without_scan_catalog(false, true);
    const auto peer = pending_peer;
    for (unsigned failure = 0; failure < 7; ++failure) {
        ble_gap_event event{};
        event.type = BLE_GAP_EVENT_CONNECT;
        event.connect.status = BLE_HS_ETIMEOUT;
        gap_event(&event, token());
        assert(!connecting);
        if (failure == 6) break;
        stub_now_us += static_cast<int64_t>(elm_backoff.delay_ms()) * 1000;
        elm_tick();
        assert(connecting);
    }
    assert(elm_enabled && elm_snapshot.phase == BleElmPhase::RetryWait);
    assert(connect_calls == 7 && !live_reader.snapshot().active && stub_write_count == 0);
    stub_now_us += 14999000;
    elm_tick();
    assert(connect_calls == 7);
    stub_now_us += 1000;
    elm_tick();
    assert(connect_calls == 8 && connecting);
    assert(std::memcmp(connected_address.val, peer.address.data(), 6) == 0);
    assert(connected_address.type == peer.address_type);
    ble_gap_event timeout{};
    timeout.type = BLE_GAP_EVENT_CONNECT;
    timeout.connect.status = BLE_HS_ETIMEOUT;
    gap_event(&timeout, token());
    process_command({Action::Disconnect, {}});
    stub_now_us += 60000000;
    elm_tick();
    assert(connect_calls == 8 && !elm_enabled);
}

void monitoring_recovers_when_adapter_identification_repeatedly_times_out() {
    using namespace dpf;
    actual_cccd_required_before_adapter_requests(false, true);
    descriptor(); descriptors_done(); complete_write(0); complete_write(1);
    assert(elm_stage == ElmStage::Bootstrap && stub_write_count == 2);
    elm_backoff = elm::ReconnectBackoff({500, 8000, 0}); // Fast retries already used up.
    const auto expired_generation = generation;
    stub_now_us += 3000000;
    elm_tick();
    assert(elm_enabled && elm_snapshot.phase == BleElmPhase::RetryWait);
    assert(terminating && !live_reader.snapshot().active && stub_write_count == 2);
    assert(std::strstr(elm_snapshot.message, "ATI"));

    // Neither a late response from that connection nor time alone may send a request.
    notify("ELM327 v2.2\r>", 11, expired_generation);
    stub_now_us += 15000000;
    elm_tick();
    assert(connect_calls == 1 && stub_write_count == 2);
    ble_gap_event gone{};
    gone.type = BLE_GAP_EVENT_DISCONNECT;
    gone.disconnect.conn.conn_handle = 23;
    gap_event(&gone, reinterpret_cast<void*>(static_cast<uintptr_t>(expired_generation)));
    elm_tick();
    assert(connect_calls == 2 && connecting && stub_write_count == 2);
}
void public_bool_means_queue_acceptance() {
    using namespace dpf;
    reset_state();
    BleSerialProfile profile{};
    started = false;
    assert(!ble_elm_start(profile));
    started = true;
    stub_queue_result = 1;
    assert(ble_elm_start(profile));
    assert(!elm_enabled); // The SDK mock queue has not dispatched anything.
    stub_queue_result = 0;
    assert(!ble_elm_start(profile) && !ble_elm_stop());
    stub_queue_result = 1;
    started = false;
}

void rejected_manual_inspection_still_stops_active_adapter_cleanly() {
    using namespace dpf;
    subscribe_and_identify();
    process_command({Action::Inspect, {}}); // No completed manual scan exists.
    assert(!elm_enabled);
    assert(terminating && terminate_calls == 1);
    assert(!elm_session.connected());
}
void indication_only_and_no_response_write_flags_are_supported() {
    using namespace dpf;
    actual_cccd_required_before_adapter_requests();
    snapshot.attributes[1].properties = 0x20;
    snapshot.attributes[2].properties = 0x04;
    begin_elm_channel();
    descriptor(); descriptors_done();
    assert(stub_writes[0].bytes[0] == 2);
    complete_write(0);
    assert(stub_write_count == 2 && !stub_writes[1].callback && !tx_pending);
    notify("ATI\rELM327 v2.2\r>");
    elm_tick();
    assert(stub_write_count == 3 && !stub_writes[2].callback);
    notify("ATRV\r13.1V\r>");
    elm_tick();
    assert(elm_snapshot.voltage_available && elm_snapshot.voltage_v == 13.1);
}
void invalid_channel_mtu_and_oversized_bootstrap_fail_closed() {
    using namespace dpf;
    actual_cccd_required_before_adapter_requests();
    snapshot.attributes_truncated = true;
    begin_elm_channel();
    assert(stub_write_count == 0 && elm_snapshot.phase == BleElmPhase::RetryWait);
    actual_cccd_required_before_adapter_requests();
    descriptor(); descriptors_done();
    stub_mtu = 6; // ATI+ATT overhead cannot fit; no split/suffix is sent.
    complete_write(0);
    assert(stub_write_count == 1 && elm_snapshot.phase == BleElmPhase::RetryWait);
    actual_cccd_required_before_adapter_requests();
    descriptor(); descriptors_done(); complete_write(0); complete_write(1);
    char overflow[300];
    std::memset(overflow, 'X', sizeof(overflow));
    overflow[sizeof(overflow) - 2] = '>';
    overflow[sizeof(overflow) - 1] = 0;
    notify(overflow);
    assert(stub_write_count == 2 && elm_snapshot.phase == BleElmPhase::RetryWait);
}

void adapter_termination_failure_requires_explicit_restart() {
    using namespace dpf;
    subscribe_and_identify();
    elm_fail("test failure");
    assert(terminating && terminate_calls == 1);
    ble_gap_event event{};
    event.type = BLE_GAP_EVENT_TERM_FAILURE;
    event.term_failure.conn_handle = 23;
    event.term_failure.status = BLE_HS_HCI_ERR(4);
    gap_event(&event, reinterpret_cast<void*>(static_cast<uintptr_t>(connection_generation)));
    assert(terminate_calls == 1);
    assert(!elm_enabled && elm_snapshot.phase == BleElmPhase::Error);
    assert(!terminating && connection_handle == 23);
}

void discover_serial_service(uint16_t handle, uint16_t start, uint16_t end) {
    using namespace dpf;
    ble_gap_event connected{};
    connected.type = BLE_GAP_EVENT_CONNECT;
    connected.connect.conn_handle = handle;
    gap_event(&connected, token());
    assert(discovering);
    ble_gatt_error ok{}, done{BLE_HS_EDONE};
    ble_gatt_svc service{start, end, {}};
    std::strcpy(service.uuid.u.text, "0x18f0");
    service_event(handle, &ok, &service, token());
    service_event(handle, &done, nullptr, token());
    ble_gatt_chr rx{static_cast<uint16_t>(start + 1), static_cast<uint16_t>(start + 2), 0x30, {}};
    std::strcpy(rx.uuid.u.text, "0x2af0");
    ble_gatt_chr tx{static_cast<uint16_t>(end - 1), end, 0x0c, {}};
    std::strcpy(tx.uuid.u.text, "0x2af1");
    characteristic_event(handle, &ok, &rx, token());
    characteristic_event(handle, &ok, &tx, token());
    characteristic_event(handle, &done, nullptr, token());
    assert(!discovering && elm_stage == ElmStage::Descriptors);
    assert(snapshot.attribute_count == 3);
}
void reconnect_discovers_new_handles_and_never_reuses_retained_report() {
    using namespace dpf;
    configured_adapter_connects_without_scan_catalog();
    discover_serial_service(23, 9, 14);
    assert(elm_channel.write_handle == 14 && elm_channel.notify_handle == 11);
    const auto old_callback = descriptor_callback;
    void* old_arg = descriptor_arg;
    const auto old_generation = generation;
    elm_fail("test link loss");
    ble_gap_event disconnected{};
    disconnected.type = BLE_GAP_EVENT_DISCONNECT;
    disconnected.disconnect.conn.conn_handle = 23;
    gap_event(&disconnected, reinterpret_cast<void*>(static_cast<uintptr_t>(old_generation)));
    assert(connection_handle == kNoConnection);
    stub_now_us = static_cast<int64_t>(elm_backoff.delay_ms()) * 1000;
    elm_tick();
    assert(connecting && snapshot.attribute_count == 0);
    discover_serial_service(47, 100, 107);
    assert(elm_channel.write_handle == 107 && elm_channel.notify_handle == 102);
    assert(descriptor_start == 102 && descriptor_end == 105);
    ble_gatt_error done{BLE_HS_EDONE};
    old_callback(23, &done, 11, nullptr, old_arg);
    old_callback(47, &done, 102, nullptr, old_arg);
    assert(elm_stage == ElmStage::Descriptors && stub_write_count == 0);
}

void configured_start_waits_for_host_sync_and_stop_cancels_it() {
    using namespace dpf;
    configured_adapter_connects_without_scan_catalog();
    Command start{};
    start.action = Action::ElmStart;
    start.profile = elm_profile;
    reset_state();
    synced = false;
    process_command(start);
    assert(elm_enabled && !connecting && pending == Pending::Elm);
    host_sync();
    assert(connecting && pending == Pending::None);
    reset_state();
    synced = false;
    process_command(start);
    process_command({Action::ElmStop, {}});
    host_sync();
    assert(!elm_enabled && !connecting && pending == Pending::None);
}

void diagnostics_state_tracks_adapter_readiness_retry_and_terminal_reason() {
    using namespace dpf;
    subscribe_and_identify();
    assert(snapshot.phase == BlePhase::Ready);
    assert(std::strstr(snapshot.message, "checking adapter"));
    assert(snapshot.attribute_count == 3);
    elm_fail("ATRV transport failed");
    assert(elm_snapshot.phase == BleElmPhase::RetryWait);
    assert(snapshot.phase == BlePhase::Starting);
    assert(std::strstr(snapshot.message, "ATRV transport failed"));
    assert(snapshot.attribute_count == 3);
    process_command({Action::Disconnect, {}});
    assert(!elm_enabled && snapshot.phase == BlePhase::Idle);

    subscribe_and_identify();
    elm_backoff = elm::ReconnectBackoff({1, 1, 0});
    elm_fail("ATI identity validation failed");
    assert(elm_snapshot.phase == BleElmPhase::Error);
    assert(snapshot.phase == BlePhase::Error);
    assert(std::strstr(snapshot.message, "ATI identity validation failed"));
    assert(std::strstr(elm_snapshot.message, "ATI identity validation failed"));
    assert(snapshot.attribute_count == 3);
}

void manual_ecu_probe_requires_matching_identity_and_never_retries() {
    using namespace dpf;
    subscribe_and_identify(true);
    elm_tick();
    assert(std::memcmp(stub_writes[2].bytes, "ATE0\r", 5) == 0);
    assert(elm_transport.write(reinterpret_cast<const uint8_t*>("22114F\r"), 7).state == elm::WriteState::WouldBlock);
    for (unsigned setup = 0; setup < 13; ++setup) {
        const unsigned index = stub_write_count - 1;
        complete_write(index);
        assert(elm_transport.write(reinterpret_cast<const uint8_t*>("22114F\r"), 7).state == elm::WriteState::Error);
        notify("OK\r>"); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    const char* replies[] = {
        "7E8100D62F18730344C\r7E82139303630323751\r>",
        "7E80762F18939353030\r>",
        "7E8100D62F19130344C\r7E82139303733303950\r>"
    };
    for (const char* response : replies) {
        complete_write(stub_write_count - 1); notify(response); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    assert(ecu_probe.snapshot().identity_matched);
    for (unsigned metric = 0; metric < ecu::kManualDpfCandidates; ++metric) {
        complete_write(stub_write_count - 1); notify("7E8037F2278\r7E8037F2231\r>"); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    assert(ecu_probe.snapshot().phase == ecu::Phase::Complete);
    assert(ecu_probe.snapshot().record_count == 3 + ecu::kManualDpfCandidates);
    assert(ecu_probe.snapshot().dpf_positive_replies == 0 && ecu_probe.snapshot().dpf_negative_replies == ecu::kManualDpfCandidates);
    const auto writes = stub_write_count;
    stub_now_us += 60000000; elm_tick();
    assert(stub_write_count == writes);
    elm_fail("later link loss");
    assert(elm_snapshot.phase == BleElmPhase::Error && !elm_enabled);
    assert(ecu_probe.snapshot().phase == ecu::Phase::Complete);
    stub_now_us += 60000000; elm_tick();
    assert(stub_write_count == writes && elm_stage != ElmStage::Retry);

    subscribe_and_identify(true);
    elm_fail("connection failed");
    assert(ecu_probe.snapshot().phase == ecu::Phase::Cancelled);
    assert(elm_snapshot.phase == BleElmPhase::Error && !elm_enabled);
    subscribe_and_identify();
    assert(!ecu_mode);
    complete_write(1);
    assert(elm_transport.write(reinterpret_cast<const uint8_t*>("ATE0\r"), 5).state == elm::WriteState::Error);
}

void start_confirmed_live_fixture() {
    using namespace dpf;
    subscribe_and_identify(false, true);
    assert(live_mode && ecu_probe.snapshot().automatic);
    elm_tick();
    for (unsigned setup = 0; setup < 13; ++setup) {
        assert(!live_reader.snapshot().active);
        complete_write(stub_write_count - 1); notify("OK\r>"); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    for (const char* response : {
        "7E8100D62F18730344C\r7E82139303630323751\r>",
        "7E80762F18939353030\r>",
        "7E8100D62F19130344C\r7E82139303733303950\r>"}) {
        assert(!live_reader.snapshot().active);
        complete_write(stub_write_count - 1); notify(response); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    for (unsigned i = 0; i < 6; ++i) {
        complete_write(stub_write_count - 1); notify("NO DATA\r>"); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    assert(live_reader.snapshot().active);
    assert(std::memcmp(stub_writes[stub_write_count - 1].bytes, "222609\r", 7) == 0);
}

void waiting_for_ecu_is_retried_without_accepting_a_different_identity() {
    using namespace dpf;
    for (const bool ecu_delayed : {true, false}) {
        subscribe_and_identify(false, true);
        elm_tick();
        for (unsigned setup = 0; setup < 13; ++setup) {
            complete_write(stub_write_count - 1);
            notify("OK\r>"); elm_tick();
            stub_now_us += 250000; elm_tick();
        }
        const auto failed_generation = generation;
        const auto writes = stub_write_count;
        complete_write(writes - 1);
        // A valid but different part number differs in its last byte.
        notify(ecu_delayed ? "NO DATA\r>" : "7E8100D62F18730344C\r7E82139303630323752\r>");
        elm_tick();
        assert(!live_reader.snapshot().active && stub_write_count == writes);
        assert(ecu_probe.snapshot().phase == ecu::Phase::Mismatch && !ecu_probe.snapshot().identity_matched);
        if (!ecu_delayed) {
            assert(!elm_enabled && elm_snapshot.phase == BleElmPhase::Error);
            BleHealthSnapshot health; ble_health_snapshot(health);
            assert(health.terminal_gate == BleTerminalGate::IdentityMismatch);
            stub_now_us += 60000000; elm_tick();
            assert(stub_write_count == writes && !connecting);
            continue;
        }
        assert(elm_snapshot.phase == BleElmPhase::RetryWait && terminate_calls == 1);
        ble_gap_event gone{};
        gone.type = BLE_GAP_EVENT_DISCONNECT;
        gone.disconnect.conn.conn_handle = 23;
        gap_event(&gone, reinterpret_cast<void*>(static_cast<uintptr_t>(failed_generation)));
        stub_now_us += 500000; elm_tick();
        assert(connecting && !live_reader.snapshot().active);
    }
}

void rejected_setup_is_terminal_but_malformed_setup_is_recoverable() {
    using namespace dpf;
    for (const bool rejected : {true, false}) {
        subscribe_and_identify(false, true);
        elm_tick();
        complete_write(stub_write_count - 1);
        notify(rejected ? "?\r>" : "\x01\r>");
        elm_tick();
        assert(!live_reader.snapshot().active && terminating);
        assert(elm_snapshot.phase == (rejected ? BleElmPhase::Error : BleElmPhase::RetryWait));
        assert(elm_enabled == !rejected);
        BleHealthSnapshot health; ble_health_snapshot(health);
        assert(health.terminal_gate == (rejected ? BleTerminalGate::ProtocolRejected : BleTerminalGate::None));
    }
}

void health_distinguishes_host_heartbeat_command_progress_and_terminal_faults() {
    using namespace dpf;
    reset_state();
    BleHealthSnapshot health;
    ble_health_snapshot(health);
    assert(!health.host_running && !health.host_synced && !health.command_pending);
    started.store(true);
    stub_now_us = 100000;
    assert(ble_live_start({}));
    ble_health_snapshot(health);
    assert(health.command_pending && health.pending_since_ms == 100);
    stub_now_us = 150000;
    host_sync();
    heartbeat_event(nullptr);
    ble_health_snapshot(health);
    assert(health.host_running && health.host_synced && health.heartbeat_ms == 150);
    assert(health.command_pending && health.pending_since_ms == 100);
    staged_command = {}; staged_command.action = Action::LiveStart;
    command_event_handler(nullptr);
    ble_health_snapshot(health);
    assert(!health.command_pending && health.progress_ms == 150);
    assert(health.terminal_gate == BleTerminalGate::InvalidProfile && health.monitoring_requested);
    stub_now_us = 250000;
    heartbeat_event(nullptr);
    ble_health_snapshot(health);
    assert(health.heartbeat_ms == 250 && health.progress_ms == 150);
    process_command({Action::Disconnect, {}});
    ble_health_snapshot(health);
    assert(!health.monitoring_requested && health.terminal_gate == BleTerminalGate::None);
    host_task(nullptr); // The stub host loop returns immediately.
    ble_health_snapshot(health);
    assert(!health.host_running && !health.host_synced && health.recovery_required);
}

void host_reset_recovers_live_monitoring_after_fast_budget() {
    using namespace dpf;
    subscribe_and_identify(false, true);
    elm_backoff = elm::ReconnectBackoff({500, 8000, 0});
    host_reset(42);
    assert(elm_enabled && elm_snapshot.phase == BleElmPhase::RetryWait && !synced);
    stub_now_us += 15000000;
    elm_tick(); assert(!connecting);
    host_sync(); elm_tick();
    assert(connecting && !live_reader.snapshot().active);
}

void public_snapshots_preserve_last_values_and_report_stalled_mutex() {
    using namespace dpf;
    reset_state();
    BleSnapshot scan; scan.revision = 123;
    BleElmSnapshot adapter; adapter.revision = 123;
    ecu::Snapshot capture; capture.revision = 123;
    ecu::LiveSnapshot live; live.active = true;
    test_lock_available = false;
    ble_diagnostics_snapshot(scan);
    assert(test_lock_wait <= 20 && scan.revision == 123);
    ble_elm_snapshot(adapter); assert(adapter.revision == 123);
    ble_ecu_snapshot(capture); assert(capture.revision == 123);
    ble_live_snapshot(live); assert(live.active);
    BleHealthSnapshot health; ble_health_snapshot(health);
    assert(health.recovery_required && stub_lock_depth == 0);
    test_lock_available = true;
}

void live_profile_and_authentication_failures_keep_a_terminal_gate() {
    using namespace dpf;
    for (unsigned failure = 0; failure < 5; ++failure) {
        actual_cccd_required_before_adapter_requests(false, true);
        if (failure == 0) {
            std::strcpy(snapshot.attributes[0].uuid, "0x0000");
            begin_elm_channel();
        } else if (failure == 1) {
            descriptors_done(); // Actual RX characteristic has no CCCD.
        } else {
            descriptor(); descriptors_done();
            if (failure == 2) complete_write(0, BLE_HS_EAUTHEN);
            else if (failure == 3) {
                stub_write_result = BLE_HS_EAUTHEN;
                complete_write(0); // ATI fails immediately, before any callback.
            } else {
                complete_write(0); complete_write(1);
                notify("ATI\rNOT AN ELM ADAPTER\r>");
            }
        }
        BleHealthSnapshot health; ble_health_snapshot(health);
        assert(!elm_enabled && elm_snapshot.phase == BleElmPhase::Error);
        assert(health.terminal_gate == (failure < 2 ? BleTerminalGate::InvalidProfile :
            failure < 4 ? BleTerminalGate::Authentication : BleTerminalGate::ProtocolRejected));
        const auto writes = stub_write_count;
        stub_now_us += 60000000; elm_tick();
        assert(!connecting && stub_write_count == writes);
    }
}
void live_polling_requires_fresh_identity_and_clears_on_disconnect() {
    using namespace dpf;
    start_confirmed_live_fixture();
    complete_write(stub_write_count - 1); notify("7E8056226090960AAAA\r>"); elm_tick();
    ecu::LiveSnapshot actual; ble_live_snapshot(actual);
    assert(actual.sample.connected && actual.sample.experimental && actual.sample.soot_calculated_g.available);
    assert(actual.sample.soot_calculated_g.value == 24.0 && actual.sample.regeneration == RegenStatus::Unknown);
    const auto old_generation = generation;
    elm_fail("live link lost");
    assert(elm_snapshot.phase == BleElmPhase::RetryWait);
    ble_live_snapshot(actual);
    assert(!actual.sample.connected && !actual.sample.soot_calculated_g.available && !actual.active);
    ble_gap_event gone{}; gone.type = BLE_GAP_EVENT_DISCONNECT; gone.disconnect.conn.conn_handle = 23;
    gap_event(&gone, reinterpret_cast<void*>(static_cast<uintptr_t>(old_generation)));
    stub_now_us += 500000; elm_tick();
    assert(connecting && !live_reader.snapshot().active);
    discover_serial_service(47, 100, 107);
    // Before a fresh ATI/ECU identification, retained data cannot authorize reads.
    assert(elm_transport.write(reinterpret_cast<const uint8_t*>("22114F\r"), 7).state == elm::WriteState::Error);
    process_command({Action::ElmStop, {}});
    assert(!live_reader.snapshot().active);
}

void missing_final_uds_response_retires_link_without_another_request() {
    using namespace dpf;
    start_confirmed_live_fixture();
    const auto retired_generation = generation;
    complete_write(stub_write_count - 1); notify("7E8037F2278\r>"); elm_tick();
    assert(!live_reader.snapshot().active && elm_enabled && elm_snapshot.phase == BleElmPhase::RetryWait);
    assert(std::strstr(elm_snapshot.message, "pending without final"));
    const auto writes = stub_write_count;
    stub_now_us += 60000000; elm_tick();
    assert(stub_write_count == writes && !connecting); // Retirement must finish first.
    notify("7E8056226090960AAAA\r>", 11, retired_generation);
    assert(stub_write_count == writes && !live_reader.snapshot().active);
    ble_gap_event gone{}; gone.type = BLE_GAP_EVENT_DISCONNECT; gone.disconnect.conn.conn_handle = 23;
    gap_event(&gone, reinterpret_cast<void*>(static_cast<uintptr_t>(retired_generation)));
    elm_tick();
    assert(connecting && stub_write_count == writes && !live_reader.snapshot().active);
}

void preflight_pending_retires_link_before_automatic_retry(bool after_identity) {
    using namespace dpf;
    subscribe_and_identify(false, true); elm_tick();
    for (unsigned i=0; i<13; ++i) {
        complete_write(stub_write_count-1); notify("OK\r>"); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    if (after_identity) for (const char* response : {
        "7E8100D62F18730344C\r7E82139303630323751\r>",
        "7E80762F18939353030\r>",
        "7E8100D62F19130344C\r7E82139303733303950\r>"}) {
        complete_write(stub_write_count-1); notify(response); elm_tick();
        stub_now_us += 250000; elm_tick();
    }
    complete_write(stub_write_count-1); notify("7E8037F2278\r>"); elm_tick();
    assert(ecu_probe.snapshot().phase == ecu::Phase::Error);
    assert(ecu_probe.snapshot().record_count == (after_identity ? 4 : 1));
    assert(elm_enabled && elm_snapshot.phase == BleElmPhase::RetryWait);
    const auto writes = stub_write_count;
    stub_now_us += 60000000; elm_tick();
    assert(stub_write_count == writes && !connecting && terminating);
}

void pending_raw_regen_reply_retires_live_link() {
    using namespace dpf;start_confirmed_live_fixture();
    for(unsigned i=0;i<5;++i){complete_write(stub_write_count-1);notify("NO DATA\r>");elm_tick();stub_now_us+=250000;elm_tick();}
    assert(std::memcmp(stub_writes[stub_write_count-1].bytes,"221AD4\r",7)==0);
    complete_write(stub_write_count-1);notify("7E8037F2278\r>");elm_tick();
    assert(!live_reader.snapshot().active && elm_enabled && elm_snapshot.phase==BleElmPhase::RetryWait);
    const auto writes=stub_write_count;stub_now_us+=60000000;elm_tick();assert(stub_write_count==writes);
}

void monitoring_transport_faults_retry_after_fast_budget_is_exhausted() {
    using namespace dpf;
    // Both a GATT failure and a reply timeout must remain recoverable after
    // the initial fast reconnect budget; the old transport stays unusable.
    for (const bool write_failure : {false, true}) {
        subscribe_and_identify(false, true);
        elm_backoff = elm::ReconnectBackoff({500, 8000, 0});
        const auto retired_generation = generation;
        if (write_failure) {
            elm_tick();
            complete_write(stub_write_count - 1, BLE_HS_ETIMEOUT);
        } else {
            elm_tick();
            complete_write(stub_write_count - 1);
            stub_now_us += 5000000;
            elm_tick();
        }
        assert(elm_enabled && elm_snapshot.phase == BleElmPhase::RetryWait);
        assert(terminating && !live_reader.snapshot().active);
        const auto writes = stub_write_count;
        ble_gap_event gone{}; gone.type = BLE_GAP_EVENT_DISCONNECT; gone.disconnect.conn.conn_handle = 23;
        gap_event(&gone, reinterpret_cast<void*>(static_cast<uintptr_t>(retired_generation)));
        stub_now_us += 14999000; elm_tick(); assert(!connecting);
        stub_now_us += 1000; elm_tick(); assert(connecting);
        assert(stub_write_count == writes);
        assert(std::memcmp(connected_address.val, elm_profile.peer.address.data(), 6) == 0);
    }
}

int main() {
    {
        using namespace dpf;
        reset_state();
        subscribe_and_identify(false,true);
        const auto writes=stub_write_count;
        ble_allow_vehicle_radio(false);
        stub_now_us+=1000000;
        elm_tick();
        assert(stub_write_count==writes);
        assert(elm_transport.write(reinterpret_cast<const uint8_t*>("ATI\r"),4).state==elm::WriteState::Disconnected);
        process_command({Action::Disconnect,{}});
        assert(!elm_enabled && pending==Pending::None);
        ble_allow_vehicle_radio(true);
    }
    {
        using namespace dpf;
        reset_state();
        started.store(true);
        commands = reinterpret_cast<void*>(1);
        elm_enabled = true;
        live_mode = true;
        pending = Pending::Elm;
        process_command({Action::Sleep, {}});
        assert(sleep_requested.load() && sleep_quiesced.load());
        assert(!elm_enabled && !live_reader.snapshot().active && pending == Pending::None);
        assert(!ble_diagnostics_scan() && !ble_diagnostics_disconnect());
        assert(!ble_elm_start({}) && !ble_ecu_start({}) && !ble_live_start({}));
        sleep_requested.store(false); sleep_quiesced.store(false);
        started.store(false);
        assert(ble_shutdown_for_sleep()); // No initialized radio is already safe.
        // SDK stop must not be able to block main forever. Tasks do not run in
        // this fixture: a stop worker that never completes must time out.
        nimble_initialized = true;
        sleep_requested.store(true); sleep_quiesced.store(true);
        const auto began = now_ms();
        assert(!ble_shutdown_for_sleep());
        assert(now_ms() - began >= 5000 && now_ms() - began <= 6000);
        nimble_initialized = false;
        sleep_requested.store(false); sleep_quiesced.store(false);
    }
    monitoring_waits_for_late_adapter_after_the_initial_retries();
    health_distinguishes_host_heartbeat_command_progress_and_terminal_faults();
    public_snapshots_preserve_last_values_and_report_stalled_mutex();
    live_profile_and_authentication_failures_keep_a_terminal_gate();
    host_reset_recovers_live_monitoring_after_fast_budget();
    monitoring_recovers_when_adapter_identification_repeatedly_times_out();
    waiting_for_ecu_is_retried_without_accepting_a_different_identity();
    rejected_setup_is_terminal_but_malformed_setup_is_recoverable();
    missing_final_uds_response_retires_link_without_another_request();
    preflight_pending_retires_link_before_automatic_retry(false);
    preflight_pending_retires_link_before_automatic_retry(true);
    monitoring_transport_faults_retry_after_fast_budget_is_exhausted();
    pending_raw_regen_reply_retires_live_link();
    live_polling_requires_fresh_identity_and_clears_on_disconnect();
    manual_ecu_probe_requires_matching_identity_and_never_retries();
    diagnostics_state_tracks_adapter_readiness_retry_and_terminal_reason();
    configured_start_waits_for_host_sync_and_stop_cancels_it();
    reconnect_discovers_new_handles_and_never_reuses_retained_report();
    adapter_termination_failure_requires_explicit_restart();
    rejected_manual_inspection_still_stops_active_adapter_cleanly();
    indication_only_and_no_response_write_flags_are_supported();
    invalid_channel_mtu_and_oversized_bootstrap_fail_closed();
    missing_or_duplicate_cccd_never_sends_adapter_request();
    only_actual_valid_voltage_is_published_and_polled_every_two_seconds();
    rejected_identity_timeout_and_async_write_failure_discard_link();
    invalid_profile_and_manual_actions_disable_commands();
    subscription_and_write_completions_require_matching_generation_and_handle();
    retry_is_bounded_and_only_connects_explicit_peer();
    public_bool_means_queue_acceptance();
    actual_cccd_required_before_adapter_requests();
    configured_adapter_connects_without_scan_catalog();
    repeated_actions_wait_for_async_connect_cancel();
    termination_failure_preserves_report_and_allows_explicit_retry();
    std::puts("PASS: BLE diagnostics plus configured GATT/CCCD, real ATI/ATRV, stale callbacks, failure closure and bounded retry");
}
