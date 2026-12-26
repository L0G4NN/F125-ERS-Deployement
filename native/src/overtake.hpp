#pragma once
#include "vehicle_slots.hpp"
#include <array>
#include <cmath>

namespace ers {
struct OvertakeReading {
    const char* state="absent";
    int slot=-1, available=-1, active=-1;
    bool changed=false;
    int active_delta=0;
    unsigned number=0;
};

// The table has no packet-16 clock. Only a change to the driver's own
// Overtake bits proves a new observation. A frame or packets_seen cannot.
class OvertakeMonitor {
    struct Key {
        uint32_t generation, participant, slot, team, driver, number, role;
        bool operator==(const Key&) const = default;
    };
    struct Prior {
        Key key{};
        uint32_t bits{};
        double poll{}, change{-1}, age{};
        bool present{};
    };
    struct Entry {
        SwoftyParticipant person{};
        uint32_t bits{};
    };
    std::array<Entry,24> entries{};
    std::array<Prior,vehicle_slots> history{};
    unsigned count{};
    double now{};
    float session_time{};
    const char* unavailable="absent";

    void fail(const char* reason) {
        count=0;
        unavailable=reason;
        history={};
    }

public:
    void clear() { fail("absent"); }
    void forget(unsigned id) { if(id<history.size())history[id]={}; }

    void poll(const SwoftyTelemetry* api,const SwoftyLiveSession& live,double seconds) {
#ifdef SWOFTY_CAR_FLAG_OVERTAKE_KNOWN
        SwoftySessionState a{}, b{};
        if(!api || !api->available || !api->session || !api->participant || !api->car ||
           !api->available() || api->session(&a)!=SWOFTY_ASSET_OK)
            return fail("absent");
        if(a.udp_format!=2026 || !(a.packets_seen & (1u<<16)))return fail("no_packet");
        if(!a.participant_count || a.participant_count>entries.size() || a.participant_count!=live.racers ||
           a.session_type!=live.type || !(std::abs(double(a.track_length)-live.track_length_m)<=2) ||
           !std::isfinite(a.session_time) || !std::isfinite(seconds))return fail("session");
        for(unsigned i=0;i<a.participant_count;++i) {
            SwoftyCarState car{};
            auto& e=entries[i];
            if(api->participant(i,&e.person)!=SWOFTY_ASSET_OK || api->car(i,&car)!=SWOFTY_ASSET_OK)
                return fail("gap");
            e.bits=car.flags & (SWOFTY_CAR_FLAG_OVERTAKE_KNOWN |
                SWOFTY_CAR_FLAG_OVERTAKE_AVAILABLE | SWOFTY_CAR_FLAG_OVERTAKE_ACTIVE);
        }
        if(api->session(&b)!=SWOFTY_ASSET_OK || a.session_time!=b.session_time ||
           a.session_type!=b.session_type || a.track_length!=b.track_length || a.udp_format!=b.udp_format ||
           a.participant_count!=b.participant_count || a.packets_seen!=b.packets_seen)
            return fail("gap");
        if(count!=a.participant_count || a.session_time<session_time)history={};
        session_time=a.session_time;
        now=seconds;
        count=a.participant_count;
#else
        (void)api; (void)live; (void)seconds;
        fail("legacy");
#endif
    }

    OvertakeReading observe(uint32_t gen,const SwoftyLiveCar& car,const SwoftyLiveCarDetail* detail,double step) {
        if(!count)return {unavailable};
#ifdef SWOFTY_CAR_FLAG_OVERTAKE_KNOWN
        const auto id=car.vehicle;
        if(id>=history.size())return {"identity"};
        auto& old=history[id];
        auto reject=[&](const char* why){old={};return OvertakeReading{why};};
        if(!detail || detail->vehicle!=id || !(detail->have & SWOFTY_LIVE_HAVE_IDENTITY) ||
           detail->driver_id==255 || detail->driver_id==65535 || detail->team_id==65535)return reject("identity");
        // UDP packet indices can differ from both vehicle and participant IDs.
        // In 1.13.54 live_udp.hpp deliberately leaves 2026 race_number at
        // zero. Require a unique driver/team pair and check any supplied number.
        int match=-1;
        for(unsigned i=0;i<count;++i){
            const auto& who=entries[i].person;
            if(who.driver_id!=detail->driver_id || who.team!=detail->team_id)continue;
            if(match!=-1)return reject("ambiguous");
            match=int(i);
        }
        if(match<0)return reject("identity");
        const auto number=entries[match].person.race_number;
        if(!number || number==255 || (detail->race_number && number!=detail->race_number))
            return reject("identity");
        const auto bits=entries[match].bits;
        if(!(bits & SWOFTY_CAR_FLAG_OVERTAKE_KNOWN))return reject("unknown");
        const Key key{gen,car.participant,unsigned(match),detail->team_id,detail->driver_id,
            number,unsigned(car.flags & (SWOFTY_LIVE_CAR_PLAYER|SWOFTY_LIVE_CAR_AI_DRIVING))};
        if(!old.present || old.key!=key || !(step>0 && step<=.25) ||
           !(now>=old.poll && now-old.poll<=.25)){
            old={key,bits,now,-1,0,true};
            return {"baseline",match};
        }
        const bool changed=old.bits!=bits;
        const int active=int(bool(bits & SWOFTY_CAR_FLAG_OVERTAKE_ACTIVE));
        const int delta=active-int(bool(old.bits & SWOFTY_CAR_FLAG_OVERTAKE_ACTIVE));
        old.poll=now;
        old.bits=bits;
        if(changed){ old.change=now; old.age=0; }
        else old.age+=step;
        if(old.change<0 || old.age>.25 || now-old.change>.25)return {"unconfirmed",match};
        return {changed?"changed":"recent",match,int(bool(bits & SWOFTY_CAR_FLAG_OVERTAKE_AVAILABLE)),
                active,changed,delta,number};
#else
        (void)gen; (void)car; (void)detail; (void)step;
        return {"legacy"};
#endif
    }
};
}
