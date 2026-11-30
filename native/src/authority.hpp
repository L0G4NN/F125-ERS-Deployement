#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include "controller.hpp"

namespace ers {
// Portable lease protocol only. No Swofty write backend is linked.
// A backend must guarantee generation/identity-scoped removal even if a slot is reused.
struct LeaseIdentity {
    uint32_t generation{}, vehicle{}, participant{};
    uint64_t incarnation{}; // backend-proven identity, never guessed from vehicle id
    bool operator==(const LeaseIdentity&) const = default;
};
struct Permission {
    bool offline{}, live{}, binding_verified{}, boost_known{}, boost{}, player{}, ai_verified{}, medium{};
    bool permits() const {
        return offline&&live&&binding_verified&&boost_known&&!boost&&medium&&(player||ai_verified);
    }
};
struct LeaseRequest {
    LeaseIdentity id;
    Permission gate;
    Decision decision;
    double observed_deploy_w{};
};
struct LeaseBackend {
    virtual ~LeaseBackend() = default;
    // Contract: failed acquisition has NO side effect. Successful token owns exactly one scoped layer.
    virtual std::optional<uint64_t> acquire(LeaseIdentity,double scale)=0;
    // False means restoration unconfirmed; token remains owned and must be retried.
    virtual bool release(uint64_t)=0;
};
enum class LeaseResult { native, simulated_apply, held, restore_failed, acquire_failed, locked };
class LeaseManager {
    struct Slot { std::optional<uint64_t> token; LeaseIdentity id{}; double scale=1; };
    std::array<Slot,32> slots{};
    bool fault=false;
    bool drop(Slot& slot,LeaseBackend& backend){
        if(!slot.token)return true;
        if(!backend.release(*slot.token)){fault=true;return false;}
        slot={};return true;
    }
public:
    LeaseManager() = default;
    LeaseManager(const LeaseManager&) = delete;
    LeaseManager& operator=(const LeaseManager&) = delete;

    bool faulted() const{return fault;}
    bool restore_all(LeaseBackend& backend){
        bool ok=true;
        for(auto& slot:slots)if(!drop(slot,backend))ok=false;
        return ok;
    }
    // Fault is sticky. Explicit rearm is possible only after confirmed cleanup.
    bool rearm(LeaseBackend& backend){if(!restore_all(backend))return false;fault=false;return true;}
    LeaseResult update(const LeaseRequest& r,LeaseBackend& backend){
        if(r.id.vehicle>=slots.size()){fault=true;return restore_all(backend)?LeaseResult::locked:LeaseResult::restore_failed;}
        auto& slot=slots[r.id.vehicle];
        if(fault){return restore_all(backend)?LeaseResult::locked:LeaseResult::restore_failed;}
        const double w=r.decision.proposed_reduction_w;
        const bool allowed=r.gate.permits()&&r.id.incarnation!=0&&r.decision.reason==Reason::deficit&&
            std::isfinite(w)&&w>0&&std::isfinite(r.observed_deploy_w)&&r.observed_deploy_w>0;
        if(!allowed){if(!drop(slot,backend)){restore_all(backend);return LeaseResult::restore_failed;}return LeaseResult::native;}
        // Prototype cap: no more than 10% reduction; quantize to 1% to avoid lease churn.
        const double reduction=std::floor(std::min(0.10,w/r.observed_deploy_w)*100.0+1e-9)/100.;
        const double scale=1.-reduction;
        if(scale>=1){if(!drop(slot,backend)){restore_all(backend);return LeaseResult::restore_failed;}return LeaseResult::native;}
        if(slot.token&&slot.id==r.id&&slot.scale==scale)return LeaseResult::held;
        if(!drop(slot,backend)){restore_all(backend);return LeaseResult::restore_failed;}
        auto token=backend.acquire(r.id,scale);
        if(!token){
            fault=true;
            return restore_all(backend)?LeaseResult::acquire_failed:LeaseResult::restore_failed;
        }
        slot={token,r.id,scale};return LeaseResult::simulated_apply;
    }
};
}
