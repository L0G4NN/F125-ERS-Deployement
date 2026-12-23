#pragma once
#include "strategy.hpp"
#include "sections.hpp"
#include <cstdint>
#include <limits>

namespace ers {
// Qualifying can start a timed lap without incrementing the game's lap
// number. Only accept a continuous, physically plausible forward crossing.
inline bool flying_start(int prior,int lap,double from,double to,double length,
                         double speed,double dt){
    const double travel=(1.-from+to)*length;
    return prior==lap && lap>=0 && from>=.985 && from<1 && to>=0 && to<.015 &&
           speed>10 && speed<=120 && dt>0 && dt<=.25 && length>0 &&
           travel>=0 && travel<=speed*dt*1.6+3.;
}

struct DeliverySample {
    int lap,raw,gear;
    StrategyMode strategy;
    double position,speed,step,power,maximum,throttle,brake,surplus,left;
    double harvest_w{0.},run_s{};
};

// Evidence belongs to this car, native mode and strategy. Store only verified
// intervals. The bounded journal lets a flashback subtract overwritten samples
// from both the response bands and the projected window.
class DeliveryMap {
    static constexpr unsigned channel_count=4, elapsed_bands=6, speed_bands=22;
    static constexpr unsigned band_count=8*speed_bands*elapsed_bands;
    static constexpr unsigned recent_laps=3, journal_size=2048;
    // Integer accumulation keeps eviction and rollback exact with eight bytes
    // per response band. The journal bounds the sum well below 32-bit range.
    static constexpr unsigned unit=65535;
    struct Band {unsigned n{},sum{};};
    struct Cell {float observed{},neutral{},neutral_age{};};
    struct Lap {
        int number{-1};
        std::array<std::array<Cell,road_cells>,channel_count> channels{};
    };
    enum class Flow : uint8_t { delivery, neutral, recovery };
    struct Reading {
        double from,to;
        int lap;
        float step,elapsed;
        uint16_t ratio,band;
        uint8_t channel;
        Flow flow;
    };
    std::array<std::array<Band,band_count>,channel_count> bands{};
    std::array<Lap,recent_laps> laps{};
    std::array<Reading,journal_size> journal{};
    unsigned head{},count{};
    std::optional<DeliverySample> prior;
    double next_setting=-1,observed_setting=-1,gear_s{},powered_s{},length_m{};

    static unsigned channel(int raw,StrategyMode strategy){
        return 2*unsigned(raw==3)+unsigned(strategy==StrategyMode::qualify);
    }
    static unsigned band(const DeliverySample& s,double elapsed){
        const unsigned age=elapsed<.5 ? 0 : elapsed<1 ? 1 : elapsed<2 ? 2 :
                           elapsed<4 ? 3 : elapsed<8 ? 4 : 5;
        return ((s.gear-1)*speed_bands+unsigned(s.speed*3.6/20.))*elapsed_bands+age;
    }
    static bool usable(const DeliverySample& s){
        return (s.raw==1 || s.raw==3) && s.gear>=1 && s.gear<=8 &&
            (s.strategy==StrategyMode::race || s.strategy==StrategyMode::qualify) &&
            s.lap>=0 && s.position>=0 && s.position<1 &&
            s.speed>=10 && s.speed<=120 && s.step>0 && s.step<=.25 &&
            s.throttle>=.95 && s.throttle<=1 && s.brake>=0 && s.brake<=.02 &&
            s.surplus>.03 && s.surplus<=1 && s.maximum>0 && std::isfinite(s.maximum) &&
            s.power>=0 && std::isfinite(s.power) && s.harvest_w>=0 && std::isfinite(s.harvest_w) &&
            s.left>s.maximum*.5 && std::isfinite(s.left);
    }
    unsigned index(unsigned offset) const {return (head+offset)%journal_size;}
    void apply(const Reading& r,bool add){
        if(r.flow!=Flow::recovery){
            auto& b=bands[r.channel][r.band];
            if(add){++b.n;b.sum+=r.ratio;}
            else if(--b.n)b.sum-=r.ratio;
            else b={};
        }
        auto& lap=laps[unsigned(r.lap)%recent_laps];
        if(add && lap.number!=r.lap){
            lap={};
            lap.number=r.lap;
        }
        const double from=r.from*road_cells,to=r.to*road_cells;
        for(unsigned i=unsigned(from);i<to && i<road_cells;++i){
            auto& cell=lap.channels[r.channel][i];
            const double fraction=(std::min(to,i+1.)-std::max(from,double(i)))/(to-from);
            const float covered=float((add ? 1. : -1.)*r.step*fraction);
            cell.observed=std::max(0.f,cell.observed+covered);
            if(r.flow==Flow::neutral){
                cell.neutral=std::max(0.f,cell.neutral+covered);
                cell.neutral_age=std::max(0.f,cell.neutral_age+covered*r.elapsed);
            }
        }
    }
    void forget_oldest(){
        apply(journal[head],false);
        head=index(1);
        --count;
    }
    void record(Reading r){
        while(count && (count==journal_size || journal[head].lap<=r.lap-int(recent_laps)))
            forget_oldest();
        journal[index(count++)]=r;
        apply(r,true);
    }
public:
    static constexpr double unknown=std::numeric_limits<double>::quiet_NaN();
    double expected_w=unknown,effective_s{},elapsed_s{},neutral_s{};
    unsigned samples{};

