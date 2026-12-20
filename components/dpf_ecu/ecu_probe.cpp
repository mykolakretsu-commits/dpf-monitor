#include "dpf/ecu_probe.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace dpf::ecu {
namespace {
using C = elm::Command;
constexpr C steps[] = {
    C::EchoOff, C::LinefeedsOff, C::SpacesOff, C::HeadersOn, C::DlcOff,
    C::MemoryOff, C::Can11Bit500k, C::CanAutoFormat, C::CanFlowControl, C::CanFlowControlAuto,
    C::CanExtendedAddressOff, C::EngineHeader, C::EngineReplyFilter,
    C::EcuPartNumber, C::EcuSoftwareVersion, C::EcuHardwareNumber,
    C::DpfSootCalculated, C::DpfSootMeasured, C::DpfInletTemperature,
    C::DpfOutletTemperature, C::DpfPressure, C::DpfDistance,
    // OBDb Volkswagen-Passat MQB candidates: raw capture only, manual test only.
    C::DpfMqbSootCalculated, C::DpfMqbSootMeasured, C::DpfMqbDistance,
    C::DpfRegenStatusRaw, C::DpfRegenLevelRaw,
    C::DpfMqbTime, C::DpfMqbOilAsh, C::DpfPostInjection1, C::DpfPostInjection2, C::DpfPostInjection3, C::EngineOdometer
};
constexpr size_t step_count = sizeof(steps) / sizeof(steps[0]);
constexpr size_t step_limit(bool automatic) {
    return automatic ? step_count - (kManualDpfCandidates - kAutoDpfCandidates) : step_count;
}
int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}
const char* expected_identity(C c) {
    // Transcribed from the user's OBDeleven screenshot27.11.2026.
    switch (c) {
    case C::EcuPartNumber: return "04L906027Q";
    case C::EcuSoftwareVersion: return "9500";
    case C::EcuHardwareNumber: return "04L907309P";
    default: return nullptr;
    }
}
}

ParsedReply parse_can_reply(const elm::Reply& reply, uint16_t did) {
    if (reply.status != elm::ReplyStatus::Success || reply.length == 0 ||
        reply.length > elm::kMaxReplyBytes || reply.text[reply.length] != 0) return {};
    std::array<uint8_t, 64> payload{};
    size_t used = 0, total = 0, cursor = 0;
    uint8_t sequence = 1;
    uint8_t pending_count = 0;
    bool started = false, complete = false;
    while (cursor < reply.length) {
        char line[20]{}; size_t count = 0;
        while (cursor < reply.length && reply.text[cursor] != '\r' && reply.text[cursor] != '\n') {
            const char c = reply.text[cursor++];
            if (c == ' ' || c == '\t') continue;
            if (count >= sizeof(line) - 1 || hex(c) < 0) return {};
            line[count++] = c;
        }
        while (cursor < reply.length && (reply.text[cursor] == '\r' || reply.text[cursor] == '\n')) ++cursor;
        if (!count) continue;
        if (complete) {
            // ELM may return several complete UDS messages before its prompt.
            // Only NRC78 for the same outstanding service is intermediate.
            if (total != 3 || payload[0] != 0x7f || payload[1] != 0x22 || payload[2] != 0x78) return {};
            ++pending_count;
            payload = {}; used = total = 0; sequence = 1;
            started = complete = false;
        }
        if (count < 7 || (count - 3) % 2 != 0 ||
            ((hex(line[0]) << 8) | (hex(line[1]) << 4) | hex(line[2])) != 0x7e8) return {};
        uint8_t frame[8]{}; const size_t size = (count - 3) / 2;
        for (size_t i = 0; i < size; ++i)
            frame[i] = static_cast<uint8_t>((hex(line[3 + i * 2]) << 4) | hex(line[4 + i * 2]));
        size_t offset;
        if (!started) {
            started = true;
            if ((frame[0] >> 4) == 0) {
                total = frame[0] & 15; offset = 1;
                if (total == 0 || total > 7 || size < total + 1) return {};
            } else if ((frame[0] >> 4) == 1) {
                total = ((frame[0] & 15) << 8) | frame[1]; offset = 2;
                if (total <= 7 || total > payload.size() || size != 8) return {};
            } else return {};
        } else {
            if ((frame[0] >> 4) != 2 || (frame[0] & 15) != sequence) return {};
            sequence = (sequence + 1) & 15; offset = 1;
            if (size < std::min<size_t>(7, total - used) + 1) return {};
        }
        for (size_t i = offset; i < size && used < total; ++i) payload[used++] = frame[i];
        complete = used == total;
    }
    if (!complete || total < 3) return {};
    ParsedReply result;
    result.pending_count = pending_count;
    if (total == 3 && payload[0] == 0x7f && payload[1] == 0x22) {
        result.nrc = payload[2];
        result.kind = result.nrc == 0x78 ? ReplyKind::Pending : ReplyKind::Negative;
        if (result.kind == ReplyKind::Pending) ++result.pending_count;
        return result;
    }
    if (total <= 3 || payload[0] != 0x62 || payload[1] != (did >> 8) || payload[2] != (did & 255)) return {};
    result.kind = ReplyKind::Positive; result.length = total - 3;
    std::copy_n(payload.begin() + 3, result.length, result.bytes.begin());
    return result;
}

