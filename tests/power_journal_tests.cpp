#include "power_journal.hpp"
#include <cassert>
#include <cstdio>
int main(){
 PowerJournal j; for(unsigned i=0;i<100;++i)j.add({1,i,i,2,0,0,0,1});
 assert(j.data().count==64 && j.data().rows[0].boot==36);
 auto blob=j.encode();PowerJournal restored;assert(restored.restore(&blob,sizeof(blob)));
 assert(restored.data().rows[63].boot==99);
 blob.rows[1].boot^=1;assert(!restored.restore(&blob,sizeof(blob)));assert(restored.data().rows[63].boot==99);
 assert(!restored.restore(&blob,1));
 j.add({3,100,42,1,UINT32_MAX,5,0,1});j.add({3,101,43,1,UINT32_MAX,5,0,1});
 assert(j.data().count==64 && j.data().rows[63].repeats==2 && j.data().rows[63].boot==101);
 puts("PASS: power journal rollover, coalescing, CRC and transactional restore");
}
