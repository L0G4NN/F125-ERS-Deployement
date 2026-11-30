#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <algorithm>
namespace ers {
// Observed battery change, NOT unconstrained demand; never used as a write command.
constexpr unsigned bins=16;
struct EnergyPoint { int lap, raw_mode; double fraction, joules, capacity, dt; };
struct LapEnergy { int lap, raw_mode; std::array<double,bins> net_j{}; };
struct EnergyStats {
    unsigned count{}; std::array<double,bins> mean{}, m2{};
    void add(const LapEnergy& lap) {
        if(count>=1000)return;
        ++count;
        for(unsigned i=0;i<bins;++i){double delta=lap.net_j[i]-mean[i];mean[i]+=delta/count;m2[i]+=delta*(lap.net_j[i]-mean[i]);}
    }
    double sd(unsigned i) const {return count>1?std::sqrt(std::max(0.,m2[i]/(count-1))):0.;}
};
class Learner {
    std::optional<EnergyPoint> previous;
    std::array<double,bins+1> boundary{};
    double lap_capacity{};
    unsigned next=0; // 0 means waiting for an observed lap crossing
public:
    std::array<EnergyStats,4> modes{};
    void interrupt(){previous.reset();next=0;}
    void reset(){interrupt();modes={};}
    std::optional<LapEnergy> feed(EnergyPoint p){
        if(p.lap<0||p.raw_mode<0||p.raw_mode>3||!std::isfinite(p.fraction)||p.fraction<0||p.fraction>=1||!std::isfinite(p.joules)||!std::isfinite(p.capacity)||p.capacity<=0||p.joules<0||p.joules>p.capacity||!std::isfinite(p.dt)||p.dt<=0||p.dt>0.3){interrupt();return {};}
        if(!previous){previous=p;return {};}
        const auto a=*previous;
        if(p.lap<a.lap||(p.lap==a.lap&&p.fraction+1e-5<a.fraction)){reset();previous=p;return {};}
        const int laps=p.lap-a.lap;
        const bool wrap=laps==1;
        const double end=p.fraction+(wrap?1.:0.);
        const double span=end-a.fraction;
        if(laps>1||span>0.03||p.raw_mode!=a.raw_mode||std::abs(p.capacity-a.capacity)>1){
            next=0;previous=p;return {};
        }
        // Compare against the lap's capacity too, so gradual drift cannot pass the per-sample tolerance.
        if(next&&std::abs(p.capacity-lap_capacity)>1)next=0;
        if(span<0)return {}; // Keep the furthest observed point through small position jitter.
        previous=p;
        if(span<=1e-8)return {};
        auto interp=[&](double x){return a.joules+(p.joules-a.joules)*(x-a.fraction)/span;};
        std::optional<LapEnergy> result;
        while(next&&next<=bins&&double(next)/bins<=end){boundary[next]=interp(double(next)/bins);++next;}
        if(wrap){
            if(next==bins+1){LapEnergy lap{a.lap,a.raw_mode,{}};for(unsigned i=0;i<bins;++i)lap.net_j[i]=boundary[i]-boundary[i+1];modes[a.raw_mode].add(lap);result=lap;}
            boundary[0]=interp(1.);lap_capacity=p.capacity;next=1;
            while(next<=bins&&double(next)/bins<=p.fraction){boundary[next]=interp(1.+double(next)/bins);++next;}
        }
        return result;
    }
};
}
