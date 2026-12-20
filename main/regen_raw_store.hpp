#pragma once
#include "dpf/regen_log.hpp"
#include "nvs.h"
class RegenRawStore {
public:
    ~RegenRawStore();
    bool open();
    void observe(const dpf::ecu::LiveSnapshot&,uint32_t boot,uint64_t now,dpf::ecu::Reference = dpf::ecu::Reference::None);
    bool flush(uint64_t now,bool force=false);
    void status(char*,size_t) const;
    void start_export(uint64_t now);
    void pump_export();
    void cancel_export();
    bool exporting() const { return export_ != nullptr; }
    const dpf::ecu::RawJournal& journal() const {return journal_;}
private:
    nvs_handle_t handle_=0;
    bool opened_=false,preserve_invalid_=false,dirty_=false,attempted_=false;
    uint64_t attempted_at_=0;
    const char* error_=nullptr;
    dpf::ecu::RawJournal journal_;
    dpf::ecu::RawLogRecord latest_;
    std::array<uint8_t,dpf::ecu::kRawLogEncodedMax> bytes_{};
    dpf::ecu::RawJournal* export_=nullptr;
    size_t export_index_=0;
    bool export_header_=false,export_saved_=false;
};
