#include "sections.hpp"
#include <cassert>
using namespace ers;

int main(){
    Circuit circuit;
    Sections a,b;
    auto sample=[&](Sections& h,int lap,double i,bool open=true,bool controlled=false,int mode=1,
                    double watts=0.,double v=80.){
        h.observe(circuit,{lap,mode,i/128.,3e6-i*1000,4e6,.1,open,controlled,
                          open ? 1. : 0.,open ? 0. : 1.,watts,350000},v);
    };
    // A start inside a cell and a break inside the next must not earn visits.
    sample(a,1,.25);sample(a,1,1.5);a.interrupt();sample(a,1,2);
    assert(!a.visits(0) && !a.visits(1));
    sample(a,1,3);sample(a,1,4);
    sample(b,1,2);sample(b,1,3);sample(b,1,4);
    assert(circuit.straight(2) && circuit.straight(3));
    a.interrupt();
    assert(a.rewind(circuit,1,3./128));
    assert(circuit.straight(2) && !circuit.known(3));
    sample(a,1,3,false);sample(a,1,4,false);
    assert(circuit.known(3) && !circuit.straight(3) && a.visits(3)==1);
    a.discard(circuit);
    assert(b.visits(2)==1 && !circuit.known(2));
    b.discard(circuit);
    // Independently cover every cell with whole laps deliberately interrupted.
    for(int lap=1;lap<=3;++lap){
        for(int i=0;i<128;++i){
            sample(a,lap,i);
            if(i==60){a.interrupt();sample(a,lap,i);}
        }
        sample(a,lap+1,0);
    }
    assert(a.ready==128);
    assert(a.calibrated(1,false)==128 && !a.calibrated(1,true));
    assert(!a.finish(1,true,.5,3e6,4e6) && !a.finish(3,false,.5,3e6,4e6));
    assert(a.finish(1,false,.5,3e6,4e6).value()==3064000);
    sample(a,4,1,true,false,1,90000);
    assert(a.power_error_w && *a.power_error_w==90000 && a.net_error_j==0.);
    // A rewind invalidates even committed passes from later laps.
    assert(a.rewind(circuit,3,.5) && a.ready==64 && a.visits(0)==3 && a.visits(64)==2);
    assert(!a.finish(1,false,.75,3e6,4e6));
    a.discard(circuit);
    for(int lap=1;lap<=3;++lap){
        sample(a,lap,127,true,true);
        sample(a,lap+1,0,true,true);
    }
    assert(a.finish(1,true,127./128,3e6,4e6) && !a.finish(1,false,127./128,3e6,4e6));
    a.discard(circuit);
    for(int lap=1;lap<=3;++lap){
        sample(a,lap,127,true,true);
        sample(a,lap+1,0,true,true,2);
    }
    assert(a.calibrated(1,true)==0);
    assert(a.ready==1 && !a.finish(1,true,127./128,3e6,4e6));
    assert(!a.finish(1,false,127./128,3e6,4e6));
    a.discard(circuit);
    sample(a,1,0);sample(a,1,2);
    assert(!a.visits(0) && !a.visits(1));
}
