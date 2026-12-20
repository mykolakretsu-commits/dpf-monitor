#include "regen_raw_store.hpp"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include <cstdio>
#include <new>
namespace {constexpr char tag[]="regen_raw";}
RegenRawStore::~RegenRawStore(){cancel_export();if(opened_)nvs_close(handle_);}
bool RegenRawStore::open(){
    if(nvs_open("dpf_regen_raw",NVS_READWRITE,&handle_)!=ESP_OK){error_="NVS unavailable / RAM only";return false;}
    opened_=true;size_t n=bytes_.size();
    const auto result=nvs_get_blob(handle_,"state_v1",bytes_.data(),&n);
    if(result==ESP_ERR_NVS_NOT_FOUND)return true;
    if(result!=ESP_OK||!journal_.restore(bytes_.data(),n)){
        preserve_invalid_=true;error_="Saved log invalid / preserved";
        ESP_LOGE(tag,"Saved raw journal invalid; no erase or overwrite");return false;
    }
    ESP_LOGI(tag,"RESTORED records=%u overwritten=%llu",static_cast<unsigned>(journal_.size()),static_cast<unsigned long long>(journal_.overwritten()));
    return true;
}
void RegenRawStore::observe(const dpf::ecu::LiveSnapshot& live,uint32_t boot,uint64_t now,dpf::ecu::Reference reference){
    latest_=dpf::ecu::raw_log_record(live,boot,now,reference);
    if(journal_.observe(latest_))dirty_=true;
    if(reference!=dpf::ecu::Reference::None){
        const bool saved=flush(now,true);
        ESP_LOGI(tag,"REGEN_REFERENCE source=USER state=%s saved=%u boot=%u uptime_ms=%llu records=%u",
            reference==dpf::ecu::Reference::Active?"active":"inactive",saved,static_cast<unsigned>(boot),
            static_cast<unsigned long long>(now),static_cast<unsigned>(journal_.size()));
    }
}
bool RegenRawStore::flush(uint64_t now,bool force){
    if(!opened_||preserve_invalid_)return false;
    if(!dirty_)return true;
    if(!force&&attempted_&&now-attempted_at_<30000)return false;
    attempted_=true;attempted_at_=now;
    const auto n=journal_.encode(bytes_.data(),bytes_.size());
    auto result=n?nvs_set_blob(handle_,"state_v1",bytes_.data(),n):ESP_FAIL;
    if(result==ESP_OK)result=nvs_commit(handle_);
    if(result!=ESP_OK){error_="NVS save failed / unsaved tail";ESP_LOGE(tag,"SAVE_FAILED err=%s",esp_err_to_name(result));return false;}
    dirty_=false;error_=nullptr;
    ESP_LOGI(tag,"SAVED records=%u overwritten=%llu bytes=%u",static_cast<unsigned>(journal_.size()),
        static_cast<unsigned long long>(journal_.overwritten()),static_cast<unsigned>(n));return true;
}
void RegenRawStore::status(char* text,size_t size)const{
    char state[16]="--",level[16]="--";
    if(latest_.valid&32)std::snprintf(state,sizeof(state),"%04X",latest_.status);
    else if(latest_.kinds[0]==dpf::ecu::RawKind::Negative)std::snprintf(state,sizeof(state),"NRC%02X",latest_.nrc[0]);
    if(latest_.valid&64)std::snprintf(level,sizeof(level),"%02X",latest_.level);
    else if(latest_.kinds[1]==dpf::ecu::RawKind::Negative)std::snprintf(level,sizeof(level),"NRC%02X",latest_.nrc[1]);
    std::snprintf(text,size,"1AD4 %s / 1AD3 %s\nLOG %u/96 / %s / overwritten %llu",state,level,
        static_cast<unsigned>(journal_.size()),error_?error_:dirty_?"saving":"saved",
        static_cast<unsigned long long>(journal_.overwritten()));
}
void RegenRawStore::start_export(uint64_t now){
    if(export_){ESP_LOGW(tag,"REGEN_RAW_EXPORT_BUSY");return;}
    export_saved_=flush(now,true);
    void* memory=heap_caps_malloc(sizeof(dpf::ecu::RawJournal),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!memory){ESP_LOGE(tag,"REGEN_RAW_EXPORT_ERROR PSRAM unavailable");ESP_LOGI(tag,"REGEN_RAW_END error=allocation");return;}
    export_=new(memory)dpf::ecu::RawJournal(journal_);export_index_=0;export_header_=false;
}
void RegenRawStore::pump_export(){
    if(!export_)return;
    if(!export_header_){
        ESP_LOGI(tag,"REGEN_RAW_BEGIN {\"schema\":1,\"mode\":\"DPF_REGEN_RAW\",\"firmware\":\"0.9.22\",\"records\":%u,\"overwritten\":%llu,\"persisted\":%s,\"ecu_status_semantics_validated\":false,\"reference_source\":\"USER\",\"raw_kind\":\"0=unavailable,1=positive,2=negative,3=no_data,4=invalid,5=pending\"}",
            static_cast<unsigned>(export_->size()),static_cast<unsigned long long>(export_->overwritten()),export_saved_?"true":"false");
        export_header_=true;return;
    }
    if(export_index_<export_->size()){
        const auto& r=export_->at(export_index_++);
        ESP_LOGI(tag,"REGEN_RAW_ROW {\"index\":%u,\"uptime_ms\":%llu,\"boot\":%u,\"link\":%u,\"valid_mask\":%u,\"raw_2609\":\"%04X\",\"raw_1ABE\":\"%04X\",\"raw_11B2\":\"%04X\",\"raw_14F5\":\"%04X\",\"raw_1ABA\":\"%04X\",\"raw_1AD4\":\"%04X\",\"raw_1AD3\":\"%02X\",\"status_kind\":%u,\"level_kind\":%u,\"status_nrc\":%u,\"level_nrc\":%u,\"status_pending\":%u,\"level_pending\":%u,\"status_age_ms\":%u,\"level_age_ms\":%u,\"user_reference\":%u}",
            static_cast<unsigned>(export_index_-1),static_cast<unsigned long long>(r.uptime_ms),static_cast<unsigned>(r.boot_id),static_cast<unsigned>(r.connection_id),r.valid,
            r.metrics[0],r.metrics[1],r.metrics[2],r.metrics[3],r.metrics[4],r.status,r.level,
            static_cast<unsigned>(r.kinds[0]),static_cast<unsigned>(r.kinds[1]),r.nrc[0],r.nrc[1],r.pending[0],r.pending[1],
            r.status_age_ms,r.level_age_ms,static_cast<unsigned>(r.reference));return;
    }
    ESP_LOGI(tag,"REGEN_RAW_END records=%u",static_cast<unsigned>(export_->size()));
    export_->~RawJournal();heap_caps_free(export_);export_=nullptr;
}
void RegenRawStore::cancel_export(){
    if(export_){ESP_LOGW(tag,"REGEN_RAW_END error=cancelled");export_->~RawJournal();heap_caps_free(export_);export_=nullptr;}
}
