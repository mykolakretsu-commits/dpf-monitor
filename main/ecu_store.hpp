#pragma once
#include "ecu_report.hpp"
#include "nvs.h"
class EcuStore {
public:
    ~EcuStore();
    bool open();
    bool save(const dpf::ecu::Snapshot&, uint64_t uptime);
    void dump();
    bool has_report() const { return has_report_; }
    const char* error() const { return error_; }
private:
    bool read();
    nvs_handle_t handle_ = 0;
    bool opened_ = false, has_report_ = false;
    const char* error_ = nullptr;
    char json_[kEcuReportCapacity]{};
};
