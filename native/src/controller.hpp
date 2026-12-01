#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace ers {
enum class Mode { none, medium, overtake, hotlap, unknown };
enum class Reason { invalid, native_mode, no_profile, no_deficit, protected_zone, confirming, deficit };
struct Zone { double start, end, priority, net_j; }; // positive net_j consumes store; negative replenishes it
struct Profile {
    std::string track; double length_m{}; Mode mode{Mode::unknown}; std::vector<Zone> zones;
    bool valid() const {
        if(track.empty() || !std::isfinite(length_m) || length_m<=0 || mode==Mode::unknown || zones.empty() || zones.size()>128) return false;
        double end=0;
        for(auto z:zones) {
            if(!std::isfinite(z.start)||!std::isfinite(z.end)||!std::isfinite(z.priority)||!std::isfinite(z.net_j)||
               z.start!=end||z.end<=z.start||z.end>1||z.priority<0||z.priority>1||std::abs(z.net_j)>2e7) return false;
            end=z.end;
        }
        return end==1;
    }
};
// Whitespace-separated, bounded, exact track key. All-or-nothing parsing.
inline std::optional<std::vector<Profile>> parse_profiles(const std::string& text) {
    if(text.size()>32768) return {};
    std::istringstream in(text); std::string line; std::vector<Profile> out;
    while(std::getline(in,line)) {
        const auto first=line.find_first_not_of(" \t\r");
        if(first==std::string::npos || line[first]=='#') continue;
        std::istringstream row(line); std::string key,mode,extra; double len; Zone z;
        if(!(row>>key>>len>>mode>>z.start>>z.end>>z.priority>>z.net_j) || row>>extra || key.size()>47) return {};
        const Mode parsed=mode=="none"?Mode::none:mode=="medium"?Mode::medium:mode=="overtake"?Mode::overtake:mode=="hotlap"?Mode::hotlap:Mode::unknown;
        if(parsed==Mode::unknown)return {};
        auto it=std::find_if(out.begin(),out.end(),[&](const auto& p){return p.track==key&&p.mode==parsed;});
        if(it==out.end()){if(out.size()>=64)return {};out.push_back({key,len,parsed,{}});it=out.end()-1;}
        if(it->length_m!=len||it->zones.size()>=128)return {};
        it->zones.push_back(z);
    }
    for(const auto& p:out) if(!p.valid())return {};
    return out;
}
struct Sample { bool valid{}, active{}, boost{}, mode_verified{}; Mode mode{Mode::unknown}; int lap{}; double pos{}, store_j{}, capacity_j{}, deploy_w{}, max_deploy_w{}, throttle{}, brake{}, dt{}; };
struct Decision { Reason reason{Reason::invalid}; double deficit_j{}, proposed_reduction_w{}; };
struct State { double dwell{}; int lap{-1}; double pos{}; };
struct Settings { double reserve{0.15}, max_reduction_fraction{0.20}, dwell_s{0.5}; };
inline Decision evaluate(State& state,const Sample& s,const Profile* p,const Settings& cfg) {
    auto stop=[&](Reason r,double d=0.){state.dwell=0;return Decision{r,d,0};};
    if(!s.valid||!s.active||!std::isfinite(s.dt)||s.dt<=0||s.dt>0.25||!std::isfinite(s.pos)||s.pos<0||s.pos>=1||s.lap<0||
       !std::isfinite(s.store_j)||!std::isfinite(s.capacity_j)||s.capacity_j<=0||s.store_j<0||s.store_j>s.capacity_j||
       !std::isfinite(s.deploy_w)||!std::isfinite(s.max_deploy_w)||s.deploy_w<0||s.max_deploy_w<=0||
       !std::isfinite(s.throttle)||!std::isfinite(s.brake)||s.throttle<0||s.throttle>1||s.brake<0||s.brake>1) {state={};return stop(Reason::invalid);}
    if(state.lap>=0) {
        const int laps=s.lap-state.lap;
        const double advance=s.pos-state.pos+(laps==1?1.:0.);
        if(laps<0||laps>1||advance < -0.0001||advance>0.05) {state={};return stop(Reason::invalid);}
    }
    if(state.lap!=s.lap)state.dwell=0;
    state.lap=s.lap;state.pos=s.pos;
    if(!s.mode_verified||s.boost||s.mode!=Mode::medium)return stop(Reason::native_mode);
    if(!p||p->mode!=s.mode)return stop(Reason::no_profile);
    if(!std::isfinite(cfg.reserve)||cfg.reserve<0||cfg.reserve>1||!std::isfinite(cfg.max_reduction_fraction)||cfg.max_reduction_fraction<0||cfg.max_reduction_fraction>1||!std::isfinite(cfg.dwell_s)||cfg.dwell_s<0)return stop(Reason::invalid);
    double projected=s.store_j, lowest=projected, priority=1;
    for(const auto& z:p->zones){
        if(s.pos>=z.end)continue;
        double drain=z.net_j;
        if(s.pos>=z.start) {
            priority=z.priority;
            if(s.pos>z.start)drain*=(z.end-s.pos)/(z.end-z.start);
        }
        projected=std::min(s.capacity_j,projected-drain); lowest=std::min(lowest,projected);
    }
    const double deficit=std::max(0.,cfg.reserve*s.capacity_j-lowest);
    // Priorities never impose clipping. They only determine eligibility after a deficit is forecast.
    if(deficit<=0.01*s.capacity_j)return stop(Reason::no_deficit,deficit);
    if(priority>=0.5||s.throttle<0.95||s.brake>0.02||s.deploy_w<=0)return stop(Reason::protected_zone,deficit);
    state.dwell+=s.dt;
    if(state.dwell+1e-9<cfg.dwell_s)return {Reason::confirming,deficit,0};
    // Advisory only. Never requests positive harvest or writes power. Cap at observed deployment.
    return {Reason::deficit,deficit,std::min({s.deploy_w,s.max_deploy_w*cfg.max_reduction_fraction*(1-priority),deficit/2.0})};
}
inline const char* name(Reason r){switch(r){case Reason::invalid:return "invalid";case Reason::native_mode:return "native_mode";case Reason::no_profile:return "no_profile";case Reason::no_deficit:return "no_deficit";case Reason::protected_zone:return "protected_zone";case Reason::confirming:return "confirming";case Reason::deficit:return "deficit";}return "unknown";}
inline const Profile* match(const std::vector<Profile>& ps,const std::string& track,double length,Mode mode=Mode::medium){
    if(!std::isfinite(length)||length<=0)return nullptr;
    for(const auto& p:ps)if(p.track==track&&p.mode==mode&&std::abs(p.length_m-length)<=2)return &p;
    return nullptr;
}
}
