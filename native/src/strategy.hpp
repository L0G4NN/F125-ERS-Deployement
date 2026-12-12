#pragma once
#include "straight_plan.hpp"

namespace ers {
enum class StrategyMode { charge, race, qualify };
enum class StrategySession { race, qualifying };
enum class QualifyingPhase { unknown, out_lap, flying_lap, in_lap };

inline std::optional<StrategyMode> strategy_mode(int selection) {
    switch(selection) {
        case 0: return StrategyMode::charge;
        case 1: return StrategyMode::race;
        case 2: return StrategyMode::qualify;
    }
    return {};
}

inline const char* name(StrategyMode mode) {
    switch(mode) {
        case StrategyMode::charge: return "Charge";
        case StrategyMode::race: return "Race";
        case StrategyMode::qualify: return "Qualify";
    }
    return "Unknown";
}

struct SocSetpoints {
    double minimum{0.15}, maximum{0.80}, finish{0.30};
};

inline std::optional<SocSetpoints> strategy_setpoints(StrategyMode mode, SocSetpoints base) {
    if(!(0 <= base.minimum && base.minimum < base.maximum && base.maximum <= 1) ||
       !(0 <= base.finish && base.finish <= 1))return {};
    switch(mode) {
        case StrategyMode::charge: base.finish=base.maximum; break;
        case StrategyMode::race: base.finish=std::clamp(base.finish,base.minimum,base.maximum); break;
        case StrategyMode::qualify: base.finish=base.minimum; break;
        default: return {};
    }
    return base;
}

struct AiStrategyState { bool charging{}; };

inline std::optional<StrategyMode> ai_strategy(AiStrategyState& state, StrategySession session,
                                              QualifyingPhase phase, double soc, SocSetpoints base) {
    const auto race=strategy_setpoints(StrategyMode::race,base);
    if(!race || !(0 <= soc && soc <= 1)) {
        state={};
        return {};
    }
    if(session==StrategySession::qualifying) {
        state={};
        switch(phase) {
            case QualifyingPhase::out_lap:
            case QualifyingPhase::in_lap: return StrategyMode::charge;
            case QualifyingPhase::flying_lap: return StrategyMode::qualify;
            case QualifyingPhase::unknown: return {};
        }
        return {};
    }
    if(session!=StrategySession::race) {
        state={};
        return {};
    }
    const double resume=race->finish>race->minimum ? race->finish :
        race->minimum+(race->maximum-race->minimum)/2;
    if(state.charging)state.charging=soc<resume;
    else state.charging=soc<=race->minimum;
    return state.charging ? StrategyMode::charge : StrategyMode::race;
}

struct StrategyInput {
    StrategyMode mode{StrategyMode::race};
    SocSetpoints setpoints{};
    double position{}, lap_length_m{}, speed_mps{}, store_j{}, capacity_j{};
    double native_deploy_w{}, native_max_deploy_w{}, throttle{}, brake{}, step_s{};
    bool on_straight{};
};

struct StrategyPlan {
    SocSetpoints setpoints;
    double soc{}, scale{1};
    std::optional<ProfileMap> map;
    std::optional<StraightPlan> straight;
    const char* budget_source = "soc_taper";
    bool corner_adjusted{}, reserve_limited{};
    std::optional<Allocation> allocation{};
    double lap_budget_j{};
};

// Once the current straight is validated, split charge over known straight distance to
// the timing line. Any continuation beyond the line belongs to the next lap's budget.
inline double straight_share_to_finish(const EnergyStats& road, double position) {
    const auto known=[&](unsigned cell) {
        return 3u*road.straight_votes[cell]>=2u*road.count;
    };
    const double progress=position*road_cells;
    auto cell=static_cast<unsigned>(progress);
    while(cell<road_cells && known(cell))++cell;
    const double current_cells=cell-progress;
    unsigned later_cells=0;
    for(;cell<road_cells;++cell)
        later_cells+=known(cell);
    return current_cells/(current_cells+later_cells);
}

// Scale only positive native deployment. The current output can already be scaled, so available
// capability supplies a stable reference for power limits even while deployment falls to zero.
inline std::optional<StrategyPlan> plan_strategy(const StrategyInput& in,
                                                const EnergyStats* baseline = nullptr,
                                                const EnergyStats* road = nullptr,
                                                const PriorityProfile* priorities = nullptr) {
    const auto setpoints=strategy_setpoints(in.mode,in.setpoints);
    if(!setpoints || !(0 <= in.position && in.position < 1) ||
       !std::isfinite(in.lap_length_m) || in.lap_length_m<=0 ||
       !std::isfinite(in.speed_mps) || in.speed_mps<=0 ||
       !std::isfinite(in.capacity_j) || in.capacity_j<=0 || !(0 <= in.store_j && in.store_j <= in.capacity_j) ||
       !std::isfinite(in.native_deploy_w) || !std::isfinite(in.native_max_deploy_w) || in.native_max_deploy_w<=0 ||
       !(0 <= in.throttle && in.throttle <= 1) || !(0 <= in.brake && in.brake <= 1) ||
       !(0 < in.step_s && in.step_s <= 0.25))return {};

    const auto [minimum,maximum,finish]=*setpoints;
    StrategyPlan plan{*setpoints,in.store_j/in.capacity_j,1,{},{}};

    const bool accelerating_straight=in.on_straight && in.throttle>=0.90 && in.brake<=0.02;
    const auto step_scale=[&](double reserve) {
        const double spendable_j=std::max(0.,in.store_j-in.capacity_j*reserve);
        return std::min(1.,spendable_j/in.step_s/in.native_max_deploy_w);
    };
    if(in.mode!=StrategyMode::charge && priorities)plan.allocation=priorities->remaining(in.position,in.throttle,accelerating_straight,
                                                        in.native_max_deploy_w);
    if(!plan.allocation && baseline)
        plan.map=plan_map(*baseline,in.position,in.store_j,in.capacity_j,minimum,finish,maximum);
    const unsigned section=static_cast<unsigned>(in.position*bins);
    bool using_stock_budget=false;
    if(!road)road=baseline;
    if(road && accelerating_straight) {
        // Straight geometry can be learned independently of energy. With geometry only, use
        // present charge above the finish target and credit no recovery or scheduled spending.
        ProfileMap current_charge;
        current_charge.current=section;
        current_charge.end_store_j.fill(in.store_j);
        plan.straight=plan_straight(*road,plan.map ? *plan.map : current_charge,
            in.position,in.lap_length_m,in.speed_mps,in.store_j,in.capacity_j,
            minimum,maximum,finish,in.native_max_deploy_w,true);
        if(plan.straight && (!std::isfinite(plan.straight->length_m) ||
           !std::isfinite(plan.straight->remaining_m) || !std::isfinite(plan.straight->horizon_s) ||
           plan.straight->horizon_s<=0))plan.straight.reset();
        if(plan.straight && !plan.allocation && in.mode!=StrategyMode::charge) {
            auto& straight=*plan.straight;
            // A 1/16-lap bin can contain both a straight and heavy braking. Zero net
            // drain there is not evidence that the straight needs zero assist. Keep
            // its distance share of *present* charge even with a stock forecast.
            const double share=straight_share_to_finish(*road,in.position) *
                               std::max(0.,in.store_j-finish*in.capacity_j);
            const bool use_share=!plan.map || share>straight.budget_j;
            using_stock_budget=!use_share;
            plan.budget_source=use_share && plan.map ? "geometry_floor" : "straight_budget";
            if(use_share){
                straight.budget_j=share;
                const double band=std::clamp((plan.soc-minimum)/(maximum-minimum),0.,1.);
                straight.target_w=std::min(in.native_max_deploy_w*band,share/straight.horizon_s);
            }
        }
    }

    if(in.mode==StrategyMode::charge) {
        plan.budget_source="charge_target";
        plan.scale=step_scale(maximum);
        plan.reserve_limited=plan.scale<1;
        return plan;
    }
    if(priorities && plan.allocation){
        const auto& a=*plan.allocation;
        plan.budget_source="weighted_lap";
        plan.lap_budget_j=std::max(0.,in.store_j-in.capacity_j*finish+a.recovery_credit_j);
        // Recovery only informs pacing. Never borrow below the finish
        // reserve on the assumption that the next braking zone will deliver.
        const double target=in.brake>0.02 || in.throttle<0.5 ? 0. :
            std::min(1.,plan.lap_budget_j*a.weight/a.weighted_demand_j);
        const double cap=step_scale(finish);
        plan.reserve_limited=cap<target;
        plan.corner_adjusted=!accelerating_straight && target>0;
        plan.scale=std::min(target,cap);
        if(plan.straight){
            // Report this straight's share for diagnostics. It never
            // overrides the common lap budget or the instantaneous reserve.
            const double end=in.position+plan.straight->remaining_m/in.lap_length_m;
            const auto later=priorities->remaining(end,1.,false,in.native_max_deploy_w);
            const double fraction=later ? 1.-later->weighted_demand_j/a.weighted_demand_j : 1.;
            plan.straight->budget_j=plan.lap_budget_j*std::clamp(fraction,0.,1.);
            plan.straight->target_w=plan.scale*in.native_max_deploy_w;
        }
        return plan;
    }

    // Without an energy history, budget only current charge above the finish target.
    // On an accelerating straight, full native deployment is available from the midpoint of that band.
    const double taper_width=(maximum-finish)/2;
    const double fallback=plan.soc<=finish ? 0. :
        taper_width>0 ? std::min(1.,(plan.soc-finish)/taper_width) : 1.;
    const double corner_scale=in.mode==StrategyMode::race ? 0.50 : 0.75;
    double target=fallback;
    double reserve=finish;
    if(plan.straight) {
        target=plan.straight->target_w/in.native_max_deploy_w;
        if(using_stock_budget && section+1<bins)reserve=minimum;
    } else if(plan.map) {
        const double observed=baseline->mean[section]*(section+1-in.position*bins);
        if(observed>0) {
            plan.budget_source="section_budget";
            const double band=std::clamp((plan.soc-minimum)/(maximum-minimum),0.,1.);
            target=std::min(band,plan.map->net_j[section]/observed);
            if(section+1<bins)reserve=minimum;
        }
    }
    if(!accelerating_straight){
        // Keep corner-exit assist when the battery is full. Steering by itself
        // should not cause an abrupt power reduction on a well-charged car.
        const double band=std::clamp((plan.soc-minimum)/(maximum-minimum),0.,1.);
        const double factor=corner_scale+(1.-corner_scale)*band;
        plan.corner_adjusted=target>0 && factor<1;
        target*=factor;
    }
    const double cap=step_scale(reserve);
    plan.reserve_limited=cap<target;
    plan.scale=std::min(target,cap);
    return plan;
}
}
