#pragma once
#include "straight_plan.hpp"
#include <numeric>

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
    double minimum{0.05}, maximum{0.80}, finish{0.25};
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

enum class AiIntent { none, charge, race, push, attack, defend, final_push };

inline const char* name(AiIntent intent) {
    switch(intent) {
        case AiIntent::charge: return "Charge";
        case AiIntent::race: return "Race";
        case AiIntent::push: return "Push";
        case AiIntent::attack: return "Attack";
        case AiIntent::defend: return "Defend";
        case AiIntent::final_push: return "FinalPush";
        default: return "none";
    }
}

struct AiRaceContext {
    int ahead_ms{-1}, behind_ms{-1};
    bool final_lap{};
    double recent_gain{}; // Mean SOC change per complete lap. Zero if unavailable.
};

struct AiStrategyState {
    AiIntent intent{};
    bool pressing() const {
        return intent==AiIntent::push || intent==AiIntent::attack || intent==AiIntent::defend;
    }
    SocSetpoints targets(SocSetpoints base) const {
        if(pressing())base.finish=std::midpoint(base.minimum,
            std::clamp(base.finish,base.minimum,base.maximum));
        return base;
    }
};

inline std::optional<StrategyMode> ai_strategy(AiStrategyState& state, StrategySession session,
                                              QualifyingPhase phase, double soc, SocSetpoints base,
                                              AiRaceContext context={}) {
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
    const auto [low,high,goal]=*race;
    // Leave a small recovery band even when the finish target equals the minimum.
    const double resume=std::min(high,context.final_lap || goal==low ? low+.05 : goal);
    if(soc<=low || (state.intent==AiIntent::charge && soc<resume)){
        state.intent=AiIntent::charge;
        return StrategyMode::charge;
    }
    if(context.final_lap){
        state.intent=AiIntent::final_push;
        return StrategyMode::qualify;
    }

    // Spend the extra margin only while the car can afford it. Separate entry
    // and exit thresholds avoid resetting the trajectory at each noisy sample.
    const double surplus=soc-goal+1e-9; // Include exact percentage thresholds after subtraction.
    const bool battle=state.intent==AiIntent::attack || state.intent==AiIntent::defend;
    const auto close=[&](int ms){return ms>0 && ms<=(battle ? 1300 : 1000);};
    const bool attack=close(context.ahead_ms), defend=close(context.behind_ms);
    if(surplus>=(battle ? .03 : .10) && (attack || defend)){
        state.intent=defend && (!attack || context.behind_ms<context.ahead_ms)
            ? AiIntent::defend : AiIntent::attack;
    }else{
        const double enter=context.recent_gain>=.02 ? .20 : .30;
        const double threshold=state.intent==AiIntent::push ? .12 : enter;
        state.intent=surplus>=threshold ? AiIntent::push : AiIntent::race;
    }
    return StrategyMode::race;
}

// Anchor on the first usable sample, including a mid-lap strategy change.
struct Trajectory {
    int lap{-1};
    StrategyMode mode{};
    double position{}, initial{}, finish{}, capacity{};
    double target(int number, StrategyMode selected, double pos, double soc, double goal, double cap) {
        if(number!=lap || mode!=selected || finish!=goal || capacity!=cap || pos<position)
            *this={number,selected,pos,std::max(soc,goal),goal,cap};
        return std::lerp(initial,finish,(pos-position)/(1.-position));
    }
};

// Piecewise gain with a two-point deadband. A 30 point surplus releases full demand.
inline double paced_request(double demand,double error) {
    if(error>=0.30)return 1.;
    if(error>0.20)return std::lerp(std::min(1.,1.30*demand),1.,(error-0.20)/0.10);
    const double gain=std::clamp((std::abs(error)-0.02)/0.03,0.,1.);
    return std::clamp(demand*(1.+gain*error*(error>0 ? 1.5 : 2.)),0.,1.);
}

