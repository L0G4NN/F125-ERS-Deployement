#pragma once
#include "priority.hpp"
#include <array>
#include <deque>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <optional>
#include <algorithm>
namespace ers {
// Observed battery change, NOT unconstrained demand; never used as a write command.
constexpr unsigned bins=16;
struct EnergyPoint { int lap, raw_mode; double fraction, joules, capacity, dt; bool on_straight{}, controlled{};
    double throttle{},brake{},deploy_w{},max_w{};
};
struct LapEnergy {
    int lap, raw_mode;
    std::array<double,bins> net_j{};
    std::bitset<road_cells> straight_cells{};
    double finish_store_j{};
    std::optional<double> finish_error_j{}; // prior model's prediction minus this lap's observed finish
    bool controlled{};
    bool energy_eligible{true};
};
struct EnergyForecast { double minimum_j, finish_j; };
struct EnergyStats {
    unsigned count{}; std::array<double,bins> mean{}, m2{};
    std::array<uint16_t,road_cells> straight_votes{};
    void add_geometry(const std::bitset<road_cells>& straight_cells) {
        if(count>=1000)return;
        ++count;
        for(unsigned i=0;i<road_cells;++i)straight_votes[i]+=straight_cells[i];
    }
    void add(const LapEnergy& lap) {
        if(count>=1000)return;
        add_geometry(lap.straight_cells);
        for(unsigned i=0;i<bins;++i){double delta=lap.net_j[i]-mean[i];mean[i]+=delta/count;m2[i]+=delta*(lap.net_j[i]-mean[i]);}
    }
    std::optional<EnergyForecast> forecast(double fraction, double store, double capacity) const {
        if(count<minimum_forecast_laps || !std::isfinite(fraction) || fraction<0 || fraction>=1 ||
           !std::isfinite(capacity) || capacity<=0 || !std::isfinite(store) || store<0 || store>capacity)
            return {};
        const double position=fraction*bins;
        const auto first=static_cast<unsigned>(position);
        EnergyForecast estimate{store,store};
        for(unsigned i=first;i<bins;++i){
            const double remaining=i==first ? (i+1)-position : 1.;
            estimate.finish_j=std::clamp(estimate.finish_j-mean[i]*remaining,0.,capacity);
            estimate.minimum_j=std::min(estimate.minimum_j,estimate.finish_j);
        }
        return estimate;
    }
    double sd(unsigned i) const {return count>1?std::sqrt(std::max(0.,m2[i]/(count-1))):0.;}
};
class Learner {
    std::optional<EnergyPoint> previous;
    std::array<double,bins+1> boundary{};
    std::optional<double> reference_capacity;
    double start_capacity{};
    bool controlled_lap{};
    bool energy_eligible{};
    std::array<double,4> mode_distance{}, native_j{}, reference_j{};
    OpportunityLap opportunities;
    std::bitset<road_cells> straight_cells;
    void record_road(double begin,double end,bool straight){
        // Assign each cell once where its midpoint is crossed.
        int first=std::max(0,int(std::floor(begin*road_cells-0.5))+1);
        for(int i=first;i<int(road_cells)&&(i+0.5)/road_cells<=end;++i)
            straight_cells.set(i,straight);
    }
    struct Completed { LapEnergy lap; OpportunityLap demand; };
    std::deque<Completed> completed;
    void accumulate(const LapEnergy& lap,const OpportunityLap& demand){
        const auto mode=lap.raw_mode;
        auto& road=road_modes[mode];
        road.add_geometry(lap.straight_cells);
        if(lap.energy_eligible){
            modes[mode].add(lap);
            if(!lap.controlled)stock_modes[mode].add(lap);
        }
        priorities[mode].add(demand,road.straight_votes,road.count);
    }
    void rebuild(){
        modes={};stock_modes={};road_modes={};
        for(auto& profile:priorities)profile.reset();
        for(const auto& item:completed)accumulate(item.lap,item.demand);
    }
    unsigned next=0; // 0 means waiting for an observed lap crossing
public:
    std::array<EnergyStats,4> modes{}, stock_modes{}, road_modes{};
    std::array<PriorityProfile,4> priorities{};
    // A tactical signal only. Use the existing rewindable journal, never add
    // a second recovery credit to the planner or train a stock mode on it.
    double recent_gain(int current_lap) const {
        if(!reference_capacity || completed.size()<2)return 0.;
        double gain=0.;
        for(int i=1;i<=2;++i){
            const auto& lap=completed[completed.size()-i].lap;
            if(!lap.controlled || lap.lap!=current_lap-i)return 0.;
            for(double spent:lap.net_j)gain-=spent;
        }
        return gain/(2. * reference_capacity.value());
    }
    void interrupt(){previous.reset();next=0;}
    void reset(){
        interrupt();
        reference_capacity.reset();
        completed.clear();
        rebuild();
    }
    bool rewind(int lap){
        if(lap<0 || completed.empty() || completed.back().lap.lap<lap)return false;
        interrupt();
        while(!completed.empty() && completed.back().lap.lap>=lap)completed.pop_back();
        rebuild();
        return true;
    }
    std::optional<LapEnergy> feed(EnergyPoint p){
        if(p.lap<0||p.raw_mode<0||p.raw_mode>3||!std::isfinite(p.fraction)||p.fraction<0||p.fraction>=1||!std::isfinite(p.joules)||!std::isfinite(p.capacity)||p.capacity<=0||p.joules<0||p.joules>p.capacity||!std::isfinite(p.dt)||p.dt<=0||p.dt>0.3){interrupt();return {};}
        // Keep every lap backing a forecast on the same battery capacity, including across mode changes.
        if(reference_capacity && std::abs(p.capacity-*reference_capacity)>1)reset();
        if(!reference_capacity)reference_capacity=p.capacity;
        rewind(p.lap);
        if(!previous){previous=p;return {};}
        const auto a=*previous;
        const int laps=p.lap-a.lap;
        const bool wrap=laps==1;
        const double end=p.fraction+(wrap?1.:0.);
        const double span=end-a.fraction;
        if(laps<0||laps>1||span < -1e-5||span>0.03){
            interrupt();previous=p;return {};
        }
        const bool same_mode=p.raw_mode==a.raw_mode;
        // An interval straddling the timing line can affect both laps.
        controlled_lap |= p.controlled;
        // Keep geometry and throttle demand through a mode change, but do not
        // use the lap's mixed battery change as a mode-specific forecast.
        energy_eligible &= same_mode;
        if(span<0)return {}; // Keep the furthest observed point through small position jitter.
        previous=p;
        // The final sample can be one floating-point step below 1, followed
        // by exactly 0 on the new lap. Still close and open the two laps.
        if(!wrap && span<=1e-8)return {};
        auto interp=[&](double x){return a.joules+(p.joules-a.joules)*(x-a.fraction)/span;};
        std::optional<LapEnergy> result;
        while(next&&next<=bins&&double(next)/bins<=end){boundary[next]=interp(double(next)/bins);++next;}
        const auto record=[&](double begin,double finish){
            record_road(begin,finish,a.on_straight && p.on_straight);
            const double delta_j=p.joules-a.joules;
            opportunities.record(begin,finish,span,p.dt,a.throttle,a.brake,
                                 same_mode ? delta_j : 0.,
                                 p.deploy_w,p.max_w,p.controlled || !same_mode);
            if(same_mode){
                mode_distance[p.raw_mode]+=finish-begin;
                native_j[p.raw_mode]+=opportunities.observed_j;
                reference_j[p.raw_mode]+=opportunities.reference_j;
            }
            opportunities.observed_j=opportunities.reference_j=0.;
        };
        if(next)record(a.fraction,std::min(1.,end));
        if(wrap){
            // A transition at the timing line does not choose the lap's mode.
            const auto dominant=std::max_element(mode_distance.begin(),mode_distance.end());
            if(next==bins+1 && *dominant>0.5){
                const int mode=static_cast<int>(dominant-mode_distance.begin());
                LapEnergy lap{a.lap,mode};
                for(unsigned i=0;i<bins;++i)lap.net_j[i]=boundary[i]-boundary[i+1];
                lap.straight_cells=straight_cells;
                lap.finish_store_j=boundary.back();
                lap.controlled=controlled_lap;
                lap.energy_eligible=energy_eligible;
                if(energy_eligible){
                    if(auto prior=modes[mode].forecast(0,boundary.front(),start_capacity))
                        lap.finish_error_j=prior->finish_j-boundary.back();
                }
                opportunities.observed_j=native_j[mode];
                opportunities.reference_j=reference_j[mode];
                if(completed.size()>=128){completed.pop_front();rebuild();}
                completed.push_back({lap,opportunities});
                accumulate(lap,opportunities);
                result=lap;
            }
            straight_cells.reset();
            controlled_lap=p.controlled;
            energy_eligible=same_mode;
            mode_distance={};
            native_j={};
            reference_j={};
            opportunities={};
            record(0.,p.fraction);
            boundary[0]=interp(1.);
            start_capacity=a.capacity+(p.capacity-a.capacity)*(1.-a.fraction)/span;
            next=1;
            while(next<=bins&&double(next)/bins<=p.fraction){boundary[next]=interp(1.+double(next)/bins);++next;}
        }
        return result;
    }
};
}