    void interrupt(){
        prior.reset();
        next_setting=observed_setting=-1;
        effective_s=elapsed_s=neutral_s=gear_s=powered_s=0;
        samples=0;expected_w=unknown;
    }
    void reset(){
        interrupt();
        head=count=0;
        length_m=0;
        for(auto& group:bands)group.fill({});
        for(auto& lap:laps)lap.number=-1;
    }
    void rewind(int lap,double position){
        interrupt();
        while(count){
            const auto& r=journal[index(count-1)];
            if(r.lap<lap || (r.lap==lap && r.to<=position+1e-5))break;
            apply(r,false);
            --count;
        }
    }
    void command(double setting){next_setting=setting;}
    unsigned weak_cells(int raw) const {
        if(raw!=1 && raw!=3)return 0;
        unsigned cells=0;
        for(unsigned i=0;i<road_cells;++i){
            for(auto strategy:{StrategyMode::race,StrategyMode::qualify}){
                unsigned passes=0;
                for(const auto& lap:laps)
                    passes+=lap.number>=0 && lap.channels[channel(raw,strategy)][i].neutral>.02f;
                if(passes>=2){++cells;break;}
            }
        }
        return cells;
    }
    void observe(const DeliverySample& s){
        if(!usable(s)){interrupt();return;}
        if(count){
            const auto& last=journal[index(count-1)];
            if(s.lap<last.lap || (s.lap==last.lap && s.position+1e-5<last.to))
                rewind(s.lap,s.position);
        }
        const auto previous=prior;
        const double setting=next_setting;
        next_setting=observed_setting=-1;
        effective_s=0;
        // Repeated positions cannot create extra evidence or advance the clock.
        if(previous && previous->lap==s.lap && previous->position==s.position &&
           previous->raw==s.raw && previous->strategy==s.strategy && previous->gear==s.gear)
            return;
        prior=s;
        const bool continuous=previous && previous->lap==s.lap && previous->raw==s.raw &&
            previous->strategy==s.strategy && previous->maximum==s.maximum &&
            s.position>previous->position && s.position-previous->position<=.015 &&
            (!(length_m>0) || (s.position-previous->position)*length_m<=s.speed*s.step*1.5+4.);
        elapsed_s=continuous ? elapsed_s+s.step : 0.;
        const bool same_gear=continuous && previous->gear==s.gear;
        gear_s=same_gear ? gear_s+s.step : 0.;
        const unsigned key=channel(s.raw,s.strategy), bucket=band(s,elapsed_s);
        const auto& b=bands[key][bucket];
        // Publish only evidence available before this sample.
        samples=b.n;
        expected_w=b.n>=3 ? s.maximum*(double(b.sum)/(unit*b.n)) : unknown;
        if(!continuous || !(setting<=1 && setting*s.maximum>=10000.)){
            powered_s=neutral_s=0;
            return;
        }
        if(!same_gear || gear_s<.18){neutral_s=0;return;}
        observed_setting=setting;
        const auto ratio=std::clamp(s.power/(s.maximum*setting),0.,1.);
        Flow flow=Flow::delivery;
        if(s.harvest_w>=1000.){
            neutral_s=powered_s=0;
            flow=Flow::recovery;
        }else if(s.power<1000.){
            neutral_s+=s.step;
            // A cut requires meaningful deployment followed by sustained
            // neutral telemetry under adequate demand on the held-open run.
            if(powered_s>=.25 && neutral_s>=.5)flow=Flow::neutral;
        }else {
            neutral_s=0;
            if(ratio>=.25)powered_s+=s.step;
        }
        record({previous->position,s.position,s.lap,float(s.step),float(elapsed_s),uint16_t(ratio*unit+.5),
                uint16_t(bucket),uint8_t(key),flow});
    }

