#include "controller.hpp"
#include "straight_plan.hpp"
#include "capability_probe.hpp"
#include <swofty/events.hpp>
#include <swofty/live.hpp>
#include <swofty/mixin.hpp>
#include <swofty/storage.hpp>
#include <cstdio>
#include <string_view>

namespace live=swofty::live;
SWOFTY_SETTING(bool, observe, true);
SWOFTY_SETTING(bool, include_ai, true);
SWOFTY_SETTING(bool, learn_laps, true);
SWOFTY_SETTING(bool, probe_ers_fields, false);
SWOFTY_SETTING(bool, shadow_medium_assumption, false);
SWOFTY_SETTING(int, reserve_percent, 15);
SWOFTY_SETTING(int, finish_soc_percent, 30);
SWOFTY_SETTING(int, max_soc_percent, 80);
SWOFTY_SETTING(int, reduction_percent, 20);

namespace {
std::vector<ers::Profile> profiles;
std::array<ers::State,live::max_cars> states{};
std::array<ers::Learner,live::max_cars> learners{};
struct Identity { uint32_t participant; bool player,ai; bool operator==(const Identity&) const = default; };
std::array<std::optional<Identity>,live::max_cars> identities{};
std::array<bool,live::max_cars> probed{};
void reset_car(uint32_t id) {
    if(!identities[id])return;
    states[id]={};learners[id].reset();identities[id].reset();probed[id]=false;
}
std::optional<uint64_t> last_frame;
std::optional<uint32_t> generation;
std::string last_track;
double last_track_length_m=0;
double tick_elapsed=0, log_elapsed=0, fresh_elapsed=0;
constexpr double poll_interval=0.1;
void clear() {
    if(generation){
        for(uint32_t id=0;id<identities.size();++id)reset_car(id);
        generation.reset();
        last_track.clear();
    }
    last_frame.reset();
    tick_elapsed=log_elapsed=fresh_elapsed=0;
}
void reset_event(const SwoftyEvent*, void*) {clear();}
void frame(double dt, void*) {
    if(!observe.get()||!std::isfinite(dt)||dt<=0||dt>0.25){clear();return;}
    tick_elapsed+=dt;log_elapsed+=dt;fresh_elapsed+=dt;
    if(tick_elapsed<poll_interval)return;
    const double remainder=std::fmod(tick_elapsed,poll_interval);
    tick_elapsed=remainder;
    if(!live::available()){clear();return;}
    const auto seq=live::frame();
    if(!seq||(last_frame&&*seq<*last_frame)){clear();return;}
    if(last_frame&&*seq==*last_frame){
        if(fresh_elapsed>0.25){
            clear();
            tick_elapsed=remainder;
            // Keep rejecting this sequence even after throwing out stale car state.
            last_frame=seq;
        }
        return;
    }
    if(fresh_elapsed>0.25){
        clear();
        // The new sample can seed a fresh timeline without charging the stale gap.
        fresh_elapsed=dt;
        tick_elapsed=remainder;
    }
    const auto session=live::session();
    if(!session){clear();return;}
    const double step=fresh_elapsed;fresh_elapsed=0;
    const auto& s=*session;
    constexpr uint64_t session_bits=SWOFTY_LIVE_SHAVE_TYPE|SWOFTY_LIVE_SHAVE_CARS|SWOFTY_LIVE_SHAVE_TRACK_LENGTH|SWOFTY_LIVE_SHAVE_TRACK_NAME|SWOFTY_LIVE_SHAVE_SAFETY_CAR|SWOFTY_LIVE_SHAVE_RED_FLAG|SWOFTY_LIVE_SHAVE_YELLOW|SWOFTY_LIVE_SHAVE_HUD;
    if((s.have&session_bits)!=session_bits||s.type<15||s.type>17||!s.hud_visible||s.safety_car!=0||s.red_flag!=0||s.yellow_sectors!=0||s.chequered||!std::isfinite(s.track_length_m)||s.track_length_m<=0){clear();return;}
    const auto* track_end=std::find(s.track_name,s.track_name+sizeof s.track_name,'\0');
    const std::string_view track(s.track_name,static_cast<size_t>(track_end-s.track_name));
    const bool include_ai_now=include_ai.get();
    // Collect one coherent snapshot before updating any car state.
    std::array<std::optional<live::Car>,live::max_cars> cars{};
    if(!include_ai_now&&live::has(s,SWOFTY_LIVE_SHAVE_PLAYER)&&s.player>=0&&
       static_cast<uint32_t>(s.player)<cars.size()){
        cars[s.player]=live::car(static_cast<uint32_t>(s.player));
    } else {
        for(uint32_t id=0;id<cars.size();++id)cars[id]=live::car(id);
    }
    if(live::frame()!=seq){clear();return;}
    if(!generation||*generation!=s.generation||last_track!=track||std::abs(s.track_length_m-last_track_length_m)>2.){
        clear();
        tick_elapsed=remainder;
        generation=s.generation;
        last_track=track;
        last_track_length_m=s.track_length_m;
        swofty::log("[adaptive-ers] observing track=%s length=%.1f; writes disabled",last_track.c_str(),s.track_length_m);
    }
    last_frame=seq;
    const bool probe_now=probe_ers_fields.get();
    const bool learn_now=learn_laps.get();
    const bool shadow_now=shadow_medium_assumption.get();
    const auto* p=shadow_now?ers::match(profiles,last_track,s.track_length_m):nullptr;
    const ers::Settings cfg{reserve_percent.get()/100.0,reduction_percent.get()/100.0,0.5};
    const double ceiling_fraction=max_soc_percent.get()/100.;
    const double finish_fraction=finish_soc_percent.get()/100.;
    const bool log_now=log_elapsed>=1.0;if(log_now)log_elapsed=0;
    // Use vehicle IDs, never UDP slots or classification positions.
    for(uint32_t id=0;id<states.size();++id){
        const auto& c=cars[id];
        constexpr uint64_t bits=SWOFTY_LIVE_HAVE_IDENT|SWOFTY_LIVE_HAVE_SPEED|SWOFTY_LIVE_HAVE_PEDALS|SWOFTY_LIVE_HAVE_ERS_STORE|SWOFTY_LIVE_HAVE_ERS_POWER|SWOFTY_LIVE_HAVE_ERS_MODE|SWOFTY_LIVE_HAVE_PROGRESS|SWOFTY_LIVE_HAVE_CLASS|SWOFTY_LIVE_HAVE_PIT;
        if(!c||c->vehicle!=id||!live::is_racer(*c)||c->ers_class!=1||(c->have&bits)!=bits){reset_car(id);continue;}
        const bool player=live::is_player(*c), ai=live::ai_driving(*c);
        if((!player&&!ai)||(ai&&!include_ai_now)){reset_car(id);continue;}
        const Identity identity{c->participant,player,ai};
        if(!identities[id]||*identities[id]!=identity){reset_car(id);identities[id]=identity;}
        if(!probe_now)probed[id]=false;
        if(probe_now&&log_now&&!probed[id]){ers::probe_car_ops(*c);probed[id]=true;}
        ers::Sample sample;
        sample.valid=true;sample.active=c->result_status==2&&!live::in_pit(*c)&&live::pit_status(*c).value_or(0)==0&&std::isfinite(c->speed)&&c->speed>10;
        // The live snapshot has no independently verified boost/override flag for 2026.
        // Opt-in shadow mode is explicitly a hypothetical interpretation, never a write permission.
        sample.mode_verified=shadow_now;sample.boost=false;
        sample.mode=c->ers_mode==1?ers::Mode::medium:ers::Mode::unknown;
        sample.lap=c->lap;sample.pos=c->lap_m/s.track_length_m;sample.store_j=c->ers_store;sample.capacity_j=c->ers_capacity;
        sample.deploy_w=c->ers_deploy;sample.max_deploy_w=c->ers_max_deploy;sample.throttle=c->throttle;sample.brake=c->brake;sample.dt=step;
        const bool on_straight=live::has(*c,SWOFTY_LIVE_HAVE_STEER) && std::abs(c->steer)<=0.10 &&
                               c->throttle>=0.90 && c->brake<=0.02;
        auto d=ers::evaluate(states[id],sample,p,cfg);
        if(!learn_now||d.reason==ers::Reason::invalid){
            // Fail closed on gaps/rewind; clear learned history when timeline is no longer known.
            learners[id].reset();
        } else if(auto lap=learners[id].feed({c->lap,c->ers_mode,sample.pos,sample.store_j,sample.capacity_j,step,on_straight})){
            const auto& stats=learners[id].modes[lap->raw_mode];
            std::ostringstream row;
            row<<"[adaptive-ers-energy] car="<<id<<" lap="<<lap->lap<<" raw_mode="<<lap->raw_mode<<" count="<<stats.count<<" net_j=";
            for(unsigned i=0;i<ers::bins;++i){if(i)row<<',';row<<lap->net_j[i];}
            row<<" mean_j=";
            for(unsigned i=0;i<ers::bins;++i){if(i)row<<',';row<<stats.mean[i];}
            row<<" sd_j=";
            for(unsigned i=0;i<ers::bins;++i){if(i)row<<',';row<<stats.sd(i);}
            if(lap->finish_error_j)row<<" prior_finish_error_j="<<*lap->finish_error_j;
            swofty::log("%s",row.str().c_str());
            // Use the observed charge at the crossing for the whole-lap plan.
            if(auto map=ers::plan_map(stats,0,lap->finish_store_j,sample.capacity_j,cfg.reserve,finish_fraction,ceiling_fraction)){
                std::ostringstream output;
                output<<"[adaptive-ers-map] track="<<last_track<<" car="<<id<<" lap="<<sample.lap
                      <<" raw_mode="<<lap->raw_mode<<" net_target_j=";
                for(unsigned i=0;i<ers::bins;++i){if(i)output<<',';output<<map->net_j[i];}
                output<<" end_soc_pct=";
                for(unsigned i=0;i<ers::bins;++i){if(i)output<<',';output<<100.*map->end_store_j[i]/sample.capacity_j;}
                output<<" finish_shortfall_j="<<map->finish_shortfall_j;
                swofty::log("%s",output.str().c_str());
            }
        }
        if(!log_now)continue;
        char forecast_fields[512]{};
        if(learn_now && d.reason!=ers::Reason::invalid && c->ers_mode>=0 && c->ers_mode<4){
            const auto& stats=learners[id].modes[c->ers_mode];
            if(auto estimate=stats.forecast(sample.pos,sample.store_j,sample.capacity_j)){
                std::snprintf(forecast_fields,sizeof forecast_fields,
                    " learned_laps=%u minimum_soc_pct=%.2f finish_soc_pct=%.2f",stats.count,
                    100.*estimate->minimum_j/sample.capacity_j,100.*estimate->finish_j/sample.capacity_j);
                if(auto map=ers::plan_map(stats,sample.pos,sample.store_j,sample.capacity_j,cfg.reserve,finish_fraction,ceiling_fraction)){
                    const size_t used=std::char_traits<char>::length(forecast_fields);
                    std::snprintf(forecast_fields+used,sizeof forecast_fields-used,
                        " map_section=%u remaining_net_target_j=%.0f section_end_target_soc_pct=%.2f plan_finish_shortfall_j=%.0f",
                        map->current+1,map->net_j[map->current],100.*map->end_store_j[map->current]/sample.capacity_j,
                        map->finish_shortfall_j);
                    if(auto straight=ers::plan_straight(stats,*map,sample.pos,s.track_length_m,c->speed,
                            sample.store_j,sample.capacity_j,cfg.reserve,ceiling_fraction,finish_fraction,
                            sample.max_deploy_w,on_straight && sample.mode==ers::Mode::medium)){
                        const size_t offset=std::char_traits<char>::length(forecast_fields);
                        std::snprintf(forecast_fields+offset,sizeof forecast_fields-offset,
                            " straight_m=%.0f remaining_m=%.0f horizon_s=%.2f spend_budget_j=%.0f advisory_deploy_w=%.0f",
                            straight->length_m,straight->remaining_m,straight->horizon_s,straight->budget_j,straight->target_w);
                    }
                }
            }
        }
        swofty::log("[adaptive-ers] car=%u player=%d ai=%d lap=%d pos=%.4f raw_mode=%d store_j=%.0f capacity_j=%.0f deploy_w=%.0f harvest_k_w=%.0f harvest_h_w=%.0f max_w=%.0f speed_mps=%.2f throttle=%.2f brake=%.2f reason=%s hypothetical_deficit_j=%.0f hypothetical_reduction_w=%.0f%s",id,int(player),int(ai),c->lap,sample.pos,c->ers_mode,c->ers_store,c->ers_capacity,c->ers_deploy,c->ers_harvest_k,c->ers_harvest_h,c->ers_max_deploy,c->speed,c->throttle,c->brake,ers::name(d.reason),d.deficit_j,d.proposed_reduction_w,forecast_fields);
    }
}
}
SWOFTY_ON_LOAD {
    char buffer[32768];size_t len=0;
    if(swofty::storage::read("profiles/track_profiles.txt",buffer,sizeof buffer,&len)==swofty::storage::Result::ok&&len<=sizeof buffer){
        auto parsed=ers::parse_profiles(std::string(buffer,len));if(parsed)profiles=std::move(*parsed);else swofty::log("[adaptive-ers] invalid profiles; using native-only");
    }
    swofty::log("[adaptive-ers] v0.6.0-dev observation only; %zu configured profiles; no game writes",profiles.size());
    if(swofty::events::subscribe(SWOFTY_EVENT_SESSION_START,reset_event)!=swofty::events::Result::ok)
        swofty::log("[adaptive-ers] session-start subscription unavailable");
    if(swofty::events::subscribe(SWOFTY_EVENT_SESSION_END,reset_event)!=swofty::events::Result::ok)
        swofty::log("[adaptive-ers] session-end subscription unavailable");
    if(swofty::events::on_frame(frame)!=swofty::events::Result::ok)
        swofty::log("[adaptive-ers] frame subscription unavailable");
}
SWOFTY_ADDON()
