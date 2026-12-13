#include "strategy.hpp"
#include <cassert>
#include <string_view>

int main(){
    using namespace ers;
    auto close=[](double a,double b){return std::abs(a-b)<1e-6;};
    OpportunityLap zero;
    zero.record(0.,.01,.01,.1,1.,0.,0.,0.,350000,false);
    assert(zero.reference_j==35000 && zero.observed_j==0);
    zero.record(.01,.02,.01,.1,1.,0.,0.,0.,350000,true);
    assert(zero.reference_j==35000 && zero.observed_j==0);
    OpportunityLap line;
    // Split one braking interval over two cells, then ignore a non-braking rise.
    line.record(0.,2./road_cells,2./road_cells,.1,0.,.8,20000,0.,350000,true);
    line.record(0.,1./road_cells,1./road_cells,.1,1.,0.,99999,100000,350000,true);
    assert(close(line.recovered_j[0],10000) && close(line.recovered_j[1],10000));
    assert(line.reference_j==0 && line.observed_j==0);

    Learner learner;
    // Four line crossings, three accepted laps. Each has 32 x 10 kJ
    // of recovery and a separate 32-cell partial-throttle section.
    for(int step=0;step<=4*128;++step){
        const int i=step%128;
        const double energy=2000000.+10000.*std::clamp(i-64,0,32);
        const bool braking=i>=64 && i<96;
        const bool straight=i<32 || i>=96;
        const double pedal=braking ? 0. : straight ? 1. : .7;
        learner.feed({step/128,1,i/128.,energy,4000000,.1,straight,true,pedal,
                      braking ? 1. : 0.,1000,350000});
        if(step<512)assert(!learner.priorities[1].remaining(0.,1.,true,350000));
    }
    assert(learner.stock_modes[1].count==0 && learner.modes[1].count==3);
    assert(!learner.priorities[3].remaining(0.,1.,true,350000));
    const auto& profile=learner.priorities[1];
    const auto early=profile.remaining(0.,1.,true,350000);
    const auto late=profile.remaining(30./128,1.,true,350000);
    assert(early && late && early->weight>1.2 && late->weight<.8);
    assert(close(early->recovery_credit_j,256000));
    assert(close(profile.remaining(80./128,0.,false,350000)->recovery_credit_j,128000));
    assert(profile.remaining(96./128,1.,true,350000)->recovery_credit_j==0);
    assert(!profile.remaining(1.,1.,true,350000));
    assert(early->weighted_demand_j>late->weighted_demand_j);
    StrategyInput in{StrategyMode::race,{.15,.80,.30},0.,4657,80,1600000,4000000,0,350000,1,0,.1,true};
    const auto plan=[&](){
        return plan_strategy(in,nullptr,&learner.modes[1],&profile).value();
    };
    const auto long_run=plan();
    assert(close(long_run.scale,400000./(long_run.straight->horizon_s*350000)));
    // Use a shorter horizon to isolate the uncapped weighting calculation.
    in.lap_length_m=512;
    const auto race=plan();
    assert(race.allocation && race.straight && std::string_view(race.budget_source)=="weighted_lap");
    assert(close(race.lap_budget_j,656000));
    assert(close(race.scale,656000*early->weight/early->weighted_demand_j));
    assert(race.straight->budget_j>0 && race.straight->budget_j<race.lap_budget_j);
    in.on_straight=false;
    const auto fast=plan();
    in.throttle=.72;
    const auto corner=plan();
    assert(fast.allocation->weight==.42 && corner.allocation->weight==.22);
    assert(corner.scale<fast.scale && fast.scale<race.scale);
    in.brake=.5;
    assert(plan().scale==0);
    in.brake=0;
    in.throttle=1;
    in.on_straight=true;
    in.mode=StrategyMode::qualify;
    assert(plan().scale>race.scale);
    in.mode=StrategyMode::charge;
    assert(plan().scale==0 && !plan().allocation);
    in.mode=StrategyMode::race;
    in.store_j=1200000;
    assert(plan().scale<1e-12 && plan().straight->budget_j==0);
    in.store_j=1200350;
    assert(close(plan().scale,350./(race.straight->horizon_s*350000)));
    in.on_straight=false;
    assert(close(plan().scale,.01));
    in.on_straight=true;
    in.store_j=4000000;
    assert(plan().scale==1);
    learner.reset();
    assert(!plan().allocation);

    // Known stock output calibrates native demand. A controlled lap with
    // suppressed power must not shrink it again.
    OpportunityLap stock;
    stock.record(0.,.01,.01,.1,1.,0.,0.,175000,350000,false);
    std::array<uint16_t,road_cells> votes{};
    votes[0]=3;
    PriorityProfile measured;
    for(unsigned n=0;n<3;++n)measured.add(stock,votes,3);
    const auto calibrated=measured.remaining(0.,1.,true,350000);
    assert(calibrated && close(calibrated->weighted_demand_j,17500*.78125+17500*.21875*.42));
    stock.reference_j=stock.observed_j=0.;
    measured.add(stock,votes,4);
    assert(close(measured.remaining(0.,1.,true,350000)->weighted_demand_j,calibrated->weighted_demand_j));
}
