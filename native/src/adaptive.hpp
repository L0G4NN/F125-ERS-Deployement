#pragma once
#include "strategy.hpp"
#include "sections.hpp"

namespace ers {
// Per vehicle. Track delayed output only across consecutive verified commands.
// Do not integrate a positive error into an ever increasing power request.
struct Response {
    int gear{},raw{};
    StrategyMode mode{};
    double cell=-1, lag_s=1.5, tail_s{}, blocked_s{}, overshoot_w{};
    bool holding{}, after_overtake{};
    double delivery=1.;
    std::array<std::bitset<road_cells>,2> refused{};
    const auto& refusals(int m) const {return refused[m==3];}
    void release(bool overtake=false){
        after_overtake=overtake;
        cell=-1;holding=false;delivery=1.;
        tail_s=blocked_s=overshoot_w=0;
    }
    void interrupt(){*this={};}
    void command(int g,int m,StrategyMode selected,double applied){
        gear=g;raw=m;mode=selected;cell=applied;
    }
    void adjust(StrategyPlan& plan,const StrategyInput& in,int g,int m,double harvest,
                double horizon){
        const auto power=in.native_deploy_w, maximum=in.native_max_deploy_w;
        const bool stable=cell>=0 && gear==g && raw==m && mode==in.mode && g>=1 && g<=8;
        const bool full=in.throttle>=.95 && in.brake<=.02;
        if(!stable || !full){tail_s=blocked_s=overshoot_w=0;delivery=1.;}
        else {
            const bool residual=cell==0 && power>10000;
            tail_s=residual ? tail_s+in.step_s : 0;
            if(residual)lag_s=std::clamp(std::max(lag_s,tail_s+.25),1.5,2.5);
            blocked_s=cell>=.95 && power<1000 && harvest>=10000 ? blocked_s+in.step_s : 0;
            const unsigned i=unsigned(in.position*road_cells);
            if(blocked_s>=.5 && plan.soc>plan.setpoints.finish+.1)refused[m==3].set(i);
            if(power>50000)refused[m==3].reset(i);
            overshoot_w=std::max(0.,power-maximum*cell);
            // Only relax pacing for measured positive delivery, never for
            // a refused request. A gear or mode change clears this estimate.
            if(cell>=.15 && power>10000)
                delivery=std::lerp(delivery,std::clamp(power/(maximum*cell),.7,1.),.2);
            else delivery=1.;
        }
        if(mode!=in.mode || raw!=m || !full)holding=false;
        if(in.mode==StrategyMode::charge)return;
        const double available=std::min(std::max(0.,plan.soc-plan.setpoints.finish)*in.capacity_j,
                                        std::max(0.,in.deploy_left_j));
        // Overtake is outside our authority. Allow extra decay time on
        // re-entry until the high-output interval has ended.
        if(!full || power<maximum*.5)after_overtake=false;
        const double delay=after_overtake ? std::max(2.,lag_s) : lag_s;
        const double pending=std::max(0.,power)*(delay+in.step_s);
        if(available<=pending && power>10000)holding=true;
        if(available>pending+maximum*.45 && power<10000)holding=false;
        double cap=holding ? 0. : std::clamp((available-pending)/(maximum*.75),0.,1.);
        // On long runs protect charge for the fast part, even at full throttle
        // through a bend where the straight-only actuator is unavailable.
        const double paced=full && horizon>0 ? available/(maximum*horizon*delivery) : 1.;
        cap=std::min(cap,paced);
        if(overshoot_w>maximum*.1 && available<maximum*3.)
            cap=std::min(cap,std::max(0.,plan.scale-.35*overshoot_w/maximum));
        if(cap<plan.scale){
            plan.scale=cap;
            plan.reserve_limited|=holding;
            plan.budget_source=holding ? "residual_cut" : cap==paced ? "shared_run" : "response_cap";
            if(plan.straight)plan.straight->target_w=std::min(plan.straight->target_w,cap*maximum);
        }
    }
};
}
