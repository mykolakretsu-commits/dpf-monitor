#pragma once
#include "dpf/elm.hpp"
#include <array>

namespace dpf::ecu {
enum class ReplyKind : uint8_t { Invalid, Positive, Negative, Pending };
struct ParsedReply {
    ReplyKind kind = ReplyKind::Invalid;
    std::array<uint8_t, 64> bytes{};
    size_t length = 0;
    uint8_t nrc = 0;
    uint8_t pending_count = 0;
};
// Accepts displayed 11-bit CAN frames only (ATH1/ATD0/ATCAF1), RX=7E8.
ParsedReply parse_can_reply(const elm::Reply&, uint16_t expected_did);
bool identifier_matches(const ParsedReply&, const char* expected);
bool allowed_wire(const uint8_t*, size_t);
uint16_t command_did(elm::Command);

enum class Phase : uint8_t { Idle, Running, Complete, Error, Mismatch, Cancelled };
inline constexpr unsigned kManualDpfCandidates = 17, kAutoDpfCandidates = 6;
struct Record {
    elm::Command command = elm::Command::Identify;
    elm::ReplyStatus status = elm::ReplyStatus::Empty;
    uint64_t timestamp_ms = 0;
    char raw[elm::kMaxReplyBytes + 1]{};
};
struct Snapshot {
    Phase phase = Phase::Idle;
    uint32_t revision = 0;
    uint8_t step = 0, record_count = 0;
    bool identity_matched = false;
    bool automatic = false;
    uint8_t dpf_positive_replies = 0, dpf_negative_replies = 0, dpf_no_data = 0;
    std::array<Record, 3 + kManualDpfCandidates> records{};
    char message[96]{};
};
bool identity_confirmed(const Snapshot&);
// One explicit run, no numerical decoder and no automatic retry/restart.
class Probe {
public:
    void start(uint64_t now, bool automatic = false);
    bool ready(uint64_t now) const;
    elm::Command command() const;
    void sent();
    void receive(const elm::Reply&, uint64_t now);
    void cancel(const char* message);
    const Snapshot& snapshot() const { return snapshot_; }
private:
    void finish(Phase, const char* message);
    Snapshot snapshot_{};
    uint64_t next_ms_ = 0;
    bool awaiting_ = false;
};
}
