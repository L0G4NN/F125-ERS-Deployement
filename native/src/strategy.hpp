#pragma once
#include "straight_plan.hpp"
#include <numeric>
#include <limits>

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

enum class AiIntent {
    none, charge, race, push, attack, defend, final_push,
    prepare_attack, prepare_defend, recover, penultimate_push, safety_charge
};

inline const char* name(AiIntent intent) {
    switch(intent) {
        case AiIntent::charge: return "Charge";
        case AiIntent::race: return "Race";
        case AiIntent::push: return "Push";
        case AiIntent::attack: return "Attack";
        case AiIntent::defend: return "Defend";
        case AiIntent::final_push: return "FinalPush";
        case AiIntent::prepare_attack: return "PrepareAttack";
        case AiIntent::prepare_defend: return "PrepareDefend";
        case AiIntent::recover: return "Recover";
        case AiIntent::penultimate_push: return "PenultimatePush";
        case AiIntent::safety_charge: return "SafetyCharge";
        default: return "none";
    }
}

struct AiRaceContext {
    int ahead_ms{-1}, behind_ms{-1};
    bool final_lap{};
    double recent_gain{}; // Mean SOC change per complete lap. Zero if unavailable.
    bool penultimate{}, safety_car{};
    double step_s{.1};
    bool player{};
};

struct AiStrategyState {
    AiIntent intent{};
    double seconds{}; // Recovery time or a short gap telemetry interruption.

    bool pressing() const {
        return intent==AiIntent::push || intent==AiIntent::attack || intent==AiIntent::defend ||
               intent==AiIntent::penultimate_push;
    }

    SocSetpoints targets(SocSetpoints base) const {
        const double goal=std::clamp(base.finish,base.minimum,base.maximum);
        if(intent==AiIntent::penultimate_push)base.finish=std::lerp(goal,base.minimum,.55);
        else if(pressing())base.finish=std::midpoint(base.minimum,goal);
        return base;
    }

