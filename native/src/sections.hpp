#pragma once
#include "learner.hpp"
#include <deque>
#include <string>
#include <string_view>

namespace ers {
// Aggregate only geometry across cars. Retain integer sums so an individual
// traversal can be removed exactly, including its contribution to speed.
class Circuit {
    std::array<unsigned,road_cells> yes{},seen{},speed_sum{};
public:
    bool dirty{};
    bool known(unsigned i) const {return seen[i]>=2;}
    bool straight(unsigned i) const {return known(i) && 3*yes[i]>=2*seen[i];}
    void change(unsigned i,unsigned speed,bool add){
        if(add){++seen[i];if(speed){++yes[i];speed_sum[i]+=speed;}}
        else {--seen[i];if(speed){--yes[i];speed_sum[i]-=speed;}}
        dirty=true;
    }
    double horizon(double pos,double length,double velocity,
                   const std::bitset<road_cells>& refused) const {
        if(!(pos>=0 && pos<1 && velocity>0))return 0;
        const double start=pos*road_cells;
        const unsigned first=unsigned(start);
        unsigned end=first;
        double seconds=0;
        while(end<road_cells && straight(end)){
            const double fraction=end==first ? end+1.-start : 1.;
            const double rate=end==first ? velocity : double(speed_sum[end])/yes[end];
            seconds+=fraction*(end>first && refused[end] ? .5 : 1.)/rate;
            ++end;
        }
        if(end<road_cells && !known(end))return 0;
        return seconds*length/road_cells;
    }
    std::string encode() const {
        std::string out="ERSC2";
        for(unsigned i=0;i<road_cells;++i){
            const auto n=std::min(12u,seen[i]);
            const unsigned y=seen[i] ? (yes[i]*n+seen[i]/2)/seen[i] : 0;
            out+=char('A'+n);out+=char('A'+y);
            out+=char(y ? (speed_sum[i]+yes[i]/2)/yes[i] : 0);
        }
        return out;
    }
    bool decode(std::string_view data){
        if(data.size()!=5+3*road_cells || !data.starts_with("ERSC2"))return false;
        Circuit tmp;
        for(unsigned i=0;i<road_cells;++i){
            int n=data[5+i*3]-'A', y=data[6+i*3]-'A';
            int speed=static_cast<unsigned char>(data[7+i*3]);
            if(n<0 || n>12 || y<0 || y>n ||
               (y ? speed<10 || speed>120 : speed!=0))return false;
            tmp.seen[i]=n;tmp.yes[i]=y;tmp.speed_sum[i]=speed*y;
        }
        *this=tmp;return true;
    }
};

// A journal entry is committed only after both boundaries have been observed.
// The private forecast never feeds a deployment command.
class Sections {
    struct Pass {
        int lap;
        unsigned index, speed, group;
        double net, power;
    };
    struct Mean {unsigned count{};double net{},power{};};
    static constexpr unsigned mixed=4;
    std::array<std::array<Mean,road_cells>,4> means{};
    std::array<unsigned,road_cells> counts{};
    std::deque<Pass> journal;
    std::optional<EnergyPoint> previous;
    double start_j{}, energy{}, seconds{};
    bool collecting{},open{};
    unsigned group=mixed;
    static unsigned channel(int mode,bool control){
        return mode==1 || mode==3 ? unsigned(mode-1)+unsigned(control) : mixed;
    }
    void apply(Circuit& map,const Pass& p,bool add){
        map.change(p.index,p.speed,add);
        auto& n=counts[p.index];
        if(add){if(++n==minimum_forecast_laps)++ready;}
        else if(n--==minimum_forecast_laps)--ready;
        if(p.group==mixed)return;
        auto& m=means[p.group][p.index];
        if(add){
            if(m.count>=minimum_forecast_laps){
                power_error_w=p.power-m.power/m.count;
                net_error_j=p.net-m.net/m.count;
            }
            ++m.count;m.net+=p.net;m.power+=p.power;
        }else{
            --m.count;m.net-=p.net;m.power-=p.power;
            if(!m.count)m={};
        }
    }
public:
    unsigned ready{};
    std::optional<double> power_error_w,net_error_j;
    unsigned calibrated(int mode,bool control) const {
        const auto k=channel(mode,control);
        if(k==mixed)return 0;
        return unsigned(std::count_if(means[k].begin(),means[k].end(),
            [](const Mean& m){return m.count>=minimum_forecast_laps;}));
    }
    unsigned visits(unsigned i) const {return counts[i];}
    void interrupt(){
        previous.reset();collecting=false;
        power_error_w.reset();net_error_j.reset();
    }
    // At a genuine session boundary, votes may be retained as geometry.
    // Never erase a different car's contribution when rolling back this one.
    void discard(Circuit& map){
        for(const auto& p:journal)apply(map,p,false);
        *this=Sections{};
    }
    bool rewind(Circuit& map,int lap,double pos){
        bool changed=false;
        while(!journal.empty()){
            const auto& p=journal.back();
            if(p.lap<lap || (p.lap==lap && (p.index+1.)/road_cells<=pos+1e-5))break;
            apply(map,p,false);
            journal.pop_back();
            changed=true;
        }
        if(changed)interrupt();
        return changed;
    }
    std::optional<double> finish(int mode,bool control,double pos,double store,double capacity) const {
        unsigned k=channel(mode,control);
        if(k==mixed || !(pos>=0 && pos<1))return {};
        double at=pos*road_cells;
        for(unsigned i=unsigned(at);i<road_cells;++i){
            const auto& m=means[k][i];
            if(m.count<minimum_forecast_laps)return {};
            store=std::clamp(store-m.net/m.count*std::min(1.,i+1.-at),0.,capacity);
        }
        return store;
    }
    void observe(Circuit& map,EnergyPoint p,double speed){
        power_error_w.reset();net_error_j.reset();
        if(p.lap<0 || !(p.fraction>=0 && p.fraction<1 && p.dt>0 && p.dt<=.25 &&
           p.joules>=0 && p.joules<=p.capacity && p.capacity>0 && speed>=10 && speed<=120 &&
           p.throttle>=0 && p.throttle<=1 && p.brake>=0 && p.brake<=1 &&
           std::isfinite(p.deploy_w))){interrupt();return;}
        rewind(map,p.lap,p.fraction);
        const auto prior=previous;
        previous=p;
        if(!prior)return;
        const auto& a=*prior;
        const int laps=p.lap-a.lap;
        const double end=(p.fraction+laps)*road_cells, start=a.fraction*road_cells;
        const double span=end-start;
        if(laps<0 || laps>1 || span < -1e-5*road_cells || span>.015*road_cells ||
           std::abs(p.capacity-a.capacity)>1){collecting=false;return;}
        if(span<=0){previous=a;return;}
        auto at=[&](double x){return std::lerp(a.joules,p.joules,(x-start)/span);};
        const auto key=p.raw_mode==a.raw_mode && p.controlled==a.controlled ? channel(p.raw_mode,p.controlled) : mixed;
        for(unsigned j=unsigned(start);j<end;++j){
            const double left=std::max(start,double(j)),right=std::min(end,j+1.);
            if(left==j){
                collecting=true;start_j=at(left);seconds=energy=0;open=true;group=key;
            }
            if(!collecting)continue;
            if(key!=group)group=mixed;
            const double dt=p.dt*(right-left)/span;
            seconds+=dt;
            energy+=std::max(0.,p.deploy_w)*dt;
            open&=a.throttle>=.90 && p.throttle>=.90 && a.brake<=.02 && p.brake<=.02;
            if(right!=j+1.)continue;
            collecting=false;
            const int lap=j>=road_cells ? p.lap : a.lap;
            const unsigned i=j%road_cells;
            if(!journal.empty() && journal.back().lap==lap && journal.back().index>=i)continue;
            // A bounded journal covers 128 full GP laps. Expire the oldest
            // observation from both the aggregate and private estimates.
            if(journal.size()>=128*road_cells){
                apply(map,journal.front(),false);
                journal.pop_front();
            }
            journal.push_back({lap,i,open ? unsigned(std::round(speed)) : 0u,
                               group,start_j-at(right),energy/seconds});
            apply(map,journal.back(),true);
        }
    }
};
}
