#include "learner.hpp"
#include <cassert>
#include <cmath>
#include <limits>
using namespace ers;
int main(){
    Learner a,b;
    auto point=[](int lap,int i,int mode=1){return EnergyPoint{lap,mode,i/100.,3000000.-lap*100000.-i*1000.,4000000.,0.1};};
    for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i)a.feed(point(lap,i));
    assert(a.modes[1].count==2&&b.modes[1].count==0);
    for(double x:a.modes[1].mean)assert(std::abs(x-6250.)<1e-5);
    assert(a.modes[1].sd(0)<1e-5);
    a.feed(point(2,50));assert(a.modes[1].count==0); // rewind invalidates all prior learning
    for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i)b.feed(point(lap,i,i==50?2:1));
    assert(b.modes[1].count==0&&b.modes[2].count==0);
    b.reset();for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i){if(i==50)b.interrupt();else b.feed(point(lap,i));}
    assert(b.modes[1].count==0);
    b.reset();
    for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i){
        auto p=point(lap,i);
        p.capacity+=(lap*100+i)*0.1;
        b.feed(p);
    }
    assert(b.modes[1].count==0); // small steps cumulatively exceed the lap's tolerance
    b.reset();
    for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i){
        auto p=point(lap,i);
        b.feed(p);
        if(i==50){p.fraction-=0.000001;b.feed(p);}
    }
    assert(b.modes[1].count==2);
    for(double x:b.modes[1].mean)assert(std::abs(x-6250.)<1e-5);
    b.reset();
    for(int i=0;i<100;++i) {
        auto p=point(0,i);
        p.lap=std::numeric_limits<int>::max();
        assert(!b.feed(p));
    }
    b.reset();for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i){if(i<45||i>55)b.feed(point(lap,i));}
    assert(b.modes[1].count==0);
    b.reset();for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i){auto p=point(lap,i);if(i==50)p.capacity=5000000.;b.feed(p);}
    assert(b.modes[1].count==0);
    EnergyStats s;LapEnergy l{};l.net_j.fill(-100.);s.add(l);l.net_j.fill(100.);s.add(l);assert(s.mean[0]==0&&std::abs(s.sd(0)-std::sqrt(20000.))<1e-6);

    EnergyStats projection;
    LapEnergy cycle{1,1};
    cycle.net_j[0]=200;
    cycle.net_j[1]=-1000;
    cycle.net_j[15]=90;
    projection.add(cycle);
    projection.add(cycle);
    assert(!projection.forecast(0,50,100));
    projection.add(cycle);
    auto full=projection.forecast(0,50,100);
    assert(full && full->minimum_j==0 && full->finish_j==10);
    auto halfway=projection.forecast(15.5/bins,100,100);
    assert(halfway && halfway->minimum_j==55 && halfway->finish_j==55);
    assert(!projection.forecast(1.,50,100));
    assert(!projection.forecast(0,101,100));
    assert(!projection.forecast(std::numeric_limits<double>::quiet_NaN(),50,100));

    Learner validation;
    std::optional<LapEnergy> completed;
    for(int lap=0;lap<=5;++lap){
        for(int i=0;i<(lap==5?1:100);++i){
            auto p=point(lap,i);
            // Lap 4 consumes 50 kJ more than the preceding three training laps.
            if(lap==4)p.joules-=i*500.;
            if(lap==5)p.joules-=50000.;
            if(auto result=validation.feed(p)){
                if(result->lap<4)assert(!result->finish_error_j);
                completed=result;
            }
        }
    }
    assert(completed && completed->lap==4 && completed->finish_error_j);
    assert(std::abs(*completed->finish_error_j-50000.)<1e-5);
    assert(!validation.modes[2].forecast(0,1000000,4000000));
    auto changed=point(5,1);
    changed.capacity+=100.;
    validation.feed(changed);
    assert(validation.modes[1].count==0);
    assert(validation.stock_modes[1].count==0);

    Learner controlled;
    for(int lap=0;lap<=5;++lap){
        for(int i=0;i<(lap==5?1:100);++i){
            auto p=point(lap,i);
            p.controlled=(lap==2 && i==50) || (lap==4 && i==0);
            if(auto result=controlled.feed(p))assert(result->controlled==(result->lap>=2));
        }
    }
    assert(controlled.modes[1].count==4 && controlled.stock_modes[1].count==1);

    Learner line;
    for(int lap=0;lap<4;++lap) {
        for(int i=0;i<100;++i)line.feed(point(lap,i));
        auto end=point(lap,100);
        end.fraction=std::nextafter(1.,0.);
        line.feed(end);
    }
    const auto crossing=line.feed(point(4,0));
    assert(crossing && crossing->lap==3 && line.stock_modes[1].count==3);
    for(double net:crossing->net_j)assert(std::abs(net-6250.)<1e-5);
}
