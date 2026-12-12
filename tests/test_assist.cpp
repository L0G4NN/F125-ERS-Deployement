#include "straight_assist.hpp"
#include <cassert>
using namespace ers;
int main(){
    // Austria lap 8, native Medium with 61% charge and full throttle.
    auto race=plan_strategy({StrategyMode::race,{},.205,4323.5,82,2440000,4e6,0,350000,1,0,.1,true},nullptr);
    assert(race);
    auto request=[&](double kmh){
        return StraightAssist::floor(StrategyMode::race,*race,true,kmh/3.6,1,4e6,350000);
    };
    assert(request(295)==1.f && request(310)==1.f && request(325)==1.f && request(335)==1.f);
    race->reserve_limited=true;
    assert(request(295)==0);
    // Silverstone, default battery, previous loss of assist just below 55%.
    for(auto mode:{StrategyMode::race,StrategyMode::qualify}){
        float previous=0;
        for(int i=0;i<=1000;++i){
            auto p=plan_strategy({mode,{},.72,5891,308./3.6,i*4000.,4e6,0,350000,1,0,.1,true});
            assert(p);
            const auto fraction=StraightAssist::floor(mode,*p,true,308./3.6,1,4e6,350000);
            assert(fraction>=previous && fraction-previous<.01f);
            previous=fraction;
        }
    }
    assert(StraightAssist::quantize(.551,.50f)==.50f);
    assert(StraightAssist::quantize(.565,.50f)==.55f);
    assert(StraightAssist::quantize(.549,.55f)==.50f);
    StraightAssist monitor;
    monitor.select(7,1);
    for(int n=0;n<58;++n)
        assert(monitor.observe(true,89,1,0,63125,0.1)==(n==4));
    assert(monitor.reported);
    monitor.select(8,1);
    assert(!monitor.reported && monitor.recovery_s==0);
    for(int n=0;n<4;++n)assert(!monitor.observe(true,89,1,0,62500,0.1));
    monitor.select(8,2);
    assert(!monitor.reported && monitor.recovery_s==0);
    assert(!monitor.observe(false,89,1,0,63125,0.1) && monitor.recovery_s==0);
    assert(!monitor.observe(true,89,1,151500,0,0.1) && monitor.recovery_s==0);
    for(auto mode:{StrategyMode::charge,StrategyMode::race,StrategyMode::qualify}){
        for(int pct=0;pct<=100;++pct){
            auto p=plan_strategy({mode,{},0.1,4664,80,pct*40000.,4e6,0,350000,1,0,.1,true},nullptr);
            assert(p);
            auto floor=StraightAssist::floor(mode,*p,true,80,1,4e6,350000);
            assert(floor>=0 && floor<=1);
            assert(floor<=p->scale+1e-7);
            if(mode==StrategyMode::charge || p->soc<=p->setpoints.finish)assert(floor==0);
            if(pct==90)assert(floor==(mode==StrategyMode::charge?0.f:1.f));
            assert(!StraightAssist::floor(mode,*p,false,80,1,4e6,350000));
            assert(!StraightAssist::floor(mode,*p,true,80,.85,4e6,350000));
            assert(!StraightAssist::floor(mode,*p,true,35,1,4e6,350000));
        }
    }
}
