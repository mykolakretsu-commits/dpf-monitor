#include "dpf/ecu_probe.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
unsigned checks = 0;
void check(bool ok, const char* name) {
    ++checks;
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", name); std::exit(1); }
}
// Synthetic fixtures only: these are not captured vehicle responses.
dpf::elm::Reply frames(const std::vector<uint8_t>& payload) {
    std::string wire;
    size_t offset = 0;
    unsigned sequence = 1;
    do {
        uint8_t frame[8]; std::memset(frame, 0xaa, sizeof(frame));
        size_t start;
        if (payload.size() <= 7) { frame[0] = static_cast<uint8_t>(payload.size()); start = 1; }
        else if (offset == 0) {
            frame[0] = static_cast<uint8_t>(0x10 | (payload.size() >> 8));
            frame[1] = static_cast<uint8_t>(payload.size()); start = 2;
        } else { frame[0] = static_cast<uint8_t>(0x20 | (sequence++ & 15)); start = 1; }
        for (size_t i = start; i < 8 && offset < payload.size(); ++i) frame[i] = payload[offset++];
        wire += "7E8";
        for (auto byte : frame) { char hex[3]; std::snprintf(hex, sizeof(hex), "%02X", byte); wire += hex; }
        wire += '\n';
    } while (offset < payload.size());
    dpf::elm::Reply result;
    result.status = dpf::elm::ReplyStatus::Success;
    check(wire.size() <= dpf::elm::kMaxReplyBytes, "fixture bounded");
    result.length = wire.size(); std::memcpy(result.text, wire.c_str(), wire.size() + 1);
    return result;
}
dpf::elm::Reply value(uint16_t did, const char* text) {
    std::vector<uint8_t> payload{0x62, static_cast<uint8_t>(did >> 8), static_cast<uint8_t>(did)};
    for (; *text; ++text) payload.push_back(static_cast<uint8_t>(*text));
    return frames(payload);
}
dpf::elm::Reply ok() {
    dpf::elm::Reply result; result.status = dpf::elm::ReplyStatus::Success;
    std::strcpy(result.text, "OK"); result.length = 2; return result;
}
dpf::elm::Reply wire(const char* raw) {
    dpf::elm::Reply result;
    result.status = dpf::elm::ReplyStatus::Success;
    result.length = std::strlen(raw);
    check(result.length <= dpf::elm::kMaxReplyBytes, "raw fixture bounded");
    std::memcpy(result.text, raw, result.length + 1);
    return result;
}
void setup(dpf::ecu::Probe& probe, uint64_t& now) {
    probe.start(now);
    while (probe.snapshot().phase == dpf::ecu::Phase::Running &&
           probe.command() != dpf::elm::Command::EcuPartNumber) {
        check(probe.ready(now), "setup request due");
        const auto command = probe.command();
        const char* text = dpf::elm::command_text(command);
        check(text && std::strncmp(text, "AT", 2) == 0, "setup adapter-local only");
        probe.sent(); probe.receive(ok(), now); now += 250;
    }
}
void answer(dpf::ecu::Probe& probe, uint64_t& now, const dpf::elm::Reply& reply) {
    check(probe.ready(now), "query due"); probe.sent();
    check(!probe.ready(now), "one outstanding query");
    probe.receive(reply, now);
    check(!probe.ready(now + 249), "minimum request spacing"); now += 250;
}
}
int main() {
    using namespace dpf;
    auto reply = value(0xf187, "04L 906 027 Q");
    auto parsed = ecu::parse_can_reply(reply, 0xf187);
    check(parsed.kind == ecu::ReplyKind::Positive && parsed.length == 13, "multiframe identity");
    check(ecu::identifier_matches(parsed, "04L906027Q"), "spaces in actual part number");
    check(!ecu::identifier_matches(parsed, "04L906027R"), "different ECU rejected");
    auto wrong_sequence = reply;
    wrong_sequence.text[24] = '2'; // second line PCI 21 -> 22
    check(ecu::parse_can_reply(wrong_sequence, 0xf187).kind == ecu::ReplyKind::Invalid, "sequence mismatch");
    check(ecu::parse_can_reply(reply, 0xf191).kind == ecu::ReplyKind::Invalid, "wrong echoed DID");
    auto wrong_header = reply; wrong_header.text[2] = '9';
    check(ecu::parse_can_reply(wrong_header, 0xf187).kind == ecu::ReplyKind::Invalid, "wrong response CAN ID");
    auto truncated = reply; truncated.length = 20; truncated.text[20] = 0;
    check(ecu::parse_can_reply(truncated, 0xf187).kind == ecu::ReplyKind::Invalid, "incomplete multiframe rejected");
    check(ecu::parse_can_reply(frames({0x62,0x11,0x4f,0x09,0x60}), 0x114f).length == 2, "single frame payload");
    parsed = ecu::parse_can_reply(frames({0x7f,0x22,0x31}), 0x114f);
    check(parsed.kind == ecu::ReplyKind::Negative && parsed.nrc == 0x31, "UDS negative response retained");
    // Captured from the user's DFHA ECU TEST28.11.2026, unlike the generated
    // fixtures above: pending and final rejection arrived inside one ELM reply.
    parsed = ecu::parse_can_reply(wire("7E8037F2278\n7E8037F2231"), 0x114f);
    check(parsed.kind == ecu::ReplyKind::Negative && parsed.nrc == 0x31,
          "actual pending plus final NRC31 must not be malformed CAN");
    check(parsed.pending_count == 1, "actual response pending count retained");
    parsed = ecu::parse_can_reply(wire("7E8037F2278\n7E8037F2278\n7E80562114F0960"), 0x114f);
    check(parsed.kind == ecu::ReplyKind::Positive && parsed.length == 2 && parsed.pending_count == 2,
          "repeated pending then final positive");
    parsed = ecu::parse_can_reply(wire("7E8037F2278"), 0x114f);
    check(parsed.kind == ecu::ReplyKind::Pending && parsed.nrc == 0x78 && parsed.pending_count == 1,
          "pending alone is not a final reply");
    for (const char* invalid : {
        "7E80562114F0960\n7E8037F2231", "7E8037F2231\n7E80562114F0960",
        "7E8037F2278\n7E80562114E0960", "7E9037F2278\n7E80562114F0960",
        "7E8037F2378\n7E80562114F0960", "7E8037F2222\n7E80562114F0960"})
        check(ecu::parse_can_reply(wire(invalid), 0x114f).kind == ecu::ReplyKind::Invalid,
              "only same-service pending may precede exactly one final reply");
    const auto identity_reply = value(0xf187, "04L906027Q");
    auto multiple = std::string("7E8037F2278\n") + identity_reply.text;
    check(ecu::identifier_matches(ecu::parse_can_reply(wire(multiple.c_str()), 0xf187), "04L906027Q"),
          "pending before ISO-TP multi-frame identity");
    std::string maximum;
    for (unsigned i=0; i<20; ++i) maximum += "7E8037F2278\n";
    maximum += "7E80562114F0960";
    parsed = ecu::parse_can_reply(wire(maximum.c_str()), 0x114f);
    check(parsed.kind == ecu::ReplyKind::Positive && parsed.pending_count == 20,
          "bounded maximum-size pending chain");
    reply = value(0xf189, "9500"); reply.status = elm::ReplyStatus::Overflow;
    check(ecu::parse_can_reply(reply, 0xf189).kind == ecu::ReplyKind::Invalid, "framing failure never positive");
    reply = frames({0x62,0xf1,0x89,'9','5',0,'0'});
    check(!ecu::identifier_matches(ecu::parse_can_reply(reply, 0xf189), "9500"), "embedded NUL not removed");
    check(!ecu::allowed_wire(reinterpret_cast<const uint8_t*>("\r"), 1), "bare CR forbidden");
    for (const char* unsafe : {"1003\r", "3101FF00\r", "2E114F0000\r", "04\r", "22FFFF\r"})
        check(!ecu::allowed_wire(reinterpret_cast<const uint8_t*>(unsafe), std::strlen(unsafe)), "no arbitrary ECU commands");
    check(ecu::allowed_wire(reinterpret_cast<const uint8_t*>("22114F\r"), 7), "candidate read explicitly listed");
    check(ecu::allowed_wire(reinterpret_cast<const uint8_t*>("ATFCSM0\r"), 8), "automatic flow-control mode explicitly configured");
    check(!ecu::allowed_wire(reinterpret_cast<const uint8_t*>("ATSP6\r"), 6), "persistent protocol selection not in probe whitelist");
    check(ecu::allowed_wire(reinterpret_cast<const uint8_t*>("ATM0\r"), 5), "protocol memory disabled");

    ecu::Probe probe; uint64_t now = 100;
    check(!probe.ready(now), "probe inactive by default");
    setup(probe, now);
    check(probe.command() == elm::Command::EcuPartNumber, "identification first");
    answer(probe, now, value(0xf187, "04L906027R"));
    check(probe.snapshot().phase == ecu::Phase::Mismatch && !probe.ready(now), "mismatch stops run");
    check(probe.snapshot().record_count == 1 && !probe.snapshot().identity_matched, "mismatch report retained");

    setup(probe, now);
    answer(probe, now, value(0xf187, "04L906027Q"));
    check(probe.command() == elm::Command::EcuSoftwareVersion, "software version second");
    answer(probe, now, value(0xf189, "9500"));
    check(!probe.snapshot().identity_matched, "hardware still required");
    answer(probe, now, value(0xf191, "04L907309P"));
    check(probe.snapshot().identity_matched && probe.command() == elm::Command::DpfSootCalculated, "all IDs gate candidate queries");
    for (uint16_t did : {0x114f,0x114e,0x11b2,0x10f9,0x14f5,0x1156,0x2609,0x1abe,0x1aba,0x1ad4,0x1ad3,0x1ac3,0x1abd,0x163c,0x163b,0x167d,0x16a9}) {
        check(ecu::command_did(probe.command()) == did, "bounded candidate list order");
        answer(probe, now, wire("7E8037F2278\n7E8037F2231"));
    }
    check(probe.snapshot().phase == ecu::Phase::Complete && probe.snapshot().record_count == 3 + ecu::kManualDpfCandidates, "negative responses complete raw capture");
    check(probe.snapshot().dpf_positive_replies == 0 && probe.snapshot().dpf_negative_replies == ecu::kManualDpfCandidates,
          "successful ECU identity does not imply accessible DPF values");
    check(std::strstr(probe.snapshot().message, "0/17") && std::strstr(probe.snapshot().message, "NRC 31"),
          "capture summary explains DPF rejections");
    check(!probe.ready(now + 100000), "completed probe never repeats");
    const auto count = probe.snapshot().record_count;
    probe.cancel("Later connection failed");
    check(probe.snapshot().phase == ecu::Phase::Complete && probe.snapshot().record_count == count, "later disconnect preserves completed run");
    probe.start(now); probe.sent(); probe.receive(value(0xf187, "wrong setup reply"), now);
    check(probe.snapshot().phase == ecu::Phase::Error && !probe.ready(now), "init requires exact OK");
    probe.start(now);
    while (probe.command() != elm::Command::CanFlowControlAuto) {
        answer(probe, now, ok());
        check(ecu::command_did(probe.command()) == 0, "flow-control setup precedes every ECU query");
    }
    auto rejected = ok(); rejected.status = elm::ReplyStatus::Rejected;
    std::strcpy(rejected.text, "?"); rejected.length = 1;
    answer(probe, now, rejected);
    check(probe.snapshot().phase == ecu::Phase::Error && probe.snapshot().record_count == 1 &&
          probe.snapshot().records[0].command == elm::Command::CanFlowControlAuto,
          "rejected automatic FC aborts without an ECU query");
    probe.start(now); probe.cancel("Disconnected");
    check(probe.snapshot().phase == ecu::Phase::Cancelled && !probe.ready(now), "cancellation requires manual restart");
    setup(probe, now);
    answer(probe, now, value(0xf187, "04L906027Q"));
    answer(probe, now, value(0xf189, "9500"));
    answer(probe, now, value(0xf191, "04L907309P"));
    answer(probe, now, wire("7E8037F2278"));
    check(probe.snapshot().phase == ecu::Phase::Error && !probe.ready(now+10000),
          "no next request while a final UDS reply is missing");
    setup(probe, now);
    answer(probe, now, value(0xf187, "04L906027Q"));
    answer(probe, now, value(0xf189, "9500"));
    answer(probe, now, value(0xf191, "04L907309P"));
    auto absent = wire("NO DATA"); absent.status = elm::ReplyStatus::NoData;
    answer(probe, now, wire("7E8037F2278\n7E8037F2231"));
    answer(probe, now, frames({0x62,0x11,0x4e,0,1}));
    answer(probe, now, absent);
    answer(probe, now, frames({0x7f,0x22,0x22}));
    answer(probe, now, frames({0x62,0x14,0xf5,0,10}));
    answer(probe, now, absent);
    answer(probe, now, frames({0x62,0x26,0x09,0x09,0x60}));
    answer(probe, now, frames({0x62,0x1a,0xbe,0xff,0x38}));
    answer(probe, now, frames({0x62,0x1a,0xba,0x04,0xd2}));
    answer(probe, now, absent);
    answer(probe, now, absent);
    for (unsigned extra = 0; extra < 6; ++extra) answer(probe, now, absent);
    check(probe.snapshot().phase == ecu::Phase::Complete && probe.snapshot().dpf_positive_replies == 5 &&
          probe.snapshot().dpf_negative_replies == 2 && probe.snapshot().dpf_no_data == 10,
          "mixed capture counts replies, final rejections and missing data independently");
    probe.start(now, true);
    while (probe.command() != elm::Command::EcuPartNumber) answer(probe, now, ok());
    answer(probe, now, value(0xf187, "04L906027Q"));
    answer(probe, now, value(0xf189, "9500"));
    answer(probe, now, value(0xf191, "04L907309P"));
    for (uint16_t did : {0x2609,0x1abe,0x11b2,0x10f9,0x14f5,0x1aba}) {
        check(ecu::command_did(probe.command()) == did, "automatic preflight uses captured MQB soot and distance addresses");
        answer(probe, now, absent);
    }
    check(probe.snapshot().phase == ecu::Phase::Complete && probe.snapshot().record_count == 9 &&
          std::strstr(probe.snapshot().message, "0/6"), "automatic profile uses6reads; manual retains9 for comparison");
    std::printf("ECU probe: %u checks passed (host fixtures include captured pending/NRC31; DPF validation pending)\n", checks);
}
