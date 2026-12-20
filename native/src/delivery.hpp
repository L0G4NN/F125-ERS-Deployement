#pragma once
#include "strategy.hpp"
#include "sections.hpp"
#include <limits>

namespace ers {
// Qualifying can start a timed lap without incrementing the game's lap
// number. Only accept a continuous, physically plausible forward crossing.
inline bool flying_start(int prior,int lap,double from,double to,double length,
                         double speed,double dt){
    const double travel=(1.-from+to)*length;
    return prior==lap && lap>=0 && from>=.985 && from<1 && to>=0 && to<.015 &&
           speed>10 && speed<=120 && dt>0 && dt<=.25 && length>0 &&
           travel>=0 && travel<=speed*dt*1.6+3.;
}

struct DeliverySample {
    int lap,raw,gear;
    StrategyMode strategy;
    double position,speed,step,power,maximum,throttle,brake,surplus,left;
};

// Per vehicle and session. A hotlap/medium interval remains useful even
// when another part of this lap was driven in Overtake. No stock training.
class DeliveryMap {
    struct Band {unsigned n{}; double mean{};};
    struct Evidence {int lap=-1; unsigned visits{};};
    struct Channel {
        std::array<std::array<Band,22>,8> bands{};
        std::array<Evidence,road_cells> weak{};
        std::bitset<road_cells> confirmed{};
    };
    std::array<Channel,2> channels{};
    std::optional<DeliverySample> prior;
    double previous_cell=-1, low_s{};
    static bool usable(const DeliverySample& s){
        return (s.raw==1 || s.raw==3) && s.gear>=1 && s.gear<=8 &&
            s.strategy!=StrategyMode::charge && s.lap>=0 && s.position>=0 && s.position<1 &&
            s.speed>=50 && s.speed<=120 && s.step>0 && s.step<=.25 &&
            s.throttle>=.95 && s.throttle<=1 && s.brake>=0 && s.brake<=.02 &&
            s.surplus>.1 && s.maximum>0 && std::isfinite(s.maximum) &&
            s.power>=0 && std::isfinite(s.power) && s.left>s.maximum*.5 && std::isfinite(s.left);
    }
public:
    static constexpr double unknown=std::numeric_limits<double>::quiet_NaN();
    double expected_w=unknown;
    unsigned samples{};
    void interrupt(){prior.reset();low_s=0;previous_cell=-1;samples=0;expected_w=unknown;}
    void command(double cell){previous_cell=cell;}
    unsigned weak_cells(int mode) const {
        return mode==1 || mode==3 ? unsigned(channels[mode==3].confirmed.count()) : 0;
    }
    void observe(const DeliverySample& s){
        if(!usable(s)){interrupt();return;}
        auto& ch=channels[s.raw==3];
        auto& b=ch.bands[s.gear-1][unsigned(s.speed*3.6/20.)];
        // Publish only evidence already available before this observation.
        samples=b.n;
        expected_w=b.n>=3 ? s.maximum*b.mean : unknown;
        const bool stable=prior && prior->lap==s.lap && prior->gear==s.gear &&
            prior->raw==s.raw && prior->strategy==s.strategy &&
            prior->maximum==s.maximum && s.position>prior->position &&
            s.position-prior->position<=.015 && previous_cell>=.95 && previous_cell<=1;
        prior=s;
        const double cell=previous_cell;
        previous_cell=-1;
        if(!stable){low_s=0;return;}
        const double ratio=std::min(1.,s.power/(s.maximum*cell));
        b.n=std::min(b.n+1,32u);
        b.mean+=(ratio-b.mean)/b.n;
        const unsigned i=unsigned(s.position*road_cells);
        auto& e=ch.weak[i];
        low_s=s.power<1000 ? low_s+s.step : 0.;
        if(ratio>.25){e={};ch.confirmed.reset(i);}
        if(low_s>=.5 && e.lap!=s.lap){
            e.visits=e.lap==s.lap-1 ? e.visits+1 : 1;
            e.lap=s.lap;
            ch.confirmed.set(i,e.visits>=2);
        }
    }
    // Move at most 15% of pacing demand forward on the SAME straight.
    // No credit for speculative recovery, or for a different native mode.
    double factor(const Circuit& circuit,double length,double horizon) const {
        if(!prior || !(horizon>0) || !(expected_w>=prior->maximum*.35) ||
           prior->power<prior->maximum*.25)return 1.;
        const auto& ch=channels[prior->raw==3];
        if(ch.confirmed.none())return 1.;
        auto recent=ch.confirmed;
        for(unsigned i=0;i<road_cells;++i)
            if(recent[i] && ch.weak[i].lap<prior->lap-1)recent.reset(i);
        const double effective=circuit.horizon(prior->position,length,prior->speed,recent);
        return effective>0 ? std::clamp(horizon/effective,1.,1.15) : 1.;
    }
};
}
