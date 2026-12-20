#pragma once
#include "dpf/ble_elm.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

inline constexpr size_t kAdapterProfileSize = 172;

inline bool profile_uuid_valid(const char* text, size_t capacity) {
    const auto* end = static_cast<const char*>(std::memchr(text, 0, capacity));
    if (!end) return false;
    size_t length = static_cast<size_t>(end - text);
    if (length == 6 || length == 10) {
        if (text[0] != '0' || (text[1] != 'x' && text[1] != 'X')) return false;
        text += 2; length -= 2;
    }
    if (length != 4 && length != 8 && length != 36) return false;
    for (size_t i = 0; i < length; ++i) {
        if (length == 36 && (i == 8 || i == 13 || i == 18 || i == 23)) {
            if (text[i] != '-') return false;
        } else if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f') ||
                     (text[i] >= 'A' && text[i] <= 'F'))) return false;
    }
    return true;
}

inline bool adapter_profile_valid(const dpf::BleSerialProfile& profile) {
    return profile.peer.address_type <= 3 &&
        std::any_of(profile.peer.address.begin(), profile.peer.address.end(), [](uint8_t b) { return b != 0; }) &&
        !std::all_of(profile.peer.address.begin(), profile.peer.address.end(), [](uint8_t b) { return b == 255; }) &&
        std::memchr(profile.peer.name, 0, sizeof(profile.peer.name)) &&
        profile_uuid_valid(profile.service_uuid, sizeof(profile.service_uuid)) &&
        profile_uuid_valid(profile.write_uuid, sizeof(profile.write_uuid)) &&
        profile_uuid_valid(profile.notify_uuid, sizeof(profile.notify_uuid));
}

inline uint32_t adapter_profile_crc(const uint8_t* bytes, size_t length) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

inline std::vector<uint8_t> encode_adapter_profile(const dpf::BleSerialProfile& profile) {
    if (!adapter_profile_valid(profile)) return {};
    std::vector<uint8_t> bytes(kAdapterProfileSize, 0);
    std::memcpy(bytes.data(), "BLP1", 4);
    bytes[4] = 1; bytes[5] = profile.peer.address_type;
    std::copy(profile.peer.address.begin(), profile.peer.address.end(), bytes.begin() + 6);
    std::memcpy(bytes.data() + 12, profile.peer.name, std::strlen(profile.peer.name) + 1);
    std::memcpy(bytes.data() + 52, profile.service_uuid, std::strlen(profile.service_uuid) + 1);
    std::memcpy(bytes.data() + 89, profile.write_uuid, std::strlen(profile.write_uuid) + 1);
    std::memcpy(bytes.data() + 126, profile.notify_uuid, std::strlen(profile.notify_uuid) + 1);
    const auto crc = adapter_profile_crc(bytes.data(), 168);
    for (unsigned i = 0; i < 4; ++i) bytes[168 + i] = static_cast<uint8_t>(crc >> (8 * i));
    return bytes;
}

inline bool decode_adapter_profile(const uint8_t* bytes, size_t length, dpf::BleSerialProfile& out) {
    if (!bytes || length != kAdapterProfileSize || std::memcmp(bytes, "BLP1", 4) != 0 || bytes[4] != 1) return false;
    uint32_t saved_crc = 0;
    for (unsigned i = 0; i < 4; ++i) saved_crc |= static_cast<uint32_t>(bytes[168 + i]) << (8 * i);
    if (saved_crc != adapter_profile_crc(bytes, 168)) return false;
    for (size_t i = 163; i < 168; ++i) if (bytes[i]) return false;
    dpf::BleSerialProfile candidate;
    candidate.peer.address_type = bytes[5]; candidate.peer.connectable = true;
    std::copy_n(bytes + 6, 6, candidate.peer.address.begin());
    std::memcpy(candidate.peer.name, bytes + 12, 40);
    std::memcpy(candidate.service_uuid, bytes + 52, 37);
    std::memcpy(candidate.write_uuid, bytes + 89, 37);
    std::memcpy(candidate.notify_uuid, bytes + 126, 37);
    if (!adapter_profile_valid(candidate)) return false;
    out = candidate;
    return true;
}