struct StrategyInput {
    StrategyMode mode{StrategyMode::race};
    SocSetpoints setpoints{};
    double position{}, lap_length_m{}, speed_mps{}, store_j{}, capacity_j{};
    double native_deploy_w{}, native_max_deploy_w{}, throttle{}, brake{}, step_s{};
    bool on_straight{};
    std::optional<double> trajectory{};
    bool press_straight{};
    double delivery_factor{1.};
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
    double trajectory{};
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
    // Subtract in SOC space so fused multiply-subtract cannot create a
    // positive budget at exactly the configured reserve.
    const auto surplus=[&](double reserve) {
        return std::max(0.,plan.soc-reserve)*in.capacity_j;
    };
    const auto step_scale=[&](double reserve) {
        return std::min(1.,surplus(reserve)/in.step_s/in.native_max_deploy_w);
    };
    plan.trajectory=in.trajectory.value_or(plan.soc);
    if(!(plan.trajectory>=0 && plan.trajectory<=1))return {};
    const double above_finish=surplus(finish);
    const auto pace=[&](double demand,double reserve) {
        if(in.throttle<0.90 || in.brake>0.02)return demand;
        const double available=surplus(reserve);
        if(in.mode==StrategyMode::qualify){
            // Attack exits and use remaining charge before the timing line.
            const double remaining_s=(1.-in.position)*in.lap_length_m/in.speed_mps;
            const double drain=available/(std::max(in.step_s,remaining_s)*in.native_max_deploy_w);
            demand=std::max(demand*(accelerating_straight ? 1. : 1.15),drain);
        }
        // Keep battle demand inside the normal trajectory, straight and response caps.
        if(in.press_straight && accelerating_straight && in.mode==StrategyMode::race)
            demand=std::min(1.,demand*1.20);
        const double factor=accelerating_straight && plan.soc>plan.trajectory &&
            in.delivery_factor>=1 && in.delivery_factor<=1.15 ? in.delivery_factor : 1.;
        double request=paced_request(demand*factor,plan.soc-plan.trajectory);
        if(plan.straight){
            // Recalculate from current store every poll. No future harvest funds a lift.
            const double limit=factor*available/(plan.straight->horizon_s*in.native_max_deploy_w);
            request=std::min(request,limit);
        }
        return request;
    };
    const auto headroom_j=[&](double recovery_j) {
        // Qualifying uses more of the available charge before the next braking
        // zone. Start both ramps above the lap finish target.
        const double ceiling=std::max(finish,maximum-
            (in.mode==StrategyMode::qualify ? 0.15*(maximum-minimum) : 0.));
        const double taper=std::clamp((plan.soc-finish)/(ceiling-finish+0.01),0.,1.);
        return std::max(0.,in.store_j+recovery_j-ceiling*in.capacity_j)*taper;
    };
    if(in.mode==StrategyMode::charge) {
        plan.budget_source="charge_target";
        plan.scale=step_scale(maximum);
        plan.reserve_limited=plan.scale<1;
        return plan;
    }
    if(priorities)plan.allocation=priorities->remaining(in.position,in.throttle,accelerating_straight,
                                                        in.native_max_deploy_w);
    if(!plan.allocation && baseline)
        plan.map=plan_map(*baseline,in.position,in.store_j,in.capacity_j,minimum,finish,maximum);
    const unsigned section=static_cast<unsigned>(in.position*bins);
    bool using_stock_budget=false;
    if(!road)road=baseline;
    if(road && accelerating_straight) {
        // Straight geometry can be learned independently of energy. With geometry only, use
        // present charge above the finish target and credit no recovery or scheduled spending.
        static constexpr ProfileMap empty{};
        plan.straight=plan_straight(*road,plan.map ? *plan.map : empty,
            in.position,in.lap_length_m,in.speed_mps,in.store_j,in.capacity_j,
            minimum,maximum,finish,in.native_max_deploy_w,true,!plan.map);
        if(plan.straight && (!std::isfinite(plan.straight->length_m) ||
           !std::isfinite(plan.straight->remaining_m) || !std::isfinite(plan.straight->horizon_s) ||
           plan.straight->horizon_s<=0))plan.straight.reset();
        if(plan.straight && !plan.allocation) {
            auto& straight=*plan.straight;
            // A 1/16-lap bin can contain both a straight and heavy braking. Zero net
            // drain there is not evidence that the straight needs zero assist. Keep
            // its distance share of *present* charge even with a stock forecast.
            const double share=straight_share_to_finish(*road,in.position)*above_finish;
            const bool use_share=!plan.map || share>straight.budget_j;
            using_stock_budget=!use_share;
            plan.budget_source=road->count<minimum_forecast_laps ? "provisional_geometry" :
                               use_share && plan.map ? "geometry_floor" : "straight_budget";
            if(use_share){
                straight.budget_j=share;
                const double band=std::clamp((plan.soc-minimum)/(maximum-minimum),0.,1.);
                straight.target_w=std::min(in.native_max_deploy_w*band,share/straight.horizon_s);
            }
        }
    }

