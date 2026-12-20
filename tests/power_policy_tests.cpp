#include "dpf/power_policy.hpp"
#include <cassert>
#include <cstdio>
int main() {
    using namespace dpf;
    PowerPolicy p;
    assert(p.update(UsbPower::Present, 1000, {}, 30000, 120000)==SleepReason::None);
    assert(p.remaining_seconds(1000)==120);
    // Supply changes, failed PMU reads and old samples cannot restart inactivity.
    assert(p.update(UsbPower::Absent, 60000, {}, 30000, 120000)==SleepReason::None);
    assert(p.remaining_seconds(60000)==61);
    assert(p.update(UsbPower::Unknown, 121000, {}, 30000, 120000)==SleepReason::NoData);
    assert(p.update(UsbPower::Present, 121001, {}, 30000, 120000)==SleepReason::NoData);
    assert(p.update(UsbPower::Absent, 121002, 121002, 30000, 120000)==SleepReason::None);
    assert(p.update(UsbPower::Absent, 900000, 900000, 30000, 120000)==SleepReason::None);
    assert(p.update(UsbPower::Absent, 1020000, 900000, 30000, 120000)==SleepReason::BatteryNoData);
    p.defer(1020000);
    assert(p.update(UsbPower::Unknown, 1020001, {}, 0, 120000)==SleepReason::None);
    assert(p.update(UsbPower::Unknown, 1030000, {}, 0, 120000)==SleepReason::NoData);
    WakePolicy w(UsbPower::Absent);
    assert(w.update(UsbPower::Absent,false,120000)==WakeAction::Wait);
    assert(w.update(UsbPower::Present,false,120001)==WakeAction::Resume);
    WakePolicy u(UsbPower::Present);
    assert(u.update(UsbPower::Present,false,60000)==WakeAction::Wait);
    assert(u.update(UsbPower::Present,false,86400000)==WakeAction::Wait);
    assert(u.update(UsbPower::Unknown,false,86400001)==WakeAction::Wait);
    assert(u.update(UsbPower::Present,false,86400002)==WakeAction::Wait);
    assert(u.update(UsbPower::Absent,false,86400003)==WakeAction::Wait);
    assert(u.update(UsbPower::Present,false,86400004)==WakeAction::Resume);
    assert(u.update(UsbPower::Present,false,86400005)==WakeAction::Wait);
    assert(u.update(UsbPower::Unknown,true,86400006)==WakeAction::Resume);
    CommunicationWindow window;
    assert(!window.allowed(0));window.resume(1000);
    assert(window.allowed(60999));assert(!window.allowed(61000));
    window.resume(70000);window.observe(71000,71000);
    assert(window.allowed(85999));assert(!window.allowed(86000));
    window.observe(71000,90000);assert(!window.allowed(90000));
    window.resume(100000);window.observe(101000,101000);window.park();
    window.observe(102000,102000);assert(!window.allowed(102000));
    FreshConfirmation confirm;
    assert(!confirm.update(100,100)); assert(!confirm.update(100,200));
    assert(!confirm.update(200,200)); assert(confirm.update(300,300));
    assert(!confirm.update({},400)); assert(!confirm.update(500,500));
    LowBatteryPolicy low;
    BatterySnapshot b{BatteryState::Ready,9,false,false,true};
    assert(!low.update(b,1000));assert(!low.update(b,10999));assert(low.update(b,11000));
    b.usb=true;assert(!low.update(b,12000));b.usb=false;assert(!low.update(b,13000));
    b.usb_valid=false;assert(!low.update(b,24000));
    puts("PASS: no-data clock independent of supply, battery polling, dark unknown, confirmation, low battery");
}
