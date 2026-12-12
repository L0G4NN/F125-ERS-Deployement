#include "strategy.hpp"
#include <cassert>
#include <limits>
#include <string_view>

int main() {
    using ers::QualifyingPhase;
    using ers::StrategyMode;
    using ers::StrategySession;
    const auto equal_joules=[](double measured,double expected) {
        return std::abs(measured-expected)<1e-6;
    };

    assert(ers::strategy_mode(0)==StrategyMode::charge);
    assert(ers::strategy_mode(1)==StrategyMode::race);
    assert(ers::strategy_mode(2)==StrategyMode::qualify);
    assert(!ers::strategy_mode(3));
    ers::Trajectory path;
    assert(path.target(3,StrategyMode::race,0.,.75,.25,4e6)==.75);
    assert(path.target(3,StrategyMode::race,.5,.6,.25,4e6)==.5);
    assert(path.target(3,StrategyMode::qualify,.6,.55,.05,4e6)==.55);
    assert(path.target(4,StrategyMode::qualify,0.,.7,.05,4e6)==.7);
    assert(path.target(4,StrategyMode::qualify,.3,.35,.05,3e6)==.35);
    for(auto [error,factor] : {std::pair{-.10,.8},{-.05,.9},{.02,1.},{.05,1.075},{.10,1.15},{.2,1.3},{.3,2.}})
        assert(equal_joules(ers::paced_request(.5,error),factor*.5));
    ers::StrategyInput final_run{StrategyMode::qualify,{},.99,5891,82,800000,4e6,0,350000,1,0,.1,true};
    assert(ers::plan_strategy(final_run)->scale==1);
    final_run.position=.1;
    assert(ers::plan_strategy(final_run)->scale<.5);
    final_run.trajectory=.1;
    assert(ers::plan_strategy(final_run)->scale>.45);
    final_run.trajectory=std::numeric_limits<double>::quiet_NaN();
    assert(!ers::plan_strategy(final_run));
    const auto race=ers::strategy_setpoints(StrategyMode::race,{});
    const auto charge=ers::strategy_setpoints(StrategyMode::charge,{});
    const auto qualify=ers::strategy_setpoints(StrategyMode::qualify,{});
    assert(race && race->minimum==0.05 && race->maximum==0.80 && race->finish==0.25);
    assert(charge && charge->finish==race->maximum);
    assert(qualify && qualify->finish==race->minimum);
    assert(ers::strategy_setpoints(StrategyMode::race,{0.25,0.60,0.20})->finish==0.25);
    assert(ers::strategy_setpoints(StrategyMode::race,{0.25,0.60,0.90})->finish==0.60);
    assert(!ers::strategy_setpoints(StrategyMode::race,{0.80,0.80,0.50}));

    ers::AiStrategyState first, second;
    const auto racing=[&](ers::AiStrategyState& state,double soc,ers::SocSetpoints setpoints={}) {
        return ers::ai_strategy(state,StrategySession::race,QualifyingPhase::unknown,soc,setpoints);
    };
    assert(racing(first,0.05)==StrategyMode::charge);
    assert(racing(second,0.20)==StrategyMode::race);
    assert(racing(first,0.20)==StrategyMode::charge);
    assert(racing(first,0.30)==StrategyMode::race);
    assert(racing(first,0.29)==StrategyMode::race);
    const ers::SocSetpoints collapsed_finish{0.25,0.75,0.25};
    assert(racing(first,0.25,collapsed_finish)==StrategyMode::charge);
    assert(racing(first,0.26,collapsed_finish)==StrategyMode::charge);
    assert(racing(first,0.50,collapsed_finish)==StrategyMode::race);
    const auto qualifying=[&](QualifyingPhase phase) {
        return ers::ai_strategy(first,StrategySession::qualifying,phase,0.60,{});
    };
    assert(qualifying(QualifyingPhase::out_lap)==StrategyMode::charge);
    assert(qualifying(QualifyingPhase::flying_lap)==StrategyMode::qualify);
    assert(qualifying(QualifyingPhase::in_lap)==StrategyMode::charge);
    assert(!qualifying(QualifyingPhase::unknown));
    assert(racing(first,0.20)==StrategyMode::race);

    ers::StrategyInput in{
        .mode=StrategyMode::race,
        .setpoints={.15,.80,.30}, // Existing profiles retain their configured values.
        .position=0.02, .lap_length_m=6400, .speed_mps=80,
        .store_j=2e6, .capacity_j=4e6,
        .native_deploy_w=150000, .native_max_deploy_w=200000,
        .throttle=1, .brake=0, .step_s=0.1, .on_straight=true
    };
    const auto plan=[&](StrategyMode mode,const ers::EnergyStats* model=nullptr,
                        const ers::EnergyStats* road=nullptr) {
        in.mode=mode;
        return ers::plan_strategy(in,model,road).value();
    };
    const auto first_lap=plan(StrategyMode::race);
    const auto qualifying_lap=plan(StrategyMode::qualify);
    assert(std::string_view(first_lap.budget_source)=="soc_taper" && !first_lap.corner_adjusted);
    assert(!first_lap.map && !first_lap.straight);
    assert(std::abs(first_lap.scale-0.8)<1e-9);
    assert(qualifying_lap.scale==1 && qualifying_lap.scale>first_lap.scale);
    assert(plan(StrategyMode::charge).scale==0);
    in.throttle=0.8;
    assert(plan(StrategyMode::race).corner_adjusted);
    assert(plan(StrategyMode::race).scale<first_lap.scale);
    assert(plan(StrategyMode::qualify).scale<qualifying_lap.scale);
    in.throttle=1;
    in.brake=0.05;
    assert(plan(StrategyMode::race).scale<first_lap.scale);
    in.brake=0;
    in.native_deploy_w=0;
    assert(plan(StrategyMode::race).scale==first_lap.scale);
    in.native_deploy_w=200;
    assert(plan(StrategyMode::race).scale==first_lap.scale);
    in.on_straight=false;
    in.store_j=3.6e6;
    assert(plan(StrategyMode::race).scale==1 && plan(StrategyMode::qualify).scale==1);
    in.on_straight=true;

    in.store_j=2.24e6;
    assert(plan(StrategyMode::race).scale==1);
    in.store_j=3.21e6;
    assert(std::abs(plan(StrategyMode::charge).scale-0.5)<1e-9);
    in.store_j=1.24e6;
    assert(std::abs(plan(StrategyMode::race).scale-0.04)<1e-9);
    in.store_j=1.2e6;
    assert(plan(StrategyMode::race).scale==0);
    assert(plan(StrategyMode::qualify).scale>0);
    in.store_j=640000;
    assert(std::abs(plan(StrategyMode::qualify).scale-0.01/0.325)<1e-9);
    in.store_j=600000;
    assert(plan(StrategyMode::qualify).scale==0);

    ers::EnergyStats road;
    road.count=2;
    road.straight_votes.fill(0);
    for(unsigned i=0;i<8;++i)road.straight_votes[i]=2;
    in.store_j=2e6;
    for(unsigned count:{1u,2u}){
        road.count=count;
        for(unsigned i=0;i<8;++i)road.straight_votes[i]=count;
        auto early=plan(StrategyMode::race,nullptr,&road);
        assert(early.straight && !early.map && !early.allocation);
        assert(std::string_view(early.budget_source)=="provisional_geometry");
    }
    road.count=3;
    road.mean.fill(-100000); // Geometry-only history may include controlled net energy.
    const auto short_straight=plan(StrategyMode::race,nullptr,&road);
    assert(!short_straight.map && short_straight.straight);
    assert(short_straight.straight->length_m==400);
    assert(equal_joules(short_straight.straight->budget_j,800000));
    for(unsigned i=0;i<40;++i)road.straight_votes[i]=2;
    const auto long_straight=plan(StrategyMode::race,nullptr,&road);
    assert(long_straight.straight && long_straight.straight->length_m==2000);
    assert(std::string_view(long_straight.budget_source)=="straight_budget");
    assert(long_straight.scale<short_straight.scale);
    in.throttle=0.89;
    assert(!plan(StrategyMode::race,nullptr,&road).straight);
    in.throttle=1;

    // Two equally long straight windows before the line. Only the last one crosses it.
    ers::EnergyStats split_road=road;
    split_road.straight_votes.fill(0);
    for(unsigned i=8;i<16;++i)split_road.straight_votes[i]=2;
    for(unsigned i=120;i<128;++i)split_road.straight_votes[i]=2;
    for(unsigned i=0;i<4;++i)split_road.straight_votes[i]=2;
    in.position=8./128;
    const auto early=plan(StrategyMode::race,nullptr,&split_road);
    const auto early_quali=plan(StrategyMode::qualify,nullptr,&split_road);
    assert(early.straight && early.straight->length_m==400 && equal_joules(early.straight->budget_j,400000));
    assert(early_quali.straight && equal_joules(early_quali.straight->budget_j,700000));
    in.position=12./128;
    in.store_j-=early.straight->budget_j/2;
    const auto halfway=plan(StrategyMode::race,nullptr,&split_road);
    assert(halfway.straight && equal_joules(halfway.straight->budget_j,200000));
    in.position=120./128;
    in.store_j-=halfway.straight->budget_j;
    const auto late=plan(StrategyMode::race,nullptr,&split_road);
    assert(late.straight && late.straight->length_m==600 && late.straight->horizon_s==5);
    assert(equal_joules(late.straight->budget_j,400000));
    assert(equal_joules(early.straight->budget_j+late.straight->budget_j,short_straight.straight->budget_j));
    in.position=0.02;

    ers::EnergyStats model;
    model.count=3;
    model.mean[0]=100000;
    model.mean[2]=-400000;
    in.store_j=1e6;
    assert(plan(StrategyMode::race).scale==0);
    const auto with_model=plan(StrategyMode::race,&model,&road);
    assert(with_model.map && with_model.straight && with_model.scale>0);
    assert(with_model.map->end_store_j.back()>=1.2e6);
    in.store_j=540000;
    assert(plan(StrategyMode::race,&model,&road).scale==0);
    in.store_j=2e6;
    assert(std::string_view(plan(StrategyMode::race,&model).budget_source)=="section_budget");

    // Heavy braking in the same bin hides a straight's deployment in net
    // energy. The remaining bins consume all forecast surplus at 90% SOC.
    ers::EnergyStats mixed;
    mixed.count=3;
    mixed.mean.fill(160000);
    mixed.mean[0]=-150000;
    for(unsigned i=0;i<ers::road_cells;++i)if(i%32<8)mixed.straight_votes[i]=3;
    in.position=0;
    in.store_j=3.6e6;
    in.native_max_deploy_w=350000;
    const auto high=plan(StrategyMode::race,&mixed);
    assert(high.map && high.straight && high.map->net_j[0]==0);
    assert(std::string_view(high.budget_source)=="straight_headroom");
    assert(equal_joules(high.straight->budget_j,1000000));
    assert(equal_joules(high.straight->target_w,200000));
    assert(std::abs(high.scale-200./350)<1e-9);
    assert(plan(StrategyMode::qualify,&mixed).scale>high.scale);

    ers::OpportunityLap opportunities;
    opportunities.full_s.fill(2.);
    opportunities.recovered_j[10]=500000;
    ers::PriorityProfile nearby, downstream;
    for(unsigned i=0;i<3;++i)nearby.add(opportunities,mixed.straight_votes,mixed.count);
    opportunities.recovered_j[10]=0;
    opportunities.recovered_j[60]=500000;
    for(unsigned i=0;i<3;++i)downstream.add(opportunities,mixed.straight_votes,mixed.count);
    in.store_j=3e6;
    in.mode=StrategyMode::race;
    const auto near=ers::plan_strategy(in,&mixed,&mixed,&nearby).value();
    const auto far=ers::plan_strategy(in,&mixed,&mixed,&downstream).value();
    assert(equal_joules(near.lap_budget_j,far.lap_budget_j));
    assert(std::string_view(near.budget_source)=="weighted_headroom");
    assert(std::string_view(far.budget_source)=="weighted_lap");
    assert(near.scale>far.scale);
    in.mode=StrategyMode::qualify;
    const auto quali=ers::plan_strategy(in,&mixed,&mixed,&nearby).value();
    assert(quali.scale>near.scale);
    in.brake=0.1;
    assert(ers::plan_strategy(in,&mixed,&mixed,&nearby)->scale==0);
    in.brake=0;
    in.store_j=1.2e6;
    // A fused subtract can leave a few picoujoules at the target.
    const auto at_finish=plan(StrategyMode::race,&mixed);
    assert(at_finish.straight && equal_joules(at_finish.straight->budget_j,0.));
    assert(at_finish.scale>=0 && at_finish.scale<1e-12);
    assert(plan(StrategyMode::charge,&mixed).scale==0);
    // A partial last cell does not force a sudden cut just because it
    // ends before the next poll. Keep spreading energy over known metres.
    in.position=399./6400;
    in.store_j=3.6e6;
    const auto tail=plan(StrategyMode::race,nullptr,&mixed);
    assert(tail.straight && tail.straight->horizon_s<in.step_s);
    assert(equal_joules(tail.straight->target_w,350000));

    in.position=0.99;
    in.store_j=1.2e6;
    model.mean.back()=100000;
    assert(plan(StrategyMode::race,&model,&road).scale==0);
    in.store_j=2e6;
    in.native_max_deploy_w=20e6; // The step can consume more than the 0.8 MJ above target.
    assert(plan(StrategyMode::race).reserve_limited);
    in.store_j=std::numeric_limits<double>::quiet_NaN();
    assert(!ers::plan_strategy(in,&model,&road));
    in.store_j=1.2e6;
    in.native_max_deploy_w=0;
    assert(!ers::plan_strategy(in,&model,&road));
}
