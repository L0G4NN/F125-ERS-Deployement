#pragma once
#include "learner.hpp"

namespace ers {
// Positive section energy spends battery charge. Negative section energy recovers it.
struct ProfileMap {
    std::array<double,bins> net_j{};
    std::array<double,bins> end_store_j{};
    unsigned current{};
    double finish_shortfall_j{};
};

inline std::optional<ProfileMap> plan_map(const EnergyStats& stats, double pos, double store,
                                          double capacity, double floor_fraction, double finish_fraction,
                                          double ceiling_fraction=1.) {
    if(stats.count<minimum_forecast_laps || !std::isfinite(pos) || pos<0 || pos>=1 ||
       !std::isfinite(capacity) || capacity<=0 || !std::isfinite(store) || store<0 || store>capacity ||
       !std::isfinite(floor_fraction) || floor_fraction<0 || floor_fraction>1 ||
       !std::isfinite(ceiling_fraction) || ceiling_fraction<=floor_fraction || ceiling_fraction>1 ||
       !std::isfinite(finish_fraction) || finish_fraction<0 || finish_fraction>1)return {};
    const double position=pos*bins;
    const auto current=static_cast<unsigned>(position);
    const double floor_j=floor_fraction*capacity;
    const double finish_j=std::clamp(finish_fraction,floor_fraction,ceiling_fraction)*capacity;
    std::array<double,bins> opportunity{};
    for(unsigned i=current;i<bins;++i){
        if(!std::isfinite(stats.mean[i]))return {};
        opportunity[i]=stats.mean[i]*(i==current ? i+1-position : 1.);
    }
    ProfileMap map;
    map.current=current;
    // More deployment can only lower or preserve the ending charge, even at saturation.
    auto project=[&](double deploy_fraction,bool record){
        double charge=store;
        for(unsigned i=current;i<bins;++i){
            const double energy=opportunity[i]>=0
                ? std::min(opportunity[i]*deploy_fraction,std::max(0.,charge-floor_j))
                : -std::min(-opportunity[i],std::max(0.,ceiling_fraction*capacity-charge));
            charge-=energy;
            if(record){
                map.net_j[i]=energy;
                map.end_store_j[i]=charge;
            }
        }
        return charge;
    };
    double scale=1.;
    if(project(1.,false)<finish_j){
        scale=0.;
        if(project(0.,false)>=finish_j){
            double high=1.;
            for(unsigned step=0;step<16;++step){
                const double mid=(scale+high)/2;
                if(project(mid,false)>=finish_j)scale=mid;
                else high=mid;
            }
        }
    }
    map.finish_shortfall_j=std::max(0.,finish_j-project(scale,true));
    return map;
}
}
