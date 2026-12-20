#pragma once
#include "dpf/live_reader.hpp"
#include <array>

namespace dpf::ecu {
enum class RawKind : uint8_t { Unavailable, Positive, Negative, NoData, Invalid, Pending };
// USER reference from another app, never an ECU-detected regeneration state.
enum class Reference : uint8_t { None, Inactive, Active };
struct RawLogRecord {
    uint64_t uptime_ms = 0;
    uint32_t boot_id = 0, connection_id = 0;
    std::array<uint16_t, 5> metrics{}; // 2609,1ABE,11B2,14F5,1ABA payloads.
    uint16_t status = 0;
    uint8_t level = 0, valid = 0; // bits0..4 metrics,5status,6level,7connected.
    std::array<RawKind, 2> kinds{};
    std::array<uint8_t, 2> nrc{}, pending{};
    Reference reference = Reference::None;
    uint16_t status_age_ms = UINT16_MAX, level_age_ms = UINT16_MAX;
};
RawLogRecord raw_log_record(const LiveSnapshot&, uint32_t boot_id, uint64_t now, Reference = Reference::None);
constexpr size_t kRawLogCapacity = 96, kRawLogRecordBytes = 42, kRawLogHeaderBytes = 24;
constexpr size_t kRawLogEncodedMax = kRawLogHeaderBytes + kRawLogCapacity * kRawLogRecordBytes;
class RawJournal {
public:
    bool observe(const RawLogRecord&, bool force = false);
    size_t size() const { return count_; }
    uint64_t overwritten() const { return overwritten_; }
    const RawLogRecord& at(size_t chronological_index) const;
    size_t encode(uint8_t*, size_t) const;
    bool restore(const uint8_t*, size_t);
private:
    std::array<RawLogRecord, kRawLogCapacity> records_{};
    size_t first_ = 0, count_ = 0;
    uint64_t overwritten_ = 0;
};
}
