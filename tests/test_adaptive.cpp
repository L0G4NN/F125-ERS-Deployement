#include "adaptive.hpp"
#include <cassert>
using namespace ers;

int main(){
    Circuit map;
    Sections player,ai;
    // Two cars traversing the same section. Rewinding a single car cannot
    // confirm its own vote. The observed lift must also have a quorum.
    auto run=[&](Sections& v,int lap){
        for(int i=0;i<=20;++i)v.observe(map,{lap,1,i/128.,3e6,4e6,.1,true,false,i<20?1.:0.,0.,0.,350000},80);
    };
    run(player,0);
    player.interrupt();
    run(player,0);
    assert(!map.known(4));
    run(ai,0);
    assert(map.straight(4) && map.known(19) && !map.straight(19));
    const double h=map.horizon(0,6400,40,{});
    assert(std::abs(h-(50./40+18*50./80))<1e-6);
    assert(!map.horizon(19./128,6400,80,{}));
    assert(!map.horizon(1.,6400,80,{}));
    Circuit loaded;
    assert(loaded.decode(map.encode()) && !loaded.dirty && loaded.horizon(0,6400,40,{})==h);
    auto broken=map.encode();
    broken[6]='Z';
    assert(!loaded.decode(broken) && !loaded.decode("ERS12") && loaded.straight(4));
    player.observe(map,{1,1,.4,3e6,4e6,.1},80);
    player.observe(map,{1,1,.6,3e6,4e6,.1},80);
    assert(!map.known(64));

    StrategyInput in{StrategyMode::qualify,{},.1,7007.5,80,4e6,4e6,0,350000,1,0,.1,true};
    Response response;
    auto step=[&](double horizon=0){
        auto p=plan_strategy(in).value();
        const auto prior=p.scale;
        response.adjust(p,in,7,1,25500,horizon);
        assert(p.scale>=0 && p.scale<=prior);
        return p.scale;
    };
    response.command(7,1,in.mode,1);
    for(int i=0;i<6;++i)assert(step()==1);
    assert(response.refusals(1)[12] && !response.refusals(3)[12]);
    assert(map.horizon(0,6400,40,response.refusals(1))<h);
    in.native_deploy_w=200000;
    step();
    assert(!response.refusals(1)[12]);
    in.store_j=800000;
    in.native_deploy_w=0;
    assert(std::abs(step(15)-600000./5250000)<1e-9);
    in.native_deploy_w=175000;
    const auto compensated=step(15);
    assert(compensated>600000./5250000 && compensated<=600000./(5250000*.7));
    response.release();
    assert(response.delivery==1);
    // Spa lap 8. At 11.9% and 300 kW, outstanding energy exceeds headroom.
    in.store_j=476000;
    in.native_deploy_w=300410;
    assert(step()==0 && response.holding);
    response.command(7,1,in.mode,0);
    for(int i=0;i<30;++i)assert(step()==0);
    assert(response.lag_s==2.5);
    response.command(8,1,in.mode,0);
    step();
    assert(response.tail_s==0);
    in.native_deploy_w=0;
    assert(step()>0);
    response.interrupt();
    assert(response.lag_s==1.5 && !response.holding);
    in.mode=StrategyMode::charge;
    in.store_j=3900000;
    assert(step(30)==1);

    // Vegas T12. Hold the observed telemetry fixed to isolate request timing.
    StrategyInput vegas{StrategyMode::qualify,{},3295.8/6200.2,6200.2,41.,2443600.,4e6,
                        171625.,350000.,.984,0.,.1,true,.30};
    vegas.gear=3;
    vegas.deploy_left_j=8828341.;
    vegas.geometric_s=18.99;
    auto watts=[&](double learned){
        vegas.delivery_factor=window_factor(vegas,vegas.geometric_s,learned);
        auto result=plan_strategy(vegas).value();
        Response controller;
        controller.adjust(result,vegas,vegas.gear,3,0.,vegas.geometric_s/vegas.delivery_factor);
        return result.scale*vegas.native_max_deploy_w;
    };
    const auto first=watts(1.);
    assert(first>147000 && first<149000);
    assert(watts(1.3)>first);
    assert(watts(18.99/8.8)>254000 && watts(18.99/8.8)<256000);
    vegas.mode=StrategyMode::race;
    vegas.store_j=2.2e6;
    assert(watts(2.25)<111000 && watts(2.25)>110000);
    vegas.soft_goal=.60;
    assert(watts(2.25)<64000); // Prepare without borrowing from future harvest.
    vegas.soft_goal=.25;
    vegas.deploy_left_j=0.;
    assert(watts(2.)==0.);
    vegas.deploy_left_j=6.e6;
    vegas.store_j=1.e6;
    assert(watts(2.)==0.);
    vegas.store_j=2.2e6;
    vegas.on_straight=false;
    assert(window_factor(vegas,18.99,2.)==1.);
    vegas.on_straight=true;
    vegas.native_deploy_w=0.;
    assert(window_factor(vegas,18.99,2.)==1. && exit_request(vegas,.55,.25)==0.);
    vegas.native_deploy_w=120000;
    vegas.speed_mps=60.;
    vegas.gear=5;
    const auto cruise=exit_request(vegas,.55,.25);
    vegas.press_straight=true;
    assert(cruise>0 && exit_request(vegas,.55,.25)>cruise);
    vegas.gear=2;
    assert(exit_request(vegas,.55,.25)==0.);
}
