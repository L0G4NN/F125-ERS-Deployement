#include "delivery.hpp"
#include <cassert>
using namespace ers;
int main(){
    assert(flying_start(2,2,4921.4/4928.7,1.1/4928.7,4928.7,72.27,.104));
    assert(!flying_start(2,2,.5,.49,4928.7,72,.1));
    assert(!flying_start(1,2,.999,.001,5000,75,.1));
    assert(!flying_start(2,2,.99,.01,5000,75,.1));
    assert(!flying_start(2,2,.999,.001,5000,75,.4));

    Circuit circuit;
    for(int pass=0;pass<2;++pass)
        for(int i=0;i<=22;++i)circuit.change(i,i<22 ? 80 : 0,true);

    DeliveryMap car;
    constexpr double length=5000.;
    constexpr double maximum=350000.;
    auto sample=[](int lap,int raw,StrategyMode mode){
        return DeliverySample{lap,raw,6,mode,.01,80,.1,maximum,maximum,1,0,.6,5e6};
    };
    auto trace=[&](DeliverySample s,double setting){
        s.run_s=circuit.horizon(s.position,length,s.speed,{});
        car.observe(s);
        car.command(setting);
        return car.factor(circuit,length,s.run_s);
    };
    enum class Ending { neutral, recovery, delivering, shift };
    auto pass=[&](DeliverySample s,Ending ending,double setting=1.){
        car.interrupt();
        s.power*=setting<=1 && setting>=0 ? setting : 1.;
        for(int i=0;i<99;++i){
            s.position=.01+i*s.speed*s.step/length;
            auto current=s;
            if(i>=15 && ending!=Ending::delivering)current.power=0;
            if(i>=15 && ending==Ending::recovery)current.harvest_w=20000;
            if(ending==Ending::shift){
                current.gear=i%12<6 ? 6 : 7;
                current.power=i%6==0 ? 0 : s.power;
            }
            trace(current,setting);
        }
    };
    auto exit=[&](DeliverySample s){
        car.interrupt();
        s.gear=4;
        s.speed=41.;
        double factor=1.;
        for(int i=0;i<5;++i){
            s.position=.01+i*s.speed*s.step/length;
            factor=trace(s,1.);
        }
        return factor;
    };

    for(auto mode:{StrategyMode::race,StrategyMode::qualify}){
        car.reset();
        const auto first=sample(0,3,mode);
        const auto next=sample(1,3,mode);
        pass(first,Ending::neutral,.6); // Verified partial setting.
        assert(car.neutral_s>7. && car.weak_cells(3)==0);
        const auto provisional=exit(next);
        assert(provisional>1.20 && provisional<=1.30);
        assert(car.effective_s>0. && car.elapsed_s>.3);
        assert(std::isnan(car.expected_w)); // A new gear/speed bin can still use the cut.
        pass(next,Ending::neutral);
        assert(car.weak_cells(3)>0 && car.weak_cells(1)==0);
        const auto repeated=exit(sample(2,3,mode));
        const double cap=mode==StrategyMode::race ? 1.75 : 2.25;
        assert(repeated>cap-.05 && repeated<=cap+1e-9);
        assert(exit(sample(2,1,mode))==1.);
        assert(exit(sample(2,3,mode==StrategyMode::race ? StrategyMode::qualify : StrategyMode::race))==1.);
        assert(exit(sample(4,3,mode))==1.); // Stale clipping never feeds the plan.
    }

    car.reset();
    auto s=sample(0,1,StrategyMode::race);
    pass(s,Ending::neutral);
    auto later=sample(1,1,StrategyMode::race);
    double early_expected=0.,late_expected=maximum;
    for(int i=0;i<25;++i){
        later.position=.01+i*later.speed*later.step/length;
        later.power=i<15 ? maximum : 0.;
        trace(later,1.);
        if(i==0)early_expected=car.expected_w;
        if(i==24)late_expected=car.expected_w;
    }
    assert(early_expected==maximum && late_expected==0.);
    car.interrupt();
    later=sample(2,1,StrategyMode::race);
    for(int i=0;i<5;++i){
        later.position=.11+i*later.speed*later.step/length;
        assert(trace(later,1.)==1.); // Throttle was reapplied late in this straight.
    }

    car.reset();
    pass(s,Ending::recovery);
    assert(car.neutral_s==0. && car.weak_cells(1)==0);
    assert(exit(sample(1,1,StrategyMode::race))==1.);
    pass(sample(2,1,StrategyMode::race),Ending::shift);
    assert(car.neutral_s==0. && exit(sample(3,1,StrategyMode::race))==1.);

    car.reset();
    pass(s,Ending::neutral);
    pass(sample(1,1,StrategyMode::race),Ending::neutral);
    car.rewind(1,.04);
    assert(car.weak_cells(1)==0);
    assert(exit(sample(2,1,StrategyMode::race))>1.20); // The earlier lap is intact.
    car.rewind(0,.03);
    assert(exit(sample(1,1,StrategyMode::race))==1.);
    assert(car.weak_cells(1)==0);

    car.reset();
    pass(s,Ending::neutral);
    pass(sample(1,1,StrategyMode::race),Ending::neutral);
    car.rewind(1,.14);
    assert(car.weak_cells(1)>0); // Confirmed cells earlier on that lap survive.
    car.rewind(0,.0);
    // Before the rewind, the exact gear/speed/elapsed band learned full delivery.
    s.position=.01;
    for(int i=0;i<3;++i){
        assert(trace(s,1.)==1.);
        assert(car.samples==0 && std::isnan(car.expected_w));
        s.position+=s.speed*s.step/length;
    }

    car.reset();
    pass(s,Ending::neutral);
    pass(sample(1,1,StrategyMode::race),Ending::delivering);
    assert(exit(sample(2,1,StrategyMode::race))==1.); // New delivery supersedes old cuts.

    car.reset();
    auto invalid=sample(0,1,StrategyMode::race);
    for(int i=0;i<8;++i){
        invalid=sample(0,1,StrategyMode::race);
        if(i==0)invalid.left=0.;
        if(i==1)invalid.left=DeliveryMap::unknown;
        if(i==2)invalid.raw=2;
        if(i==3)invalid.strategy=StrategyMode::charge;
        if(i==4)invalid.brake=.1;
        if(i==5)invalid.surplus=0.;
        if(i==6)invalid.throttle=.8;
        if(i==7)invalid.harvest_w=DeliveryMap::unknown;
        pass(invalid,Ending::neutral);
        assert(car.samples==0 && car.weak_cells(1)==0);
    }
    pass(s,Ending::neutral,DeliveryMap::unknown);
    assert(exit(sample(1,1,StrategyMode::race))==1.); // Unverified command.
    pass(s,Ending::neutral,.01);
    assert(exit(sample(1,1,StrategyMode::race))==1.); // Insufficient demand.

    car.reset();
    for(int i=0;i<50;++i){
        auto point=s;
        point.position=.05+i*.0016;
        if(i>=15){
            point.position+=.02; // Lost interval between deployment and neutral samples.
            point.power=0.;
        }
        trace(point,1.);
    }
    assert(exit(sample(1,1,StrategyMode::race))==1.);
}
