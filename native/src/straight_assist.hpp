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
           mode==StrategyMode::charge || plan.reserve_limited || plan.scale!=1. ||
           !(plan.soc>plan.setpoints.finish && plan.soc<=1.) ||
           !(max_w>0 && std::isfinite(max_w)) || !(capacity_j>0 && std::isfinite(capacity_j)))return 0;
        // Require at least one second of full power in hand above the finish reserve.
        const double surplus=capacity_j*(plan.soc-plan.setpoints.finish);
        if(surplus<max_w)return 0;
        if(mode==StrategyMode::qualify)return 1.f;
        // Spend more when the store is near saturation. Use a few discrete levels
        // to keep the core from flushing every vehicle table on each sample.
        if(plan.soc>=plan.setpoints.maximum)return 0.90f;
        if(plan.soc>=plan.setpoints.finish+0.35)return 0.75f;
        return 0.60f;
    }
};
}