    double soft_target(SocSetpoints base) const {
        const double goal=std::clamp(base.finish,base.minimum,base.maximum);
        switch(intent) {
            case AiIntent::charge:
            case AiIntent::safety_charge: return base.maximum;
            case AiIntent::prepare_attack:
            case AiIntent::prepare_defend: return std::min(base.maximum,goal+.20);
            case AiIntent::recover: return std::min(base.maximum,goal+.15);
            case AiIntent::final_push: return std::min(goal,base.minimum+.025);
            default: return std::clamp(targets(base).finish,base.minimum,base.maximum);
        }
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
    const auto select=[&](AiIntent intent,StrategyMode mode=StrategyMode::race){
        state={intent};
        return mode;
    };
    if(context.safety_car)return select(AiIntent::safety_charge,StrategyMode::charge);
    const double band=context.penultimate ? AiStrategyState{AiIntent::penultimate_push}.targets(base).finish : goal;
    const double resume=std::min(high,context.final_lap || band==low ? low+.05 : band);
    if(soc<=low || (state.intent==AiIntent::charge && soc<resume))
        return select(AiIntent::charge,StrategyMode::charge);
    if(context.final_lap)return select(AiIntent::final_push,StrategyMode::qualify);
    if(context.penultimate)return select(AiIntent::penultimate_push);

    const double step=0<context.step_s && context.step_s<=.25 ? context.step_s : .1;
    if(state.intent==AiIntent::recover){
        state.seconds+=step;
        if(state.seconds<2. || (state.seconds<8. && soc<state.soft_target(base)-.025))
            return StrategyMode::race;
        state={};
    }

    const auto closest=[&](AiIntent ahead,AiIntent behind,int enter,int leave){
        const bool a=context.ahead_ms>0 && context.ahead_ms<=(state.intent==ahead ? leave : enter);
        const bool b=context.behind_ms>0 && context.behind_ms<=(state.intent==behind ? leave : enter);
        if(!a)return b ? behind : AiIntent::none;
        if(!b)return ahead;
        // Keep the current direction until the other gap is meaningfully smaller.
        const int difference=context.ahead_ms-context.behind_ms;
        if(state.intent==ahead && difference<=150)return ahead;
        if(state.intent==behind && difference>=-150)return behind;
        return difference>0 ? behind : ahead;
    };
    const auto current_gap=[&]{
        return state.intent==AiIntent::attack || state.intent==AiIntent::prepare_attack
            ? context.ahead_ms : context.behind_ms;
    };

    const bool battle=state.intent==AiIntent::attack || state.intent==AiIntent::defend;
    const double battle_target=AiStrategyState{AiIntent::attack}.targets(base).finish;
    const double battle_threshold=std::min(high,context.player ?
        battle_target+(battle ? .02 : .10) : goal+(battle ? .03 : .10));
    const auto opponent=closest(AiIntent::attack,AiIntent::defend,1000,1300);
    if(soc+1e-9>=battle_threshold && opponent!=AiIntent::none)return select(opponent);
    if(battle){
        if(soc+1e-9<battle_threshold || current_gap()>0)return select(AiIntent::recover);
        state.seconds+=step;
        if(state.seconds<.7)return StrategyMode::race;
        state={};
    }

    const auto approach=closest(AiIntent::prepare_attack,AiIntent::prepare_defend,1500,1700);
    if(approach!=AiIntent::none)return select(approach);
    const bool preparing=state.intent==AiIntent::prepare_attack || state.intent==AiIntent::prepare_defend;
    if(preparing && current_gap()<=0){
        state.seconds+=step;
        if(state.seconds<.7)return StrategyMode::race;
    }

    // Lower the surplus threshold only after multiple complete laps of rising SOC.
    const double enter=(context.player ? .20 : .30)-(context.recent_gain>=.02 ? .10 : 0.);
    const double threshold=state.intent==AiIntent::push ? (context.player ? .05 : .12) : enter;
    return select(soc-goal+1e-9>=threshold ? AiIntent::push : AiIntent::race);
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
    double geometric_s{}, soft_goal{}, recent_gain{};
    double deploy_left_j{std::numeric_limits<double>::infinity()};
    double expected_w{std::numeric_limits<double>::quiet_NaN()};
    int gear{};
};

// The first clean run has no response map. Bias early acceleration modestly
// until the car has actually demonstrated a shorter delivery window.
inline double window_factor(const StrategyInput& in,double run_s,double learned) {
    const auto points=strategy_setpoints(in.mode,in.setpoints);
    if(!points || in.mode==StrategyMode::charge || !in.on_straight || in.throttle<.95 ||
       in.brake>.02 || !(run_s>0 && std::isfinite(run_s)) || !(in.capacity_j>0) ||
       !(in.deploy_left_j>.5*in.native_max_deploy_w && std::isfinite(in.deploy_left_j)))return 1.;
    const bool qualifying=in.mode==StrategyMode::qualify;
    const double soc=in.store_j/in.capacity_j;
    if(!(soc>points->finish+.05) || (!qualifying &&
        (soc<in.trajectory.value_or(0.)-.02 || soc<in.soft_goal)))return 1.;
    // Avoid amplifying a taper or dividing by close-to-zero measured power.
    if(!(in.native_deploy_w>=10000) || in.gear<3 || in.gear>8)return 1.;
    const double limit=qualifying ? 2.25 : 1.75;
    const double observed=learned>=1 && std::isfinite(learned) ? std::min(limit,learned) : 1.;
    if(in.gear>6 || in.speed_mps>78 || run_s<3. || in.expected_w<10000)return observed;
    const double opening=qualifying ? 1.25 : in.press_straight ? 1.20 : 1.10;
    return std::max(observed,opening);
}

// Soft requests, interpolated across speed bands. No speed forces a cut.
// Only lift an existing plan where the throttle, battery and response permit.
inline double exit_request(const StrategyInput& in,double soc,double finish) {
    if(!in.on_straight || in.throttle<.95 || in.brake>.02 || in.gear<3 || in.gear>8 ||
       in.mode==StrategyMode::charge || !(soc>finish+.05) || !(in.speed_mps>0) ||
       !(in.deploy_left_j>.5*in.native_max_deploy_w && std::isfinite(in.deploy_left_j)) ||
       !(in.native_deploy_w>=10000) || in.expected_w<10000)return 0.;
    const double kmh=in.speed_mps*3.6;
    const bool qualify=in.mode==StrategyMode::qualify;
    if(!qualify && (soc<in.soft_goal || soc<in.trajectory.value_or(0.)-.02))return 0.;
    const bool attack=in.press_straight || qualify;
    const double surplus=std::clamp((soc-finish-.05)/.25,0.,1.);
    // The excess charge shapes the request within each band. The maximum
    // remains the car's native limit, including cars rated below 350 kW.
    const auto target=[&](double normal,double push,double range){
        return (attack ? push : normal)+surplus*range;
    };
    const double low=target(100,150,75), mid=target(175,250,75);
    const double peak=target(200,300,attack ? 50 : 75);
    const double fast=attack ? 350 : 100+surplus*100;
    const double kw=kmh<100 ? low*std::clamp((kmh-75)/25.,0.,1.) :
        kmh<160 ? std::lerp(low,mid,(kmh-100)/60.) :
        kmh<220 ? std::lerp(mid,peak,(kmh-160)/60.) :
        kmh<280 ? peak : std::lerp(peak,fast,std::min(1.,(kmh-280)/30.));
    const double effective=in.expected_w>0 ? std::clamp(in.expected_w,
        .85*in.native_max_deploy_w,in.native_max_deploy_w) : in.native_max_deploy_w;
    return std::min(1.,kw*1000./effective)*std::min(1.,2.*surplus);
}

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
    const double factor=accelerating_straight && in.delivery_factor>=1. &&
        in.delivery_factor<=(in.mode==StrategyMode::qualify ? 2.25 : 1.75) ? in.delivery_factor : 1.;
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
        double request=paced_request(demand*factor,plan.soc-plan.trajectory);
        if(in.mode==StrategyMode::race){
            // A two-lap trend trims repeated deficits, but never funds a request
            // with hypothetical recovery. Track a soft preparation target.
            const double trend=std::isfinite(in.recent_gain) ? std::clamp(in.recent_gain,-.05,.05) : 0.;
            const double saving=std::clamp(in.soft_goal-plan.soc,0.,.20);
            request*=std::clamp(1.+2.*trend-1.5*saving,.60,1.10);
        }
        if(in.gear>0 && demand>0 && request<1.){
            const double lift=exit_request(in,plan.soc,finish);
            // Retain the weighted lap allocation. Bring forward a bounded
            // amount from the same straight, even on its first acceleration.
            request=std::max(request,std::min(lift,request+.20));
        }
        request=std::min(1.,request);
        if(plan.straight){
            // Recalculate from current store every poll. No future harvest funds a lift.
            const double limit=available/(plan.straight->horizon_s*in.native_max_deploy_w);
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
        // The private distance/speed estimate can be much longer than the
        // measured run while accelerating. Use the same window at both caps.
        if(plan.straight && in.geometric_s>0 && std::isfinite(in.geometric_s))
            plan.straight->horizon_s=std::min(plan.straight->horizon_s,in.geometric_s);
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
            if(use_share)straight.budget_j=share;
            // Both budgets must use the updated duration, including stock
            // estimates created before the measured horizon was available.
            const double band=std::clamp((plan.soc-minimum)/(maximum-minimum),0.,1.);
            straight.target_w=std::min(in.native_max_deploy_w*band,straight.budget_j/straight.horizon_s);
        }
    }

    if(plan.straight)plan.straight->horizon_s/=factor;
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
