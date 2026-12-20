#include "regen_raw_store.hpp"
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
namespace {std::vector<uint8_t> saved,pending;bool fail_write=false,fail_commit=false,fail_alloc=false;unsigned writes=0;std::vector<std::string> logs;}
int nvs_open(const char* name,int,nvs_handle_t* h){assert(std::strcmp(name,"dpf_regen_raw")==0);*h=1;return ESP_OK;}
void nvs_close(nvs_handle_t){}
int nvs_get_blob(nvs_handle_t,const char*,void* bytes,size_t* n){if(saved.empty())return ESP_ERR_NVS_NOT_FOUND;if(*n<saved.size())return ESP_ERR_NVS_INVALID_LENGTH;*n=saved.size();std::memcpy(bytes,saved.data(),*n);return ESP_OK;}
int nvs_set_blob(nvs_handle_t,const char*,const void* data,size_t n){++writes;if(fail_write)return ESP_FAIL;const auto* b=static_cast<const uint8_t*>(data);pending.assign(b,b+n);return ESP_OK;}
int nvs_commit(nvs_handle_t){if(fail_commit)return ESP_FAIL;saved=pending;return ESP_OK;}
const char* esp_err_to_name(int){return "STUB_ERROR";}
void* heap_caps_malloc(size_t n,int){return fail_alloc?nullptr:std::malloc(n);}
void heap_caps_free(void* p){std::free(p);}
void regen_test_log(const char* fmt,...){char text[1500];va_list args;va_start(args,fmt);std::vsnprintf(text,sizeof(text),fmt,args);va_end(args);logs.emplace_back(text);}
int main(){
    using namespace dpf::ecu;
    RegenRawStore store;assert(store.open());LiveSnapshot live;
    store.observe(live,1,100);assert(store.flush(100));assert(!saved.empty());const auto first=saved;
    live.active=true;live.sample.connected=true;live.connection_id=1;
    store.observe(live,1,200);assert(!store.flush(200));assert(saved==first);
    fail_write=true;assert(!store.flush(30100));assert(saved==first);
    fail_write=false;assert(!store.flush(30101));assert(store.flush(60100));
    store.observe(live,1,60200,Reference::Active);
    RegenRawStore restored;assert(restored.open());assert(restored.journal().at(restored.journal().size()-1).reference==Reference::Active);
    logs.clear();restored.start_export(60300);
    // Reference added during export cannot mutate its frozen snapshot.
    const auto frozen_count=restored.journal().size();restored.observe(live,1,60400,Reference::Inactive);
    for(size_t i=0;i<frozen_count+2;++i)restored.pump_export();
    size_t rows=0;for(const auto& line:logs)if(line.find("REGEN_RAW_ROW ")==0)++rows;
    assert(rows==frozen_count && logs.back().find("REGEN_RAW_END records=")==0);
    fail_alloc=true;logs.clear();restored.start_export(60500);assert(logs.back().find("error=allocation")!=std::string::npos);fail_alloc=false;
    saved[0]^=1;const auto corrupted=saved;const auto before=writes;
    RegenRawStore invalid;assert(!invalid.open());invalid.observe(live,2,1,Reference::Active);
    assert(saved==corrupted && writes==before && !invalid.flush(50000,true));
    std::puts("PASS: NVS namespace/rate/retry; USER-marker persistence; frozen paced export; allocation failure; corrupt bytes preserved");
}
