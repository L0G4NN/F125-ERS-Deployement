#include "controller.hpp"
#include <cassert>
#include <iostream>
#include <limits>
using namespace ers;
int main(){
    auto profiles=parse_profiles("test 5000 medium 0 0.5 0.1 1000000\ntest 5000 medium 0.5 1 0.9 1000000\n");assert(profiles&&profiles->size()==1);
    auto p=match(*profiles,"test",5000);assert(p&& !match(*profiles,"wrong",5000)&&!match(*profiles,"test",5100));
    assert(!parse_profiles("test 5000 medium 0 0.4 0.1 1\ntest 5000 medium 0.5 1 0.9 1"));
    assert(!parse_profiles("test 5000 medium 0 0.5 0.1 1\ntest 5000 medium 0.499999999 1 0.9 1"));
    assert(!parse_profiles("test 5000 medium 0 0.5 0.1 1\ntest 5000 medium 0.500000001 1 0.9 1"));
    assert(!parse_profiles("test 5000 medium 0 0.999999999 0.1 1"));
    assert(!parse_profiles("test 5000 medium 0 1 1.5 1"));
    assert(!parse_profiles("test 5000 bogus 0 1 0 1"));
    auto multi=parse_profiles("test 5000 medium 0 1 0 1\ntest 5000 overtake 0 1 1 2\ntest 5000 none 0 1 1 -3\ntest 5000 hotlap 0 1 1 4\n");
    assert(multi&&multi->size()==4&&match(*multi,"test",5000,Mode::overtake)->zones[0].net_j==2);
    assert(match(*multi,"test",5000,Mode::none)->zones[0].net_j==-3);
    assert(!match(*profiles,"test",5000,Mode::hotlap));
    assert(parse_profiles("# empty\n")->empty());
    State a,b; Settings cfg{.reserve=.15}; Sample s{true,true,false,true,Mode::medium,1,0.1,4000000,4000000,300000,350000,1,0,0.1};
    assert(evaluate(a,s,p,cfg).reason==Reason::no_deficit); // high SOC + low priority never triggers alone
    s.store_j=800000;
    for(int i=0;i<4;++i) assert(evaluate(a,s,p,cfg).reason==Reason::confirming);
    auto d=evaluate(a,s,p,cfg);assert(d.reason==Reason::deficit&&d.proposed_reduction_w>0&&d.proposed_reduction_w<=70000);
    assert(evaluate(b,s,p,cfg).reason==Reason::confirming); // per-car independence
    s.boost=true;assert(evaluate(a,s,p,cfg).reason==Reason::native_mode);s.boost=false;
    assert(evaluate(a,s,p,cfg).reason==Reason::confirming); // dwell reset
    s.mode_verified=false;assert(evaluate(a,s,p,cfg).reason==Reason::native_mode);s.mode_verified=true;
    s.mode=Mode::overtake;assert(evaluate(a,s,p,cfg).reason==Reason::native_mode);s.mode=Mode::medium;
    assert(evaluate(a,s,nullptr,cfg).reason==Reason::no_profile);
    a={};s.pos=0.6;assert(evaluate(a,s,p,cfg).reason==Reason::protected_zone);
    s.pos=0.2;assert(evaluate(a,s,p,cfg).reason==Reason::invalid); // rewind
    s.brake=0.2;assert(evaluate(a,s,p,cfg).reason==Reason::protected_zone);s.brake=0;
    s.deploy_w=-50000; // Signed power can be reported during native recovery.
    assert(evaluate(a,s,p,cfg).reason==Reason::protected_zone);
    s.deploy_w=std::numeric_limits<double>::quiet_NaN();
    assert(evaluate(a,s,p,cfg).reason==Reason::invalid);
    s.deploy_w=300000;
    s.active=false;assert(evaluate(a,s,p,cfg).reason==Reason::invalid);s.active=true;
    s.store_j=std::numeric_limits<double>::quiet_NaN();assert(evaluate(a,s,p,cfg).reason==Reason::invalid);
    s.store_j=800000;s.dt=0.5;assert(evaluate(a,s,p,cfg).reason==Reason::invalid);
    // Harvest saturation: early gain cannot be stored beyond battery capacity.
    Profile q{"test",5000,Mode::medium,{{0,0.5,0.2,-4000000},{0.5,1,0.2,3900000}}};
    s.dt=0.1;s.pos=0;s.store_j=3500000;assert(evaluate(a,s,&q,cfg).deficit_j>0);
    // Only the current zone is prorated. The protected zone still contributes its full drain.
    a={};s.pos=0.25;s.store_j=800000;
    assert(evaluate(a,s,p,cfg).deficit_j==1300000);
    a={};s.pos=0.5;
    d=evaluate(a,s,p,cfg);
    assert(d.reason==Reason::protected_zone&&d.deficit_j==800000);
    // A new lap must be an actual crossing within the progress-gap limit.
    a={};s.pos=0.98;s.lap=1;
    assert(evaluate(a,s,p,cfg).reason!=Reason::invalid);
    s.pos=0.01;s.lap=2;
    assert(evaluate(a,s,p,cfg).reason==Reason::confirming);
    s.lap=3;
    assert(evaluate(a,s,p,cfg).reason==Reason::invalid);
    s.lap=std::numeric_limits<int>::max();
    assert(evaluate(a,s,p,cfg).reason==Reason::confirming);
    assert(evaluate(a,s,p,cfg).reason==Reason::confirming);
    std::cout<<"All controller regression assertions passed\n";
}
