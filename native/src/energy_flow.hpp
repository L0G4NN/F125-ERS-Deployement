#pragma once
#include <algorithm>
#include <cmath>
#include <optional>

namespace ers {
// Kinetic ERS reference model. All lap energy budgets are measured at the battery.
struct EnergyLimits {
    double capacity_j, max_drive_w, max_recovery_w; // power limits at the motor shaft
    double discharge_efficiency, recovery_efficiency;
    double deploy_budget_j, harvest_budget_j;
};

struct EnergyAccount {
    double store_j, deployed_j, harvested_j;
};

// The caller supplies a signed MGU-K request: positive drives, negative regenerates.
// Recoverable shaft power is supplied by the vehicle model for this step.
struct EnergyDemand {
    double requested_shaft_w, recoverable_shaft_w, seconds;
};

struct EnergyStep {
    double delivered_shaft_w;
    EnergyAccount after;
};

inline std::optional<EnergyStep> energy_step(const EnergyAccount& before, const EnergyLimits& limits,
                                              const EnergyDemand& demand) {
    for(double v : {before.store_j, before.deployed_j, before.harvested_j, limits.capacity_j,
                    limits.max_drive_w, limits.max_recovery_w, limits.deploy_budget_j,
                    limits.harvest_budget_j, demand.recoverable_shaft_w})
        if(!std::isfinite(v) || v<0)return {};
    for(double efficiency : {limits.discharge_efficiency, limits.recovery_efficiency})
        if(!std::isfinite(efficiency) || efficiency<=0 || efficiency>1)return {};
    if(limits.capacity_j<=0 || before.store_j>limits.capacity_j || !std::isfinite(demand.seconds) ||
       demand.seconds<=0 || !std::isfinite(demand.requested_shaft_w))return {};

    EnergyStep step{0,before};
    if(demand.requested_shaft_w>0){
        const double requested_w=std::min(demand.requested_shaft_w,limits.max_drive_w);
        const double budget=std::max(0.,limits.deploy_budget_j-before.deployed_j);
        const double drawn=std::min({requested_w*demand.seconds/limits.discharge_efficiency,
                                     before.store_j,budget});
        step.after.store_j-=drawn;
        step.after.deployed_j+=drawn;
        step.delivered_shaft_w=drawn*limits.discharge_efficiency/demand.seconds;
    }else if(demand.requested_shaft_w<0){
        const double braking_w=std::min({-demand.requested_shaft_w,limits.max_recovery_w,
                                         demand.recoverable_shaft_w});
        const double budget=std::max(0.,limits.harvest_budget_j-before.harvested_j);
        const double stored=std::min({braking_w*limits.recovery_efficiency*demand.seconds,
                                      limits.capacity_j-before.store_j,budget});
        step.after.store_j+=stored;
        step.after.harvested_j+=stored;
        step.delivered_shaft_w=-(stored/demand.seconds)/limits.recovery_efficiency;
    }
    return step;
}
}
