#pragma once
#include "dpf/preferences.hpp"
#include "nvs.h"

class PreferencesStore {
public:
    ~PreferencesStore();
    bool open(dpf::Preferences&);
    bool save(const dpf::Preferences&);
    bool writable() const { return opened_ && !preserve_invalid_; }
    const char* error() const { return error_; }
private:
    nvs_handle_t handle_ = 0;
    bool opened_ = false;
    bool preserve_invalid_ = false;
    const char* error_ = nullptr;
};
