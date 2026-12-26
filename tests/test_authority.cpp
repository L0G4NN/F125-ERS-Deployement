#include "authority.hpp"
#include <cassert>
#include <map>
#include <type_traits>
using namespace ers;
struct Fake:LeaseBackend{
    uint64_t next=1;std::map<uint64_t,double> active;bool fail_add=false,fail_remove=false;
    std::optional<uint64_t> acquire(LeaseIdentity,double scale) override {
        if(fail_add)return {};
        auto token=next++;
        active[token]=scale;
        return token;
    }
    bool release(uint64_t t) override {if(fail_remove)return false;return active.erase(t)==1;}
};
static_assert(!std::is_copy_constructible_v<LeaseManager>);
static_assert(!std::is_move_constructible_v<LeaseManager>);

int main(){
    Fake b;LeaseManager m;
    LeaseRequest r{{1,0,2,17},{true,true,true,true,false,true,false,true},{Reason::deficit,50000,40000},200000};
    assert(m.update(r,b)==LeaseResult::simulated_apply&&b.active.size()==1);
    assert(std::abs(b.active.begin()->second-.9)<1e-8);
    assert(m.update(r,b)==LeaseResult::held&&b.next==2);
    r.gate.boost=true;assert(m.update(r,b)==LeaseResult::native&&b.active.empty());r.gate.boost=false;
    r.gate.player=false;assert(m.update(r,b)==LeaseResult::native);r.gate.player=true;
    r.gate.binding_verified=false;assert(m.update(r,b)==LeaseResult::native);r.gate.binding_verified=true;
    r.gate.offline=false;assert(m.update(r,b)==LeaseResult::native);r.gate.offline=true;
    r.gate.boost_known=false;assert(m.update(r,b)==LeaseResult::native);r.gate.boost_known=true;
    r.decision.reason=Reason::no_deficit;assert(m.update(r,b)==LeaseResult::native);r.decision.reason=Reason::deficit;
    assert(m.update(r,b)==LeaseResult::simulated_apply);
    r.id.incarnation=18;assert(m.update(r,b)==LeaseResult::simulated_apply&&b.active.size()==1);
    auto other=r;other.id.vehicle=63;assert(m.update(other,b)==LeaseResult::simulated_apply&&b.active.size()==2);
    b.fail_remove=true;r.gate.live=false;assert(m.update(r,b)==LeaseResult::restore_failed&&m.faulted()&&b.active.size()==2);
    b.fail_remove=false;assert(m.update(other,b)==LeaseResult::locked&&b.active.empty());
    assert(m.rearm(b));b.fail_add=true;assert(m.update(other,b)==LeaseResult::acquire_failed&&m.faulted());
    assert(m.restore_all(b)&&b.active.empty());
    assert(m.rearm(b));b.fail_add=false;assert(m.update(other,b)==LeaseResult::simulated_apply);
    assert(m.restore_all(b)&&b.active.empty());

    // A failed acquisition on another car can leave an existing lease awaiting restoration.
    assert(m.update(other,b)==LeaseResult::simulated_apply);
    r.gate.live=true;
    b.fail_add=true;
    b.fail_remove=true;
    assert(m.update(r,b)==LeaseResult::restore_failed);
    assert(m.faulted()&&b.active.size()==1);
    assert(!m.rearm(b));
    b.fail_remove=false;
    assert(m.update(r,b)==LeaseResult::locked&&b.active.empty());
    assert(m.rearm(b));
}
