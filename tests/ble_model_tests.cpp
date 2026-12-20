#include "dpf/ble_model.hpp"
#include "dpf/ble_elm_model.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
dpf::BleDevice peer(uint8_t value, uint8_t type = 0) {
    dpf::BleDevice device{};
    device.address[0] = value;
    device.address_type = type;
    return device;
}

void empty_and_duplicate() {
    dpf::BleSnapshot snapshot{};
    dpf::ScanCatalog catalog(snapshot);
    assert(catalog.find(peer(0)) == -1);
    assert(catalog.upsert(peer(0)) == 0); // The all-zero address is still a key.
    assert(catalog.upsert(peer(0)) == 0);
    assert(snapshot.device_count == 1);
    assert(snapshot.devices[0].name[0] == '\0');
    assert(catalog.upsert(peer(0, 1)) == 1);
    assert(snapshot.device_count == 2);
    assert(catalog.find(peer(0, 1)) == 1);
}

void merges_scan_response_without_losing_advertisement() {
    dpf::BleSnapshot snapshot{};
    dpf::ScanCatalog catalog(snapshot);
    auto device = peer(12, 1);
    device.connectable = true;
    device.rssi = -81;
    assert(catalog.upsert(device) == 0);
    auto response = device;
    response.connectable = false;
    response.rssi = -60;
    std::strcpy(response.name, "TEST DEVICE");
    assert(catalog.upsert(response) == 0);
    assert(snapshot.device_count == 1);
    assert(snapshot.devices[0].connectable);
    assert(snapshot.devices[0].rssi == -60);
    assert(std::strcmp(snapshot.devices[0].name, "TEST DEVICE") == 0);
    response.name[0] = '\0';
    catalog.upsert(response);
    assert(std::strcmp(snapshot.devices[0].name, "TEST DEVICE") == 0);
    assert(snapshot.devices[0].address_type == 1);
}

void bounded_stable_catalog_and_reset() {
    dpf::BleSnapshot snapshot{};
    dpf::ScanCatalog catalog(snapshot);
    for (size_t index = 0; index < dpf::kBleDeviceCapacity; ++index) {
        assert(catalog.upsert(peer(static_cast<uint8_t>(index))) == static_cast<int>(index));
    }
    assert(!snapshot.devices_truncated);
    assert(catalog.upsert(peer(250)) == -1);
    assert(snapshot.devices_truncated);
    assert(snapshot.device_count == dpf::kBleDeviceCapacity);
    auto update = peer(2);
    update.rssi = -21;
    catalog.upsert(update);
    assert(snapshot.devices[2].rssi == -21);
    for (size_t index = 0; index < dpf::kBleDeviceCapacity; ++index) {
        assert(snapshot.devices[index].address[0] == index);
    }
    snapshot.selected_index = 2;
    const auto revision = snapshot.revision;
    catalog.reset();
    assert(snapshot.device_count == 0);
    assert(!snapshot.devices_truncated);
    assert(snapshot.selected_index == -1);
    assert(snapshot.revision > revision);
    assert(catalog.find(peer(2)) == -1);
    assert(snapshot.devices[2].name[0] == '\0');
}

void bounded_sanitized_names() {
    dpf::BleSnapshot snapshot{};
    dpf::ScanCatalog catalog(snapshot);
    auto device = peer(8);
    std::memset(device.name, 'A', sizeof(device.name)); // No input terminator.
    device.name[1] = '\n';
    device.name[2] = static_cast<char>(0x7f);
    device.name[3] = static_cast<char>(0xff);
    catalog.upsert(device);
    const auto& saved = snapshot.devices[0];
    assert(std::strlen(saved.name) == sizeof(saved.name) - 1);
    assert(saved.name[1] == '?' && saved.name[2] == '?' && saved.name[3] == '?');
    assert(saved.name[39] == '\0');
    auto before = snapshot.revision;
    catalog.upsert(device);
    assert(snapshot.revision == before); // An identical packet need not redraw.
    device.rssi = -1;
    catalog.upsert(device);
    assert(snapshot.revision > before);
}
}

void real_channel_validation() {
    using namespace dpf;
    using namespace dpf::ble_elm_detail;
    BleSerialProfile profile{};
    assert(!valid_profile(profile));
    profile.peer.address[0] = 1;
    profile.peer.address_type = 1;
    std::strcpy(profile.service_uuid, "0x18f0");
    std::strcpy(profile.write_uuid, "0x2af1");
    std::strcpy(profile.notify_uuid, "0x2af0");
    assert(valid_profile(profile));
    assert(uuid_equal("0x18f0", "000018F0-0000-1000-8000-00805f9b34fb"));
    assert(!uuid_equal("", ""));
    assert(!uuid_equal("0x18f0junk", "0x18f0"));
    BleSnapshot report{};
    report.attribute_count = 3;
    report.attributes[0] = {BleAttributeKind::Service, 9, 14, 0, 0, "0x18f0"};
    report.attributes[1] = {BleAttributeKind::Characteristic, 10, 14, 11, 48, "0x2af0"};
    report.attributes[2] = {BleAttributeKind::Characteristic, 13, 14, 14, 12, "0x2af1"};
    Channel channel{};
    assert(resolve_channel(profile, report, channel));
    assert(channel.write_handle == 14 && channel.notify_handle == 11 && channel.notify_end == 12);
    report.attributes_truncated = true;
    assert(!resolve_channel(profile, report, channel));
    report.attributes_truncated = false;
    report.attributes[2].properties = 2;
    assert(!resolve_channel(profile, report, channel));
    report.attributes[2].properties = 12;
    report.attributes[3] = report.attributes[1];
    report.attribute_count = 4;
    assert(!resolve_channel(profile, report, channel));
    report.attribute_count = 3;
    report.attributes[3] = report.attributes[0];
    report.attribute_count = 4;
    assert(!resolve_channel(profile, report, channel));
    std::memset(profile.notify_uuid, 'x', sizeof(profile.notify_uuid));
    assert(!valid_profile(profile));
}

void actual_reply_validation() {
    using namespace dpf::ble_elm_detail;
    assert(valid_identity("ELM327 v1.5"));
    assert(!valid_identity("OK"));
    assert(!valid_identity("SIMULATED ELM327 v1.5"));
    assert(!valid_identity("ELM327 v1.5\n12.6V"));
    double voltage = -1;
    assert(parse_voltage("12.6V", voltage) && voltage == 12.6);
    assert(parse_voltage("0.0V", voltage) && voltage == 0);
    assert(parse_voltage("36V", voltage) && voltage == 36);
    for (const char* bad : {"37V", "-1V", "nanV", "infV", "12.6", "12.6Vjunk", "12.6V\n12V", "0x1p2V"}) {
        assert(!parse_voltage(bad, voltage));
    }
}

int main() {
    real_channel_validation();
    actual_reply_validation();
    empty_and_duplicate();
    merges_scan_response_without_losing_advertisement();
    bounded_stable_catalog_and_reset();
    bounded_sanitized_names();
    std::puts("PASS: BLE catalog, explicit profile/UUID validation, unique in-service channel and actual ELM reply validation");
}
