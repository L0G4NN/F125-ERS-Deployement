#include <swofty/live.hpp>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <string>

extern "C" int SwoftyAddonInit(const SwoftyApi*);

namespace {
constexpr uint32_t player_id = 12;
uint64_t sequence = 1;
unsigned session_reads = 0, car_reads = 0, player_rows = 0;
bool include_ai = true, ai_driving = false, coherent = true, learning = true;
int lap_number = 0, percent = 0, raw_mode = 1;
float track_length_m = 5000;
std::string last_player_row, last_energy_row, last_map_row;
SwoftyFrameFn tick = nullptr;
SwoftyEventFn session_end = nullptr;
void (*load_addon)() = nullptr;

int read_session(SwoftyLiveSession* out) {
    ++session_reads;
    out->have = SWOFTY_LIVE_SHAVE_TYPE | SWOFTY_LIVE_SHAVE_CARS | SWOFTY_LIVE_SHAVE_TRACK_LENGTH |
        SWOFTY_LIVE_SHAVE_TRACK_NAME | SWOFTY_LIVE_SHAVE_SAFETY_CAR | SWOFTY_LIVE_SHAVE_RED_FLAG |
        SWOFTY_LIVE_SHAVE_YELLOW | SWOFTY_LIVE_SHAVE_HUD | SWOFTY_LIVE_SHAVE_PLAYER;
    out->type = 15;
    out->hud_visible = 1;
    out->track_length_m = track_length_m;
    out->player = player_id;
    return SWOFTY_ASSET_OK;
}

int read_car(uint32_t id, SwoftyLiveCar* out) {
    ++car_reads;
    if(id != player_id) return SWOFTY_ASSET_UNAVAILABLE;
    out->vehicle = id;
    out->have = SWOFTY_LIVE_HAVE_IDENT | SWOFTY_LIVE_HAVE_SPEED | SWOFTY_LIVE_HAVE_PEDALS |
        SWOFTY_LIVE_HAVE_ERS_STORE | SWOFTY_LIVE_HAVE_ERS_POWER | SWOFTY_LIVE_HAVE_ERS_MODE | SWOFTY_LIVE_HAVE_STEER |
        SWOFTY_LIVE_HAVE_PROGRESS | SWOFTY_LIVE_HAVE_CLASS | SWOFTY_LIVE_HAVE_PIT;
    out->flags = SWOFTY_LIVE_CAR_RACER | SWOFTY_LIVE_CAR_PLAYER |
        (ai_driving ? SWOFTY_LIVE_CAR_AI_DRIVING : 0);
    out->throttle = 1.f;
    out->steer = percent>=60 ? 0.f : 0.5f;
    out->ers_class = 1;
    out->lap = lap_number;
    out->lap_m = (track_length_m/100.f)*percent;
    out->ers_store = 3000000.f-100000.f*lap_number-1000.f*percent;
    out->ers_mode = raw_mode;
    out->result_status = 2;
    out->speed = 40;
    out->ers_max_deploy = 350000;
    out->ers_capacity = 4000000;
    return SWOFTY_ASSET_OK;
}

void capture_log(const char* format, ...) {
    char line[2048];
    va_list args;
    va_start(args,format);
    std::vsnprintf(line,sizeof line,format,args);
    va_end(args);
    if(std::strstr(line,"[adaptive-ers] car=")){
        ++player_rows;
        last_player_row=line;
    }
    if(std::strstr(line,"[adaptive-ers-map]"))last_map_row=line;
    if(std::strstr(line,"[adaptive-ers-energy]"))last_energy_row=line;
}

void advance(unsigned n) {
    for(unsigned i = 0; i < n; ++i) {
        ++sequence;
        tick(0.1, nullptr);
    }
}
}

