#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace ers {
constexpr unsigned road_cells=128;
constexpr unsigned minimum_forecast_laps=3;
using Cells=std::array<double,road_cells>;

// Accumulate elapsed throttle demand independently of the applied multiplier.
// Only battery increases under braking count towards expected recovery.
struct OpportunityLap {
    Cells full_s{}, partial_s{}, recovered_j{};
    double observed_j{}, reference_j{};
    bool valid=true;

    void record(double begin,double end,double span,double dt,double throttle,double brake,
                double delta_j,double native_w,double maximum_w,bool controlled){
        if(begin>=end || !valid)return;
        if(!(0<=throttle && throttle<=1 && 0<=brake && brake<=1) ||
           !std::isfinite(native_w) || !std::isfinite(maximum_w) || maximum_w<=0){
            valid=false;
            return;
        }
        const bool braking=brake>0.02;
        const bool full=throttle>=0.90;
        const double seconds=braking || throttle<0.5 ? 0. : dt*throttle;
        if(!controlled && full && seconds>0 && native_w>=0){
            const double fraction=(end-begin)/span;
            observed_j+=native_w*dt*fraction;
            reference_j+=maximum_w*seconds*fraction;
        }
        for(unsigned i=static_cast<unsigned>(begin*road_cells);i<road_cells;++i){
            const double left=std::max(begin,double(i)/road_cells);
            if(left>=end)break;
            const double part=(std::min(end,double(i+1)/road_cells)-left)/span;
            (full?full_s:partial_s)[i]+=part*seconds;
            if(braking)recovered_j[i]+=part*std::max(0.,delta_j);
        }
    }
};

struct Allocation {
    double weight, weighted_demand_j, recovery_credit_j;
};

// Rebuild the cumulative demand curves once per accepted lap. A poll then
// needs just one cell lookup and an interpolation, even for a full grid.
class PriorityProfile {
    OpportunityLap totals{};
    Cells weight{}, demand_s{}, recovery_j{};
    unsigned count{};
    bool ready{};
public:
    void reset(){count=0;ready=false;}

    void add(const OpportunityLap& lap,const std::array<uint16_t,road_cells>& votes,unsigned laps){
        if(!lap.valid || count>=1000 || !laps)return;
        if(!count)totals={};
        ++count;
        totals.observed_j+=lap.observed_j;
        totals.reference_j+=lap.reference_j;
        unsigned straights=0;
        for(unsigned i=0;i<road_cells;++i){
            totals.full_s[i]+=lap.full_s[i];
            totals.partial_s[i]+=lap.partial_s[i];
            totals.recovered_j[i]+=lap.recovered_j[i];
            weight[i]=3u*votes[i]>=2u*laps ? 1. : 0.;
            if(weight[i]>0)++straights;
        }
        ready=count>=minimum_forecast_laps && straights && straights<road_cells;
        if(!ready)return;
        // The timing line ends the budget even on a continuous straight.
        for(unsigned i=0;i<road_cells;){
            if(!weight[i]){++i;continue;}
            const unsigned start=i;
            while(i<road_cells && weight[i])++i;
            for(unsigned j=start;j<i;++j)
                weight[j]=1.25-0.50*(j-start+0.5)/(i-start);
        }
        double demand=0,recovered=0;
        for(unsigned i=road_cells;i-->0;){
            demand+=totals.full_s[i]*(weight[i]>0 ? weight[i] : 0.42)+totals.partial_s[i]*0.22;
            recovered+=totals.recovered_j[i];
            demand_s[i]=demand/count;
            recovery_j[i]=recovered/count;
        }
    }

    std::optional<Allocation> remaining(double pos,double throttle,bool straight,double max_w) const {
        if(!ready || !(0<=pos && pos<1) || !(max_w>0) || !std::isfinite(max_w))return {};
        const double location=pos*road_cells;
        const auto i=static_cast<unsigned>(location);
        const auto tail=[&](const Cells& cells){
            return std::lerp(cells[i],i+1<road_cells ? cells[i+1] : 0.,location-i);
        };
        // Until there is an unscaled sample, use the prototype's reference
        // fraction. Never infer native demand from our own reduced output.
        const double fraction=totals.reference_j>0. ?
            std::clamp(totals.observed_j/totals.reference_j,0.1,1.) : 0.60;
        const double demand=tail(demand_s)*max_w*fraction;
        const double credit=0.80*tail(recovery_j);
        if(!(demand>0) || !std::isfinite(demand) || !std::isfinite(credit))return {};
        const double priority=throttle<0.9 ? 0.22 : !straight ? 0.42 : weight[i]>0 ? weight[i] : 1.;
        return Allocation{priority,demand,credit};
    }
};
}
