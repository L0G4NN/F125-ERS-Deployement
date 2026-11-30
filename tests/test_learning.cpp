#include "learner.hpp"
#include <cassert>
#include <cmath>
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
    b.reset();for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i){if(i<45||i>55)b.feed(point(lap,i));}
    assert(b.modes[1].count==0);
    b.reset();for(int lap=0;lap<4;++lap)for(int i=0;i<100;++i){auto p=point(lap,i);if(i==50)p.capacity=5000000.;b.feed(p);}
    assert(b.modes[1].count==0);
    EnergyStats s;LapEnergy l{};l.net_j.fill(-100.);s.add(l);l.net_j.fill(100.);s.add(l);assert(s.mean[0]==0&&std::abs(s.sd(0)-std::sqrt(20000.))<1e-6);
}
