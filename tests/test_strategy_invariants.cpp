#include "strategy.hpp"
#include <cassert>
#include <cstdio>
#include <random>

int main() {
    using namespace ers;
    std::mt19937_64 rng(1731);
    const auto unit=[&]{return std::generate_canonical<double,53>(rng);};
    PriorityProfile profile;
    OpportunityLap lap;
    lap.full_s.fill(.25);
    lap.recovered_j.fill(10000);
    std::array<uint16_t,road_cells> votes{};
    for(unsigned i=0;i<road_cells;++i)votes[i]=i%16<8 ? 3 : 0;
    for(unsigned i=0;i<3;++i)profile.add(lap,votes,3);
    unsigned decisions=0, straights=0;
    constexpr double tolerance_j=1e-5;
    for(unsigned i=0;i<100000;++i) {
        EnergyStats stock;
        stock.count=3;
        for(auto& mean:stock.mean)mean=(unit()-0.4)*1.2e6;
        for(auto& votes:stock.straight_votes)votes=static_cast<uint16_t>(rng()%4);
        const double capacity=1e6+unit()*4e6;
        StrategyInput in{
            .setpoints={unit()*0.5,0.55+0.45*unit(),unit()},
            .position=unit(), .lap_length_m=3000+unit()*4000, .speed_mps=20+unit()*75,
            .store_j=unit()*capacity, .capacity_j=capacity,
            .native_deploy_w=unit()*350000, .native_max_deploy_w=100000+unit()*250000,
            .throttle=1, .brake=0, .step_s=0.07+unit()*0.18, .on_straight=true, .trajectory=unit()
        };
        if(i%40==0)in.position=std::nextafter(1.,0.);
        if(i%60==0)in.position=0.;
        for(auto mode:{StrategyMode::race, StrategyMode::qualify, StrategyMode::charge}) {
            in.mode=mode;
            in.gear=3+int(rng()%6);
            in.deploy_left_j=unit()*6.e6;
            in.geometric_s=unit()*20.;
            in.expected_w=unit()*in.native_max_deploy_w;
            in.recent_gain=(unit()-.5)*.2;
            in.soft_goal=unit();
            in.press_straight=i%2==0;
            in.delivery_factor=window_factor(in,in.geometric_s,1.+unit()*1.5);
            assert(in.delivery_factor>=1 && in.delivery_factor<=(mode==StrategyMode::qualify ? 2.25 : 1.75));
            const auto plan=plan_strategy(in,&stock);
            ++decisions;
            assert(plan && plan->map.has_value()==(mode!=StrategyMode::charge) && plan->scale>=0 && plan->scale<=1.);
            const auto& sp=plan->setpoints;
            const double reserve=mode==StrategyMode::charge ? sp.maximum : sp.minimum;
            const double allowed=std::max(0.,in.store_j-reserve*capacity);
            assert(plan->scale*in.native_max_deploy_w*in.step_s<=allowed+tolerance_j);

            const auto weighted=plan_strategy(in,&stock,&stock,&profile);
            assert(weighted && weighted->scale>=0 && weighted->scale<=1.);
            assert(weighted->allocation.has_value()==(mode!=StrategyMode::charge));
            const double available=std::max(0.,in.store_j-sp.finish*capacity);
            assert(weighted->scale*in.native_max_deploy_w*in.step_s<=available+tolerance_j);
            if(mode==StrategyMode::charge)assert(plan->scale==weighted->scale);
            else if(weighted->straight){
                const auto& straight=*weighted->straight;
                assert(straight.budget_j<=available+tolerance_j);
                assert(straight.budget_j<=weighted->lap_budget_j+tolerance_j);
                assert(straight.target_w*straight.horizon_s<=straight.budget_j+tolerance_j);
            }

            if(!plan->straight || mode==StrategyMode::charge)continue;
            ++straights;
            // Net-energy history can expose extra recovery. It must never
            // eliminate assist funded by the current distance share.
            const auto geometry=plan_strategy(in,nullptr,&stock);
            assert(geometry && geometry->straight);
            assert(plan->scale+1e-10>=geometry->scale);
            const auto& straight=*plan->straight;
            assert(std::abs(straight.target_w-plan->scale*in.native_max_deploy_w)<1e-5);
            assert(straight.budget_j<=allowed+tolerance_j);
            assert(straight.target_w*straight.horizon_s<=straight.budget_j+tolerance_j);
        }
    }
    std::printf("%u strategy decisions, %u straight budgets checked\n",decisions,straights);
}
