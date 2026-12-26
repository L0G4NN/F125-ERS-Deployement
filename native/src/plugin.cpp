#include "controller.hpp"
#include "capability_probe.hpp"
#include "deployment_layer.hpp"
#include "straight_assist.hpp"
#include "adaptive.hpp"
#include "delivery.hpp"
#include "diagnostics.hpp"
#include "overtake.hpp"
#include <swofty/events.hpp>
#include <swofty/live.hpp>
#include <swofty/mfd.hpp>
#include <swofty/mixin.hpp>
#include <swofty/storage.hpp>
#include <swofty/systems/cars.hpp>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <string_view>

namespace live=swofty::live;
namespace mfd=swofty::hud::mfd;
SWOFTY_SETTING(bool, observe, true);
SWOFTY_SETTING(bool, apply_strategy, true);
SWOFTY_SETTING(bool, straight_assist, true);
SWOFTY_SETTING(bool, include_ai, true);
SWOFTY_SETTING(bool, trace_enabled, false);
SWOFTY_SETTING(int, trace_vehicle, -1);
SWOFTY_SETTING(bool, learn_laps, true);
SWOFTY_SETTING(bool, probe_ers_fields, false);
SWOFTY_SETTING(int, reserve_percent, 5);
SWOFTY_SETTING(int, finish_soc_percent, 25);
SWOFTY_SETTING(int, ai_finish_soc_percent, 15);
SWOFTY_SETTING(int, max_soc_percent, 80);

