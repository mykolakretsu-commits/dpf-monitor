#pragma once
#include "dpf/ble_model.hpp"
#include <cstdarg>
#include <cstdio>

inline constexpr size_t kBleReportCapacity = 8192;

// Bounded JSON with no heap allocation. Only the selected peer is exported.
inline bool format_ble_report(const dpf::BleSnapshot& snapshot, char* output, size_t capacity) {
    if (!output || capacity == 0) return false;
    output[0] = '\0';
    if (snapshot.phase != dpf::BlePhase::Ready || snapshot.selected_index < 0 ||
        snapshot.device_count > snapshot.devices.size() ||
        static_cast<size_t>(snapshot.selected_index) >= snapshot.device_count ||
        snapshot.attribute_count > snapshot.attributes.size()) return false;
    struct Writer {
        char* buffer;
        size_t capacity;
        size_t used = 0;
        bool ok = true;
        void append(const char* format, ...) {
            if (!ok) return;
            va_list args;
            va_start(args, format);
            const int count = std::vsnprintf(buffer + used, capacity - used, format, args);
            va_end(args);
            if (count < 0 || static_cast<size_t>(count) >= capacity - used) {
                ok = false;
                buffer[0] = '\0';
            } else used += static_cast<size_t>(count);
        }
        void quoted(const char* text, size_t limit) {
            append("\"");
            for (size_t i = 0; i < limit && text[i]; ++i) {
                const auto byte = static_cast<unsigned char>(text[i]);
                if (byte == '"' || byte == '\\') append("\\%c", byte);
                else if (byte < 0x20 || byte >= 0x7f) append("\\u%04x", byte);
                else append("%c", byte);
            }
            append("\"");
        }
    } writer{output, capacity};
    const auto& peer = snapshot.devices[static_cast<size_t>(snapshot.selected_index)];
    writer.append("{\"schema\":1,\"mode\":\"BLE_DISCOVERY_ONLY\",\"address\":\"%02X:%02X:%02X:%02X:%02X:%02X\","
                  "\"address_type\":%u,\"name\":", peer.address[5], peer.address[4], peer.address[3],
                  peer.address[2], peer.address[1], peer.address[0], peer.address_type);
    writer.quoted(peer.name, sizeof(peer.name));
    writer.append(",\"rssi\":%d,\"attributes_truncated\":%s,\"attributes\":[", peer.rssi,
                  snapshot.attributes_truncated ? "true" : "false");
    for (size_t i = 0; i < snapshot.attribute_count; ++i) {
        const auto& attribute = snapshot.attributes[i];
        writer.append("%s{\"kind\":\"%s\",\"start\":%u,\"end\":%u,\"value\":%u,\"properties\":%u,\"uuid\":",
                      i ? "," : "", attribute.kind == dpf::BleAttributeKind::Service ? "svc" : "chr",
                      attribute.start_handle, attribute.end_handle, attribute.value_handle, attribute.properties);
        writer.quoted(attribute.uuid, sizeof(attribute.uuid));
        writer.append("}");
    }
    writer.append("]}");
    return writer.ok;
}
