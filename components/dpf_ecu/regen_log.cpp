#include "dpf/regen_log.hpp"
#include <algorithm>
#include <cstring>

namespace dpf::ecu {
namespace {
using C = elm::Command;
constexpr C metrics[] = {C::DpfMqbSootCalculated,C::DpfMqbSootMeasured,C::DpfInletTemperature,C::DpfPressure,C::DpfMqbDistance};
uint16_t age(uint64_t timestamp, uint64_t now) {
    return now < timestamp ? UINT16_MAX : static_cast<uint16_t>(std::min<uint64_t>(now-timestamp,UINT16_MAX));
}
ParsedReply parsed_record(const Record& r, C command) {
    if(r.command!=command || !std::memchr(r.raw,0,sizeof(r.raw))) return {};
    elm::Reply reply;reply.status=r.status;reply.length=std::strlen(r.raw);
    std::memcpy(reply.text,r.raw,reply.length+1);return parse_can_reply(reply,command_did(command));
}
bool valid_record(const RawLogRecord& r) {
    if(static_cast<unsigned>(r.reference)>2) return false;
    for(auto k:r.kinds) if(static_cast<unsigned>(k)>5) return false;
    if(!(r.valid&128) && (r.valid&127)) return false;
    return (!(r.valid&32)||r.kinds[0]==RawKind::Positive) && (!(r.valid&64)||r.kinds[1]==RawKind::Positive);
}
bool same_status(const RawLogRecord& a,const RawLogRecord& b) {
    return a.boot_id==b.boot_id && a.connection_id==b.connection_id && (a.valid&0xe0)==(b.valid&0xe0) &&
        a.status==b.status && a.level==b.level && a.kinds==b.kinds && a.nrc==b.nrc;
}
void put(uint8_t*& p,uint64_t value,size_t n) {for(size_t i=0;i<n;++i){*p++=static_cast<uint8_t>(value);value>>=8;}}
uint64_t get(const uint8_t*& p,size_t n) {uint64_t v=0;for(size_t i=0;i<n;++i)v|=static_cast<uint64_t>(*p++)<<(8*i);return v;}
void pack(uint8_t*& p,const RawLogRecord& r) {
    put(p,r.uptime_ms,8);put(p,r.boot_id,4);put(p,r.connection_id,4);
    for(auto v:r.metrics)put(p,v,2);
    put(p,r.status,2);put(p,r.level,1);put(p,r.valid,1);
    for(auto v:r.kinds)put(p,static_cast<uint8_t>(v),1);
    for(auto v:r.nrc)put(p,v,1);
    for(auto v:r.pending)put(p,v,1);
    put(p,static_cast<uint8_t>(r.reference),1);put(p,0,1);
    put(p,r.status_age_ms,2);put(p,r.level_age_ms,2);
}
bool unpack(const uint8_t*& p,RawLogRecord& r) {
    r.uptime_ms=get(p,8);r.boot_id=static_cast<uint32_t>(get(p,4));r.connection_id=static_cast<uint32_t>(get(p,4));
    for(auto& v:r.metrics)v=static_cast<uint16_t>(get(p,2));
    r.status=static_cast<uint16_t>(get(p,2));r.level=static_cast<uint8_t>(get(p,1));r.valid=static_cast<uint8_t>(get(p,1));
    for(auto& v:r.kinds)v=static_cast<RawKind>(get(p,1));
    for(auto& v:r.nrc)v=static_cast<uint8_t>(get(p,1));
    for(auto& v:r.pending)v=static_cast<uint8_t>(get(p,1));
    r.reference=static_cast<Reference>(get(p,1));const auto reserved=get(p,1);
    r.status_age_ms=static_cast<uint16_t>(get(p,2));r.level_age_ms=static_cast<uint16_t>(get(p,2));
    return !reserved && valid_record(r);
}
uint32_t crc(const uint8_t* p,size_t n) {
    uint32_t v=UINT32_MAX;
    for(size_t i=0;i<n;++i){if(i>=20&&i<24)continue;v^=p[i];for(unsigned bit=0;bit<8;++bit)v=(v>>1)^((v&1)?0xedb88320u:0);}
    return ~v;
}
}
RawLogRecord raw_log_record(const LiveSnapshot& live,uint32_t boot,uint64_t now,Reference reference) {
    RawLogRecord r;r.boot_id=boot;r.uptime_ms=now;r.connection_id=live.connection_id;r.reference=reference;
    const bool connected=live.active && live.sample.connected;
    if(connected)r.valid|=128;
    for(size_t i=0;i<5;++i){
        const auto p=parsed_record(live.latest[i],metrics[i]);
        if(p.kind==ReplyKind::Positive&&p.length==2){
            r.metrics[i]=static_cast<uint16_t>((p.bytes[0]<<8)|p.bytes[1]);
            if(connected && age(live.latest[i].timestamp_ms,now)<=kMaxAgeMs)r.valid|=static_cast<uint8_t>(1u<<i);
        }
    }
    for(size_t i=0;i<2;++i){
        const auto& record=live.regen_raw[i];
        const auto p=parsed_record(record,i?C::DpfRegenLevelRaw:C::DpfRegenStatusRaw);
        const bool has_reply=record.raw[0] || record.status!=elm::ReplyStatus::Empty;
        const bool width=p.kind==ReplyKind::Positive&&p.length==(i?1u:2u);
        r.kinds[i]=!has_reply?RawKind::Unavailable:record.status==elm::ReplyStatus::NoData?RawKind::NoData:
            width?RawKind::Positive:p.kind==ReplyKind::Negative?RawKind::Negative:
            p.kind==ReplyKind::Pending?RawKind::Pending:RawKind::Invalid;
        r.nrc[i]=p.nrc;r.pending[i]=p.pending_count;
        const uint16_t elapsed=has_reply?age(record.timestamp_ms,now):UINT16_MAX;
        if(i)r.level_age_ms=elapsed;else r.status_age_ms=elapsed;
        if(width){
            if(i)r.level=p.bytes[0];else r.status=static_cast<uint16_t>((p.bytes[0]<<8)|p.bytes[1]);
            if(connected&&elapsed<=kRegenerationRawMaxAgeMs)r.valid|=static_cast<uint8_t>(32u<<i);
        }
    }
    return r;
}
bool RawJournal::observe(const RawLogRecord& r,bool force) {
    if(!valid_record(r))return false;
    if(count_ && !force && r.reference==Reference::None){
        const auto& last=at(count_-1);
        const bool heartbeat=(r.valid&128) && r.uptime_ms>=last.uptime_ms && r.uptime_ms-last.uptime_ms>=30000;
        if(same_status(r,last)&&!heartbeat)return false;
    }
    if(count_<kRawLogCapacity)records_[(first_+count_++)%kRawLogCapacity]=r;
    else{records_[first_]=r;first_=(first_+1)%kRawLogCapacity;if(overwritten_!=UINT64_MAX)++overwritten_;}
    return true;
}
const RawLogRecord& RawJournal::at(size_t i)const {
    static const RawLogRecord unavailable;
    return i<count_?records_[(first_+i)%kRawLogCapacity]:unavailable;
}
size_t RawJournal::encode(uint8_t* bytes,size_t capacity)const {
    const size_t length=kRawLogHeaderBytes+count_*kRawLogRecordBytes;
    if(!bytes||capacity<length)return 0;
    auto* p=bytes;std::memcpy(p,"DRL1",4);p+=4;put(p,1,2);put(p,count_,2);put(p,overwritten_,8);put(p,0,4);put(p,0,4);
    for(size_t i=0;i<count_;++i)pack(p,at(i));
    p=bytes+20;put(p,crc(bytes,length),4);return length;
}
bool RawJournal::restore(const uint8_t* bytes,size_t length) {
    if(!bytes||length<kRawLogHeaderBytes||length>kRawLogEncodedMax||std::memcmp(bytes,"DRL1",4))return false;
    const uint8_t* p=bytes+4;const auto version=get(p,2),count=get(p,2),overwritten=get(p,8),reserved=get(p,4),checksum=get(p,4);
    if(version!=1||count>kRawLogCapacity||reserved||length!=kRawLogHeaderBytes+count*kRawLogRecordBytes||
        (count<kRawLogCapacity&&overwritten)||checksum!=crc(bytes,length))return false;
    // Validate all records before modifying the existing journal.
    for(size_t i=0;i<count;++i){RawLogRecord r;if(!unpack(p,r))return false;}
    p=bytes+kRawLogHeaderBytes;
    for(size_t i=0;i<count;++i)unpack(p,records_[i]);
    count_=static_cast<size_t>(count);first_=0;overwritten_=overwritten;return true;
}
}
