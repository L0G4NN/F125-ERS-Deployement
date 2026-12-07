#include <swofty/live.hpp>
#include <swofty/mfd.hpp>
#include <swofty/systems/cars.hpp>
#include <array>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <cstdarg>
#include <map>
#include <optional>
#include <string>

extern "C" int SwoftyAddonInit(const SwoftyApi*);

namespace {
constexpr uint32_t player_id = 12;
constexpr uint32_t ai_id = 5;
constexpr int gear = 3;
uint64_t sequence = 1;
uint32_t session_generation = 1;
unsigned session_reads = 0, car_reads = 0, player_rows = 0;
bool include_ai = true, ai_driving = false, coherent = true, learning = true;
bool observe = true, strategy_enabled = true, mfd_present = true, ai_present = false;
uint32_t mfd_index = 1;
int lap_number = 0, percent = 0, raw_mode = 1;
float track_length_m = 5000;
std::optional<float> player_store;
float player_brake = 0;
uint8_t player_pit = 0;
uint8_t session_type = 15, safety_car = 0, red_flag = 0, yellow_sectors = 0;
std::optional<uint8_t> ai_phase;
float ai_store = 2e6f;
bool trace_enabled = false;
int trace_vehicle = -1;
unsigned trace_rows = 0;
std::string last_trace;
std::string last_player_row, last_energy_row, last_map_row;
SwoftyFrameFn tick = nullptr;
std::map<std::string, SwoftyEventFn> event_callbacks;
void (*load_addon)() = nullptr;

struct DriveCells {
    std::array<float, 4> mode{-0.25f, 0.5f, 1.0f, 0.75f};
};
DriveCells player_cells, ai_cells;
struct LayerToken { float* cell; float stock; };
std::map<uint32_t,LayerToken> tokens;
uint32_t next_token = 1;

DriveCells* cells(uint32_t id) {
    if(id == player_id) return &player_cells;
    if(id == ai_id && ai_present) return &ai_cells;
    return nullptr;
}

float& deployment_cell(DriveCells& drive, uint32_t field) {
    const auto offset = field - SWOFTY_CAR_ERS_GEAR_BASE;
    assert(offset % 8 == gear - 1 && (offset / 8 == 1 || offset / 8 == 3));
    return drive.mode.at(offset / 8);
}

SwoftyCarOps fake_ops() {
    SwoftyCarOps ops{};
    ops.version = 5;
    ops.available = [] { return 1; };
    ops.car = [](uint32_t id, void** handle, uint32_t* driving_ai) -> int {
        auto* drive = cells(id);
        if(!drive) return SWOFTY_ASSET_UNAVAILABLE;
        if(handle) *handle = drive;
        if(driving_ai) *driving_ai = id == ai_id || ai_driving;
        return SWOFTY_ASSET_OK;
    };
    ops.get = [](uint32_t id, const void* handle, uint32_t field, float* out) -> int {
        auto* drive = cells(id);
        assert(drive && drive == handle);
        *out = deployment_cell(*drive, field);
        return SWOFTY_ASSET_OK;
    };
    ops.field = [](const char* name, uint32_t* field) -> int {
        int mode = 0;
        if(std::strcmp(name, "ers.medium.gear_3") == 0) mode = 1;
        else if(std::strcmp(name, "ers.hotlap.gear_3") == 0) mode = 3;
        else return SWOFTY_ASSET_INVALID;
        *field = SWOFTY_CAR_ERS_GEAR_BASE + mode * 8 + gear - 1;
        return SWOFTY_ASSET_OK;
    };
    ops.layer = [](const char*, uint32_t id, uint32_t field, uint32_t op, float scale,
                   int32_t, uint32_t* token) -> int {
        assert(op == SWOFTY_CAR_OP_SCALE && scale >= 0 && scale < 1);
        auto& cell = deployment_cell(*cells(id), field);
        assert(cell > 0);
        *token = next_token++;
        tokens.emplace(*token, LayerToken{&cell, cell});
        cell *= scale;
        return SWOFTY_ASSET_OK;
    };
    ops.unlayer = [](uint32_t token) -> int {
        const auto saved = tokens.at(token);
        *saved.cell = saved.stock;
        tokens.erase(token);
        return SWOFTY_ASSET_OK;
    };
    return ops;
}

int read_session(SwoftyLiveSession* out) {
    ++session_reads;
    out->have = SWOFTY_LIVE_SHAVE_TYPE | SWOFTY_LIVE_SHAVE_CARS | SWOFTY_LIVE_SHAVE_TRACK_LENGTH |
        SWOFTY_LIVE_SHAVE_TRACK_NAME | SWOFTY_LIVE_SHAVE_SAFETY_CAR | SWOFTY_LIVE_SHAVE_RED_FLAG |
        SWOFTY_LIVE_SHAVE_YELLOW | SWOFTY_LIVE_SHAVE_HUD | SWOFTY_LIVE_SHAVE_PLAYER;
    out->generation = session_generation;
    out->type = session_type;
    out->hud_visible = 1;
    out->safety_car = safety_car;
    out->red_flag = red_flag;
    out->yellow_sectors = yellow_sectors;
    out->track_length_m = track_length_m;
    out->player = player_id;
    return SWOFTY_ASSET_OK;
}

int read_car(uint32_t id, SwoftyLiveCar* out) {
    ++car_reads;
    if(!cells(id)) return SWOFTY_ASSET_UNAVAILABLE;
    const bool player = id == player_id;
    out->vehicle = id;
    out->participant = id + 20;
    out->have = SWOFTY_LIVE_HAVE_IDENT | SWOFTY_LIVE_HAVE_SPEED | SWOFTY_LIVE_HAVE_PEDALS |
        SWOFTY_LIVE_HAVE_ERS_STORE | SWOFTY_LIVE_HAVE_ERS_POWER | SWOFTY_LIVE_HAVE_ERS_MODE | SWOFTY_LIVE_HAVE_STEER |
        SWOFTY_LIVE_HAVE_PROGRESS | SWOFTY_LIVE_HAVE_CLASS | SWOFTY_LIVE_HAVE_PIT | SWOFTY_LIVE_HAVE_GEAR;
    if(!player && ai_phase)out->have |= SWOFTY_LIVE_HAVE_DRIVER_STATUS;
    out->flags = SWOFTY_LIVE_CAR_RACER | (player ? SWOFTY_LIVE_CAR_PLAYER : 0) |
        ((!player || ai_driving) ? SWOFTY_LIVE_CAR_AI_DRIVING : 0);
    out->throttle = 1.f;
    out->brake = player ? player_brake : 0;
    out->steer = percent>=60 ? 0.f : 0.5f;
    out->ers_class = 1;
    out->lap = lap_number;
    out->lap_m = (track_length_m/100.f)*percent;
    out->ers_store = player ? player_store.value_or(3000000.f-100000.f*lap_number-1000.f*percent) : ai_store;
    out->ers_mode = player ? raw_mode : 3;
    out->gear = gear;
    out->pit_state = player ? player_pit : 0;
    out->result_status = 2;
    out->speed = 40;
    out->ers_max_deploy = 350000;
    out->ers_capacity = 4000000;
    return SWOFTY_ASSET_OK;
}

int read_car_detail(uint32_t id, SwoftyLiveCarDetail* out) {
    assert(id == ai_id);
    if(!ai_phase) return SWOFTY_ASSET_UNAVAILABLE;
    out->have = SWOFTY_LIVE_HAVE_DRIVER_STATUS;
    out->vehicle = id;
    out->driver_status = *ai_phase;
    return SWOFTY_ASSET_OK;
}

void capture_log(const char* format, ...) {
    char line[2048];
    va_list args;
    va_start(args,format);
    std::vsnprintf(line,sizeof line,format,args);
    va_end(args);
    if(std::strstr(line,"[adaptive-ers-trace]")){
        ++trace_rows;
        last_trace=line;
    }
    unsigned id = 0;
    if(std::sscanf(line,"[adaptive-ers] car=%u ",&id) == 1 && id == player_id){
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

void fire(const char* name) {
    event_callbacks.at(name)(nullptr, nullptr);
}

void test_race_controls() {
    const auto stock = player_cells.mode;
    const auto assert_stock = [&] {
        assert(player_cells.mode == stock && tokens.empty());
    };
    const auto assert_charge = [&] {
        assert(player_cells.mode[1] == 0 && tokens.size() == 1);
        assert(player_cells.mode[0] == stock[0] && player_cells.mode[2] == stock[2] &&
               player_cells.mode[3] == stock[3]);
    };

    learning = false;
    player_store = 2e6f;
    lap_number = 0;
    percent = 62;
    mfd_index = 0;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    assert_charge();
    ++percent;
    mfd_index = 1;
    advance(1);
    assert(player_cells.mode[1] > 0 && player_cells.mode[1] < stock[1]);
    assert(tokens.size() == 1);
    ++percent;
    mfd_index = 2;
    advance(1);
    assert_stock();
    ++percent;
    mfd_index = 0;
    advance(1);
    assert_charge();

    raw_mode = 2;
    advance(1);
    assert_stock();
    raw_mode = 1;
    advance(1);
    assert_charge();

    player_brake = 0.3f;
    advance(1);
    assert_stock();
    player_brake = 0;
    advance(1);
    assert_charge();
    player_pit = 2;
    advance(1);
    assert_stock();
    player_pit = 0;
    advance(1);
    assert_charge();

    for(auto* flag : {&yellow_sectors, &red_flag, &safety_car}) {
        *flag = 1;
        advance(1);
        assert_stock();
        *flag = 0;
        advance(1);
        assert_charge();
    }
    mfd_present = false;
    advance(1);
    assert_stock();
    mfd_present = true;
    advance(1);
    assert_charge();
    strategy_enabled = false;
    advance(1);
    assert_stock();
    strategy_enabled = true;
    advance(1);
    assert_charge();
    observe = false;
    advance(1);
    assert_stock();
    observe = true;
    advance(1);
    assert_charge();

    fire(SWOFTY_EVENT_PAUSE);
    assert_stock();
    advance(1);
    assert_stock();
    fire(SWOFTY_EVENT_RESUME);
    advance(1);
    assert_charge();
    for(const auto* event : {SWOFTY_EVENT_SESSION_END, SWOFTY_EVENT_SESSION_UNLOAD}) {
        fire(event);
        assert_stock();
        advance(1);
        assert_stock();
        fire(SWOFTY_EVENT_SESSION_START);
        advance(1);
        assert_charge();
    }
    // A pause invalidates telemetry, then the core can end/unload the session
    // while the live table still exposes the old racing car.
    fire(SWOFTY_EVENT_PAUSE);
    fire(SWOFTY_EVENT_SESSION_END);
    fire(SWOFTY_EVENT_SESSION_UNLOAD);
    fire(SWOFTY_EVENT_RESUME);
    advance(2);
    assert_stock();
    ++session_generation;
    advance(1);
    assert_charge();

    // A session may end before the first coherent poll identifies it.
    fire(SWOFTY_EVENT_SESSION_START);
    fire(SWOFTY_EVENT_SESSION_END);
    advance(2);
    assert_stock();
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    assert_charge();
    fire(SWOFTY_EVENT_SESSION_END);
    assert_stock();
}

void test_ai_race_controls() {
    include_ai = ai_present = true;
    ai_store = 560000;
    mfd_index = 1;
    const auto player_stock = player_cells.mode[1];
    const auto ai_stock = ai_cells.mode[3];
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    const auto player_race = player_cells.mode[1];
    assert(player_race > 0 && player_race < player_stock);
    assert(ai_cells.mode[3] == 0 && tokens.size() == 2);

    ai_store = 800000;
    advance(1);
    assert(ai_cells.mode[3] == 0 && player_cells.mode[1] == player_race);
    ai_store = 1.4e6f;
    advance(1);
    const auto ai_race = ai_cells.mode[3];
    assert(ai_race > 0 && ai_race < ai_stock);
    mfd_index = 0;
    advance(1);
    assert(ai_cells.mode[3] == ai_race && player_cells.mode[1] == 0);
    fire(SWOFTY_EVENT_SESSION_END);
    assert(ai_cells.mode[3] == ai_stock && player_cells.mode[1] == player_stock && tokens.empty());
}

void test_qualifying_controls() {
    // Both cars are on the first session lap. The AI's driver phase comes from its
    // own live detail, independently of the player's MFD strategy.
    session_type = 5;
    include_ai = ai_present = true;
    lap_number = 0;
    percent = 65;
    raw_mode = 3;
    player_store = 1.6e6f;
    ai_store = 2e6f;
    const auto human_stock = player_cells.mode[3];
    const auto ai_stock = ai_cells.mode[3];
    mfd_index = 2;
    ai_phase = 3;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    assert(player_cells.mode[3] > 0 && player_cells.mode[3] < human_stock);
    assert(ai_cells.mode[3] == 0 && tokens.size() == 2);

    ai_phase = 1;
    ++percent;
    advance(1);
    assert(ai_cells.mode[3] == ai_stock && tokens.size() == 1);
    assert(player_cells.mode[3] < human_stock);
    mfd_index = 0;
    ai_phase = 2;
    advance(1);
    assert(player_cells.mode[3] == 0 && ai_cells.mode[3] == 0 && tokens.size() == 2);
    ai_phase.reset();
    advance(1);
    assert(player_cells.mode[3] == 0 && ai_cells.mode[3] == ai_stock && tokens.size() == 1);
    ai_phase = 3;
    mfd_present = false;
    advance(1);
    assert(player_cells.mode[3] == human_stock && ai_cells.mode[3] == 0 && tokens.size() == 1);
    include_ai = false;
    advance(1);
    assert(ai_cells.mode[3] == ai_stock && tokens.empty());
    fire(SWOFTY_EVENT_SESSION_END);
}

void test_trace() {
    assert(trace_rows==0);
    const auto has=[](const char* field){ return last_trace.find(field)!=std::string::npos; };
    include_ai=ai_present=true;
    learning=false;
    session_type=15;
    raw_mode=1;
    player_store=2e6f;
    mfd_present=true;
    mfd_index=0;
    strategy_enabled=false;
    trace_enabled=true;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(2);
    assert(trace_rows==2 && has("row=2 ") && has("car=12 participant=32 player=1"));
    assert(has("control=0") && has("budget=charge_target") && has("requested_scale=0.0000"));
    assert(has("layer=native applied_scale=1.00") && tokens.empty());
    tick(0.1,nullptr);
    assert(trace_rows==2); // Duplicate sequence.
    coherent=false;
    advance(1);
    coherent=true;
    assert(trace_rows==2);

    strategy_enabled=true;
    advance(1);
    assert(has("prior_scale=1.00 layer=active applied_scale=0.00"));
    raw_mode=2;
    advance(1);
    assert(has("raw_mode=2") && has("budget=none") && has("prior_scale=0.00 layer=native applied_scale=1.00"));

    trace_vehicle=ai_id;
    strategy_enabled=false;
    advance(1);
    assert(trace_rows==5 && has("car=5 participant=25 player=0 ai=1"));
    include_ai=false;
    advance(1);
    assert(trace_rows==5);
    trace_vehicle=-1;
    advance(6000);
    assert(trace_rows==6000 && has("row=6000 "));
    fire(SWOFTY_EVENT_SESSION_START);
    advance(2);
    assert(trace_rows==6000);
    trace_enabled=false;
    advance(1);
    trace_enabled=true;
    advance(1);
    assert(trace_rows==6001 && has("row=1 t_s=0.000"));
    fire(SWOFTY_EVENT_SESSION_END);
}

}

int main() {
    SwoftyLive live{};
    live.version = SWOFTY_LIVE_VERSION;
    live.available = [] { return 1; };
    live.seq = [](uint64_t* out) -> int { *out = sequence; if(!coherent) ++sequence; return SWOFTY_ASSET_OK; };
    live.session = read_session;
    live.car = read_car;
    live.car_detail = read_car_detail;
    swofty::live::detail::set_table(&live);

    SwoftyMfd mfd{};
    mfd.size = sizeof mfd;
    mfd.version = 1;
    mfd.value = [](const char* row, uint32_t* index) -> int {
        if(!mfd_present || std::strcmp(row, "ers_strategy") != 0) return SWOFTY_MFD_NO_ROW;
        *index = mfd_index;
        return SWOFTY_MFD_OK;
    };
    swofty::hud::mfd::detail::set_table(&mfd);
    SwoftyEvents events{};
    events.subscribe = [](const char* name, SwoftyEventFn fn, void*, uint32_t*) -> int {
        event_callbacks.emplace(name, fn);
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
        else if(std::strcmp(id,"apply_strategy")==0) out->toggle=strategy_enabled;
        else if(std::strcmp(id,"trace_enabled")==0) out->toggle=trace_enabled;
        else if(std::strcmp(id,"trace_vehicle")==0) out->slider=trace_vehicle;
        else if(std::strcmp(id,"observe")==0) out->toggle=observe;
        else return 0;
        return 1;
    };
    api.watch_setting = [](const char*, SwoftySettingFn, void*) { return 1; };
    assert(SwoftyAddonInit(&api) && load_addon);
    load_addon();
    assert(tick);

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

    fire(SWOFTY_EVENT_SESSION_END);
    fire(SWOFTY_EVENT_SESSION_START);
    auto before = session_reads;
    for(int i = 0; i < 240; ++i) {
        ++sequence;
        tick(1.0 / 24, nullptr);
    }
    assert(session_reads - before >= 99 && session_reads - before <= 100);

    // The normal observation settings and empty track profile still produce learned telemetry.
    fire(SWOFTY_EVENT_SESSION_END);
    fire(SWOFTY_EVENT_SESSION_START);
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
    assert(last_player_row.find("strategy=Race")!=std::string::npos);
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

    const auto ops = fake_ops();
    swofty::detail::set_car_ops_table(&ops);
    test_race_controls();
    test_ai_race_controls();
    test_qualifying_controls();
    test_trace();
    swofty::detail::set_car_ops_table(nullptr);
    swofty::hud::mfd::detail::set_table(nullptr);
}