int main() {
    SwoftyLive live{};
    live.version = 1;
    live.available = [] { return 1; };
    live.seq = [](uint64_t* out) -> int { *out = sequence; if(!coherent) ++sequence; return SWOFTY_ASSET_OK; };
    live.session = read_session;
    live.car = read_car;
    swofty::live::detail::set_table(&live);

    SwoftyEvents events{};
    events.subscribe = [](const char* name, SwoftyEventFn fn, void*, uint32_t*) -> int {
        if(std::strcmp(name, SWOFTY_EVENT_SESSION_END) == 0) session_end = fn;
        return SWOFTY_ASSET_OK;
    };
    events.on_frame = [](SwoftyFrameFn fn, void*, uint32_t*) -> int { tick = fn; return SWOFTY_ASSET_OK; };
    SwoftyApi api{};
    api.version = SWOFTY_API_VERSION;
    api.events = &events;
    api.log = capture_log;
    api.resolve = [](const char*) -> uintptr_t { return 0; };
    api.register_mixins = [](const SwoftyMixin* mixins, size_t count) {
        for(size_t i = 0; i < count; ++i)
            if(mixins[i].kind == SWOFTY_MIXIN_ON_LOAD) load_addon = reinterpret_cast<void(*)()>(mixins[i].handler);
        return 1;
    };
    api.setting = [](const char* id, uint32_t, SwoftySettingValue* out) {
        if(std::strcmp(id,"include_ai")==0) out->toggle=include_ai;
        else if(std::strcmp(id,"learn_laps")==0) out->toggle=learning;
        else return 0;
        return 1;
    };
    api.watch_setting = [](const char*, SwoftySettingFn, void*) { return 1; };
    assert(SwoftyAddonInit(&api) && load_addon);
    load_addon();
    assert(tick && session_end);

    tick(0.1, nullptr);
    assert(session_reads == 1 && car_reads == swofty::live::max_cars);
    for(int i = 0; i < 10; ++i) tick(0.1, nullptr);
    assert(session_reads == 1); // frozen sequence must stay discarded past the stale timeout

    include_ai = false;
    advance(1);
    assert(session_reads == 2 && car_reads == swofty::live::max_cars + 1);
    advance(12);
    assert(player_rows > 0);
    auto rows = player_rows;
    ai_driving = true;
    advance(12);
    assert(player_rows == rows);

    ai_driving = false;
    coherent = false;
    advance(12);
    assert(player_rows == rows);
    coherent = true;
    advance(12);
    assert(player_rows > rows);

    session_end(nullptr, nullptr);
    auto before = session_reads;
    for(int i = 0; i < 240; ++i) {
        ++sequence;
        tick(1.0 / 24, nullptr);
    }
    assert(session_reads - before >= 99 && session_reads - before <= 100);

    // The normal observation settings and empty track profile still produce learned telemetry.
    session_end(nullptr, nullptr);
    for(int lap=0;lap<=5;++lap){
        lap_number=lap;
        for(percent=0;percent<100;++percent)advance(1);
        if(lap<4)assert(last_player_row.find("finish_soc_pct=")==std::string::npos);
        else {
            const char* expected=lap==4 ? "finish_soc_pct=62.50" : "finish_soc_pct=60.00";
            assert(last_player_row.find(expected)!=std::string::npos);
        }
    }
    assert(last_map_row.find("net_target_j=")!=std::string::npos);
    assert(last_map_row.find("end_soc_pct=")!=std::string::npos);
    assert(last_player_row.find("advisory_deploy_w=")!=std::string::npos);
    assert(last_player_row.find("map_section=16")!=std::string::npos);
    assert(last_energy_row.find("prior_finish_error_j=0")!=std::string::npos);
    raw_mode=2;
    ++lap_number;
    percent=0;
    advance(12);
    assert(last_player_row.find("learned_laps=")==std::string::npos);
    raw_mode=1;
    advance(12);
    assert(last_player_row.find("learned_laps=")!=std::string::npos);
    learning=false;
    advance(12);
    assert(last_player_row.find("learned_laps=")==std::string::npos);
    learning=true;
    advance(12);
    assert(last_player_row.find("learned_laps=")==std::string::npos);
    for(int lap=7;lap<=11;++lap){
        lap_number=lap;
        for(percent=0;percent<100;++percent)advance(1);
    }
    assert(last_player_row.find("learned_laps=")!=std::string::npos);
    track_length_m+=20;
    percent=99;
    advance(12);
    assert(last_player_row.find("learned_laps=")==std::string::npos);
}