    if(priorities && plan.allocation){
        const auto& a=*plan.allocation;
        plan.budget_source="weighted_lap";
        plan.lap_budget_j=std::max(0.,in.store_j-in.capacity_j*finish+a.recovery_credit_j);
        // Recovery only informs pacing. Never borrow below the finish
        // reserve on the assumption that the next braking zone will deliver.
        double target=in.brake>0.02 || in.throttle<0.5 ? 0. :
            std::min(1.,plan.lap_budget_j*a.weight/a.weighted_demand_j);
        if(accelerating_straight){
            const double straight_end=plan.straight ?
                in.position+plan.straight->remaining_m/in.lap_length_m : in.position;
            const double recovery_end=std::min(1.,straight_end+1./bins);
            const auto beyond=priorities->remaining(recovery_end,1.,false,in.native_max_deploy_w);
            // Use only recovery near this straight for headroom. The whole
            // lap's recovery already contributes to the pacing budget.
            const double recovery=beyond ? std::max(0.,a.recovery_credit_j-beyond->recovery_credit_j) :
                recovery_end==1. ? a.recovery_credit_j : 0.;
            const double horizon=plan.straight ? std::max(2.,plan.straight->horizon_s) : 2.;
            const double extra=std::min(headroom_j(recovery),above_finish);
            if(extra>0){
                plan.budget_source="weighted_headroom";
                target=std::min(1.,target+extra/horizon/in.native_max_deploy_w);
            }
        }
        target=pace(target,finish);
        const double cap=step_scale(finish);
        plan.reserve_limited=cap<target;
        plan.corner_adjusted=!accelerating_straight && target>0;
        plan.scale=std::min(target,cap);
        if(plan.straight){
            const double end=in.position+plan.straight->remaining_m/in.lap_length_m;
            const auto later=priorities->remaining(end,1.,false,in.native_max_deploy_w);
            const double fraction=later ? 1.-later->weighted_demand_j/a.weighted_demand_j : 1.;
            const double paced_j=plan.lap_budget_j*std::clamp(fraction,0.,1.);
            const double requested_w=plan.scale*in.native_max_deploy_w;
            plan.straight->budget_j=std::min(above_finish,std::max(paced_j,
                requested_w*plan.straight->horizon_s));
            plan.straight->target_w=std::min(requested_w,
                plan.straight->budget_j/plan.straight->horizon_s);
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
        const double extra=headroom_j(0.);
        if(extra>0){
            auto& straight=*plan.straight;
            const double fraction=straight.horizon_s/std::max(2.,straight.horizon_s);
            const double budget=std::min(above_finish,straight.budget_j+extra*fraction);
            const double power=std::min(in.native_max_deploy_w,budget/straight.horizon_s);
            if(power>straight.target_w)plan.budget_source="straight_headroom";
            straight.budget_j=std::max(straight.budget_j,budget);
            straight.target_w=std::max(straight.target_w,power);
        }
        target=plan.straight->target_w/in.native_max_deploy_w;
        // A single pass can identify a straight but can miss later zones.
        // Never let a provisional distance share suppress available assist.
        if(road && road->count<minimum_forecast_laps)
            target=std::max(target,fallback);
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
    if(accelerating_straight && !plan.straight && headroom_j(0.)>0.)
        target=std::min(1.,target+headroom_j(0.)/2./in.native_max_deploy_w);
    if(!accelerating_straight){
        // Keep corner-exit assist when the battery is full. Steering by itself
        // should not cause an abrupt power reduction on a well-charged car.
        const double band=std::clamp((plan.soc-minimum)/(maximum-minimum),0.,1.);
        const double factor=corner_scale+(1.-corner_scale)*band;
        plan.corner_adjusted=target>0 && factor<1;
        target*=factor;
    }
    target=pace(target,reserve);
    const double cap=step_scale(reserve);
    plan.reserve_limited=cap<target;
    plan.scale=std::min(target,cap);
    if(plan.straight){
        auto& straight=*plan.straight;
        straight.target_w=plan.scale*in.native_max_deploy_w;
        straight.budget_j=std::max(straight.budget_j,straight.target_w*straight.horizon_s);
    }
    return plan;
}
}
