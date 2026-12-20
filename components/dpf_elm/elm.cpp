#include "dpf/elm.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

// Framing/commands: Elm Electronics ELM327DSJ, pp8–9,17–18,20,24,29.
// Error text: pp87–89. These describe the original IC, not a verified Vgate.
// https://www.elmelectronics.com/wp-content/uploads/2016/07/ELM327DS.pdf
namespace dpf {
namespace elm {
namespace {
bool padding(char byte) { return byte == ' ' || byte == '\t'; }

char upper(char byte) {
    return byte >= 'a' && byte <= 'z' ? static_cast<char>(byte - 'a' + 'A') : byte;
}

bool is_echo(const char* line, size_t length, const char* command) {
    size_t matched = 0;
    for (size_t i = 0; i < length; ++i) {
        if (padding(line[i])) continue;
        if (command[matched] == '\0' || upper(line[i]) != command[matched]) return false;
        ++matched;
    }
    return command[matched] == '\0';
}

bool suffix(const char* text, size_t length, const char* ending) {
    const size_t ending_length = std::strlen(ending);
    return length >= ending_length &&
        std::memcmp(text + length - ending_length, ending, ending_length) == 0;
}

ReplyStatus line_status(const char* line, size_t length) {
    if (std::strcmp(line, "?") == 0) return ReplyStatus::Rejected;
    if (std::strcmp(line, "NO DATA") == 0) return ReplyStatus::NoData;
    if (std::strcmp(line, "STOPPED") == 0) return ReplyStatus::Stopped;
    constexpr const char* errors[] = {
        "BUFFER FULL", "BUS BUSY", "BUS ERROR", "CAN ERROR", "DATA ERROR",
        "RX ERROR", "UNABLE TO CONNECT", "FB ERROR", "LV RESET",
        "ACT ALERT", "!ACT ALERT", "LP ALERT", "!LP ALERT", "ERROR"
    };
    for (const char* error : errors) {
        if (std::strcmp(line, error) == 0) return ReplyStatus::AdapterError;
    }
    // The datasheet also permits error text appended to a received line.
    if (suffix(line, length, "<DATA ERROR") || suffix(line, length, "<RX ERROR") ||
        (length >= 9 && std::memcmp(line, "BUS INIT:", 9) == 0 && suffix(line, length, "ERROR")) ||
        (length == 5 && std::memcmp(line, "ERR", 3) == 0)) {
        return ReplyStatus::AdapterError;
    }
    return ReplyStatus::Success;
}
} // namespace

const char* command_text(Command command) {
    switch (command) {
    case Command::Identify: return "ATI";
    case Command::EchoOff: return "ATE0";
    case Command::LinefeedsOff: return "ATL0";
    case Command::SpacesOff: return "ATS0";
    case Command::Voltage: return "ATRV";
    case Command::HeadersOn: return "ATH1";
    case Command::DlcOff: return "ATD0";
    case Command::Can11Bit500k: return "ATTP6";
    case Command::MemoryOff: return "ATM0";
    case Command::CanFlowControlAuto: return "ATFCSM0";
    case Command::CanAutoFormat: return "ATCAF1";
    case Command::CanFlowControl: return "ATCFC1";
    case Command::CanExtendedAddressOff: return "ATCEA";
    case Command::EngineHeader: return "ATSH7E0";
    case Command::EngineReplyFilter: return "ATCRA7E8";
    case Command::EcuPartNumber: return "22F187";
    case Command::EcuSoftwareVersion: return "22F189";
    case Command::EcuHardwareNumber: return "22F191";
    case Command::DpfSootCalculated: return "22114F";
    case Command::DpfSootMeasured: return "22114E";
    case Command::DpfInletTemperature: return "2211B2";
    case Command::DpfOutletTemperature: return "2210F9";
    case Command::DpfPressure: return "2214F5";
    case Command::DpfDistance: return "221156";
    case Command::DpfMqbSootCalculated: return "222609";
    case Command::DpfMqbSootMeasured: return "221ABE";
    case Command::DpfMqbDistance: return "221ABA";
    case Command::DpfRegenStatusRaw: return "221AD4";
    case Command::DpfRegenLevelRaw: return "221AD3";
    case Command::DpfMqbTime: return "221AC3";
    case Command::DpfMqbOilAsh: return "221ABD";
    case Command::DpfPostInjection1: return "22163C";
    case Command::DpfPostInjection2: return "22163B";
    case Command::DpfPostInjection3: return "22167D";
    case Command::EngineOdometer: return "2216A9";
    }
    return nullptr;
}

void FrameParser::reset() {
    size_ = 0;
    active_ = ready_ = overflow_ = malformed_ = false;
    raw_[0] = '\0';
    reply_ = {};
}

bool FrameParser::begin(Command command) {
    reset();
    if (!command_text(command)) return false;
    command_ = command;
    active_ = true;
    return true;
}

bool FrameParser::feed(uint8_t byte) {
    if (!active_ || ready_) return false;
    if (byte == '>') {
        complete();
        ready_ = true;
        return true;
    }
    if (overflow_ || malformed_) return false;
    if ((byte < 0x20 && byte != '\r' && byte != '\n' && byte != '\t') || byte > 0x7e) {
        malformed_ = true;
    } else if (size_ == kMaxReplyBytes) {
        overflow_ = true;
    } else {
        raw_[size_++] = static_cast<char>(byte);
    }
    return false;
}

bool FrameParser::ready() const { return ready_; }
const Reply& FrameParser::reply() const { return reply_; }

void FrameParser::complete() {
    reply_ = {};
    if (overflow_ || malformed_) {
        reply_.status = overflow_ ? ReplyStatus::Overflow : ReplyStatus::Malformed;
        return;
    }
    raw_[size_] = '\0';
    size_t cursor = 0;
    bool first_line = true;
    while (cursor < size_) {
        size_t end = cursor;
        while (end < size_ && raw_[end] != '\r' && raw_[end] != '\n') ++end;
        size_t next = end;
        while (next < size_ && (raw_[next] == '\r' || raw_[next] == '\n')) ++next;
        while (cursor < end && padding(raw_[cursor])) ++cursor;
        while (end > cursor && padding(raw_[end - 1])) --end;
        const size_t length = end - cursor;
        raw_[end] = '\0';
        if (length != 0) {
            const bool echo = first_line && is_echo(raw_ + cursor, length, command_text(command_));
            first_line = false;
            if (!echo) {
                const size_t separator = reply_.length != 0 ? 1 : 0;
                if (length + separator > kMaxReplyBytes - reply_.length) {
                    reply_ = {};
                    reply_.status = ReplyStatus::Overflow;
                    return;
                }
                if (separator != 0) reply_.text[reply_.length++] = '\n';
                std::memcpy(reply_.text + reply_.length, raw_ + cursor, length);
                reply_.length += length;
                reply_.text[reply_.length] = '\0';
                const ReplyStatus status = line_status(raw_ + cursor, length);
                if (reply_.status == ReplyStatus::Empty || reply_.status == ReplyStatus::Success) {
                    reply_.status = status;
                }
            }
        }
        cursor = next;
    }
}
Session::Session(Transport& transport) : transport_(transport) {}

void Session::on_connected(uint32_t epoch) {
    epoch_ = epoch;
    connected_ = true;
    synchronized_ = pending_ = has_reply_ = false;
    tx_size_ = tx_offset_ = 0;
    parser_.reset();
    reply_ = {};
}

void Session::on_disconnected(uint32_t epoch) {
    if (!connected_ || epoch != epoch_) return;
    if (pending_) {
        fail(ReplyStatus::Disconnected, false);
    } else {
        connected_ = synchronized_ = false;
        parser_.reset();
        tx_size_ = tx_offset_ = 0;
    }
}

StartResult Session::start(Command command, uint64_t now_ms, uint32_t timeout_ms) {
    if (!connected_) return StartResult::NotConnected;
    if (pending_ || has_reply_) return StartResult::Busy;
    if (!synchronized_) return StartResult::NotReady;
    const char* text = command_text(command);
    if (!text) return StartResult::InvalidCommand;
    if (timeout_ms == 0) return StartResult::InvalidTimeout;
    const size_t length = std::strlen(text);
    if (length + 2 > sizeof(tx_)) return StartResult::InvalidCommand;
    std::memcpy(tx_, text, length);
    tx_[length] = '\r';
    tx_[length + 1] = '\0';
    tx_size_ = length + 1;
    tx_offset_ = 0;
    started_ms_ = now_ms;
    timeout_ms_ = timeout_ms;
    pending_ = true;
    synchronized_ = false;
    parser_.begin(command);
    return StartResult::Started;
}

void Session::fail(ReplyStatus status, bool close_transport) {
    connected_ = synchronized_ = pending_ = false;
    tx_size_ = tx_offset_ = 0;
    parser_.reset();
    reply_ = {};
    reply_.status = status;
    has_reply_ = true;
    if (close_transport) transport_.close();
}

void Session::pump(uint64_t now_ms) {
    if (!pending_) return;
    if (now_ms - started_ms_ >= timeout_ms_) {
        fail(ReplyStatus::Timeout, true);
        return;
    }
    if (tx_offset_ == tx_size_) return;
    const size_t remaining = tx_size_ - tx_offset_;
    const WriteResult result = transport_.write(
        reinterpret_cast<const uint8_t*>(tx_ + tx_offset_), remaining);
    if (result.state == WriteState::Accepted && result.accepted > 0 && result.accepted <= remaining) {
        tx_offset_ += result.accepted;
    } else if (result.state == WriteState::WouldBlock && result.accepted == 0) {
        return;
    } else {
        const bool disconnected = result.state == WriteState::Disconnected && result.accepted == 0;
        fail(disconnected ? ReplyStatus::Disconnected : ReplyStatus::TransportError, true);
    }
}

void Session::receive(uint32_t epoch, uint64_t now_ms, const uint8_t* bytes, size_t length) {
    if (!connected_ || epoch != epoch_) return;
    if (pending_ && now_ms - started_ms_ >= timeout_ms_) {
        fail(ReplyStatus::Timeout, true);
        return;
    }
    if (!bytes && length != 0) {
        fail(ReplyStatus::TransportError, true);
        return;
    }
    for (size_t i = 0; i < length; ++i) {
        const uint8_t byte = bytes[i];
        if (!pending_) {
            if (byte == '>') synchronized_ = true;
            else if (byte != '\r' && byte != '\n' && byte != ' ' && byte != '\t') synchronized_ = false;
        } else if (byte == '>' && tx_offset_ < tx_size_) {
            // Adapter became ready before our command terminator was accepted.
            // Its input state is ambiguous; never send a potentially new suffix.
            fail(ReplyStatus::TransportError, true);
            return;
        } else if (parser_.feed(byte)) {
            reply_ = parser_.reply();
            parser_.reset();
            pending_ = false;
            has_reply_ = synchronized_ = true;
            tx_size_ = tx_offset_ = 0;
        }
    }
}

bool Session::take_reply(Reply& reply) {
    if (!has_reply_) return false;
    reply = reply_;
    reply_ = {};
    has_reply_ = false;
    return true;
}

bool Session::connected() const { return connected_; }
bool Session::pending() const { return pending_; }

ReconnectBackoff::ReconnectBackoff(BackoffConfig config) : config_(config) {
    config_.maximum_ms = std::max(uint32_t{1}, std::min(config_.maximum_ms, kMaxBackoffMs));
    config_.initial_ms = std::max(uint32_t{1}, std::min(config_.initial_ms, config_.maximum_ms));
    config_.maximum_attempts = std::min(config_.maximum_attempts, kMaxReconnectAttempts);
}

bool ReconnectBackoff::schedule(uint64_t now_ms) {
    if (waiting_ || attempts_ >= config_.maximum_attempts) return false;
    delay_ms_ = attempts_ == 0 ? config_.initial_ms : std::min(delay_ms_ * 2, config_.maximum_ms);
    ++attempts_;
    scheduled_ms_ = now_ms;
    waiting_ = true;
    return true;
}

bool ReconnectBackoff::take_attempt(uint64_t now_ms) {
    if (!waiting_ || now_ms - scheduled_ms_ < delay_ms_) return false;
    waiting_ = false;
    return true;
}

void ReconnectBackoff::reset() {
    scheduled_ms_ = 0;
    delay_ms_ = 0;
    attempts_ = 0;
    waiting_ = false;
}

bool ReconnectBackoff::exhausted() const { return !waiting_ && attempts_ >= config_.maximum_attempts; }
uint32_t ReconnectBackoff::delay_ms() const { return delay_ms_; }
uint8_t ReconnectBackoff::attempts() const { return attempts_; }
} // namespace elm

namespace {
// Fixed storage and explicitly injected ASCII fixtures. This simulated transport
// owns no radio, SDK or vehicle-bus object and cannot reach a real adapter.
class OfflineFakeTransport final : public elm::Transport {
public:
    elm::WriteResult write(const uint8_t* bytes, size_t length) override {
        if (blocked) return {elm::WriteState::WouldBlock, 0};
        const size_t accepted = std::min(length, size_t{2});
        if (accepted > sizeof(wire) - 1 - size) return {elm::WriteState::Error, 0};
        std::memcpy(wire + size, bytes, accepted);
        size += accepted;
        wire[size] = '\0';
        return {elm::WriteState::Accepted, accepted};
    }
    void close() override { ++closes; }
    void inject(elm::Session& session, uint32_t epoch, uint64_t now, const char* text) {
        session.receive(epoch, now, reinterpret_cast<const uint8_t*>(text), std::strlen(text));
    }
    char wire[24]{};
    size_t size = 0;
    unsigned closes = 0;
    bool blocked = false;
};
} // namespace

OfflineReport run_offline_checks() {
    using namespace elm;
    OfflineReport report;
    const char* first_failure = nullptr;
    const auto check = [&report, &first_failure](bool passed, const char* name) {
        ++report.checks;
        if (!passed) {
            ++report.failures;
            if (!first_failure) first_failure = name;
        }
    };
    const auto feed = [](FrameParser& parser, const char* text) {
        for (size_t i = 0; text[i] != '\0'; ++i) parser.feed(static_cast<uint8_t>(text[i]));
    };

    FrameParser parser;
    check(parser.begin(Command::Voltage), "begin");
    feed(parser, "a t r v\r\n12.");
    check(!parser.ready(), "fragment waits");
    feed(parser, "6V\r\n>");
    check(parser.ready() && parser.reply().status == ReplyStatus::Success &&
          std::strcmp(parser.reply().text, "12.6V") == 0, "echo/CRLF/fragments");
    struct ErrorFixture { const char* bytes; ReplyStatus status; };
    constexpr ErrorFixture errors[] = {
        {"?\r>", ReplyStatus::Rejected}, {"NO DATA\r>", ReplyStatus::NoData},
        {"STOPPED\r>", ReplyStatus::Stopped}, {"CAN ERROR\r>", ReplyStatus::AdapterError},
        {"BUFFER FULL\r>", ReplyStatus::AdapterError}, {"LV RESET\r>", ReplyStatus::AdapterError}
    };
    for (const auto& error : errors) {
        parser.begin(Command::Identify);
        feed(parser, error.bytes);
        check(parser.ready() && parser.reply().status == error.status, "error classification");
    }
    parser.begin(Command::Identify);
    for (size_t i = 0; i < kMaxReplyBytes + 1; ++i) parser.feed('X');
    feed(parser, "OK\r");
    check(!parser.ready(), "overflow waits");
    parser.feed('>');
    check(parser.reply().status == ReplyStatus::Overflow && parser.reply().length == 0, "overflow discards");
    parser.begin(Command::EchoOff);
    feed(parser, "OK\r>");
    check(parser.reply().status == ReplyStatus::Success, "parser recovery");

    OfflineFakeTransport fake;
    Session session(fake);
    session.on_connected(1);
    check(session.start(Command::Identify, 0, 50) == StartResult::NotReady, "fresh prompt required");
    fake.inject(session, 1, 0, "SIMULATED ADAPTER\r>");
    check(session.start(Command::Identify, 0, 50) == StartResult::Started, "session start");
    check(session.start(Command::Voltage, 0, 50) == StartResult::Busy, "single outstanding");
    session.pump(0);
    fake.inject(session, 1, 0, "AT");
    session.pump(1);
    check(std::strcmp(fake.wire, "ATI\r") == 0, "partial write resumes");
    fake.inject(session, 1, 1, "I\rSIMULATED ID\r>");
    Reply reply;
    check(session.take_reply(reply) && reply.status == ReplyStatus::Success &&
          std::strcmp(reply.text, "SIMULATED ID") == 0, "session fragments");
    session.start(Command::Identify, 2, 5);
    session.pump(2);
    session.pump(3);
    fake.inject(session, 1, 3, "ATI\rOLD PARTIAL");
    session.pump(7);
    check(session.take_reply(reply) && reply.status == ReplyStatus::Timeout && fake.closes == 1,
          "timeout closes");
    fake.inject(session, 1, 7, "\r>");
    check(!session.connected(), "late prompt ignored");
    ReconnectBackoff backoff({2, 3, 2});
    check(backoff.schedule(7) && backoff.delay_ms() == 2, "retry scheduled");
    check(!backoff.take_attempt(8) && backoff.take_attempt(9), "retry delay");
    check(backoff.schedule(9) && backoff.delay_ms() == 3 && backoff.take_attempt(12), "retry capped");
    check(backoff.exhausted() && !backoff.schedule(12), "retry exhausted");
    session.on_connected(2);
    fake.inject(session, 1, 12, "STALE\r>");
    check(session.start(Command::EchoOff, 12, 10) == StartResult::NotReady, "old epoch ignored");
    fake.inject(session, 2, 12, ">");
    session.start(Command::EchoOff, 12, 10);
    session.pump(12);
    session.pump(13);
    session.pump(14);
    fake.inject(session, 2, 14, "ATE0\rOK\r>");
    check(session.take_reply(reply) && std::strcmp(reply.text, "OK") == 0, "fresh parser after reconnect");
    backoff.reset();
    check(backoff.attempts() == 0 && backoff.schedule(14) && backoff.delay_ms() == 2, "retry reset");
    session.start(Command::Voltage, 15, 10);
    session.on_disconnected(1);
    check(session.connected() && session.pending(), "old disconnect ignored");
    session.on_disconnected(2);
    check(session.take_reply(reply) && reply.status == ReplyStatus::Disconnected, "disconnect result");
    session.on_connected(3);
    fake.inject(session, 3, 20, ">");
    check(session.start(static_cast<Command>(255), 20, 10) == StartResult::InvalidCommand,
          "invalid request rejected");
    fake.blocked = true;
    session.start(Command::Voltage, 20, 10);
    session.pump(20);
    session.pump(30);
    check(session.take_reply(reply) && reply.status == ReplyStatus::Timeout, "write-stall timeout");
    session.on_connected(4);
    fake.inject(session, 4, 31, ">");
    fake.blocked = false;
    session.start(Command::Identify, 31, 10);
    session.pump(31);
    fake.inject(session, 4, 32, ">");
    check(session.take_reply(reply) && reply.status == ReplyStatus::TransportError && !session.connected(),
          "premature prompt closes");

    report.passed = report.failures == 0;
    if (report.passed) {
        std::snprintf(report.summary, sizeof(report.summary),
                      "SIMULATED: %u/%u passed; framing, errors, timeout, reconnect. No BLE/CAN.",
                      static_cast<unsigned>(report.checks), static_cast<unsigned>(report.checks));
    } else {
        std::snprintf(report.summary, sizeof(report.summary), "SIMULATED: %u/%u failed; %s. No BLE/CAN.",
                      static_cast<unsigned>(report.failures), static_cast<unsigned>(report.checks), first_failure);
    }
    return report;
}
} // namespace dpf
