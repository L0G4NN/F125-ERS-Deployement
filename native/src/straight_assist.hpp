#pragma once
#include "strategy.hpp"

namespace ers {
// A fraction of the gear table, before the game's track factor. Never a power override.
struct StraightAssist {
    double recovery_s{};
    bool reported{};
    int gear{}, mode{};
    // A gear change or mode switch starts a new observation window.
    void select(int next_gear,int next_mode){
        if(gear!=next_gear || mode!=next_mode){
            *this={};
            gear=next_gear;
            mode=next_mode;
        }
    }
    bool observe(bool straight,double speed,double throttle,double deploy,double harvest,double dt){
        if(!straight || speed<50 || !(throttle>=0.95 && throttle<=1) || !(deploy>=0 && deploy<1000) ||
           !(harvest>=10000 && std::isfinite(harvest)) || !(dt>0 && dt<=0.25)){
            recovery_s=0;
            reported=false;
            return false;
        }
        recovery_s+=dt;
        if(reported || recovery_s+1e-9<0.5)return false;
        reported=true;
        return true;
    }
    static float floor(StrategyMode mode,const StrategyPlan& plan,bool straight,double speed,
                       double throttle,double capacity_j,double max_w) {
        if(!straight || !(speed>=50 && std::isfinite(speed)) || !(throttle>=0.95 && throttle<=1) ||
           mode==StrategyMode::charge || plan.reserve_limited || !(plan.scale>0 && plan.scale<=1) ||
           !(plan.soc>plan.setpoints.finish && plan.soc<=1.) ||
           !(max_w>0 && std::isfinite(max_w)) || !(capacity_j>0 && std::isfinite(capacity_j)))return 0;
        const double seconds=capacity_j*(plan.soc-plan.setpoints.finish)/max_w;
        // Progressive assistance at low surplus and while accelerating past 180 km/h.
        const double factor=mode==StrategyMode::race ? std::min(1.,0.55+0.15*seconds) : 1.;
        return float(plan.scale*factor*std::min({1.,seconds,(speed-50.)/5.}));
    }
    // Hold a rising request inside a 1 percentage point noise band. Never delay a cut.
    static float quantize(double request,float prior) {
        const auto steps=std::floor(20.*request+1e-9);
        const auto next=float(steps/20.);
        return next<1 && next>prior && next-prior<0.051f && request-next<0.01 ? prior : next;
    }
};
}
