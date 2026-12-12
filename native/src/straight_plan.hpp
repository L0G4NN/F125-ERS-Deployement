#pragma once
#include "profile_map.hpp"

namespace ers {
struct StraightPlan {
    double length_m, remaining_m, horizon_s, budget_j, target_w;
};

// Called after plan_map has validated the same position, store, capacity and SOC band.
inline std::optional<StraightPlan> plan_straight(const EnergyStats& stats,const ProfileMap& map,
    double pos,double lap_m,double speed_mps,double store,double capacity,
    double low,double high,double finish,double max_power_w,bool on_straight,bool geometry_only=false){
    if(!on_straight || stats.count==0 || !std::isfinite(pos) || pos<0 || pos>=1 ||
       !std::isfinite(lap_m) || lap_m<=0 || !std::isfinite(speed_mps) || speed_mps<=0 ||
       !std::isfinite(max_power_w) || max_power_w<=0 || !(0<=low && low<high && high<=1) ||
       !std::isfinite(capacity) || capacity<=0 || !(0<=store && store<=capacity) ||
       !std::isfinite(finish))return {};
    const unsigned cell=static_cast<unsigned>(pos*road_cells);
    auto known=[&](unsigned i){return 3u*stats.straight_votes[i%road_cells]>=2u*stats.count;};
    if(!known(cell))return {};
    unsigned ahead=1;
    while(ahead<road_cells && known(cell+ahead))++ahead;
    if(ahead==road_cells)return {}; // No observed endpoint.
    unsigned behind=0;
    while(behind+ahead<road_cells && known(cell+road_cells-behind-1))++behind;
    const double end=double(cell+ahead)/road_cells;
    const double horizon=std::min(end,1.); // The finish target applies at the timing line.
    const double seconds=(horizon-pos)*lap_m/speed_mps;
    const double length=(ahead+behind)*lap_m/road_cells;
    const double remaining=(end-pos)*lap_m;
    if(geometry_only)return StraightPlan{length,remaining,seconds,0,0};
    double scheduled=0;
    for(unsigned i=map.current;i<bins;++i){
        const double from=std::max(pos,double(i)/bins);
        const double to=double(i+1)/bins;
        if(from>=horizon)break;
        scheduled+=std::max(0.,map.net_j[i])*(std::min(to,horizon)-from)/(to-from);
    }
    const auto lowest=std::min_element(map.end_store_j.begin()+map.current,map.end_store_j.end());
    const double surplus=std::max(0.,std::min(*lowest-low*capacity,
                                      map.end_store_j.back()-capacity*std::clamp(finish,low,high)));
    const double budget=std::min(scheduled+surplus,std::max(0.,store-low*capacity));
    const double band=std::clamp((store/capacity-low)/(high-low),0.,1.);
    return StraightPlan{length,remaining,seconds,budget,
                        std::min(max_power_w*band,budget/seconds)};
}
}
