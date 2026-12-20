#include "adapter_profile.hpp"
#include <cassert>
#include <cstring>
#include <iostream>

int main() {
    dpf::BleSerialProfile profile;
    profile.peer.address = {1,2,3,4,5,6}; // Synthetic test peer, never a real MAC.
    profile.peer.address_type = 1;
    profile.peer.connectable = true;
    std::strcpy(profile.peer.name, "TEST PEER");
    std::strcpy(profile.service_uuid, "0x18f0");
    std::strcpy(profile.write_uuid, "0x2af1");
    std::strcpy(profile.notify_uuid, "0x2af0");
    auto bytes = encode_adapter_profile(profile);
    assert(bytes.size() == kAdapterProfileSize);
    dpf::BleSerialProfile decoded;
    assert(decode_adapter_profile(bytes.data(), bytes.size(), decoded));
    assert(decoded.peer.address == profile.peer.address);
    assert(decoded.peer.address_type == 1 && decoded.peer.connectable);
    assert(std::strcmp(decoded.write_uuid, profile.write_uuid) == 0);
    auto corrupt = bytes; corrupt[20] ^= 1;
    assert(!decode_adapter_profile(corrupt.data(), corrupt.size(), decoded));
    assert(decoded.peer.address == profile.peer.address); // Transactional rejection.
    assert(!decode_adapter_profile(bytes.data(), bytes.size()-1, decoded));
    profile.peer.address = {};
    assert(encode_adapter_profile(profile).empty());
    profile.peer.address = {1,2,3,4,5,6};
    std::strcpy(profile.write_uuid,"garbage");
    assert(encode_adapter_profile(profile).empty());
    std::strcpy(profile.write_uuid, "00002af1-0000-1000-8000-00805f9b34fb");
    assert(!encode_adapter_profile(profile).empty());
    std::cout << "PASS: adapter profile codec, UUID validation, CRC and transactional restore\n";
}
