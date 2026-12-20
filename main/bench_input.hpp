#pragma once
#include <array>
#include <cstddef>
#include <cstring>

enum class BenchCommand { None, Status, Adapter, Bind, Disconnect, Sound, Restart, Next, Previous, Settings, Help, Unknown, Overflow, Ecu, Report, Live, Sleep, Trace, ReferenceActive, ReferenceInactive, SleepProbe, PowerLog, PowerOff };

// A fixed desk-test command list, never an adapter/ECU passthrough.
class BenchInput {
public:
    BenchCommand feed(char byte) {
        if (byte != '\r' && byte != '\n') {
            const auto value = static_cast<unsigned char>(byte);
            if (value < 0x20 || value > 0x7e) invalid_ = true;
            if (used_ + 1 < bytes_.size()) bytes_[used_++] = byte;
            else overflow_ = true;
            return BenchCommand::None;
        }
        BenchCommand result = BenchCommand::None;
        if (overflow_) result = BenchCommand::Overflow;
        else if (invalid_) result = BenchCommand::Unknown;
        else {
            while (used_ && bytes_[used_ - 1] == ' ') --used_;
            bytes_[used_] = '\0';
            const char* start = bytes_.data();
            while (*start == ' ') ++start;
            if (!*start) result = BenchCommand::None;
            else if (std::strcmp(start, "status") == 0) result = BenchCommand::Status;
            else if (std::strcmp(start, "adapter") == 0) result = BenchCommand::Adapter;
            else if (std::strcmp(start, "ecu") == 0) result = BenchCommand::Ecu;
            else if (std::strcmp(start, "live") == 0) result = BenchCommand::Live;
            else if (std::strcmp(start, "report") == 0) result = BenchCommand::Report;
            else if (std::strcmp(start, "powerlog") == 0) result = BenchCommand::PowerLog;
            else if (std::strcmp(start, "park") == 0) result = BenchCommand::PowerOff;
            else if (std::strcmp(start, "poweroff") == 0) result = BenchCommand::PowerOff;
            else if (std::strcmp(start, "trace") == 0) result = BenchCommand::Trace;
            else if (std::strcmp(start, "ref_active") == 0) result = BenchCommand::ReferenceActive;
            else if (std::strcmp(start, "ref_inactive") == 0) result = BenchCommand::ReferenceInactive;
            else if (std::strcmp(start, "bind") == 0) result = BenchCommand::Bind;
            else if (std::strcmp(start, "disconnect") == 0) result = BenchCommand::Disconnect;
            else if (std::strcmp(start, "next") == 0) result = BenchCommand::Next;
            else if (std::strcmp(start, "prev") == 0) result = BenchCommand::Previous;
            else if (std::strcmp(start, "settings") == 0) result = BenchCommand::Settings;
            else if (std::strcmp(start, "sound") == 0) result = BenchCommand::Sound;
            else if (std::strcmp(start, "restart") == 0) result = BenchCommand::Restart;
            else if (std::strcmp(start, "sleep") == 0) result = BenchCommand::Sleep;
            else if (std::strcmp(start, "sleep_probe") == 0) result = BenchCommand::SleepProbe;
            else if (std::strcmp(start, "help") == 0) result = BenchCommand::Help;
            else result = BenchCommand::Unknown;
        }
        used_ = 0;
        overflow_ = invalid_ = false;
        return result;
    }
private:
    std::array<char, 48> bytes_{};
    size_t used_ = 0;
    bool overflow_ = false;
    bool invalid_ = false;
};
