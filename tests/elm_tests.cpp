#include "dpf/elm.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace {
unsigned checks = 0;
unsigned failures = 0;

void check(bool condition, const char* description) {
    ++checks;
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", description);
    }
}

// Explicitly simulated byte transport. No BLE, SDK, addresses or ECU payloads.
class TestFakeTransport final : public dpf::elm::Transport {
public:
    dpf::elm::WriteResult write(const uint8_t* bytes, size_t length) override {
        ++calls;
        if (next_state != dpf::elm::WriteState::Accepted) {
            return {next_state, invalid_count};
        }
        const size_t accepted = invalid_count != 0 ? invalid_count :
            std::min(length, chunk_size);
        if (accepted <= length) wire.append(reinterpret_cast<const char*>(bytes), accepted);
        return {next_state, accepted};
    }
    void close() override { ++closes; }
    size_t chunk_size = 64;
    size_t invalid_count = 0;
    unsigned calls = 0;
    unsigned closes = 0;
    dpf::elm::WriteState next_state = dpf::elm::WriteState::Accepted;
    std::string wire;
};

void feed(dpf::elm::FrameParser& parser, const char* bytes) {
    for (const char* p = bytes; *p != '\0'; ++p) parser.feed(static_cast<uint8_t>(*p));
}

void receive(dpf::elm::Session& session, uint32_t epoch, const char* bytes, uint64_t now = 0) {
    session.receive(epoch, now, reinterpret_cast<const uint8_t*>(bytes), std::strlen(bytes));
}

void connect(dpf::elm::Session& session, uint32_t epoch = 1) {
    session.on_connected(epoch);
    receive(session, epoch, "SIMULATED ADAPTER\r\n>");
}

void framing_and_echo() {
    using namespace dpf::elm;
    FrameParser parser;
    check(parser.begin(Command::Identify), "parser accepts whitelisted identity command");
    feed(parser, "\r\na t i\r\nELM327 simulated");
    check(!parser.ready(), "fragmented text cannot finish before prompt");
    feed(parser, "\r\n");
    check(!parser.ready(), "CR/LF does not finish a response");
    check(parser.feed('>'), "prompt completes a response once");
    check(parser.reply().status == ReplyStatus::Success, "framed identity succeeds");
    check(std::strcmp(parser.reply().text, "ELM327 simulated") == 0, "echo and blank lines removed");
    check(!parser.feed('>'), "completed frame stays immutable until begin");
    check(parser.begin(Command::Voltage), "new command resets completed frame");
    feed(parser, "ATRV\r12.");
    check(!parser.ready(), "voltage can split at any byte");
    feed(parser, "6V\n>");
    check(std::strcmp(parser.reply().text, "12.6V") == 0, "fragments reassemble exactly");
    parser.begin(Command::EchoOff);
    feed(parser, "ATE0\r\n  OK \r\n second line\n>");
    check(std::strcmp(parser.reply().text, "OK\nsecond line") == 0, "mixed CR/LF normalize multiline replies");
    parser.begin(Command::Identify);
    feed(parser, "ATI\r\n>");
    check(parser.reply().status == ReplyStatus::Empty, "echo alone is not success");
}

