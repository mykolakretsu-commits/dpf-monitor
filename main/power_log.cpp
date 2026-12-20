#include "power_log.hpp"
#include "esp_log.h"
void PowerLog::open() {
    if(nvs_open("dpf_power",NVS_READWRITE,&handle_)!=ESP_OK)return;
    static PowerJournal::Blob saved;
    size_t bytes=sizeof(saved);
    const auto result=nvs_get_blob(handle_,"events_v1",&saved,&bytes);
    writable_=result==ESP_ERR_NVS_NOT_FOUND || (result==ESP_OK && journal_.restore(&saved,bytes));
    if(!writable_)ESP_LOGE("powerlog","Invalid journal preserved; using RAM only");
}
void PowerLog::add(PowerRecord record) { journal_.add(record);dirty_=true; }
bool PowerLog::flush() {
    if(!dirty_)return true;
    if(!writable_)return false;
    const auto& blob=journal_.encode();
    if(nvs_set_blob(handle_,"events_v1",&blob,sizeof(blob))!=ESP_OK || nvs_commit(handle_)!=ESP_OK)return false;
    dirty_=false;return true;
}
void PowerLog::dump() const {
    const auto& data=journal_.data();
    ESP_LOGI("powerlog","POWER_LOG_BEGIN schema=1 records=%lu writable=%u",static_cast<unsigned long>(data.count),writable_);
    for(size_t i=0;i<data.count;++i){const auto& r=data.rows[i];
      ESP_LOGI("powerlog","POWER_ROW event=%lu boot=%lu uptime=%lu usb=%lu age=%lu phase=%lu detail=%lu repeats=%lu",
        static_cast<unsigned long>(r.event),static_cast<unsigned long>(r.boot),static_cast<unsigned long>(r.uptime),
        static_cast<unsigned long>(r.usb),static_cast<unsigned long>(r.data_age),static_cast<unsigned long>(r.phase),
        static_cast<unsigned long>(r.detail),static_cast<unsigned long>(r.repeats));
    }
    ESP_LOGI("powerlog","POWER_LOG_END");
}
