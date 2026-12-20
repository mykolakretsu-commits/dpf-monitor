#include "dpf/regen_log.hpp"
#include <cassert>
#include <cstring>
#include <cstdio>
int main() {
    using namespace dpf; using namespace ecu;
    LiveSnapshot live; live.active=true;live.sample.connected=true;live.connection_id=7;
    live.sample.regeneration=RegenStatus::Unknown;
    auto& status=live.regen_raw[0];status.command=elm::Command::DpfRegenStatusRaw;
    status.status=elm::ReplyStatus::Success;status.timestamp_ms=100;
    std::strcpy(status.raw,"7E805621AD40000");
    auto r=raw_log_record(live,0x12345678,200);
    assert(r.status==0 && r.kinds[0]==RawKind::Positive && (r.valid&32) && r.status_age_ms==100);
    assert(r.reference==Reference::None && live.sample.regeneration==RegenStatus::Unknown);
    auto stale=raw_log_record(live,1,10200);assert(!(stale.valid&32));
    live.sample.connected=false;
    assert(!(raw_log_record(live,1,200).valid&32));live.sample.connected=true;
    RawJournal journal;assert(journal.observe(r));r.uptime_ms=1000;
    assert(!journal.observe(r));r.uptime_ms=30200;assert(journal.observe(r));
    r.reference=Reference::Active;r.uptime_ms=30300;assert(journal.observe(r));
    assert(journal.at(2).reference==Reference::Active && journal.at(2).status==0);
    std::array<uint8_t,kRawLogEncodedMax> bytes{};auto n=journal.encode(bytes.data(),bytes.size());
    assert(n==kRawLogHeaderBytes+3*kRawLogRecordBytes);
    RawJournal restored;assert(restored.restore(bytes.data(),n));assert(restored.size()==3);
    assert(restored.at(2).reference==Reference::Active && restored.at(0).boot_id==0x12345678);
    for(size_t i=0;i<n;++i){auto damaged=bytes;damaged[i]^=1;assert(!restored.restore(damaged.data(),n));assert(restored.size()==3);}
    assert(!restored.restore(bytes.data(),n-1));assert(!journal.encode(bytes.data(),10));
    for(size_t i=0;i<kRawLogCapacity+4;++i){r.uptime_ms+=1;r.reference=Reference::None;journal.observe(r,true);}
    assert(journal.size()==kRawLogCapacity && journal.overwritten()==7);
    n=journal.encode(bytes.data(),bytes.size());assert(n==kRawLogEncodedMax);
    assert(restored.restore(bytes.data(),n) && restored.overwritten()==7);
    assert(restored.at(kRawLogCapacity-1).uptime_ms==r.uptime_ms);
    std::puts("PASS: raw0 is unknown; freshness; USER markers; heartbeat; rollover; CRC; transactional restore");
}