void parser_limits_and_errors() {
    using namespace dpf::elm;
    FrameParser parser;
    struct Fixture { const char* text; ReplyStatus status; };
    const Fixture fixtures[] = {
        {"?\r>", ReplyStatus::Rejected},
        {"NO DATA\r>", ReplyStatus::NoData},
        {"STOPPED\r>", ReplyStatus::Stopped},
        {"BUFFER FULL\r>", ReplyStatus::AdapterError},
        {"CAN ERROR\r>", ReplyStatus::AdapterError},
        {"BUS ERROR\r>", ReplyStatus::AdapterError},
        {"BUS INIT: ...ERROR\r>", ReplyStatus::AdapterError},
        {"UNABLE TO CONNECT\r>", ReplyStatus::AdapterError},
        {"DATA ERROR\r>", ReplyStatus::AdapterError},
        {"<DATA ERROR\r>", ReplyStatus::AdapterError},
        {"RX ERROR\r>", ReplyStatus::AdapterError},
        {"<RX ERROR\r>", ReplyStatus::AdapterError},
        {"BUS BUSY\r>", ReplyStatus::AdapterError},
        {"FB ERROR\r>", ReplyStatus::AdapterError},
        {"ERR94\r>", ReplyStatus::AdapterError},
        {"ACT ALERT\r>", ReplyStatus::AdapterError},
        {"!LP ALERT\r>", ReplyStatus::AdapterError},
        {"LV RESET\r>", ReplyStatus::AdapterError},
        {"OK\rCAN ERROR\r>", ReplyStatus::AdapterError},
        {"\r\n>", ReplyStatus::Empty},
    };
    for (const auto& fixture : fixtures) {
        parser.begin(Command::Identify);
        feed(parser, fixture.text);
        check(parser.ready() && parser.reply().status == fixture.status, fixture.text);
    }
    parser.begin(Command::Identify);
    for (size_t i = 0; i < kMaxReplyBytes; ++i) parser.feed('X');
    parser.feed('>');
    check(parser.reply().status == ReplyStatus::Success && parser.reply().length == kMaxReplyBytes,
          "exact maximum frame remains bounded and valid");
    parser.begin(Command::Identify);
    for (size_t i = 0; i < kMaxReplyBytes + 1000; ++i) parser.feed('X');
    feed(parser, "\rOK\r");
    check(!parser.ready(), "overflow discards until prompt");
    parser.feed('>');
    check(parser.reply().status == ReplyStatus::Overflow && parser.reply().length == 0,
          "overflow cannot expose a valid truncated reply");
    parser.begin(Command::EchoOff);
    feed(parser, "OK\r>");
    check(parser.reply().status == ReplyStatus::Success, "fresh frame recovers after overflow prompt");
    parser.begin(Command::Identify);
    parser.feed(0);
    feed(parser, "OK\r>");
    check(parser.reply().status == ReplyStatus::Malformed, "binary data rejects whole frame");
    check(!parser.begin(static_cast<Command>(255)), "parser rejects invalid command enum");
    feed(parser, "OK\r>");
    check(!parser.ready(), "invalid parser command cannot produce a reply");
}

void whitelist_and_session_ordering() {
    using namespace dpf::elm;
    const Command commands[] = {Command::Identify, Command::EchoOff, Command::LinefeedsOff,
                                Command::SpacesOff, Command::Voltage};
    const char* expected[] = {"ATI", "ATE0", "ATL0", "ATS0", "ATRV"};
    for (size_t i = 0; i < 5; ++i) {
        const char* text = command_text(commands[i]);
        check(text && std::strcmp(text, expected[i]) == 0, "only prepared adapter-local command names");
    }
    check(command_text(static_cast<Command>(255)) == nullptr, "no enum-to-arbitrary-command fallback");
    TestFakeTransport transport;
    Session session(transport);
    check(session.start(Command::Identify, 0, 100) == StartResult::NotConnected, "no request without a link");
    session.on_connected(1);
    check(session.start(Command::Identify, 0, 100) == StartResult::NotReady, "new link must first reach prompt");
    receive(session, 1, ">");
    check(session.start(static_cast<Command>(255), 0, 100) == StartResult::InvalidCommand,
          "invalid enum rejected without output");
    check(session.start(Command::Identify, 0, 0) == StartResult::InvalidTimeout, "zero timeout rejected");
    check(transport.calls == 0, "rejected requests do not write bytes");
    check(session.start(Command::Identify, 10, 100) == StartResult::Started, "start whitelisted command");
    check(session.start(Command::Voltage, 10, 100) == StartResult::Busy, "exactly one outstanding command");
    session.pump(10);
    check(transport.wire == "ATI\r", "request sends exact command and one carriage return");
    receive(session, 1, "ATI\rELM327 sim\r>", 10);
    check(session.start(Command::Voltage, 20, 100) == StartResult::Busy, "unconsumed result cannot be overwritten");
    Reply reply;
    check(session.take_reply(reply) && reply.status == ReplyStatus::Success, "session delivers response");
    check(!session.take_reply(reply), "response consumed exactly once");
    check(session.start(Command::Voltage, 20, 100) == StartResult::Started, "prompt permits next request");
    session.pump(20);
    receive(session, 1, "12.6V\r>\r\n>", 20);
    check(session.take_reply(reply) && std::strcmp(reply.text, "12.6V") == 0,
          "extra prompts do not replace response");
}

