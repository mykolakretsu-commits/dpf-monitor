#pragma once
#include <array>
#include <cstdint>
#include <cstddef>
#include <cstring>

// Own versioned blob: independent of the DPF measurement/history journal.
enum class PowerEvent : uint32_t { Boot=1, Standby, ProbeFailed, DataResumed, Paused, AutoResumed, Recovery, SaveFailed, LowBattery, ManualOff };
struct PowerRecord {
    uint32_t event=0, boot=0, uptime=0, usb=0, data_age=UINT32_MAX, phase=0, detail=0, repeats=1;
};
class PowerJournal {
public:
    static constexpr size_t capacity=64;
    struct Blob { uint32_t magic=0x50575231, count=0; std::array<PowerRecord,capacity> rows{}; uint32_t crc=0; };
    void add(PowerRecord r) {
        if (blob_.count && (r.event==static_cast<uint32_t>(PowerEvent::ProbeFailed) || r.event==static_cast<uint32_t>(PowerEvent::SaveFailed))) {
            auto& prev=blob_.rows[blob_.count-1];
            if (prev.event==r.event && prev.usb==r.usb && prev.phase==r.phase && prev.detail==r.detail) {
                r.repeats=prev.repeats==UINT32_MAX?UINT32_MAX:prev.repeats+1;prev=r;return;
            }
        }
        if(blob_.count==capacity) {
            for(size_t i=1;i<capacity;++i)blob_.rows[i-1]=blob_.rows[i];
            --blob_.count;
        }
        blob_.rows[blob_.count++]=r;
    }
    const Blob& encode() { blob_.crc=checksum(blob_);return blob_; }
    bool restore(const void* bytes,size_t length) {
        if(length!=sizeof(Blob))return false;
        Blob candidate;std::memcpy(&candidate,bytes,length);
        if(candidate.magic!=0x50575231 || candidate.count>capacity || candidate.crc!=checksum(candidate))return false;
        blob_=candidate;return true;
    }
    const Blob& data() const { return blob_; }
private:
    static uint32_t checksum(const Blob& b) {
        uint32_t crc=~0u;
        const auto* p=reinterpret_cast<const uint8_t*>(&b);
        for(size_t i=0;i<offsetof(Blob,crc);++i){crc^=p[i];for(int bit=0;bit<8;++bit)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}
        return ~crc;
    }
    Blob blob_{};
};
static_assert(sizeof(PowerRecord)==32);
