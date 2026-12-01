#include "profile_map.hpp"
#include <cassert>
#include <limits>

int main(){
    ers::EnergyStats history;
    history.mean[0]=300;
    history.mean[1]=-100;
    history.mean[2]=300;
    auto plan=[&](double charge,double pos=0.,double floor=.15,double finish=.30){
        return ers::plan_map(history,pos,charge,1000,floor,finish);
    };
    assert(!plan(500));
    history.count=3;
    const auto high=plan(900);
    assert(high && high->net_j[0]==300 && high->net_j[1]==-100 && high->end_store_j.back()==400);
    const auto lower=plan(500);
    assert(lower && lower->net_j[0]==150 && lower->net_j[2]==150 && lower->end_store_j.back()==300);
    assert(lower->finish_shortfall_j==0);
    const auto low=plan(50);
    assert(low && low->net_j[0]==0 && low->net_j[1]==-100 && low->finish_shortfall_j==150);
    const auto partial=plan(900,.5/ers::bins);
    assert(partial && partial->current==0 && partial->net_j[0]==150);
    const auto changed=plan(980,1./ers::bins);
    assert(changed && changed->current==1 && changed->net_j[1]==-20);
    const auto floor=plan(300,2./ers::bins,.25,.10);
    assert(floor && floor->net_j[2]==50 && floor->end_store_j.back()==250);
    assert(!plan(500,1.));
    assert(!plan(500,0.,.15,1.1));
    history.mean[2]=std::numeric_limits<double>::quiet_NaN();
    assert(!plan(500));
}