bool identifier_matches(const ParsedReply& reply, const char* expected) {
    if (reply.kind != ReplyKind::Positive || !expected || !*expected || reply.length > reply.bytes.size()) return false;
    size_t end = reply.length;
    while (end && (reply.bytes[end - 1] == 0 || reply.bytes[end - 1] == ' ')) --end;
    size_t matched = 0;
    for (size_t i = 0; i < end; ++i) {
        uint8_t c = reply.bytes[i];
        if (c == ' ') continue;
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')) ||
            expected[matched] == 0 || c != static_cast<uint8_t>(expected[matched++])) return false;
    }
    return expected[matched] == 0;
}

bool allowed_wire(const uint8_t* bytes, size_t length) {
    if (!bytes || length < 2 || bytes[length - 1] != '\r') return false;
    for (auto c : steps) {
        const char* text = elm::command_text(c);
        if (std::strlen(text) + 1 == length && std::memcmp(text, bytes, length - 1) == 0) return true;
    }
    return false;
}
uint16_t command_did(C c) {
    switch (c) {
    case C::EcuPartNumber: return 0xf187;
    case C::EcuSoftwareVersion: return 0xf189;
    case C::EcuHardwareNumber: return 0xf191;
    // Source-backed candidates, not validated decoding for this ECU.
    case C::DpfSootCalculated: return 0x114f;
    case C::DpfSootMeasured: return 0x114e;
    case C::DpfInletTemperature: return 0x11b2;
    case C::DpfOutletTemperature: return 0x10f9;
    case C::DpfPressure: return 0x14f5;
    case C::DpfDistance: return 0x1156;
    case C::DpfMqbSootCalculated: return 0x2609;
    case C::DpfMqbSootMeasured: return 0x1abe;
    case C::DpfMqbDistance: return 0x1aba;
    case C::DpfRegenStatusRaw: return 0x1ad4;
    case C::DpfRegenLevelRaw: return 0x1ad3;
    case C::DpfMqbTime: return 0x1ac3;
    case C::DpfMqbOilAsh: return 0x1abd;
    case C::DpfPostInjection1: return 0x163c;
    case C::DpfPostInjection2: return 0x163b;
    case C::DpfPostInjection3: return 0x167d;
    case C::EngineOdometer: return 0x16a9;
    default: return 0;
    }
}
void Probe::finish(Phase phase, const char* message) {
    snapshot_.phase = phase; awaiting_ = false;
    std::snprintf(snapshot_.message, sizeof(snapshot_.message), "%s", message);
    ++snapshot_.revision;
}
bool identity_confirmed(const Snapshot& state) {
    if (state.phase != Phase::Complete || !state.identity_matched || state.record_count < 3 ||
        state.record_count > state.records.size()) return false;
    constexpr C ids[] = {C::EcuPartNumber, C::EcuSoftwareVersion, C::EcuHardwareNumber};
    for (size_t i = 0; i < 3; ++i) {
        const auto& record = state.records[i];
        if (record.command != ids[i] || record.status != elm::ReplyStatus::Success ||
            !std::memchr(record.raw, 0, sizeof(record.raw))) return false;
        elm::Reply reply; reply.status = record.status; reply.length = std::strlen(record.raw);
        std::memcpy(reply.text, record.raw, reply.length + 1);
        if (!identifier_matches(parse_can_reply(reply, command_did(ids[i])), expected_identity(ids[i]))) return false;
    }
    return true;
}
void Probe::start(uint64_t now, bool automatic) {
    const auto revision = snapshot_.revision + 1;
    snapshot_ = {}; snapshot_.revision = revision;
    snapshot_.automatic = automatic;
    next_ms_ = now; finish(Phase::Running, "Configuring candidate CAN link; no DPF decoding");
}
bool Probe::ready(uint64_t now) const {
    return snapshot_.phase == Phase::Running && !awaiting_ && now >= next_ms_;
}
C Probe::command() const {
    if (snapshot_.phase != Phase::Running || snapshot_.step >= step_limit(snapshot_.automatic))
        return static_cast<C>(255);
    const C selected = steps[snapshot_.step];
    // These replacements returned positive two-byte payloads on the matching
    // ECU in manual0.8.2. Manual mode retains both lists for raw comparison.
    if (snapshot_.automatic) {
        if (selected == C::DpfSootCalculated) return C::DpfMqbSootCalculated;
        if (selected == C::DpfSootMeasured) return C::DpfMqbSootMeasured;
        if (selected == C::DpfDistance) return C::DpfMqbDistance;
    }
    return selected;
}
void Probe::sent() { if (snapshot_.phase == Phase::Running) awaiting_ = true; }
void Probe::receive(const elm::Reply& reply, uint64_t now) {
    if (snapshot_.phase != Phase::Running || !awaiting_) return;
    const C c = command(); const uint16_t did = command_did(c);
    const bool setup_ok = reply.status == elm::ReplyStatus::Success && reply.length == 2 &&
        reply.text[0] == 'O' && reply.text[1] == 'K' && reply.text[2] == 0;
    if (did || !setup_ok) {
        if (snapshot_.record_count == snapshot_.records.size()) { finish(Phase::Error, "ECU report full"); return; }
        auto& record = snapshot_.records[snapshot_.record_count++];
        record.command = c; record.status = reply.status; record.timestamp_ms = now;
        const size_t length = std::min(reply.length, elm::kMaxReplyBytes);
        std::memcpy(record.raw, reply.text, length); record.raw[length] = 0;
    }
    if (!did && !setup_ok) { finish(Phase::Error, "ELM setup rejected; ECU reads stopped"); return; }
    const auto parsed = did ? parse_can_reply(reply, did) : ParsedReply{};
    if (did && parsed.kind == ReplyKind::Pending) {
        finish(Phase::Error, "ECU pending (78) without final reply; capture stopped"); return;
    }
    if (const char* expected = expected_identity(c)) {
        if (!identifier_matches(parsed, expected)) {
            finish(Phase::Mismatch, "ECU ID not confirmed; no DPF queries sent"); return;
        }
        if (c == C::EcuHardwareNumber) snapshot_.identity_matched = true;
    } else if (did && reply.status != elm::ReplyStatus::NoData &&
               (reply.status != elm::ReplyStatus::Success || parsed.kind == ReplyKind::Invalid)) {
        finish(Phase::Error, "Invalid ECU response; raw bytes saved"); return;
    } else if (did) {
        if (reply.status == elm::ReplyStatus::NoData) ++snapshot_.dpf_no_data;
        else if (parsed.kind == ReplyKind::Positive) ++snapshot_.dpf_positive_replies;
        else if (parsed.kind == ReplyKind::Negative) ++snapshot_.dpf_negative_replies;
    }
    awaiting_ = false; next_ms_ = now + 250; ++snapshot_.step; ++snapshot_.revision;
    if (snapshot_.step == step_limit(snapshot_.automatic)) {
        char summary[96];
        const Record* rejected = nullptr;
        ParsedReply rejection;
        for (size_t i=3; i<snapshot_.record_count; ++i) {
            const auto& record = snapshot_.records[i];
            elm::Reply raw; raw.status = record.status; raw.length = std::strlen(record.raw);
            std::memcpy(raw.text, record.raw, raw.length+1);
            const auto result = parse_can_reply(raw, command_did(record.command));
            if (result.kind == ReplyKind::Negative) { rejected = &record; rejection = result; break; }
        }
        const unsigned candidates = snapshot_.automatic ? kAutoDpfCandidates : kManualDpfCandidates;
        if (rejected) std::snprintf(summary, sizeof(summary), "ECU OK / DPF %u/%u replies / %04X NRC %02X",
            snapshot_.dpf_positive_replies, candidates, command_did(rejected->command), rejection.nrc);
        else std::snprintf(summary, sizeof(summary), "ECU OK / DPF %u/%u raw replies / %u NO DATA",
            snapshot_.dpf_positive_replies, candidates, snapshot_.dpf_no_data);
        finish(Phase::Complete, summary);
    }
    else std::snprintf(snapshot_.message, sizeof(snapshot_.message), "ECU read-only capture %u/%u",
        static_cast<unsigned>(snapshot_.step), static_cast<unsigned>(step_limit(snapshot_.automatic)));
}
void Probe::cancel(const char* message) {
    if (snapshot_.phase == Phase::Running) finish(Phase::Cancelled, message);
}
}