void partial_writes_and_failures() {
    using namespace dpf::elm;
    TestFakeTransport transport;
    transport.chunk_size = 1;
    Session session(transport);
    connect(session);
    session.start(Command::Identify, 0, 100);
    session.pump(0);
    check(transport.wire == "A", "partial write sends only accepted prefix");
    receive(session, 1, "A");
    transport.next_state = WriteState::WouldBlock;
    session.pump(1);
    check(transport.wire == "A", "would-block does not duplicate bytes");
    transport.next_state = WriteState::Accepted;
    session.pump(2);
    receive(session, 1, "T", 2);
    session.pump(3);
    receive(session, 1, "I", 3);
    session.pump(4);
    receive(session, 1, "\rSIMULATED\r>", 4);
    Reply reply;
    check(transport.wire == "ATI\r", "partial writes resume at accepted offset");
    check(session.take_reply(reply) && std::strcmp(reply.text, "SIMULATED") == 0,
          "echo fragments during partial transmission remain correctly framed");

    for (WriteState state : {WriteState::Disconnected, WriteState::Error}) {
        TestFakeTransport broken;
        broken.next_state = state;
        Session failed(broken);
        connect(failed);
        failed.start(Command::Voltage, 0, 100);
        failed.pump(0);
        const ReplyStatus expected = state == WriteState::Disconnected ?
            ReplyStatus::Disconnected : ReplyStatus::TransportError;
        check(failed.take_reply(reply) && reply.status == expected, "write failure delivered explicitly");
        check(broken.closes == 1 && !failed.connected(), "write failure closes and invalidates link");
        failed.pump(1);
        check(broken.calls == 1, "failed command is never automatically resent");
    }
    for (WriteState state : {WriteState::Accepted, WriteState::WouldBlock}) {
        TestFakeTransport broken;
        broken.next_state = state;
        broken.invalid_count = 100;
        Session failed(broken);
        connect(failed);
        failed.start(Command::Identify, 0, 100);
        failed.pump(0);
        check(failed.take_reply(reply) && reply.status == ReplyStatus::TransportError && broken.closes == 1,
              "invalid accepted-count contract fails closed");
    }
    TestFakeTransport zero;
    zero.chunk_size = 0;
    Session stalled(zero);
    connect(stalled);
    stalled.start(Command::Identify, 0, 100);
    stalled.pump(0);
    check(stalled.take_reply(reply) && reply.status == ReplyStatus::TransportError,
          "accepted state with zero progress violates write contract");

    TestFakeTransport interrupted;
    interrupted.chunk_size = 1;
    Session interrupted_session(interrupted);
    connect(interrupted_session);
    interrupted_session.start(Command::Identify, 0, 100);
    interrupted_session.pump(0);
    receive(interrupted_session, 1, "A>", 1);
    check(interrupted_session.take_reply(reply) && reply.status == ReplyStatus::TransportError &&
          interrupted.closes == 1, "prompt during partial command aborts ambiguous stream");
    interrupted_session.pump(2);
    check(interrupted.wire == "A", "interrupted command suffix is never sent on ambiguous stream");
}

