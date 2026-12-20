#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dpf {

inline constexpr size_t kBleDeviceCapacity = 24;
inline constexpr size_t kBleAttributeCapacity = 64;

enum class BlePhase : uint8_t {
    Unavailable, Starting, Idle, Scanning, Connecting, Discovering, Ready, Error
};

struct BleDevice {
    std::array<uint8_t, 6> address{}; // NimBLE/native order, preserve address type.
    uint8_t address_type = 0;
    int8_t rssi = 0;
    bool connectable = false;
    char name[40]{};
};

enum class BleAttributeKind : uint8_t { Service, Characteristic };

struct BleAttribute {
    BleAttributeKind kind = BleAttributeKind::Service;
    uint16_t start_handle = 0, end_handle = 0, value_handle = 0;
    uint8_t properties = 0;
    char uuid[37]{};
};

struct BleSnapshot {
    BlePhase phase = BlePhase::Unavailable;
    std::array<BleDevice, kBleDeviceCapacity> devices{};
    size_t device_count = 0;
    std::array<BleAttribute, kBleAttributeCapacity> attributes{};
    size_t attribute_count = 0;
    int selected_index = -1;
    bool devices_truncated = false, attributes_truncated = false;
    uint32_t revision = 0;
    char message[96]{};
};

// Mutates caller-owned storage. The caller supplies synchronization when needed.
class ScanCatalog {
public:
    explicit ScanCatalog(BleSnapshot& snapshot) : snapshot_(snapshot) {}
    void reset();
    int find(const BleDevice& device) const;
    // Returns a stable insertion index, or -1 if the bounded catalog is full.
    int upsert(const BleDevice& device);

private:
    BleSnapshot& snapshot_;
};

} // namespace dpf
