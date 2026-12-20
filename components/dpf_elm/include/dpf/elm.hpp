#pragma once

#include <cstddef>
#include <cstdint>

namespace dpf {

struct OfflineReport {
    bool passed = false;
    uint16_t checks = 0;
    uint16_t failures = 0;
    char summary[160]{};
};

// Runs only named fake-transport fixtures. Never accesses BLE or a vehicle bus.
OfflineReport run_offline_checks();

namespace elm {

constexpr size_t kMaxReplyBytes = 256;
constexpr uint32_t kMaxBackoffMs = 60000;
constexpr uint8_t kMaxReconnectAttempts = 16;

// Deliberately no raw command API. ECU candidate reads are manual-probe only;
// their availability/meaning on the selected ECU remains unverified.
enum class Command : uint8_t {
    Identify, EchoOff, LinefeedsOff, SpacesOff, Voltage,
    HeadersOn, DlcOff, Can11Bit500k, CanAutoFormat, CanFlowControl,
    MemoryOff, CanFlowControlAuto,
    CanExtendedAddressOff, EngineHeader, EngineReplyFilter,
    EcuPartNumber, EcuSoftwareVersion, EcuHardwareNumber,
    DpfSootCalculated, DpfSootMeasured, DpfInletTemperature,
    DpfOutletTemperature, DpfPressure, DpfDistance,
    DpfMqbSootCalculated, DpfMqbSootMeasured, DpfMqbDistance,
    DpfRegenStatusRaw, DpfRegenLevelRaw,
    DpfMqbTime, DpfMqbOilAsh, DpfPostInjection1, DpfPostInjection2, DpfPostInjection3, EngineOdometer
};
const char* command_text(Command command);

enum class ReplyStatus : uint8_t {
    Success, Empty, Rejected, NoData, Stopped, AdapterError, Overflow, Malformed,
    Timeout, Disconnected, TransportError
};

struct Reply {
    ReplyStatus status = ReplyStatus::Empty;
    size_t length = 0;
    char text[kMaxReplyBytes + 1]{};
};

// Fixed storage; exactly one prompt-delimited reply per begin(). Overflow and
// malformed frames discard all bytes until '>'; no truncated success is exposed.
// Success describes framing only, not validated adapter identity or voltage.
class FrameParser {
public:
    bool begin(Command command);
    bool feed(uint8_t byte);
    bool ready() const;
    const Reply& reply() const;
    void reset();
private:
    void complete();
    Command command_ = Command::Identify;
    char raw_[kMaxReplyBytes + 1]{};
    size_t size_ = 0;
    bool active_ = false;
    bool ready_ = false;
    bool overflow_ = false;
    bool malformed_ = false;
    Reply reply_{};
};

enum class WriteState : uint8_t { Accepted, WouldBlock, Disconnected, Error };
struct WriteResult {
    WriteState state = WriteState::WouldBlock;
    size_t accepted = 0;
};

class Transport {
public:
    virtual ~Transport() = default;
    // Nonblocking, ordered, synchronous consumption of the supplied byte span.
    // Accepted: 1..length bytes copied/owned by transport before returning.
    // WouldBlock: accepted=0; caller retries only remaining bytes on later pump.
    // Disconnected/Error: accepted=0; session closes; never blindly replays.
    // Async transmit failure must be reported through on_disconnected(epoch).
    // Transport methods must not reenter Session.
    virtual WriteResult write(const uint8_t* bytes, size_t length) = 0;
    // Abandon connection plus any buffered RX/TX bytes. Nonblocking/idempotent.
    virtual void close() = 0;
};

enum class StartResult : uint8_t {
    Started, Busy, NotConnected, NotReady, InvalidCommand, InvalidTimeout
};

// One Session owner per Transport/link; single-owner/event-loop API, no SDK calls.
// Caller supplies monotonic (unsigned rollover permitted)
// milliseconds to start/pump/receive and distinct epochs for separate links.
// Old-link callbacks must retain their old epoch. A new link first consumes an
// adapter prompt; idle bytes are discarded. No requests or reconnects are sent
// automatically. A timeout/error or premature prompt during transmission closes
// the ambiguous stream before reuse. Call on_disconnected before replacing a link.
class Session {
public:
    explicit Session(Transport& transport);
    void on_connected(uint32_t epoch);
    void on_disconnected(uint32_t epoch);
    StartResult start(Command command, uint64_t now_ms, uint32_t timeout_ms);
    void pump(uint64_t now_ms);
    void receive(uint32_t epoch, uint64_t now_ms, const uint8_t* bytes, size_t length);
    bool take_reply(Reply& reply);
    bool connected() const;
    bool pending() const;
private:
    void fail(ReplyStatus status, bool close_transport);
    Transport& transport_;
    FrameParser parser_{};
    Reply reply_{};
    char tx_[16]{};
    size_t tx_size_ = 0;
    size_t tx_offset_ = 0;
    uint64_t started_ms_ = 0;
    uint32_t timeout_ms_ = 0;
    uint32_t epoch_ = 0;
    bool connected_ = false;
    bool synchronized_ = false;
    bool pending_ = false;
    bool has_reply_ = false;
};

struct BackoffConfig {
    uint32_t initial_ms = 250;
    uint32_t maximum_ms = 8000;
    uint8_t maximum_attempts = 6;
};

// Scheduling only; performs no connection or transport operations. Caller must
// reset after a verified reconnection or an explicit new user connection action.
class ReconnectBackoff {
public:
    explicit ReconnectBackoff(BackoffConfig config = {});
    bool schedule(uint64_t now_ms);
    bool take_attempt(uint64_t now_ms);
    void reset();
    bool exhausted() const;
    uint32_t delay_ms() const;
    uint8_t attempts() const;
private:
    BackoffConfig config_{};
    uint64_t scheduled_ms_ = 0;
    uint32_t delay_ms_ = 0;
    uint8_t attempts_ = 0;
    bool waiting_ = false;
};

} // namespace elm
} // namespace dpf
