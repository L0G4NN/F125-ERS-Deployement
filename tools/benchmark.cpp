// Deterministic CPU and process memory benchmark. See docs/benchmark.md.
#include "adaptive.hpp"
#include "diagnostics.hpp"
#include "delivery.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {
double peak_mib(){
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS stats{};
    if(GetProcessMemoryInfo(GetCurrentProcess(), &stats, sizeof(stats)))
        return stats.PeakWorkingSetSize / 1048576.;
#elif defined(__linux__) || defined(__APPLE__)
    rusage stats{};
    if(getrusage(RUSAGE_SELF,&stats)==0 && stats.ru_maxrss>0){
#ifdef __APPLE__
        return stats.ru_maxrss / 1048576.;
#else
        return stats.ru_maxrss / 1024.;
#endif
    }
#endif
    return std::numeric_limits<double>::quiet_NaN();
}

double cpu_seconds(){
#if defined(_WIN32)
    FILETIME start,end,kernel,user;
    if(GetProcessTimes(GetCurrentProcess(),&start,&end,&kernel,&user)){
        auto ticks=[](FILETIME t){return (uint64_t(t.dwHighDateTime)<<32) + t.dwLowDateTime;};
        return (ticks(user)+ticks(kernel))*1.e-7;
    }
    return std::numeric_limits<double>::quiet_NaN();
#else
    auto t=std::clock();
    return t==std::clock_t(-1) ? std::numeric_limits<double>::quiet_NaN() : double(t)/CLOCKS_PER_SEC;
#endif
}

constexpr int ticks_per_lap=800;
struct Car {
    ers::Learner learner;
    ers::Sections sections;
    ers::Trajectory trajectory;
    ers::AiStrategyState ai;
    ers::Response response;
    ers::DeliveryMap model;
    ers::Diagnostics diagnostics;
    unsigned weighted{};
    double checksum{};

    void poll(ers::Circuit& circuit,int tick,int id){
        constexpr double capacity=4.e6, maximum=350000., dt=.1;
        const int sample=tick+7*id, lap=sample/ticks_per_lap, phase=sample%200;
        const double pos=double(sample%ticks_per_lap)/ticks_per_lap;
        const bool straight=phase<100, braking=phase>=100 && phase<140;
        const double deploy=phase<50 ? 136000. : 0., harvest=braking ? 170000. : 0.;
        const double throttle=straight ? 1. : braking ? 0. : .65, brake=braking ? .8 : 0.;
        const double store=1600000.-13600.*std::min(50,phase)+17000.*std::clamp(phase-100,0,40);
        const double speed=straight ? 90. : 45.;
        const int gear=straight ? 8 : 4, raw=id ? 1 : 3;
        const ers::EnergyPoint point{lap,raw,pos,store,capacity,dt,straight,true,throttle,brake,deploy,maximum};
        sections.observe(circuit,point,speed);
        learner.feed(point);
        ers::SocSetpoints base;
        if(id)base.finish=.15;
        const double gain=learner.recent_gain(lap);
        const auto mode=ers::ai_strategy(ai,ers::StrategySession::race,ers::QualifyingPhase::unknown,
            store/capacity,base,{id%2 ? 900 : 2000,-1,false,gain,false,false,dt,id==0}).value();
        const auto soft=ai.soft_target(base);
        base=ai.targets(base);
        const auto goal=ers::strategy_setpoints(mode,base).value().finish;
        ers::StrategyInput input{mode,base,pos,5600.,speed,store,capacity,deploy,maximum,
            throttle,brake,dt,straight,trajectory.target(lap,mode,pos,store/capacity,soft,capacity),ai.pressing()};
        const double run=straight ? circuit.horizon(pos,5600.,speed,{}) : 0.;
        input.soft_goal=soft;
        input.recent_gain=gain;
        input.deploy_left_j=6.e6;
        if(straight){
            model.observe({lap,raw,gear,mode,pos,speed,dt,deploy,maximum,throttle,brake,
                           store/capacity-goal,input.deploy_left_j,harvest,run});
            input.gear=gear;
            input.expected_w=model.expected_w;
            input.geometric_s=run;
            input.delivery_factor=ers::window_factor(input,run,model.factor(circuit,5600.,run));
        }else model.interrupt();
        auto plan=ers::plan_strategy(input,&learner.stock_modes[raw],&learner.road_modes[raw],
                                     &learner.priorities[raw]).value();
        weighted+=plan.allocation.has_value();
        const double unknown=std::numeric_limits<double>::quiet_NaN();
        if(!braking){
            response.adjust(plan,input,gear,raw,harvest,run/input.delivery_factor);
            response.command(gear,raw,mode,plan.scale);
            if(straight)model.command(plan.scale);
        }else response.release(false);
        // Assume perfect readback of a unit cell for the synthetic command.
        auto result=diagnostics.observe({dt,deploy,harvest,throttle,brake,gear,raw,int(mode),
            braking ? unknown : plan.scale,maximum,plan.soc<=goal && !braking,unknown,unknown});
        checksum+=plan.scale+result.blocked_s+result.flow[0]+result.outcome[0];
    }
};

int integer(std::string_view text){
    int value=0;
    const char* end=text.data()+text.size();
    auto parsed=std::from_chars(text.data(),end,value);
    return parsed.ec==std::errc{} && parsed.ptr==end ? value : 0;
}
}

int main(int argc,char** argv){
    const int count=argc>1 ? integer(argv[1]) : 22, laps=argc>2 ? integer(argv[2]) : 70;
    if(argc>3 || count<1 || count>32 || laps<5 || laps>500){
        std::cerr<<"Usage: benchmark [cars 1..32] [laps 5..500]\n";
        return 2;
    }
    using Clock=std::chrono::steady_clock;
    const int polls=laps*ticks_per_lap;
    std::vector<Car> cars(count);
    ers::Circuit circuit;
    std::vector<double> times(polls);
    const double start=cpu_seconds();
    for(int tick=0;tick<polls;++tick){
        auto before=Clock::now();
        for(int id=0;id<count;++id)cars[id].poll(circuit,tick,id);
        times[tick]=std::chrono::duration<double,std::micro>(Clock::now()-before).count();
    }
    const double cpu=cpu_seconds()-start, memory=peak_mib();
    double checksum=0.;
    unsigned weighted=0;
    for(const auto& car:cars){
        if(!car.weighted || car.sections.ready!=ers::road_cells || !std::isfinite(car.checksum)){
            std::cerr<<"Incomplete workload\n";
            return 1;
        }
        checksum+=car.checksum;
        weighted+=car.weighted;
    }
    std::sort(times.begin(),times.end());
    std::cout<<std::fixed<<std::setprecision(3)
             <<"cars="<<count<<" laps="<<laps<<" polls="<<polls<<" decisions="<<polls*count
             <<" weighted="<<weighted<<" checksum="<<checksum
             <<"\ncpu_s="<<cpu<<" cpu_us_per_poll="<<cpu*1.e6/polls
             <<" wall_p99_us="<<times[99*polls/100-1]<<" wall_max_us="<<times.back()
             <<" peak_process_MiB="<<memory<<'\n';
}
