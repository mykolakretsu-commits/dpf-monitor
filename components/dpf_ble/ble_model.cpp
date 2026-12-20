#include "dpf/ble_model.hpp"

#include <cstring>

namespace dpf {

void ScanCatalog::reset() {
    snapshot_.devices = {};
    snapshot_.device_count = 0;
    snapshot_.devices_truncated = false;
    snapshot_.selected_index = -1;
    ++snapshot_.revision;
}

int ScanCatalog::find(const BleDevice& device) const {
    for (size_t index = 0; index < snapshot_.device_count; ++index) {
        const auto& saved = snapshot_.devices[index];
        if (saved.address == device.address && saved.address_type == device.address_type) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int ScanCatalog::upsert(const BleDevice& device) {
    int index = find(device);
    if (index < 0 && snapshot_.device_count == kBleDeviceCapacity) {
        if (!snapshot_.devices_truncated) {
            snapshot_.devices_truncated = true;
            ++snapshot_.revision;
        }
        return -1;
    }
    bool changed = false;
    if (index < 0) {
        index = static_cast<int>(snapshot_.device_count++);
        snapshot_.devices[index] = device;
        snapshot_.devices[index].name[0] = '\0';
        changed = true;
    }
    auto& saved = snapshot_.devices[index];
    changed |= saved.rssi != device.rssi || (!saved.connectable && device.connectable);
    saved.rssi = device.rssi;
    saved.connectable = saved.connectable || device.connectable;
    if (device.name[0]) {
        char name[sizeof(saved.name)]{};
        for (size_t offset = 0; offset + 1 < sizeof(name) && device.name[offset]; ++offset) {
            const auto byte = static_cast<unsigned char>(device.name[offset]);
            name[offset] = byte >= 0x20 && byte <= 0x7e ? static_cast<char>(byte) : '?';
        }
        changed |= std::strcmp(saved.name, name) != 0;
        std::memcpy(saved.name, name, sizeof(name));
    }
    if (changed) ++snapshot_.revision;
    return index;
}

} // namespace dpf

#include "dpf/ble_elm_model.hpp"

#include <cmath>
#include <cstdio>

namespace dpf::ble_elm_detail {
namespace {
char lower(char c) { return c >= 'A' && c <= 'F' ? static_cast<char>(c + ('a' - 'A')) : c; }
bool hex(char c) { return (c >= '0' && c <= '9') || (lower(c) >= 'a' && lower(c) <= 'f'); }
bool normalize(const char* text, char (&out)[37]) {
    if (!text) return false;
    size_t length = 0;
    while (length < 37 && text[length]) ++length;
    if (length == 37) return false;
    if (length == 6 || length == 10) {
        if (text[0] != '0' || (text[1] != 'x' && text[1] != 'X')) return false;
        text += 2;
        length -= 2;
    }
    if (length == 4 || length == 8) {
        for (size_t i = 0; i < length; ++i) if (!hex(text[i])) return false;
        std::memcpy(out, "00000000-0000-1000-8000-00805f9b34fb", 37);
        const size_t offset = 8 - length;
        for (size_t i = 0; i < length; ++i) out[offset + i] = lower(text[i]);
        return true;
    }
    if (length != 36) return false;
    for (size_t i = 0; i < length; ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? text[i] != '-' : !hex(text[i])) return false;
        out[i] = lower(text[i]);
    }
    out[36] = 0;
    return true;
}
bool nonzero_uuid(const char* text) {
    char normalized[37]{};
    if (!normalize(text, normalized)) return false;
    // Reject both zero UUID encodings, including the Bluetooth-base alias.
    return std::strcmp(normalized, "00000000-0000-0000-0000-000000000000") != 0 &&
        std::strcmp(normalized, "00000000-0000-1000-8000-00805f9b34fb") != 0;
}
} // namespace

bool uuid_equal(const char* first, const char* second) {
    char a[37]{}, b[37]{};
    return normalize(first, a) && normalize(second, b) && std::strcmp(a, b) == 0;
}

bool valid_profile(const BleSerialProfile& profile) {
    bool nonzero = false, not_all_ff = false;
    for (uint8_t byte : profile.peer.address) {
        nonzero |= byte != 0;
        not_all_ff |= byte != 0xff;
    }
    return nonzero && not_all_ff && profile.peer.address_type <= 3 &&
        nonzero_uuid(profile.service_uuid) && nonzero_uuid(profile.write_uuid) &&
        nonzero_uuid(profile.notify_uuid);
}

bool resolve_channel(const BleSerialProfile& profile, const BleSnapshot& report, Channel& channel) {
    channel = {};
    if (!valid_profile(profile) || report.attributes_truncated ||
        report.attribute_count > report.attributes.size()) return false;
    unsigned matched_services = 0, writes = 0, notifies = 0;
    Channel found{};
    for (size_t i = 0; i < report.attribute_count; ++i) {
        const auto& row = report.attributes[i];
        if (row.kind != BleAttributeKind::Service || !uuid_equal(row.uuid, profile.service_uuid)) continue;
        ++matched_services;
        if (!row.start_handle || row.end_handle <= row.start_handle) return false;
        found.service_start = row.start_handle;
        found.service_end = row.end_handle;
    }
    if (matched_services != 1) return false;
    for (size_t i = 0; i < report.attribute_count; ++i) {
        const auto& row = report.attributes[i];
        if (row.kind != BleAttributeKind::Characteristic || row.start_handle <= found.service_start ||
            row.start_handle > found.service_end) continue;
        if (row.value_handle <= row.start_handle || row.value_handle > found.service_end) return false;
        if (uuid_equal(row.uuid, profile.write_uuid)) {
            ++writes;
            found.write_handle = row.value_handle;
            found.write_properties = row.properties;
        }
        if (uuid_equal(row.uuid, profile.notify_uuid)) {
            ++notifies;
            found.notify_handle = row.value_handle;
            found.notify_properties = row.properties;
        }
    }
    if (writes != 1 || notifies != 1 || !(found.write_properties & 0x0c) ||
        !(found.notify_properties & 0x30)) return false;
    found.notify_end = found.service_end;
    for (size_t i = 0; i < report.attribute_count; ++i) {
        const auto& row = report.attributes[i];
        if (row.kind == BleAttributeKind::Characteristic && row.start_handle > found.notify_handle &&
            row.start_handle <= found.notify_end) found.notify_end = row.start_handle - 1;
    }
    // There must be room for an actually discovered descriptor after RX's value.
    if (found.notify_end <= found.notify_handle) return false;
    channel = found;
    return true;
}

bool valid_identity(const char* text) {
    if (!text || std::strncmp(text, "ELM327 v", 8) != 0) return false;
    size_t length = 0;
    while (length < 96 && text[length]) {
        const unsigned char byte = static_cast<unsigned char>(text[length]);
        if (byte < 0x20 || byte > 0x7e) return false;
        ++length;
    }
    return length > 8 && length < 96 && text[8] >= '0' && text[8] <= '9';
}

bool parse_voltage(const char* text, double& voltage) {
    if (!text || text[0] < '0' || text[0] > '9') return false;
    // Decimal ASCII only: no NaN, exponent, hexadecimal, signs or extra lines.
    double result = 0, scale = 1;
    size_t i = 0, digits = 0;
    while (i < 32 && text[i] >= '0' && text[i] <= '9') {
        result = result * 10 + (text[i++] - '0');
        ++digits;
    }
    if (text[i] == '.') {
        ++i;
        const size_t fraction = i;
        while (i < 32 && text[i] >= '0' && text[i] <= '9') {
            scale *= 10;
            result += (text[i++] - '0') / scale;
            ++digits;
        }
        if (i == fraction) return false;
    }
    if (!digits || i >= 32 || text[i] != 'V' || text[i + 1] != 0 ||
        !std::isfinite(result) || result < 0 || result > 36) return false;
    voltage = result;
    return true;
}
} // namespace dpf::ble_elm_detail
