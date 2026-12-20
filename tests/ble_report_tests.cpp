#include "ble_report.hpp"
#include <cassert>
#include <cstring>
#include <iostream>

int main() {
    static dpf::BleSnapshot snapshot;
    static char report[kBleReportCapacity];
    assert(!format_ble_report(snapshot, report, sizeof(report)));
    snapshot.phase = dpf::BlePhase::Ready;
    snapshot.device_count = 1;
    snapshot.selected_index = 0;
    auto& peer = snapshot.devices[0];
    peer.address = {1, 2, 3, 4, 5, 6};
    peer.address_type = 1;
    std::strcpy(peer.name, "TEST \"DEVICE\"\\\n");
    peer.connectable = true;
    snapshot.attribute_count = 1;
    std::strcpy(snapshot.attributes[0].uuid, "1800");
    assert(format_ble_report(snapshot, report, sizeof(report)));
    assert(std::strstr(report, "06:05:04:03:02:01"));
    assert(std::strstr(report, "TEST \\\"DEVICE\\\"\\\\\\u000a"));
    assert(std::strstr(report, "\"address_type\":1"));
    assert(std::strstr(report, "\"uuid\":\"1800\""));
    char small[20]{};
    assert(!format_ble_report(snapshot, small, sizeof(small)));
    assert(small[0] == '\0');
    snapshot.attribute_count = dpf::kBleAttributeCapacity;
    snapshot.attributes_truncated = true;
    for (auto& attribute : snapshot.attributes) {
        attribute.kind = dpf::BleAttributeKind::Characteristic;
        attribute.start_handle = attribute.end_handle = attribute.value_handle = 65535;
        attribute.properties = 255;
        std::strcpy(attribute.uuid, "ffffffff-ffff-ffff-ffff-ffffffffffff");
    }
    assert(format_ble_report(snapshot, report, sizeof(report)));
    assert(std::strlen(report) < sizeof(report));
    assert(std::strstr(report, "\"attributes_truncated\":true"));
    snapshot.attribute_count++;
    assert(!format_ble_report(snapshot, report, sizeof(report)));
    snapshot.attribute_count = 0;
    snapshot.selected_index = 1;
    assert(!format_ble_report(snapshot, report, sizeof(report)));
    std::cout << "BLE report tests passed\n";
}
