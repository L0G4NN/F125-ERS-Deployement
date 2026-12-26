#include "overtake.hpp"
#include <cassert>
#include <cstring>

namespace {
SwoftySessionState header{};
SwoftyParticipant names[2]{};
SwoftyCarState cars[2]{};
bool fail_read{}, move_clock{};
SwoftyTelemetry api{
    []{return 1;},
    [](SwoftySessionState* out)->int{
        *out=header;
        if(move_clock)header.session_time+=.1f;
        return SWOFTY_ASSET_OK;
    },
    [](uint32_t id,SwoftyCarState* out)->int{
        assert(id<2);
        *out=cars[id];
        return fail_read ? SWOFTY_ASSET_UNAVAILABLE : SWOFTY_ASSET_OK;
    },
    [](uint32_t id,SwoftyParticipant* out)->int{
        assert(id<2);
        *out=names[id];
        return SWOFTY_ASSET_OK;
    }, nullptr
};
}
int main(){
    ers::OvertakeMonitor monitor;
    SwoftyLiveSession s{};
    SwoftyLiveCar c{};
    SwoftyLiveCarDetail d{};
    c.vehicle=d.vehicle=ers::vehicle_slots-1;
    c.participant=71;
    c.flags=SWOFTY_LIVE_CAR_PLAYER;
    d.have=SWOFTY_LIVE_HAVE_IDENTITY;
    d.team_id=5; d.driver_id=256; d.race_number=0; // The 2026 live decoder supplies only team and driver.
    names[1].driver_id=256; names[1].team=5; names[1].race_number=44;
    header.session_type=s.type=15;
    header.participant_count=s.racers=2;
    header.track_length=5000;
    s.track_length_m=5000;
    double clock=0;
    auto sample=[&]{
        monitor.poll(&api,s,clock+=.1);
        return monitor.observe(s.generation,c,&d,.1);
    };
    auto unknown=[&](const char* reason){
        auto r=sample();
        assert(!std::strcmp(r.state,reason) && !r.changed && r.active==-1 && r.available==-1);
    };
#ifdef SWOFTY_CAR_FLAG_OVERTAKE_KNOWN
    constexpr auto known=SWOFTY_CAR_FLAG_OVERTAKE_KNOWN;
    constexpr auto available=SWOFTY_CAR_FLAG_OVERTAKE_AVAILABLE;
    constexpr auto active=SWOFTY_CAR_FLAG_OVERTAKE_ACTIVE;
    header.udp_format=2025;
    header.packets_seen=1u<<16;
    unknown("no_packet");
    header.udp_format=2026;
    header.packets_seen=0;
    unknown("no_packet");
    header.packets_seen=1u<<16;
    unknown("unknown");
    cars[1].flags=known|available;
    unknown("baseline");
    cars[0].flags=known|active;
    unknown("unconfirmed");
    cars[1].flags=known|active;
    auto r=sample();
    assert(r.changed && r.available==0 && r.active==1 && r.active_delta==1 && r.slot==1 && r.number==44);
    assert(sample().active==1 && sample().active==1);
    for(int i=0;i<300;++i){
        header.session_time+=.1f;
        cars[1].flags^=SWOFTY_CAR_FLAG_DRS_ALLOWED;
        unknown("unconfirmed");
    }
    cars[1].flags=known;
    r=sample();
    assert(r.changed && r.active==0 && r.active_delta==-1 && r.available==0);
    cars[1].flags=known|available;
    r=sample();
    assert(r.changed && r.active_delta==0 && r.available==1);
    clock+=1;
    cars[1].flags|=active;
    unknown("baseline");
    d.race_number=45;
    unknown("identity");
    d.race_number=44;
    names[0]=names[1];
    unknown("ambiguous");
    names[0]={};
    ++d.driver_id;
    unknown("identity");
    --d.driver_id;
    unknown("baseline");
    ++c.participant;
    cars[1].flags=known;
    unknown("baseline");
    ++s.generation;
    cars[1].flags=known|available;
    unknown("baseline");
    cars[1].flags=known|active|available;
    r=sample();
    assert(r.changed && r.active==1 && r.available==1);
    monitor.forget(c.vehicle);
    unknown("baseline");
    fail_read=true;
    unknown("gap");
    fail_read=false;
    move_clock=true;
    unknown("gap");
    move_clock=false;
    unknown("baseline");
    header.track_length=4100;
    unknown("session");
    header.track_length=5000;
    header.participant_count=s.racers=25;
    unknown("session");
    header.participant_count=s.racers=2;
    monitor.poll(nullptr,s,clock);
    assert(monitor.observe(s.generation,c,&d,.1).active==-1);
#else
    unknown("legacy");
#endif
}
