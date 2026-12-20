#pragma once
#include "dpf/core.hpp"
#include "nvs.h"

class HistoryStore {
public:
    ~HistoryStore();
    bool open();
    dpf::RestoreResult load(dpf::Monitor&);
    bool save(const dpf::Monitor&);
    bool writable() const { return opened_ && !preserve_invalid_; }
    bool initial_settings_imported() const { return imported_; }
    const char* error() const { return error_; }
private:
    nvs_handle_t handle_ = 0;
    bool opened_ = false;
    bool preserve_invalid_ = false;
    bool imported_ = false;
    const char* error_ = nullptr;
};
