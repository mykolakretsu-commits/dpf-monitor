#pragma once
#include "power_journal.hpp"
#include "nvs.h"
class PowerLog {
public:
    void open();
    void add(PowerRecord record);
    bool flush();
    void dump() const;
private:
    PowerJournal journal_;
    nvs_handle_t handle_=0;
    bool writable_=false, dirty_=false;
};
