#include "energy_flow.hpp"
#include <array>
#include <cassert>
#include <limits>

int main() {
    using namespace ers;
    // Synthetic numbers chosen for hand-checkable energy balances.
    const EnergyLimits limits{1000000,200000,150000,0.8,0.75,300000,200000};
    const EnergyAccount start{500000,0,0};
    const auto run=[&](EnergyAccount state, EnergyDemand demand){
        const auto result=energy_step(state,limits,demand);
        assert(result);
        return *result;
    };

    const auto exit=run(start,{180000,0,0.5});
    assert(exit.delivered_shaft_w==180000 && exit.after.store_j==387500);
    const auto brake=run(exit.after,{-150000,80000,0.5});
    assert(brake.delivered_shaft_w==-80000 && brake.after.store_j==417500);
    assert(brake.after.deployed_j==112500 && brake.after.harvested_j==30000);
    assert(run(start,{-100000,0,1}).delivered_shaft_w==0);
    assert(run(start,{0,100000,1}).after.store_j==start.store_j);
    assert(run({999250,0,0},{-150000,150000,1}).delivered_shaft_w==-1000);
    assert(run({0,0,0},{200000,0,1}).delivered_shaft_w==0);
    assert(run({1000000,0,0},{-150000,150000,1}).delivered_shaft_w==0);
    assert(run({900000,300000,0},{200000,0,1}).delivered_shaft_w==0);
    assert(run({900000,290000,0},{200000,0,1}).delivered_shaft_w==8000);
    assert(run({500000,0,200000},{-150000,150000,1}).delivered_shaft_w==0);
    assert(run(start,{250000,0,0.1}).delivered_shaft_w==200000);

    // Same driver inputs give the same result, independent of who drives either car.
    std::array<EnergyAccount,2> cars{start,start};
    for(auto& car:cars){
        for(int i=0;i<20;++i){
            car=run(car,{180000,0,0.1}).after;
            car=run(car,{-150000,80000,0.1}).after;
        }
    }
    assert(cars[0].store_j==cars[1].store_j && cars[0].deployed_j==300000);
    const EnergyAccount next_lap{cars[0].store_j,0,0};
    assert(run(next_lap,{180000,0,0.1}).delivered_shaft_w==180000);
    assert(run(cars[1],{180000,0,0.1}).delivered_shaft_w==0);
    assert(!energy_step(start,limits,{1,0,std::numeric_limits<double>::quiet_NaN()}));
    assert(!energy_step(start,limits,{-1,-5,1}));
}