void timeout_disconnect_and_reconnect() {
    using namespace dpf::elm;
    TestFakeTransport transport;
    Session session(transport);
    connect(session, 7);
    session.start(Command::Identify, 100, 50);
    session.pump(100);
    receive(session, 7, "ATI\rOLD PARTIAL", 100);
    session.pump(149);
    Reply reply;
    check(!session.take_reply(reply), "timeout does not fire early");
    session.pump(150);
    check(session.take_reply(reply) && reply.status == ReplyStatus::Timeout, "timeout fires at explicit deadline");
    check(transport.closes == 1 && !session.connected(), "timeout closes ambiguous command stream");
    receive(session, 7, "\r>", 151);
    check(session.start(Command::Identify, 151, 50) == StartResult::NotConnected,
          "late prompt cannot reopen timed-out link");
    session.on_connected(8);
    receive(session, 7, "OLD\r>", 160);
    check(session.start(Command::Identify, 160, 50) == StartResult::NotReady,
          "old connection generation cannot synchronize new link");
    receive(session, 8, ">", 160);
    session.start(Command::Identify, 160, 50);
    session.pump(160);
    receive(session, 7, "STALE\r>", 160);
    session.on_disconnected(7);
    check(session.connected() && session.pending(), "old disconnect cannot stop new command");
    receive(session, 8, "ATI\rNEW\r>", 160);
    check(session.take_reply(reply) && std::strcmp(reply.text, "NEW") == 0,
          "reconnect clears stale parser state");
    session.start(Command::Voltage, 170, 50);
    session.on_disconnected(8);
    check(session.take_reply(reply) && reply.status == ReplyStatus::Disconnected,
          "active command receives explicit disconnect result");
    session.on_connected(9);
    check(!session.take_reply(reply), "fresh connection clears stale completed response");

    TestFakeTransport blocked;
    blocked.next_state = WriteState::WouldBlock;
    Session blocked_session(blocked);
    connect(blocked_session);
    blocked_session.start(Command::Identify, 0, 10);
    blocked_session.pump(0);
    blocked_session.pump(10);
    check(blocked_session.take_reply(reply) && reply.status == ReplyStatus::Timeout && blocked.calls == 1,
          "timeout includes write stall and never writes at expired deadline");

    TestFakeTransport late;
    Session late_session(late);
    connect(late_session);
    late_session.start(Command::Identify, 0, 10);
    late_session.pump(0);
    receive(late_session, 1, "LATE\r>", 10);
    check(late_session.take_reply(reply) && reply.status == ReplyStatus::Timeout && late.closes == 1,
          "RX at deadline times out even before next pump");
}

void bounded_backoff() {
    using namespace dpf::elm;
    ReconnectBackoff backoff({10, 25, 4});
    const uint32_t delays[] = {10, 20, 25, 25};
    uint64_t now = 100;
    for (uint32_t delay : delays) {
        check(backoff.schedule(now), "schedule bounded reconnect attempt");
        check(backoff.delay_ms() == delay, "backoff doubles then caps");
        check(!backoff.schedule(now + 1), "one pending retry cannot be rescheduled");
        check(!backoff.take_attempt(now + delay - 1), "retry waits full delay");
        check(backoff.take_attempt(now + delay), "retry becomes eligible at deadline");
        check(!backoff.take_attempt(now + delay), "one attempt per schedule");
        now += delay;
    }
    check(backoff.exhausted() && !backoff.schedule(now), "reconnect attempts have hard cap");
    backoff.reset();
    check(backoff.attempts() == 0 && backoff.schedule(now) && backoff.delay_ms() == 10,
          "successful reconnection can reset backoff");
    ReconnectBackoff invalid({0, std::numeric_limits<uint32_t>::max(), 255});
    check(invalid.schedule(0) && invalid.delay_ms() >= 1 && invalid.delay_ms() <= kMaxBackoffMs,
          "invalid configuration remains bounded");
    for (unsigned i = 0; i < 100; ++i) {
        invalid.take_attempt(kMaxBackoffMs * static_cast<uint64_t>(i + 1));
        invalid.schedule(kMaxBackoffMs * static_cast<uint64_t>(i + 1));
    }
    check(invalid.attempts() <= kMaxReconnectAttempts, "configuration cannot remove retry cap");
    ReconnectBackoff disabled({1, 1, 0});
    check(disabled.exhausted() && !disabled.schedule(0), "zero allowed attempts disables retry");
    ReconnectBackoff rollover({10, 10, 1});
    rollover.schedule(std::numeric_limits<uint64_t>::max() - 5);
    check(!rollover.take_attempt(3) && rollover.take_attempt(4), "retry timer handles unsigned clock rollover");
}
} // namespace

int main() {
    framing_and_echo();
    parser_limits_and_errors();
    whitelist_and_session_ordering();
    partial_writes_and_failures();
    timeout_disconnect_and_reconnect();
    bounded_backoff();
    const dpf::OfflineReport report = dpf::run_offline_checks();
    check(report.passed && report.checks >= 10 && report.failures == 0,
          "on-device self-test runs real parser/session/backoff cases");
    check(std::strstr(report.summary, "SIMULATED") != nullptr, "self-test summary labels simulation");
    std::printf("%s: %u ELM checks, %u failures; %s\n", failures ? "FAIL" : "PASS",
                checks, failures, report.summary);
    return failures == 0 ? 0 : 1;
}
