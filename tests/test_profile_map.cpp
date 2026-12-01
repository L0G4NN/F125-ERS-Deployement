#include "straight_plan.hpp"
#include <cassert>
#include <limits>

int main(){
    ers::EnergyStats history;
    history.mean[0]=300;
    history.mean[1]=-100;
    history.mean[2]=300;
    auto plan=[&](double charge,double pos=0.,double floor=.15,double finish=.30){
        return ers::plan_map(history,pos,charge,1000,floor,finish);
    };
    assert(!plan(500));
    history.count=3;
    const auto high=plan(900);
    assert(high && high->net_j[0]==300 && high->net_j[1]==-100 && high->end_store_j.back()==400);
    const auto lower=plan(500);
    assert(lower && lower->net_j[0]==150 && lower->net_j[2]==150 && lower->end_store_j.back()==300);
    assert(lower->finish_shortfall_j==0);
    const auto low=plan(50);
    assert(low && low->net_j[0]==0 && low->net_j[1]==-100 && low->finish_shortfall_j==150);
    const auto partial=plan(900,.5/ers::bins);
    assert(partial && partial->current==0 && partial->net_j[0]==150);
    const auto changed=plan(980,1./ers::bins);
    assert(changed && changed->current==1 && changed->net_j[1]==-20);
    const auto floor=plan(300,2./ers::bins,.25,.10);
    assert(floor && floor->net_j[2]==50 && floor->end_store_j.back()==250);
    assert(!plan(500,1.));
    assert(!plan(500,0.,.15,1.1));
    history.mean[2]=std::numeric_limits<double>::quiet_NaN();
    assert(!plan(500));

    ers::EnergyStats road;
    road.count=3;
    // 4 MJ battery; 50% SOC; 20–80% operating band; 35% finish target.
    // 600 kJ is available above the finish target. The band caps power at 100 kW.
    auto advice=[&](unsigned cells,double pos=0.,double soc=.5,bool straight=true){
        road.straight_votes.fill(0);
        for(unsigned i=0;i<cells;++i)road.straight_votes[i]=2;
        auto map=ers::plan_map(road,pos,soc*4e6,4e6,.2,.35,.8);
        assert(map);
        return ers::plan_straight(road,*map,pos,6400,80,soc*4e6,4e6,.2,.8,.35,200000,straight);
    };
    auto short_run=advice(8), long_run=advice(24);
    assert(short_run && short_run->length_m==400 && short_run->horizon_s==5);
    assert(std::abs(short_run->target_w-100000)<1e-6);
    assert(long_run && long_run->remaining_m==1200 && long_run->horizon_s==15);
    assert(std::abs(long_run->target_w-40000)<1e-6);
    assert(advice(24,8./128)->remaining_m==800);
    assert(advice(8,0,.2)->target_w==0);
    assert(!advice(8,0,.5,false) && !advice(128));
    road.straight_votes.fill(0);
    road.straight_votes[126]=road.straight_votes[127]=road.straight_votes[0]=3;
    const double pos=127./128;
    auto map=ers::plan_map(road,pos,2e6,4e6,.2,.35,.8);
    auto wrap=ers::plan_straight(road,*map,pos,6400,50,2e6,4e6,.2,.8,.35,200000,true);
    assert(wrap && wrap->length_m==150 && wrap->remaining_m==100 && wrap->horizon_s==1);
    road.mean[0]=-200000;
    auto near_full=ers::plan_map(road,0,790000,1e6,.2,.35,.8);
    assert(near_full && std::abs(near_full->net_j[0]+10000)<1e-6);
    auto over=ers::plan_map(road,0,850000,1e6,.2,.35,.8);
    assert(over && over->net_j[0]==0 && over->end_store_j[0]==850000);
}