namespace {
std::array<ers::Response,live::max_cars> responses{};
std::array<ers::Sections,live::max_cars> voters{};
std::array<ers::DeliveryMap,live::max_cars> delivery{};
ers::Circuit circuit;
std::string circuit_key;
void save_geometry(){
    if(!circuit.dirty || circuit_key.empty())return;
    const auto* storage=swofty::storage::detail::table();
    if(storage && storage->write && swofty::storage::write(circuit_key,circuit.encode())==swofty::storage::Result::ok){
        circuit.dirty=false;
        swofty::log("[adaptive-ers] saved geometry %s",circuit_key.c_str());
    }else swofty::log("[adaptive-ers] geometry write failed, using memory only (%s)",circuit_key.c_str());
}
void select_geometry(std::string_view track,double length){
    // Never use a game-supplied string as a filesystem path.
    uint64_t hash=14695981039346656037ull;
    for(unsigned char c:track)hash=(hash^c)*1099511628211ull;
    auto key="ers-road-"+std::to_string(hash)+"-"+std::to_string(std::round(length*10.))+".dat";
    if(key==circuit_key)return;
    save_geometry();
    circuit_key=key;
    circuit={};
    for(auto& journal:voters)journal=ers::Sections{};
    char buffer[512];size_t len=0;
    const auto* storage=swofty::storage::detail::table();
    if(!storage || !storage->read){
        swofty::log("[adaptive-ers] geometry storage unavailable, using memory only");
        return;
    }
    const auto result=swofty::storage::read(key,buffer,sizeof buffer,&len);
    if(result!=swofty::storage::Result::ok || len>sizeof buffer){
        swofty::log("[adaptive-ers] geometry missing or unreadable %s (result=%d bytes=%zu)",
                    key.c_str(),static_cast<int>(result),len);
        return;
    }
    const std::string_view data{buffer,len};
    if(circuit.decode(data))
        swofty::log("[adaptive-ers] loaded geometry %s",key.c_str());
    else
        swofty::log("[adaptive-ers] rejected geometry %s (%s), relearning",key.c_str(),
                    data.starts_with("ERSC") && !data.starts_with("ERSC2") ? "unsupported schema" : "invalid data");
}
std::array<ers::State,live::max_cars> states{};
std::array<ers::Learner,live::max_cars> learners{};
std::array<ers::AiStrategyState,live::max_cars> ai_strategies{};
ers::DeploymentLayers layers;
ers::OvertakeMonitor overtake;
std::array<ers::StraightAssist,live::max_cars> straights{};
std::array<ers::Trajectory,live::max_cars> trajectories{};
static_assert(ers::vehicle_slots==live::max_cars);
std::atomic<uint64_t> rebuilt_cars{0};
bool paused=false, under_safety_car=false;
bool lifecycle_ready=false;
// Session lifetime outlasts transient resets of the sampling and learning state.
std::optional<uint32_t> last_observed_generation;
bool session_ended=false;
struct Driver {
    uint16_t team,driver;
    uint8_t number;
    bool operator==(const Driver&) const = default;
};
struct Identity {
    uint32_t participant;
    bool player,ai;
    std::optional<Driver> driver;
    bool operator==(const Identity&) const = default;
};
std::array<std::optional<Identity>,live::max_cars> identities{};
std::array<bool,live::max_cars> probed{},learning_active{};
struct Timeline {
    int lap=-1;
    double pos{},capacity{};
    unsigned epoch{};
    bool interrupted{},controlled{};
    int extra_laps{};
    bool assist{};
};
std::array<Timeline,live::max_cars> timelines{};
void cut(uint32_t id,const char* why){
    overtake.forget(id);
    auto& t=timelines[id];
    if(!t.interrupted){
        ++t.epoch;
        if(identities[id])swofty::log("[adaptive-ers-reset] car=%u lap=%d epoch=%u reason=%s",id,t.lap,t.epoch,why);
    }
    t.interrupted=true;
    delivery[id].interrupt();
    learners[id].interrupt();
    voters[id].interrupt();
    responses[id].interrupt();
    straights[id]={};
    ai_strategies[id]={};
}
void suspend_car(uint32_t id,const char* why){
    layers.clear(id);
    if(!identities[id])return;
    cut(id,why);
    states[id]={};
    probed[id]=false;
}
void reset_car(uint32_t id,const char* why="session"){
    suspend_car(id,why);
    delivery[id].reset();
    if(!identities[id])return;
    learning_active[id]=false;
    auto& t=timelines[id];
    t={-1,0,0,t.epoch,true};
    trajectories[id]={};
    learners[id].reset();
    identities[id].reset();
}
// Kept across clear(). A pause or a failed read cannot make the old snapshot fresh.
std::optional<uint64_t> last_frame;
std::optional<uint32_t> generation;
std::string last_track;
double last_track_length_m=0;
uint32_t last_session_type=0;
double tick_elapsed=0, log_elapsed=0, fresh_elapsed=0;
constexpr double poll_interval=0.1;
constexpr unsigned trace_limit=144000;
unsigned trace_rows=0;
std::chrono::steady_clock::time_point trace_start;

// Only one vehicle is traced. Never attribute power across a missing
// observation, a lap boundary or a change of driver or controller state.
struct TraceContext {
    uint32_t id;
    unsigned epoch;
    int lap;
    bool assist;
    bool operator==(const TraceContext&) const = default;
};
std::optional<TraceContext> trace_context;
ers::Diagnostics trace_diagnostics;
int last_mfd=-3;

void trace_sample(const live::Session& session, const live::Car& car, uint64_t sequence,
                  bool control, bool accelerating, std::optional<ers::StrategyMode> mode,
                  const std::optional<ers::StrategyPlan>& plan, float previous_scale, float previous_floor, double run_s, const char* gate,
                  double step, double pre_feedback_w, bool assist, double factor, double goal, double deploy_limit,
                  const ers::OvertakeReading& ot) {
    const auto now=std::chrono::steady_clock::now();
    if(trace_rows==0){
        trace_start=now;
        swofty::log("[adaptive-ers] trace started car=%u",unsigned(car.vehicle));
    }
    const double elapsed=std::chrono::duration<double>(now-trace_start).count();
    const auto id=car.vehicle;
    const double unknown=std::numeric_limits<double>::quiet_NaN();
    const double soc=car.ers_capacity>0 ? 100.*car.ers_store/car.ers_capacity : unknown;
    const bool lap_energy=live::has(car,SWOFTY_LIVE_HAVE_ERS_LAP);
    const auto& driver=identities[id]->driver;
    const auto& sections=voters[id];
    const auto finish=timelines[id].interrupted ? std::optional<double>{} : sections.finish(car.ers_mode,control,double(car.lap_m)/session.track_length_m,
                                      car.ers_store,car.ers_capacity);
    const auto remaining=[&](double limit,double used){
        return lap_energy && limit>0 && used>=0 && std::isfinite(limit) && std::isfinite(used)
            ? std::max(0.,limit-used) : unknown;
    };
    const auto deploy_left=remaining(deploy_limit,car.ers_deployed_lap);
    const auto harvest_left=remaining(car.ers_harvest_limit_lap,car.ers_harvested_lap);
    const TraceContext key{uint32_t(id),timelines[id].epoch,int(car.lap),assist};
    const std::string_view state=gate;
    const bool valid=!timelines[id].interrupted && (state=="eligible" || state=="stock" || state=="inputs");
    if(!valid || trace_rows==0 || trace_context!=key)trace_diagnostics={};
    if(valid)trace_context=key;
    else trace_context.reset();
    const auto applied=layers.gear_fraction(id,false);
    const bool hold=plan && applied==0 && plan->scale==0 &&
        (plan->soc<=plan->setpoints.finish || responses[id].holding);
    const auto diag=trace_diagnostics.observe({step,car.ers_deploy,car.ers_harvest_k,car.throttle,car.brake,
        live::has(car,SWOFTY_LIVE_HAVE_GEAR)?int(car.gear):-1,int(car.ers_mode),mode?int(*mode):-1,
        applied,car.ers_max_deploy,hold,deploy_left,harvest_left});
    swofty::log("[adaptive-ers-trace] row=%u t_s=%.3f seq=%llu gen=%u session=%u"
        " car=%u participant=%u player=%d ai=%d lap=%d dist_m=%.1f speed_mps=%.2f"
        " soc_pct=%.2f store_j=%.0f capacity_j=%.0f deploy_w=%.0f max_w=%.0f harvest_k_w=%.0f harvest_h_w=%.0f"
        " gear=%d gear_known=%d throttle=%.3f brake=%.3f raw_mode=%d strategy=%s control=%d accelerating=%d"
        " finish_pct=%.1f straight_left_m=%.1f budget=%s corner_adjusted=%d reserve_limited=%d requested_scale=%.4f prior_scale=%.2f layer=%s applied_scale=%.2f"
        " gate=%s budget_j=%.0f horizon_s=%.3f deployed_lap_j=%.0f harvested_lap_j=%.0f harvest_limit_j=%.0f track_m=%.1f"
        " priority=%.3f weighted_demand_j=%.0f recovery_credit_j=%.0f lap_budget_j=%.0f prior_floor=%.2f applied_floor=%.2f harvest_streak_s=%.2f"
        " target_soc_pct=%.2f planner_w=%.0f base_cell=%.4f applied_cell=%.4f run_s=%.2f lag_s=%.2f residual_s=%.2f blocked_s=%.2f"
        " epoch=%u steer=%.4f assist=%d ready_cells=%u coverage_pct=%.2f section_finish_j=%.0f"
        " power_error_w=%.0f net_error_j=%.0f deploy_left_j=%.0f harvest_left_j=%.0f"
        " step_s=%.6f flow=%s outcome=%s limit=%s no_delivery_s=%.3f prior_nominal_w=%.1f pre_feedback_w=%.1f hold=%d mfd_index=%d"
        " expected_full_w=%.0f response_samples=%u weak_cells=%u pacing_factor=%.4f energy_cells=%u"
        " effective_s=%.3f elapsed_s=%.3f neutral_s=%.3f tactical_target_pct=%.2f usable_j=%.0f"
        " ot=%s ot_slot=%d ot_avail=%d ot_active=%d ai_intent=%s driver_id=%d track=%s",
        ++trace_rows,elapsed,static_cast<unsigned long long>(sequence),session.generation,session.type,
        id,car.participant,int(live::is_player(car)),int(live::ai_driving(car)),car.lap,car.lap_m,car.speed,
        soc,car.ers_store,car.ers_capacity,car.ers_deploy,car.ers_max_deploy,car.ers_harvest_k,car.ers_harvest_h,
        car.gear,int(live::has(car,SWOFTY_LIVE_HAVE_GEAR)),car.throttle,car.brake,car.ers_mode,
        mode?ers::name(*mode):"native",int(control),int(accelerating),
        plan?plan->setpoints.finish*100.:unknown,plan && plan->straight?plan->straight->remaining_m:unknown,
        plan?plan->budget_source:"none",
        int(plan && plan->corner_adjusted),int(plan && plan->reserve_limited),plan?plan->scale:unknown,
        previous_scale,ers::name(layers.status(id)),layers.applied_scale(id),
        gate,plan && plan->straight?plan->straight->budget_j:unknown,
        plan && plan->straight?plan->straight->horizon_s:unknown,
        lap_energy?car.ers_deployed_lap:unknown,lap_energy?car.ers_harvested_lap:unknown,
        lap_energy?car.ers_harvest_limit_lap:unknown,session.track_length_m,
        plan && plan->allocation?plan->allocation->weight:unknown,
        plan && plan->allocation?plan->allocation->weighted_demand_j:unknown,
        plan && plan->allocation?plan->allocation->recovery_credit_j:unknown,
        plan && plan->allocation?plan->lap_budget_j:unknown,
        previous_floor,layers.applied_floor(id),straights[id].recovery_s,
        plan?plan->trajectory*100.:unknown,plan?plan->scale*car.ers_max_deploy:unknown,
        layers.gear_fraction(id,true),layers.gear_fraction(id,false),run_s,responses[id].lag_s,responses[id].tail_s,responses[id].blocked_s,
        timelines[id].epoch,live::has(car,SWOFTY_LIVE_HAVE_STEER)?car.steer:unknown,int(assist),
        sections.ready,100.*sections.ready/ers::road_cells,finish.value_or(unknown),
        sections.power_error_w.value_or(unknown),sections.net_error_j.value_or(unknown),
        deploy_left,harvest_left,step,diag.flow,diag.outcome,diag.limit,diag.blocked_s,diag.nominal_w,
        pre_feedback_w,int(hold),live::is_player(car)?last_mfd:-1,
        delivery[id].expected_w,delivery[id].samples,delivery[id].weak_cells(car.ers_mode),
        factor,sections.calibrated(car.ers_mode,control),
        delivery[id].effective_s,delivery[id].elapsed_s,delivery[id].neutral_s,mode ? goal*100. : unknown,
        plan && std::isfinite(deploy_left) ? std::min(deploy_left,
            std::max(0.,plan->soc-plan->setpoints.finish)*car.ers_capacity) : unknown,
        ot.state,ot.slot,ot.available,ot.active,ers::name(ai_strategies[id].intent),driver?int(driver->driver):-1,last_track.c_str());
    if(trace_rows==trace_limit)swofty::log("[adaptive-ers] trace complete (%u samples)",trace_limit);
}
void suspend_all(const char* why){
    for(uint32_t id=0;id<identities.size();++id)
        if(identities[id] || layers.has_lease(id))suspend_car(id,why);
    tick_elapsed=log_elapsed=fresh_elapsed=0;
}
void clear() {
    overtake.clear();
    trace_context.reset();
    last_mfd=-3;
    for(uint32_t id=0;id<identities.size();++id)
        if(identities[id] || layers.has_lease(id))reset_car(id);
    if(generation){
        generation.reset();
        last_track.clear();
    }
    tick_elapsed=log_elapsed=fresh_elapsed=0;
}
void session_start(const SwoftyEvent*, void*) {
    clear();
    paused=false;
    save_geometry();
    for(auto& journal:voters)journal=ers::Sections{};
    last_observed_generation.reset();
    session_ended=false;
}
void session_end(const SwoftyEvent*, void*) {
    save_geometry();
    for(auto& journal:voters)journal=ers::Sections{};
    session_ended=true;
    clear();
    paused=false;
}
void pause_event(const SwoftyEvent*, void*) {
    paused=true;
    layers.clear();
    tick_elapsed=log_elapsed=fresh_elapsed=0;
    for(uint32_t id=0;id<states.size();++id){
        // Keep last position so evaluate() can reject a rewind on the first fresh frame.
        states[id].dwell=0;
        if(identities[id])cut(id,"pause");
    }
}
void resume_event(const SwoftyEvent*, void*) {paused=false;}

template<class Event> void car_rebuilt(const Event& event,const swofty::events::Context&) {
    const auto id=event.car.index();
    if(auto mask=ers::rebuild_bit(id))rebuilt_cars.fetch_or(mask);
}

ers::QualifyingPhase qualifying_phase(const std::optional<live::CarDetail>& detail) {
    if(detail && live::has(*detail,SWOFTY_LIVE_HAVE_DRIVER_STATUS)){
        switch(detail->driver_status){
            case 1: return ers::QualifyingPhase::flying_lap;
            case 2: return ers::QualifyingPhase::in_lap;
            case 3: return ers::QualifyingPhase::out_lap;
        }
    }
    return ers::QualifyingPhase::unknown;
}

using Grid=std::array<std::optional<live::Car>,live::max_cars>;

// The SDK has no definitive network-session bit. Reject incomplete grids,
// conflicting player IDs and any racer other than the player not driven by AI.
bool single_player_grid(const live::Session& session,const Grid& cars) {
    if(!live::has(session,SWOFTY_LIVE_SHAVE_PLAYER) || session.player<0 ||
       static_cast<uint32_t>(session.player)>=cars.size() || !cars[session.player] ||
       !live::is_racer(*cars[session.player]))return false;
    unsigned racers=0;
    for(uint32_t id=0;id<cars.size();++id){
        const auto& c=cars[id];
        if(!c || !live::is_racer(*c))continue;
        if(c->vehicle!=id || !live::has(*c,SWOFTY_LIVE_HAVE_IDENT) ||
           live::is_player(*c)!=(int(id)==session.player) ||
           (!live::is_player(*c) && !live::ai_driving(*c)))return false;
        ++racers;
    }
    return racers==session.racers && racers<=session.cars && session.cars<=cars.size();
}

bool pit_or_caution(const std::optional<live::CarDetail>& detail,bool neutralised=false) {
    if(!detail)return false;
    return (live::has(*detail,SWOFTY_LIVE_HAVE_PIT_LIMITER) && detail->pit_limiter) ||
           (live::has(*detail,SWOFTY_LIVE_HAVE_PIT_TIMING) && detail->pit_lane_timer_active) ||
           (!neutralised && live::has(*detail,SWOFTY_LIVE_HAVE_FIA_FLAG) && detail->fia_flag==3);
}

// A gap belongs to the trailing car. Match adjacent classified racers using
// this same snapshot. Missing, ambiguous or implausible pairs have no tactic.
using RaceContexts=std::array<ers::AiRaceContext,live::max_cars>;
RaceContexts race_contexts(const live::Session& session,const Grid& cars,
                           const std::array<std::optional<live::CarDetail>,live::max_cars>& details) {
    RaceContexts result{};
    std::array<int,live::max_cars+1> slots;
    slots.fill(-1);
    if(session.racers>cars.size())return result;
    const auto laps=live::total_laps(session).value_or(0);
    constexpr auto required=SWOFTY_LIVE_HAVE_CLASS|SWOFTY_LIVE_HAVE_PROGRESS|
                            SWOFTY_LIVE_HAVE_PIT|SWOFTY_LIVE_HAVE_SPEED;
    for(uint32_t id=0;id<cars.size();++id){
        const auto& c=cars[id];
        if(!c || c->vehicle!=id || !live::is_racer(*c) || (c->have&required)!=required ||
           c->result_status!=2 || c->lap<0 || !(c->lap_m>=0 && c->lap_m<=session.track_length_m) ||
           !(c->speed>10 && std::isfinite(c->speed)) || live::in_pit(*c) ||
           live::pit_status(*c).value_or(0)!=0 || pit_or_caution(details[id]))continue;
        result[id].final_lap=laps>0 && uint32_t(c->lap)==laps-1;
        result[id].penultimate=laps>1 && uint32_t(c->lap)==laps-2;
        if(c->position<=0 || unsigned(c->position)>session.racers)continue;
        auto& slot=slots[c->position];
        slot=slot==-1 ? int(id) : -2;
    }
    for(unsigned pos=2;pos<=session.racers;++pos){
        const int front=slots[pos-1],back=slots[pos];
        if(front<0 || back<0)continue;
        const auto& a=*cars[front];
        const auto& b=*cars[back];
        const int gap=live::gap_ahead_ms(b).value_or(-1);
        // Include a battle spanning the timing line, exclude lapped traffic.
        const double separation=(a.lap-b.lap)*double(session.track_length_m)+a.lap_m-b.lap_m;
        if(gap<=0 || gap>1800 || separation<0 || separation>190.)continue;
        result[front].behind_ms=result[back].ahead_ms=gap;
    }
    return result;
}

std::optional<ers::StrategyMode> player_selection() {
    const auto index=mfd::value("ers_strategy");
    const int selected=!index ? -1 : *index<3 ? int(*index) : -2;
    if(selected!=last_mfd){
        swofty::log("[adaptive-ers-mfd] index=%d selection=%s",selected,
            selected<0 ? (index ? "invalid" : "unavailable") : ers::name(*ers::strategy_mode(selected)));
        last_mfd=selected;
    }
    return ers::strategy_mode(selected);
}

void frame(double dt, void*) {
    auto rebuilt=rebuilt_cars.exchange(0);
    while(rebuilt){
        delivery[std::countr_zero(rebuilt)].reset();
        suspend_car(std::countr_zero(rebuilt),"rebuild");
        rebuilt &= rebuilt-1;
    }
    if(paused){layers.clear();return;}
    if(!observe.get()){suspend_all("disabled");return;}
    if(!std::isfinite(dt)||dt<=0||dt>0.25){suspend_all("frame_gap");return;}
    tick_elapsed+=dt;log_elapsed+=dt;fresh_elapsed+=dt;
    if(tick_elapsed+1e-9<poll_interval){
        if(fresh_elapsed>0.25)suspend_all("stale");
        return;
    }
    const double polls=std::floor((tick_elapsed+1e-9)/poll_interval);
    const double remainder=std::max(0.,tick_elapsed-polls*poll_interval);
    tick_elapsed=remainder;
    const bool trace_now=trace_enabled.get();
    if(!trace_now && trace_rows){
        swofty::log("[adaptive-ers] trace reset after %u samples, ready to re-arm",trace_rows);
        trace_rows=0;
    }
    const int trace_id=trace_now && trace_rows<trace_limit ? trace_vehicle.get() : -2;
    if(!live::available()){suspend_all("live_unavailable");return;}
    const auto seq=live::frame();
    if(!seq){suspend_all("no_frame");return;}
    if(last_frame && *seq<*last_frame){last_frame=seq;suspend_all("sequence_rewind");return;}
    const bool include_ai_now=include_ai.get();
    const bool control=apply_strategy.get();
    if(last_frame && *seq==*last_frame){
        if(fresh_elapsed>0.25){
            suspend_all("stale");
            tick_elapsed=remainder;
        }else if(!control || !include_ai_now){
            // Switches can change while telemetry stands still. The unobserved
            // interval before removal must not become part of a stock lap.
            for(uint32_t id=0;id<identities.size();++id){
                if(!include_ai_now && identities[id] && identities[id]->ai)suspend_car(id,"ai_disabled");
                else if(!control && layers.has_lease(id)){
                    cut(id,"control_disabled");
                    layers.clear(id);
                }
            }
        }
        return;
    }
    last_frame=seq;
    if(fresh_elapsed>0.25){
        suspend_all("stale");
        // The new sample can seed a fresh timeline without charging the stale gap.
        fresh_elapsed=dt;
        tick_elapsed=remainder;
    }
    const auto session=live::session();
    if(!session){suspend_all("session_gap");return;}
    const double step=fresh_elapsed;fresh_elapsed=0;
    const auto& s=*session;
    if(session_ended && (!last_observed_generation || *last_observed_generation==s.generation)){clear();return;}
    constexpr uint64_t session_bits=SWOFTY_LIVE_SHAVE_TYPE|SWOFTY_LIVE_SHAVE_CARS|SWOFTY_LIVE_SHAVE_TRACK_LENGTH|SWOFTY_LIVE_SHAVE_TRACK_NAME|SWOFTY_LIVE_SHAVE_SAFETY_CAR|SWOFTY_LIVE_SHAVE_RED_FLAG|SWOFTY_LIVE_SHAVE_YELLOW|SWOFTY_LIVE_SHAVE_HUD;
    const auto sc=live::safety_car(s);
    const bool caution=s.type>=15 && (sc==live::SafetyCar::safety_car || sc==live::SafetyCar::virtual_safety_car);
    if((s.have&session_bits)!=session_bits || s.type<5 || s.type>17 ||
       live::game_mode(s)==live::GameMode::time_trial || s.hud_visible!=1 || s.hud_hidden_by ||
       s.red_flag!=0 || (!caution && (s.safety_car!=0 || s.yellow_sectors!=0)) ||
       !std::isfinite(s.track_length_m) || s.track_length_m<=0 || !s.track_name[0]){
        suspend_all("session_gate");return;
    }
    const auto session_kind=s.type<15 ? ers::StrategySession::qualifying : ers::StrategySession::race;
    const auto* track_end=std::find(s.track_name,s.track_name+sizeof s.track_name,'\0');
    const std::string_view track(s.track_name,static_cast<size_t>(track_end-s.track_name));
    const bool probe_now=probe_ers_fields.get();
    const auto* ops=control || probe_now || trace_now ? swofty::detail::car_ops_table() : nullptr;
    // Collect one coherent snapshot before updating any car state.
    Grid cars{};
    std::array<std::optional<live::CarDetail>,live::max_cars> details{};
    if(!include_ai_now && trace_id==-2 && !(control && ops) && live::has(s,SWOFTY_LIVE_SHAVE_PLAYER) &&
       s.player>=0 && static_cast<uint32_t>(s.player)<cars.size()){
        cars[s.player]=live::car(static_cast<uint32_t>(s.player));
    } else {
        for(uint32_t id=0;id<cars.size();++id)cars[id]=live::car(id);
    }
    const bool grid_ok=single_player_grid(s,cars);
    for(uint32_t id=0;id<cars.size();++id){
        auto& c=cars[id];
        if(!c || c->vehicle!=id || (!include_ai_now && !live::is_player(*c) &&
           !(grid_ok && session_kind==ers::StrategySession::race)))continue;
        uint64_t needed=c->have & (SWOFTY_LIVE_HAVE_PIT_LIMITER | SWOFTY_LIVE_HAVE_PIT_TIMING |
                                   SWOFTY_LIVE_HAVE_FIA_FLAG | SWOFTY_LIVE_HAVE_IDENTITY);
        if(session_kind==ers::StrategySession::qualifying && live::ai_driving(*c))
            needed|=c->have & SWOFTY_LIVE_HAVE_DRIVER_STATUS;
        if(!needed)continue;
        auto& detail=details[id];
        detail=live::car_detail(id);
        if(!detail || detail->vehicle!=id || (detail->have&needed)!=needed)c.reset();
    }
    if(live::frame()!=seq){suspend_all("torn_snapshot");return;}
    if(!generation||*generation!=s.generation||last_session_type!=s.type||last_track!=track||std::abs(s.track_length_m-last_track_length_m)>2.){
        if(generation){
            save_geometry();
            for(auto& journal:voters)journal=ers::Sections{};
        }
        clear();
        tick_elapsed=remainder;
        generation=s.generation;
        last_observed_generation=s.generation;
        session_ended=false;
        last_session_type=s.type;
        last_track=track;
        select_geometry(track,s.track_length_m);
        last_track_length_m=s.track_length_m;
        swofty::log("[adaptive-ers] track=%s length=%.1f",last_track.c_str(),s.track_length_m);
    }
    // Neutralised racing is eligible only for Charge reductions. Interrupt
    // partial laps at both boundaries without discarding clean history.
    if(caution!=under_safety_car){
        suspend_all(caution ? "safety_car" : "restart");
        under_safety_car=caution;
    }
    const bool learn_now=learn_laps.get();
    const bool assist_now=straight_assist.get();
    const ers::Settings cfg{reserve_percent.get()/100.0};
    const double ceiling_fraction=max_soc_percent.get()/100.;
    const double finish_fraction=finish_soc_percent.get()/100.;
    const ers::SocSetpoints base{cfg.reserve,ceiling_fraction,finish_fraction};
    const double ai_finish=ai_finish_soc_percent.get()/100.;
    auto tactics=grid_ok && !caution && session_kind==ers::StrategySession::race
        ? race_contexts(s,cars,details) : RaceContexts{};
    const bool monitor=trace_id>=-1 && grid_ok && !caution;
    if(monitor){
        const auto seconds=std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto* api=swofty::api;
        overtake.poll(api && api->version>=5 ? api->telemetry : nullptr,s,seconds);
        if(live::frame()!=seq)overtake.clear();
    }else overtake.clear();
    const auto selection=player_selection();
    const char* blocked=!control ? "stock" : !lifecycle_ready ? "lifecycle" :
                        !ops ? "no_car_ops" : !grid_ok ? "grid" : nullptr;
    bool traced=false;
    const bool log_now=log_elapsed>=1.0;if(log_now)log_elapsed=0;
    // Use vehicle IDs, never UDP slots or classification positions.
    for(uint32_t id=0;id<states.size();++id){
        const auto& c=cars[id];
        constexpr uint64_t bits=SWOFTY_LIVE_HAVE_IDENT|SWOFTY_LIVE_HAVE_SPEED|SWOFTY_LIVE_HAVE_PEDALS|SWOFTY_LIVE_HAVE_ERS_STORE|SWOFTY_LIVE_HAVE_ERS_POWER|SWOFTY_LIVE_HAVE_ERS_MODE|SWOFTY_LIVE_HAVE_PROGRESS|SWOFTY_LIVE_HAVE_CLASS|SWOFTY_LIVE_HAVE_PIT;
        if(!c||c->vehicle!=id||!live::is_racer(*c)||c->ers_class!=1||(c->have&bits)!=bits){suspend_car(id,"car_gap");continue;}
        // The leader's flag is global. Drivers behind may still be on a timed lap.
        if(s.chequered && c->result_status!=2){suspend_car(id,"finished");continue;}
        const bool player=live::is_player(*c), ai=live::ai_driving(*c);
        if(!player&&!ai){
            if(identities[id])voters[id].discard(circuit);
            reset_car(id,"role");continue;
        }
        if(ai&&!include_ai_now){suspend_car(id,"ai_disabled");continue;}
        const auto& detail=details[id];
        Identity identity{c->participant,player,ai,{}};
        if(detail && live::has(*detail,SWOFTY_LIVE_HAVE_IDENTITY))
            identity.driver=Driver{detail->team_id,detail->driver_id,detail->race_number};
        // Missing optional details are not a driver substitution. Keep the
        // last known details to detect a conflict when they return.
        auto& old=identities[id];
        if(old && (old->participant!=identity.participant || old->player!=player ||
           old->ai!=ai || (old->driver && identity.driver && old->driver!=identity.driver))){
            voters[id].discard(circuit);
            reset_car(id,"identity");
        }
        if(!old || identity.driver)old=identity;
        if(!probe_now)probed[id]=false;
        if(probe_now&&log_now&&!probed[id]){ers::probe_car_ops(ops,*c);probed[id]=true;}
        ers::Sample sample;
        sample.valid=true;
        sample.active=c->result_status==2 && !live::in_pit(*c) && live::pit_status(*c).value_or(0)==0 &&
                      !pit_or_caution(detail,caution) && std::isfinite(c->speed) && c->speed>10;
        sample.lap=c->lap;
        // Swofty clamps lap_m to the inclusive track length. Keep the final
        // point in this lap's last cell until the lap counter actually changes.
        sample.pos=c->lap_m==s.track_length_m ? std::nextafter(1.,0.) : double(c->lap_m)/s.track_length_m;
        sample.store_j=c->ers_store;sample.capacity_j=c->ers_capacity;
        sample.deploy_w=c->ers_deploy;sample.max_deploy_w=c->ers_max_deploy;sample.throttle=c->throttle;sample.brake=c->brake;sample.dt=step;
        const bool on_straight=live::has(*c,SWOFTY_LIVE_HAVE_STEER) && std::abs(c->steer)<=0.10 &&
                               c->throttle>=0.90 && c->brake<=0.02;
        auto& t=timelines[id];
        if(sample.lap>=0 && sample.pos>=0 && sample.pos<1){
            // Keep raw lap numbers in the trace and race tactics. Give the
            // learner a continuous ordinal on out-lap to flying-lap transitions.
            if(session_kind==ers::StrategySession::qualifying && sample.lap<10000){
                const int previous_raw=t.lap-t.extra_laps;
                // A flashback across an unnumbered start moves distance
                // forward but returns to the preceding logical lap.
                if(t.extra_laps && t.interrupted && sample.lap==previous_raw &&
                   t.pos<.25 && sample.pos>.75)--t.extra_laps;
                if(sample.lap<previous_raw)t.extra_laps=0; // conservative rollback
                if(t.extra_laps && sample.lap==previous_raw+1 && t.pos<.015 && sample.pos<.015)
                    --t.extra_laps; // the game counter caught up one poll later
                if(!t.interrupted && sample.active && t.extra_laps<128 &&
                   ers::flying_start(previous_raw,sample.lap,t.pos,sample.pos,s.track_length_m,c->speed,step)){
                    ++t.extra_laps;
                    ++t.epoch;
                    trajectories[id]={};
                    responses[id].interrupt();
                    straights[id]={};
                    delivery[id].interrupt();
                    swofty::log("[adaptive-ers-crossing] car=%u lap=%d epoch=%u",id,c->lap,t.epoch);
                }
                sample.lap+=t.extra_laps;
            }
            if(t.lap>=0 && (sample.lap<t.lap || (sample.lap==t.lap && sample.pos+1e-5<t.pos))){
                delivery[id].rewind(sample.lap,sample.pos);
                cut(id,"rewind");
                voters[id].rewind(circuit,sample.lap,sample.pos);
                learners[id].rewind(sample.lap);
                trajectories[id]={};
                swofty::log("[adaptive-ers-rollback] car=%u lap=%d pos=%.5f ready=%u",id,sample.lap,sample.pos,voters[id].ready);
            }
            t.lap=sample.lap;t.pos=sample.pos;
        }
        if(sample.capacity_j>0 && std::isfinite(sample.capacity_j)){
            if(t.capacity && std::abs(sample.capacity_j-t.capacity)>1){
                cut(id,"capacity");
                delivery[id].reset();
                voters[id].discard(circuit);
                learners[id].reset();
                t.capacity=0;
            }
            if(!t.capacity)t.capacity=sample.capacity_j;
        }
        const auto d=ers::evaluate(states[id],sample,nullptr,cfg);
        auto car_base=base;
        auto& ai_state=ai_strategies[id];
        if(t.controlled!=control)ai_state={};
        if(t.assist!=assist_now || t.controlled!=control){
            delivery[id].reset();
            t.assist=assist_now;
        }
        std::optional<ers::StrategyMode> mode;
        const bool human=player && !ai && live::has(s,SWOFTY_LIVE_SHAVE_PLAYER) && s.player==int(id);
        const bool race=session_kind==ers::StrategySession::race;
        const bool tactical=race && ((ai && !player) || (human && selection==ers::StrategyMode::race));
        double goal=0.;
        if(d.reason!=ers::Reason::invalid && (tactical || (ai && !player))){
            auto& context=tactics[id];
            context.player=human;
            context.safety_car=caution;
            context.step_s=step;
            if(race){
                if(!human)car_base.finish=ai_finish;
                if(learn_now && control && !caution)context.recent_gain=learners[id].recent_gain(sample.lap);
            }
            mode=ers::ai_strategy(ai_state,session_kind,qualifying_phase(detail),
                                  sample.store_j/sample.capacity_j,car_base,context);
            if(mode && tactical){
                goal=ai_state.soft_target(car_base);
                car_base=ai_state.targets(car_base);
            }
        }else{
            ai_state={};
            if(human && !caution && d.reason!=ers::Reason::invalid)mode=selection;
        }
        const auto setpoints=ers::strategy_setpoints(mode.value_or(ers::StrategyMode::race),car_base).value_or(car_base);
        if(!tactical)goal=setpoints.finish;
        const bool valid=d.reason!=ers::Reason::invalid && !(player && ai) &&
            (grid_ok || (!control && player && !include_ai_now));
        if(t.controlled!=control){
            ++t.epoch;
            voters[id].interrupt();
            responses[id].interrupt();
            t.controlled=control;
        }
        const ers::EnergyPoint point{sample.lap,c->ers_mode,sample.pos,sample.store_j,sample.capacity_j,
            step,on_straight,control || layers.has_lease(id),sample.throttle,sample.brake,sample.deploy_w,sample.max_deploy_w};
        if(!valid)cut(id,!sample.active ? "inactive" : "invalid_snapshot");
        else t.interrupted=false;
        if(!learn_now){
            if(learning_active[id]){
                delivery[id].reset();
                voters[id].discard(circuit);
                learners[id].reset();
                swofty::log("[adaptive-ers-reset] car=%u reason=learning_disabled",id);
            }
            learning_active[id]=false;
        }else if(valid && !caution){
            learning_active[id]=true;
            voters[id].observe(circuit,point,c->speed);
        }
        if(learn_now && valid && !caution)if(auto lap=learners[id].feed(point)){
            const auto& stats=learners[id].modes[lap->raw_mode];
            std::ostringstream row;
            row<<"[adaptive-ers-energy] car="<<id<<" lap="<<lap->lap<<" raw_mode="<<lap->raw_mode<<" count="<<stats.count
               <<" road_laps="<<learners[id].road_modes[lap->raw_mode].count
               <<" calibration="<<(!lap->energy_eligible?"mixed_mode":lap->controlled?"controlled":"stock")<<" net_j=";
            for(unsigned i=0;i<ers::bins;++i){if(i)row<<',';row<<lap->net_j[i];}
            row<<" mean_j=";
            for(unsigned i=0;i<ers::bins;++i){if(i)row<<',';row<<stats.mean[i];}
            row<<" sd_j=";
            for(unsigned i=0;i<ers::bins;++i){if(i)row<<',';row<<stats.sd(i);}
            if(lap->finish_error_j)row<<" prior_finish_error_j="<<*lap->finish_error_j;
            swofty::log("%s",row.str().c_str());
            // Use the observed charge at the crossing for the whole-lap plan.
            if(lap->energy_eligible)if(auto map=ers::plan_map(stats,0,lap->finish_store_j,sample.capacity_j,setpoints.minimum,setpoints.finish,setpoints.maximum)){
                std::ostringstream output;
                output<<"[adaptive-ers-map] track="<<last_track<<" car="<<id<<" lap="<<sample.lap
                      <<" raw_mode="<<lap->raw_mode<<" strategy="<<(mode?ers::name(*mode):"native")
                      <<" controlled_lap="<<lap->controlled<<" net_target_j=";
                for(unsigned i=0;i<ers::bins;++i){if(i)output<<',';output<<map->net_j[i];}
                output<<" end_soc_pct=";
                for(unsigned i=0;i<ers::bins;++i){if(i)output<<',';output<<100.*map->end_store_j[i]/sample.capacity_j;}
                output<<" finish_shortfall_j="<<map->finish_shortfall_j;
                swofty::log("%s",output.str().c_str());
            }
        }
        auto& trajectory=trajectories[id];
        if(!mode && d.reason!=ers::Reason::invalid)trajectory={};
        auto& feedback=responses[id];
        std::optional<ers::StrategyInput> input;
        const bool tracing=trace_id==static_cast<int>(id) ||
            (trace_id==-1 && player && live::has(s,SWOFTY_LIVE_SHAVE_PLAYER) && s.player==int(id));
        const bool driving=valid && mode && *mode!=ers::StrategyMode::charge && !caution &&
                           (c->ers_mode==1 || c->ers_mode==3);
        const double run_s=learn_now && driving && sample.throttle>=.9 && sample.brake<=.02 ?
            circuit.horizon(sample.pos,s.track_length_m,c->speed,{}) : 0.;
        auto& model=delivery[id];
        double factor=1.;
        const bool counters=live::has(*c,SWOFTY_LIVE_HAVE_ERS_LAP) &&
            c->ers_deployed_lap>=0 && std::isfinite(c->ers_deployed_lap);
        const double limit=counters && (tracing || (driving && !blocked && sample.throttle>=.5 && sample.brake<=.02)) ?
            ers::read_deploy_limit(ops,*c) : ers::DeliveryMap::unknown;
        const double left=std::isfinite(limit) ? std::max(0.,limit-c->ers_deployed_lap) : ers::DeliveryMap::unknown;
        const bool modelling=driving && learn_now && assist_now && !blocked && on_straight &&
            sample.throttle>=.95 && live::has(*c,SWOFTY_LIVE_HAVE_GEAR) && std::isfinite(left);
        if(modelling){
            model.observe({sample.lap,c->ers_mode,c->gear,*mode,sample.pos,c->speed,step,
                sample.deploy_w,sample.max_deploy_w,sample.throttle,sample.brake,
                sample.store_j/sample.capacity_j-setpoints.finish,left,c->ers_harvest_k,run_s});
        }else model.interrupt();
        std::optional<ers::StrategyPlan> strategy;
        if(mode && (control||log_now||tracing) && (c->ers_mode==1||c->ers_mode==3)){
            const auto& learner=learners[id];
            input=ers::StrategyInput{*mode,car_base,sample.pos,s.track_length_m,c->speed,sample.store_j,
                sample.capacity_j,sample.deploy_w,sample.max_deploy_w,sample.throttle,sample.brake,
                std::max(step,poll_interval),on_straight,
                trajectory.target(sample.lap,*mode,sample.pos,sample.store_j/sample.capacity_j,goal,sample.capacity_j),
                ai_state.pressing()};
            if(std::isfinite(left))input->deploy_left_j=left;
            input->recent_gain=tactics[id].recent_gain;
            input->soft_goal=goal;
            if(modelling){
                input->gear=c->gear;
                input->expected_w=model.expected_w;
                const double learned=model.factor(circuit,s.track_length_m,run_s);
                factor=ers::window_factor(*input,run_s,learned);
                input->delivery_factor=factor;
                input->geometric_s=run_s;
            }
            const auto& local=learner.road_modes[c->ers_mode];
            strategy=ers::plan_strategy(*input,
                learn_now?&learner.stock_modes[c->ers_mode]:nullptr,learn_now?&local:nullptr,
                learn_now?&learner.priorities[c->ers_mode]:nullptr);
        }
        const bool accelerating=sample.brake<=0.02 && sample.throttle>=0.5 &&
            live::has(*c,SWOFTY_LIVE_HAVE_STEER) && std::isfinite(c->steer);
        const float prior_scale=layers.applied_scale(id);
        const float prior_floor=layers.applied_floor(id);
        straights[id].select(c->gear,c->ers_mode);
        const bool clipping=straights[id].observe(on_straight && d.reason!=ers::Reason::invalid &&
            mode && *mode!=ers::StrategyMode::charge && strategy.has_value(),
            c->speed,c->throttle,c->ers_deploy,c->ers_harvest_k,step);
        const char* gate=blocked ? blocked : d.reason==ers::Reason::invalid ? "invalid" :
                         !mode ? "no_strategy" : !strategy ? "native_mode" :
                         sample.deploy_w<0 ? "negative_power" : !accelerating ? "inputs" : nullptr;
        const double pre_feedback_w=tracing && strategy ? strategy->scale*sample.max_deploy_w :
            std::numeric_limits<double>::quiet_NaN();
        if(!gate){
            // Do not stack two estimates of the same unavailable tail.
            double horizon=run_s/factor;
            const auto& recovery=feedback.refusals(c->ers_mode);
            if(horizon>0 && recovery.any())
                horizon=std::min(horizon,circuit.horizon(sample.pos,s.track_length_m,c->speed,recovery));
            if(model.effective_s>0)model.effective_s=horizon;
            feedback.adjust(*strategy,*input,c->gear,c->ers_mode,c->ers_harvest_k,horizon);
            if(feedback.blocked_s>=.5 && feedback.blocked_s-input->step_s<.5)
                swofty::log("[adaptive-ers-blocked] car=%u ai=%d lap=%d dist_m=%.1f soc=%.3f gear=%d",id,int(ai),c->lap,c->lap_m,strategy->soc,int(c->gear));
            // Each layer change flushes the core's car tables. Round down to five-percent
            // steps so small changes in the estimate do not rewrite every car's layer.
            const float scale=ers::StraightAssist::quantize(strategy->scale,prior_scale);
            const float request=assist_now ? ers::StraightAssist::floor(*mode,*strategy,on_straight,c->speed,
                c->throttle,c->ers_capacity,c->ers_max_deploy) : 0.f;
            const float floor=std::min(scale,ers::StraightAssist::quantize(request,prior_floor));
            layers.apply(ops,*c,scale,floor,straights[id].reported);
            const auto applied=layers.gear_fraction(id,false);
            feedback.command(c->gear,c->ers_mode,*mode,applied);
            if(modelling)model.command(applied);
        }else {
            layers.clear(id);
            if(!mode || blocked)feedback.interrupt();
            else feedback.release(c->ers_mode==2);
        }
        if(!gate && prior_floor>0 && straights[id].recovery_s>=1.0 && straights[id].recovery_s-step<1.0)
            swofty::log("[adaptive-ers-recovery] car=%u lap=%d dist_m=%.1f speed_kmh=%.1f harvest_kw=%.1f prior_floor=%.2f gear=%d mode=%d",
                        id,c->lap,c->lap_m,c->speed*3.6,c->ers_harvest_k/1000.,prior_floor,int(c->gear),int(c->ers_mode));
        if(clipping)swofty::log("[adaptive-ers-clip] car=%u lap=%d dist_m=%.1f speed_kmh=%.1f soc_pct=%.1f harvest_kw=%.1f prior_floor=%.2f layer=%s gate=%s",
            id,c->lap,c->lap_m,c->speed*3.6,100.*strategy->soc,c->ers_harvest_k/1000.,prior_floor,
            ers::name(layers.status(id)),gate?gate:"eligible");
        ers::OvertakeReading ot;
        if(monitor && valid){
            ot=overtake.observe(s.generation,*c,detail ? &*detail : nullptr,step);
            if(ot.changed)
                swofty::log("[adaptive-ers-overtake] gen=%u session=%u seq=%llu car=%u participant=%u driver_id=%u number=%u"
                    " player=%d ai=%d lap=%d dist_m=%.1f speed_kmh=%.1f soc_pct=%.2f raw_mode=%d control=%d"
                    " deploy_w=%.0f harvest_k_w=%.0f ot_slot=%d ot_avail=%d ot_active=%d active_delta=%d track=%s",
                    s.generation,unsigned(s.type),static_cast<unsigned long long>(*seq),id,c->participant,
                    unsigned(detail->driver_id),ot.number,int(player),int(ai),c->lap,c->lap_m,
                    c->speed*3.6,100.*c->ers_store/c->ers_capacity,c->ers_mode,int(control),c->ers_deploy,
                    c->ers_harvest_k,ot.slot,ot.available,ot.active,ot.active_delta,last_track.c_str());
        }
        if(tracing){
            trace_sample(s,*c,*seq,control,accelerating,mode,strategy,prior_scale,prior_floor,run_s,
                         gate?gate:"eligible",step,pre_feedback_w,assist_now,factor,goal,limit,ot);
            traced=true;
        }
        if(!log_now)continue;
        char forecast_fields[512]{};
        if(learn_now && d.reason!=ers::Reason::invalid && c->ers_mode>=0 && c->ers_mode<4){
            const auto& stats=learners[id].modes[c->ers_mode];
            if(auto estimate=stats.forecast(sample.pos,sample.store_j,sample.capacity_j)){
                std::snprintf(forecast_fields,sizeof forecast_fields,
                    " learned_laps=%u minimum_soc_pct=%.2f finish_soc_pct=%.2f",stats.count,
                    100.*estimate->minimum_j/sample.capacity_j,100.*estimate->finish_j/sample.capacity_j);
                if(auto map=ers::plan_map(stats,sample.pos,sample.store_j,sample.capacity_j,setpoints.minimum,setpoints.finish,setpoints.maximum)){
                    const size_t used=std::char_traits<char>::length(forecast_fields);
                    std::snprintf(forecast_fields+used,sizeof forecast_fields-used,
                        " map_section=%u remaining_net_target_j=%.0f section_end_target_soc_pct=%.2f plan_finish_shortfall_j=%.0f",
                        map->current+1,map->net_j[map->current],100.*map->end_store_j[map->current]/sample.capacity_j,
                        map->finish_shortfall_j);
                    if(strategy && strategy->straight){
                        const auto& straight=strategy->straight;
                        const size_t offset=std::char_traits<char>::length(forecast_fields);
                        std::snprintf(forecast_fields+offset,sizeof forecast_fields-offset,
                            " straight_m=%.0f remaining_m=%.0f horizon_s=%.2f spend_budget_j=%.0f advisory_deploy_w=%.0f",
                            straight->length_m,straight->remaining_m,straight->horizon_s,straight->budget_j,straight->target_w);
                    }
                }
            }
        }
        const char* source="native";
        if(strategy){
            if(strategy->allocation)source="weighted_lap";
            else if(strategy->map)source="stock_laps";
            else if(strategy->straight)source="straight_geometry";
            else source=run_s>0 ? "shared_geometry" : "current_soc";
        }
        swofty::log("[adaptive-ers] car=%u player=%d ai=%d lap=%d pos=%.4f raw_mode=%d"
            " store_j=%.0f capacity_j=%.0f deploy_w=%.0f harvest_k_w=%.0f harvest_h_w=%.0f max_w=%.0f"
            " speed_mps=%.2f throttle=%.2f brake=%.2f strategy=%s finish_target_pct=%.1f"
            " plan_source=%s requested_scale=%.2f layer=%s applied_scale=%.2f gate=%s reason=%s applied_floor=%.2f road_laps=%u budget=%s"
            " run_s=%.2f residual_s=%.2f blocked_s=%.2f coverage_pct=%.2f ai_intent=%s ahead_ms=%d behind_ms=%d recent_gain_pct=%.2f%s",
            id,int(player),int(ai),c->lap,sample.pos,c->ers_mode,c->ers_store,c->ers_capacity,
            c->ers_deploy,c->ers_harvest_k,c->ers_harvest_h,c->ers_max_deploy,c->speed,c->throttle,c->brake,
            mode?ers::name(*mode):"native",100.*setpoints.finish,source,strategy?strategy->scale:1.,
            ers::name(layers.status(id)),layers.applied_scale(id),gate?gate:"eligible",gate?gate:ers::name(layers.status(id)),layers.applied_floor(id),
            c->ers_mode>=0 && c->ers_mode<4 ? learners[id].road_modes[c->ers_mode].count : 0u,
            strategy?strategy->budget_source:"none",run_s,feedback.tail_s,feedback.blocked_s,100.*voters[id].ready/ers::road_cells,
            ers::name(ai_state.intent),tactics[id].ahead_ms,tactics[id].behind_ms,100.*tactics[id].recent_gain,forecast_fields);
    }
    if(!traced)trace_context.reset();
}
}
SWOFTY_ON_LOAD {
    swofty::log("[adaptive-ers] v0.17.0 ERS Strategy");
    lifecycle_ready=true;
    auto subscribe=[](const char* event,SwoftyEventFn callback){
        if(swofty::events::subscribe(event,callback)!=swofty::events::Result::ok){
            lifecycle_ready=false;
            swofty::log("[adaptive-ers] %s unavailable, deployment disabled",event);
        }
    };
    subscribe(SWOFTY_EVENT_SESSION_START,session_start);
    subscribe(SWOFTY_EVENT_SESSION_END,session_end);
    subscribe(SWOFTY_EVENT_SESSION_UNLOAD,session_end);
    subscribe(SWOFTY_EVENT_PAUSE,pause_event);
    subscribe(SWOFTY_EVENT_RESUME,resume_event);
    namespace car_events=swofty::cars::events;
    const auto built=swofty::events::on<car_events::Built>().after(car_rebuilt<car_events::Built>);
    const auto reset=swofty::events::on<car_events::Reset>().after(car_rebuilt<car_events::Reset>);
    if(built!=swofty::events::Result::ok || reset!=swofty::events::Result::ok)
        swofty::log("[adaptive-ers] car rebuild event coverage incomplete (built=%s reset=%s)",
                    swofty::events::name(built),swofty::events::name(reset));
    if(swofty::events::on_frame(frame)!=swofty::events::Result::ok)
        swofty::log("[adaptive-ers] frame subscription unavailable");
}
SWOFTY_ADDON()