    double factor(const Circuit& circuit,double length,double horizon){
        effective_s=0;
        if(!(length>0 && std::isfinite(length)))return 1.;
        length_m=length;
        if(!prior || !(horizon>0 && std::isfinite(horizon)) || observed_setting<0 ||
           prior->harvest_w>=1000. || prior->power<std::max(10000.,prior->maximum*observed_setting*.25))
            return 1.;
        const unsigned key=channel(prior->raw,prior->strategy);
        const double start=prior->position*road_cells;
        const std::array<Cell,road_cells>* recent=nullptr;
        const std::array<Cell,road_cells>* older=nullptr;
        for(const auto& lap:laps){
            if(lap.number<0)continue;
            if(lap.number==prior->lap-1)recent=&lap.channels[key];
            if(lap.number==prior->lap-2)older=&lap.channels[key];
        }
        if(!recent && !older)return 1.;
        unsigned end=unsigned(start);
        while(end<road_cells && circuit.straight(end))++end;
        if(end<=start || (end<road_cells && !circuit.known(end)))return 1.;
        double lost=0.,repeated=0.;
        // The circuit supplies the horizon. Estimate phase at each upcoming
        // cell by its share of that horizon, with room for acceleration.
        // A late throttle reapplication must earn its own sustained run.
        const double seconds_per_cell=horizon/(end-start);
        for(unsigned i=unsigned(start);i<end;++i){
            const Cell latest=recent ? (*recent)[i] : Cell{};
            const Cell earlier=older ? (*older)[i] : Cell{};
            const double fraction=std::min(1.,i+1.-start);
            const double ahead=(i+1.-start)*seconds_per_cell;
            const double age=elapsed_s+ahead+std::max(.75,ahead*.20);
            const double last=latest.neutral_age<=age*latest.neutral ? latest.neutral : 0.;
            const double old=earlier.neutral_age<=age*earlier.neutral ? earlier.neutral : 0.;
            lost+=std::min(seconds_per_cell,latest.observed>.02f ? last : old)*fraction;
            repeated+=std::min({seconds_per_cell,last,old})*fraction;
        }
        if(lost<.10)return 1.;
        // A single pass can move a modest amount of demand forward. Match
        // independent passes before allowing the larger mode-specific lift.
        const double cap=repeated>=.10 ? (prior->strategy==StrategyMode::qualify ? 2.25 : 1.75) : 1.30;
        if(prior->run_s>0 && std::isfinite(prior->run_s))
            lost*=std::min(1.,horizon/prior->run_s);
        effective_s=std::clamp(horizon-lost,horizon/cap,horizon);
        return horizon/effective_s;
    }
};
}
