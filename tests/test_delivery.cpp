#include "delivery.hpp"
#include <cassert>
using namespace ers;
int main(){
    assert(flying_start(2,2,4921.4/4928.7,1.1/4928.7,4928.7,72.27,.104));
    assert(!flying_start(2,2,.5,.49,4928.7,72,.1));
    assert(!flying_start(1,2,.999,.001,5000,75,.1));
    assert(!flying_start(2,2,.99,.01,5000,75,.1));
    assert(!flying_start(2,2,.999,.001,5000,75,.4));

    DeliveryMap car;
    Circuit circuit;
    for(int j=0;j<2;++j)
        for(int i=0;i<21;++i)circuit.change(i,i==20?0:80,true);
    DeliverySample s{0,3,7,StrategyMode::qualify,0,84,.1,0,350000,1,0,.6,5e6};
    auto pass=[&](int lap,double cell=1.){
        car.interrupt();
        s.lap=lap;
        for(int i=0;i<16;++i){
            s.position=(15.+.2*i)/128.;
            car.observe(s);
            car.command(cell);
        }
    };
    // A single pass, a repeated observation or an unverified setting is insufficient.
    pass(0);pass(0);
    assert(car.weak_cells(3)==0 && car.samples>3 && car.expected_w==0);
    pass(1,.8);
    assert(car.weak_cells(3)==0);
    pass(1);
    assert(car.weak_cells(3)==3 && car.weak_cells(1)==0);
    s.gear=5;s.speed=58;s.power=280000;s.lap=2;
    auto exit_sample=[&](int n){
        s.position=(10.+.1*n)/128.;
        car.observe(s);car.command(1.);
        return car.factor(circuit,5000,circuit.horizon(s.position,5000,s.speed,{}));
    };
    assert(exit_sample(0)==1 && std::isnan(car.expected_w));
    for(int i=1;i<=3;++i)assert(exit_sample(i)==1);
    const double factor=exit_sample(4);
    assert(factor>1 && factor<=1.15 && car.expected_w==280000);
    StrategyInput in{StrategyMode::race,{},.1,5000,58,1600000,4e6,100000,350000,1,0,.1,true,.36};
    const double before=plan_strategy(in)->scale;
    in.delivery_factor=factor;
    assert(plan_strategy(in)->scale>before && plan_strategy(in)->scale<=before*1.15+1e-8);
    in.store_j=1e6;
    assert(plan_strategy(in)->scale==0);
    in.mode=StrategyMode::charge;
    assert(plan_strategy(in)->scale==0);
    s.raw=1;
    assert(exit_sample(5)==1 && !car.samples);
    s.raw=3;s.lap=4;
    assert(exit_sample(6)==1); // old weak-cell evidence expired
    s.gear=7;s.speed=84;
    pass(4);assert(!car.weak_cells(3)); // successful delivery invalidates suppression
    for(int invalid=0;invalid<7;++invalid){
        car={};s={0,3,7,StrategyMode::race,0,84,.1,0,350000,1,0,.6,5e6};
        if(invalid==0)s.left=0;
        if(invalid==1)s.left=DeliveryMap::unknown;
        if(invalid==2)s.raw=2;
        if(invalid==3)s.strategy=StrategyMode::charge;
        if(invalid==4)s.brake=.1;
        if(invalid==5)s.surplus=.04;
        if(invalid==6)s.throttle=.8;
        pass(1);pass(2);
        assert(!car.samples && !car.weak_cells(3));
    }
}
