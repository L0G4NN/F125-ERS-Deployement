#include <swofty/live.hpp>
#include <swofty/mfd.hpp>
#include <swofty/systems/cars.hpp>
#include <array>
#include <chrono>
#include <cmath>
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
bool chequered=false;
uint8_t player_result=2;
unsigned crossings=0,rollbacks=0;
int lap_number = 0, percent = 0, raw_mode = 1;
float track_length_m = 5000;
std::optional<float> player_store;
float speed_mps = 40, harvest_w = 0, ai_deploy = 0;
bool assist = true;
float player_brake = 0, player_deploy = 0;
bool second_human = false, wrong_count = false, wrong_player = false, detail_failure = false;
bool refuse_end_event = false;
uint8_t hidden_by = 0;
SwoftyLiveCarDetail player_detail{};
uint8_t player_pit = 0;
uint8_t session_type = 15, safety_car = 0, red_flag = 0, yellow_sectors = 0;
std::optional<uint8_t> ai_phase;
float ai_store = 2e6f;
int ai_position=0, pair_gap=-1, ai_native=3;
unsigned total_laps=0;
float ai_offset=0;
bool trace_enabled = false;
int trace_vehicle = -1;
unsigned trace_rows = 0, trace_starts = 0, trace_resets = 0;
std::string last_trace, last_overtake;
std::string last_player_row, last_energy_row, last_map_row;
SwoftyFrameFn tick = nullptr;
std::map<std::string, SwoftyEventFn> event_callbacks;
void (*load_addon)() = nullptr;

struct DriveCells {
    std::array<float, 4> mode{-0.25f, 0.5f, 1.0f, 0.75f};
};
DriveCells player_cells, ai_cells;
unsigned grid_size = 0, grid_sample = 0;
std::array<DriveCells,swofty::live::max_cars> grid_cells;
constexpr unsigned samples_per_lap = 900;
unsigned energy_rows = 0, weighted_maps = 0;
struct LayerToken { float* cell; float stock; };
std::map<uint32_t,LayerToken> tokens;
uint32_t next_token = 1;

DriveCells* cells(uint32_t id) {
    if(grid_size)return id<grid_size ? &grid_cells.at(id) : nullptr;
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
        if(driving_ai) *driving_ai = id != player_id || ai_driving;
        return SWOFTY_ASSET_OK;
    };
    ops.get = [](uint32_t id, const void* handle, uint32_t field, float* out) -> int {
        auto* drive = cells(id);
        assert(drive && drive == handle);
        if(field==SWOFTY_CAR_ERS_DEPLOY_LIMIT){*out=13000000;return SWOFTY_ASSET_OK;}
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
        assert((op == SWOFTY_CAR_OP_SCALE || op == SWOFTY_CAR_OP_SET) && scale >= 0 && scale <= 1);
        auto& cell = deployment_cell(*cells(id), field);
        assert(cell > 0 || op==SWOFTY_CAR_OP_SET);
        *token = next_token++;
        tokens.emplace(*token, LayerToken{&cell, cell});
        if(op==SWOFTY_CAR_OP_SET)cell=scale;else cell *= scale;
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
    out->chequered=chequered;
    out->generation = session_generation;
    out->cars = grid_size ? grid_size : 1 + unsigned(ai_present);
    out->racers = out->cars + unsigned(wrong_count);
    std::memcpy(out->track_name,"test",5);
    out->hud_hidden_by = hidden_by;
    out->type = session_type;
    if(total_laps){
        out->have |= SWOFTY_LIVE_SHAVE_TOTAL_LAPS;
        out->total_laps=total_laps;
    }
    out->hud_visible = 1;
    out->safety_car = safety_car;
    out->red_flag = red_flag;
    out->yellow_sectors = yellow_sectors;
    out->track_length_m = track_length_m;
    out->player = wrong_player ? ai_id : player_id;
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
    if(player)out->have |= player_detail.have | SWOFTY_LIVE_HAVE_ERS_LAP;
    if(!player && ai_phase)out->have |= SWOFTY_LIVE_HAVE_DRIVER_STATUS;
    out->flags = SWOFTY_LIVE_CAR_RACER | (player ? SWOFTY_LIVE_CAR_PLAYER : 0) |
        (((!player && !second_human) || ai_driving) ? SWOFTY_LIVE_CAR_AI_DRIVING : 0);
    out->throttle = 1.f;
    out->brake = player ? player_brake : 0;
    out->steer = percent>=60 ? 0.f : 0.5f;
    out->ers_class = 1;
    out->lap = lap_number;
    out->lap_m = (track_length_m/100.f)*percent;
    out->ers_store = player ? player_store.value_or(3000000.f-100000.f*lap_number-1000.f*percent) : ai_store;
    out->ers_mode = player ? raw_mode : ai_native;
    if(ai_position){
        out->position=player ? 3-ai_position : ai_position;
        if(!player)out->lap_m+=ai_offset;
        if(out->position==2 && pair_gap>=0){
            out->gap_ahead_ms=pair_gap;
            out->have |= SWOFTY_LIVE_HAVE_GAP_AHEAD;
        }
    }
    out->ers_deploy = player ? player_deploy : ai_deploy;
    out->ers_deployed_lap = 123456;
    out->ers_harvested_lap = 654321;
    out->ers_harvest_limit_lap = 4000000;
    out->gear = gear;
    out->pit_state = player ? player_pit : 0;
    out->result_status = player ? player_result : 2;
    out->speed = speed_mps;
    out->ers_harvest_k = harvest_w;
    out->ers_max_deploy = 350000;
    out->ers_capacity = 4000000;
    if(grid_size){
        const unsigned offset=grid_sample+17*id;
        const unsigned step=offset%samples_per_lap;
        out->lap=int(offset/samples_per_lap);
        out->lap_m=track_length_m*(float(step)/samples_per_lap);
        const unsigned section=step%150;
        const bool straight=section<100;
        out->steer=straight ? 0.f : 0.3f;
        out->brake=straight ? 0.f : 0.6f;
        out->throttle=straight ? 1.f : 0.f;
        out->ers_deploy=straight ? 180000.f : -20000.f;
        out->ers_store=2400000.f-9000.f*(straight ? section : 2*(150-section));
        out->speed=track_length_m/90.f;
    }
    return SWOFTY_ASSET_OK;
}

int read_car_detail(uint32_t id, SwoftyLiveCarDetail* out) {
    if(id == player_id){
        if(detail_failure)return SWOFTY_ASSET_UNAVAILABLE;
        *out=player_detail;
        out->vehicle=player_id;
        return SWOFTY_ASSET_OK;
    }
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
    if(std::strstr(line,"[adaptive-ers] trace started"))++trace_starts;
    if(std::strstr(line,"[adaptive-ers] trace reset"))++trace_resets;
    if(std::strstr(line,"[adaptive-ers-overtake]"))last_overtake=line;
    if(std::strstr(line,"[adaptive-ers-trace]")){
        assert(std::strlen(line)<sizeof(line)-1 && std::strstr(line," track="));
        ++trace_rows;
        last_trace=line;
    }
    if(std::strstr(line,"[adaptive-ers-crossing] car=12 "))++crossings;
    if(std::strstr(line,"[adaptive-ers-rollback] car=12 "))++rollbacks;
    unsigned id = 0;
    if(std::sscanf(line,"[adaptive-ers] car=%u ",&id) == 1 && id == player_id){
        ++player_rows;
        last_player_row=line;
    }
    if(std::strstr(line,"[adaptive-ers-map]"))last_map_row=line;
    if(std::strstr(line,"[adaptive-ers-energy]")){last_energy_row=line;++energy_rows;}
    if(std::strstr(line,"plan_source=weighted_lap"))++weighted_maps;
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

void test_assist(){
    fire(SWOFTY_EVENT_SESSION_START);
    ai_present=include_ai=true;
    percent=75;
    speed_mps=80;
    player_store=ai_store=3.6e6f;
    raw_mode=mfd_index=1;
    advance(2);
    assert(player_cells.mode[1]==1.f && ai_cells.mode[3]==1.f);
    // Only the AI car is still discharging close to its Race reserve.
    ai_store=760000; // 19%, within the decay allowance of the 15% race target.
    ai_deploy=300000;
    advance(1);
    assert(ai_cells.mode[3]==0 && player_cells.mode[1]==1.f);
    ai_deploy=0;
    ai_store=3.6e6f;
    raw_mode=2;
    advance(1);
    assert(player_cells.mode[1]==0.5f && player_cells.mode[2]==1.f);
    raw_mode=1;
    mfd_index=2;
    // First sample back from Overtake at 648 m on Spa lap 8.
    player_store=812800;
    player_deploy=356504;
    advance(1);
    assert(player_cells.mode[1]==0.f && player_cells.mode[2]==1.f);
    player_store=3.6e6f;
    player_deploy=0;
    advance(1);
    assert(player_cells.mode[1]==1.f);
    player_brake=0.4f;
    advance(1);
    assert(player_cells.mode[1]==0.5f);
    player_brake=0;
    assist=false;
    advance(1);
    assert(tokens.empty());
    fire(SWOFTY_EVENT_SESSION_END);
    ai_present=false;
    speed_mps=40;
    player_store.reset();
    ai_store=2e6f;
    assist=true;
    mfd_index=1;
    // Reproduce sustained full-throttle recovery, then native Overtake.
    player_cells.mode[1]=-0.18f;
    speed_mps=84;
    player_store=3.6e6f;
    harvest_w=62500;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(4);
    assert(player_cells.mode[1]==-0.18f && tokens.empty());
    advance(1);
    assert(player_cells.mode[1]==1.f);
    harvest_w=0;
    advance(2);
    assert(player_cells.mode[1]==1.f);
    raw_mode=2;
    advance(1);
    assert(tokens.empty() && player_cells.mode[1]==-0.18f);
    fire(SWOFTY_EVENT_SESSION_END);
    player_cells.mode[1]=0.5f;
    speed_mps=40;
    player_store.reset();
    raw_mode=1;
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
    player_store = 1.76e6f; // 44%, below the automatic Push threshold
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
    player_store = 2e6f; // Surplus prompts Push in Race.
    advance(1);
    assert_stock();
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

    chequered=true;
    advance(1);
    assert_charge(); // leader already finished, player still running
    player_result=3;
    advance(1);
    assert_stock();
    chequered=false;
    player_result=2;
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
    player_store = 1.6e6f; // Normal Race, keep the AI decision independent.
    include_ai = ai_present = true;
    ai_store = 160000;
    mfd_index = 1;
    const auto player_stock = player_cells.mode[1];
    const auto ai_stock = ai_cells.mode[3];
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    const auto player_race = player_cells.mode[1];
    assert(player_race > 0 && player_race < player_stock);
    assert(ai_cells.mode[3] == 0 && tokens.size() == 2);

    ai_store = 560000; // 14%, still charging.
    advance(1);
    assert(ai_cells.mode[3] == 0 && player_cells.mode[1] == player_race);
    ai_store = 800000;
    advance(1);
    assert(ai_cells.mode[3]>0 && player_cells.mode[1]==player_race);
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

void test_ai_tactics(){
    session_type=15;
    strategy_enabled=include_ai=ai_present=trace_enabled=assist=true;
    trace_vehicle=ai_id;
    learning=false;
    ai_native=1;
    speed_mps=75;
    ai_store=1.2e6f;
    lap_number=3;
    percent=70;
    mfd_index=1;
    raw_mode=1;
    player_store=1.2e6f;
    fire(SWOFTY_EVENT_SESSION_START);
    const auto expect=[](const char* intent){
        advance(1);
        assert(last_trace.find(std::string("ai_intent=")+intent+" ")!=std::string::npos);
    };
    expect("Race");
    const auto cruising=ai_cells.mode[1],human=player_cells.mode[1];
    assert(cruising>human && last_trace.find("finish_pct=15.0 ")!=std::string::npos);
    ai_position=2;
    ai_offset=-30;
    ++percent;
    pair_gap=700;
    expect("Attack");
    assert(ai_cells.mode[1]>cruising && player_cells.mode[1]>human);
    trace_vehicle=player_id;
    expect("Defend");
    assert(last_trace.find("tactical_target_pct=15.00")!=std::string::npos);
    assert(last_trace.find("mfd_index=1 ")!=std::string::npos);
    trace_vehicle=ai_id;
    expect("Attack");
    assert(last_trace.find("finish_pct=10.0 ")!=std::string::npos);
    ai_native=2;
    expect("Attack");
    assert(ai_cells.mode[1]==.5f && ai_cells.mode[2]==1.f);
    ai_native=1;
    ai_position=1;
    ai_offset=30;
    expect("Defend");
    assert(ai_cells.mode[1]>cruising);
    pair_gap=-1;
    expect("Defend"); // Brief missing gaps do not reset a battle.
    advance(8);
    expect("Race");
    pair_gap=600;
    player_pit=2;
    expect("Race");
    player_pit=0;
    pair_gap=1400;
    expect("PrepareDefend");
    pair_gap=600;
    expect("Defend");
    total_laps=5;
    expect("PenultimatePush");
    assert(last_trace.find("finish_pct=9.5 ")!=std::string::npos);
    total_laps=0;
    ai_offset=210; // A stale short gap with a large physical separation.
    expect("Race");
    total_laps=4;
    expect("FinalPush");
    assert(last_trace.find("finish_pct=5.0 ")!=std::string::npos);
    for(auto flag : {1,2}){
        safety_car=flag;
        yellow_sectors=1;
        expect("SafetyCharge");
        assert(ai_cells.mode[1]==0 && player_cells.mode[1]==0);
        assert(last_trace.find("tactical_target_pct=80.00")!=std::string::npos);
        ai_native=raw_mode=2;
        advance(1);
        assert(tokens.empty());
        ai_native=raw_mode=1;
        red_flag=1;
        advance(1);
        assert(tokens.empty());
        red_flag=yellow_sectors=safety_car=0;
        expect("FinalPush");
    }
    ai_store=160000;
    expect("Charge");
    assert(ai_cells.mode[1]==0);
    fire(SWOFTY_EVENT_SESSION_END);
    assert(tokens.empty());
    ai_position=0;total_laps=0;ai_offset=0;
    pair_gap=trace_vehicle=-1;
    trace_enabled=false;
    ai_native=3;
    ai_store=2e6f;
    speed_mps=40;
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

void test_eligibility() {
    include_ai=false;
    ai_present=true;
    session_type=15;
    lap_number=1;
    percent=62;
    raw_mode=1;
    player_store=2e6f;
    mfd_index=0;
    mfd_present=true;
    fire(SWOFTY_EVENT_SESSION_START);
    const auto active=[] { assert(tokens.size()==1 && player_cells.mode[1]==0); };
    const auto stock=[] { assert(tokens.empty() && player_cells.mode[1]==0.5f); };
    advance(1);
    active();
    for(bool* blocked : {&second_human, &wrong_count, &wrong_player}){
        *blocked=true;
        advance(1);
        stock();
        *blocked=false;
        advance(1);
        active();
    }
    player_detail.have=SWOFTY_LIVE_HAVE_FIA_FLAG | SWOFTY_LIVE_HAVE_PIT_TIMING |
                       SWOFTY_LIVE_HAVE_PIT_LIMITER | SWOFTY_LIVE_HAVE_IDENTITY;
    player_detail.fia_flag=3;
    advance(1);
    stock();
    player_detail.fia_flag=2;
    advance(1);
    active();
    for(auto* signal : {&player_detail.pit_lane_timer_active,&player_detail.pit_limiter,&hidden_by}){
        *signal=1;
        advance(1);
        stock();
        *signal=0;
        advance(1);
        active();
    }
    detail_failure=true;
    advance(1);
    stock();
    detail_failure=false;
    advance(1);
    active();
    const auto token=tokens.begin()->first;
    player_detail.have &= ~SWOFTY_LIVE_HAVE_IDENTITY;
    advance(1);
    active();
    assert(tokens.begin()->first==token); // Missing optional metadata alone is not a swap.
    player_detail.have |= SWOFTY_LIVE_HAVE_IDENTITY;
    ++player_detail.driver_id;
    advance(1);
    active();
    assert(tokens.begin()->first!=token);
    player_deploy=-50000;
    advance(1);
    stock();
    player_deploy=0;
    advance(1);
    active();

    strategy_enabled=false;
    tick(0.1,nullptr); // Same telemetry, changed controls.
    stock();
    strategy_enabled=true;
    tick(0.1,nullptr);
    stock();
    advance(1);
    active();
    fire(SWOFTY_EVENT_PAUSE);
    fire(SWOFTY_EVENT_RESUME);
    tick(0.1,nullptr); // The pre-pause sample cannot rearm a lease.
    stock();
    advance(1);
    active();
    tick(0.1,nullptr);
    tick(0.1,nullptr);
    tick(0.06,nullptr);
    stock();
    advance(1);
    active();
    fire(SWOFTY_EVENT_SESSION_END);
    player_detail={};
    ai_present=false;
}

void test_signed_power_and_line() {
    learning=true;
    include_ai=false;
    strategy_enabled=false;
    player_store.reset();
    fire(SWOFTY_EVENT_SESSION_START);
    last_energy_row.clear();
    const auto before=energy_rows;
    for(lap_number=0;lap_number<4;++lap_number){
        for(percent=0;percent<=100;++percent){
            player_deploy=percent==55 ? -50000.f : 0.f;
            player_brake=percent==55 ? 0.7f : 0.f;
            advance(1);
        }
    }
    percent=0;
    advance(1);
    assert(energy_rows-before==3);
    assert(last_energy_row.find("lap=3 raw_mode=1 count=3")!=std::string::npos);
    assert(tokens.empty());
    fire(SWOFTY_EVENT_SESSION_END);
    strategy_enabled=true;
}

void test_flying_start(){
    const auto old_length=track_length_m,old_speed=speed_mps;
    const auto old_percent=percent;
    const auto before=crossings,rewinds=rollbacks;
    session_type=8;
    track_length_m=1200;speed_mps=84;percent=99;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    percent=0;
    advance(1);
    assert(crossings==before+1 && rollbacks==rewinds);
    percent=2;
    advance(1);
    percent=1;
    advance(1);
    assert(rollbacks==rewinds+1);
    fire(SWOFTY_EVENT_PAUSE);
    fire(SWOFTY_EVENT_RESUME);
    percent=99;
    advance(1);
    assert(rollbacks==rewinds+2);
    fire(SWOFTY_EVENT_SESSION_END);
    track_length_m=old_length;speed_mps=old_speed;percent=old_percent;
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
    assert(has("track_m=") && has("driver_id=-1 track=test"));
    assert(has("energy_cells=0") && has("pacing_factor=1.0000") && has("response_samples=0"));
    assert(has("epoch=") && has("steer=") && has("coverage_pct=0.00"));
    assert(has("deploy_left_j=12876544 harvest_left_j=3345679"));
    assert(has("prior_floor=0.00 applied_floor=0.00 harvest_streak_s=0.00"));
    assert(has("step_s=0.100000") && has("mfd_index=0") && has("outcome=UNKNOWN"));
    assert(has("prior_nominal_w=nan") && has("hold=0") && has("pre_feedback_w=0.0"));
    assert(has("gate=stock") && has("deployed_lap_j=123456 harvested_lap_j=654321 harvest_limit_j=4000000"));
    tick(0.1,nullptr);
    assert(trace_rows==2); // Duplicate sequence.
    coherent=false;
    advance(1);
    coherent=true;
    assert(trace_rows==2);

    strategy_enabled=true;
    advance(1);
    assert(has("prior_scale=1.00 layer=active applied_scale=0.00 gate=eligible"));
    assert(has("planner_w=0 base_cell=0.5000 applied_cell=0.0000"));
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
    assert(trace_rows==6005 && has("row=6005 "));
    fire(SWOFTY_EVENT_SESSION_START);
    advance(2);
    assert(trace_rows==6007);
    trace_enabled=false;
    advance(1);
    trace_enabled=true;
    advance(1);
    assert(has("mfd_index=0") && has("outcome=UNKNOWN"));
    assert(trace_starts==2 && trace_resets==1);
    assert(trace_rows==6008 && has("row=1 t_s=0.000"));
    // Monza-like plateau. A zero command at the Race reserve must be
    // distinguishable from no delivery with a positive verified command.
    const auto saved_speed=speed_mps, saved_deploy=player_deploy, saved_harvest=harvest_w;
    const int saved_percent=percent;
    raw_mode=1;
    strategy_enabled=true;
    percent=70;
    speed_mps=325.f/3.6f;
    player_deploy=harvest_w=0;
    player_store=920000.f;
    mfd_index=1;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(2);
    assert(has("flow=NEUTRAL outcome=RESERVE_HOLD") && has("hold=1 mfd_index=1"));
    mfd_index=2;
    advance(1);
    assert(has("outcome=UNKNOWN") && has("mfd_index=2"));
    advance(6);
    assert(has("flow=NEUTRAL outcome=BLOCKED_DEPLOYMENT") && has("blocked_s=0.00"));
    fire(SWOFTY_EVENT_PAUSE);
    fire(SWOFTY_EVENT_RESUME);
    advance(1);
    assert(has("outcome=UNKNOWN"));
    speed_mps=saved_speed;
    player_deploy=saved_deploy;
    harvest_w=saved_harvest;
    percent=saved_percent;
    player_store=2e6f;
    strategy_enabled=false;
    raw_mode=2;
    mfd_index=0;
    fire(SWOFTY_EVENT_SESSION_END);
    trace_enabled=false;
}

#ifdef SWOFTY_CAR_FLAG_OVERTAKE_KNOWN
void test_overtake_trace(SwoftyApi& api){
    static uint32_t flags=SWOFTY_CAR_FLAG_OVERTAKE_KNOWN;
    SwoftyTelemetry telemetry{};
    telemetry.available=[](){return 1;};
    telemetry.session=[](SwoftySessionState* s)->int{
        s->udp_format=2026;
        s->packets_seen=1u<<16;
        s->session_type=session_type;
        s->track_length=uint32_t(std::lround(track_length_m));
        s->participant_count=2;
        return SWOFTY_ASSET_OK;
    };
    telemetry.participant=[](uint32_t id,SwoftyParticipant* p)->int{
        p->team=5; p->driver_id=250+id; p->race_number=id==1 ? 44 : 16;
        return SWOFTY_ASSET_OK;
    };
    telemetry.car=[](uint32_t id,SwoftyCarState* c)->int{
        c->flags=id==1 ? flags : 0;
        return SWOFTY_ASSET_OK;
    };
    api.telemetry=&telemetry;
    const auto original=player_detail;
    player_detail.have=SWOFTY_LIVE_HAVE_IDENTITY;
    player_detail.team_id=5;
    player_detail.driver_id=251;
    player_detail.race_number=0;
    trace_enabled=include_ai=ai_present=true;
    strategy_enabled=false;
    raw_mode=1;
    trace_vehicle=-1;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    assert(last_trace.find("ot=baseline ")!=std::string::npos);
    flags|=SWOFTY_CAR_FLAG_OVERTAKE_ACTIVE;
    advance(1);
    assert(last_trace.find("ot=changed ot_slot=1 ot_avail=0 ot_active=1")!=std::string::npos);
    assert(last_overtake.find("car=12 participant=32 driver_id=251 number=44")!=std::string::npos);
    assert(last_overtake.find("active_delta=1 ")!=std::string::npos);
    advance(3);
    assert(last_trace.find("ot=unconfirmed ot_slot=1 ot_avail=-1 ot_active=-1")!=std::string::npos);
    fire(SWOFTY_EVENT_SESSION_END);
    fire(SWOFTY_EVENT_SESSION_START);
    flags=SWOFTY_CAR_FLAG_OVERTAKE_KNOWN;
    advance(1);
    assert(last_trace.find("ot=baseline ")!=std::string::npos && tokens.empty());
    fire(SWOFTY_EVENT_SESSION_END);
    api.telemetry=nullptr;
    player_detail=original;
    trace_enabled=false;
}
#endif

// A deterministic load test of the registered callback, including learning,
// logging and the fake layer API. These counters do not model vehicle physics.
void test_grid(unsigned count,unsigned laps) {
    const auto before=energy_rows, first_token=next_token, maps=weighted_maps;
    const auto start=std::chrono::steady_clock::now();
    grid_size=count;
    raw_mode=1;
    mfd_index=1;
    std::array<bool,swofty::live::max_cars> adjusted{};
    learning=include_ai=true;
    fire(SWOFTY_EVENT_SESSION_START);
    for(grid_sample=0;grid_sample<laps*samples_per_lap;++grid_sample){
        strategy_enabled=grid_sample>=4*samples_per_lap+1;
        advance(1);
        assert(tokens.size()<=count);
        if(!strategy_enabled)assert(tokens.empty());
        for(unsigned i=0;i<count;++i){
            const auto& cell=grid_cells[i].mode;
            assert(cell[0]==-0.25f && cell[2]==1.f);
            const bool eligible=strategy_enabled && (grid_sample+17*i)%150<100;
            assert(cell[1]>=0 && cell[1]<=1 && cell[3]>=0 && cell[3]<=1);
            if(!eligible)assert(cell==DriveCells{}.mode);
            if(i==player_id)assert(cell[3]==0.75f);
            else assert(cell[1]==0.5f);
            if(cell[1]!=0.5f || cell[3]!=0.75f)adjusted[i]=true;
        }
    }
    fire(SWOFTY_EVENT_SESSION_END);
    assert(tokens.empty() && next_token>first_token && weighted_maps>maps);
    for(unsigned i=0;i<count;++i){
        assert(adjusted[i]);
        assert(grid_cells[i].mode==DriveCells{}.mode);
    }
    assert(energy_rows-before>=(laps-2)*count);
    const double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    std::printf("Mock grid %u cars x %u laps, %u car samples, %u learned laps, %u layer registrations, %.3f s\n",
        count,laps,count*laps*samples_per_lap,energy_rows-before,next_token-first_token,elapsed);
    grid_size=0;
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
        if(refuse_end_event && std::strcmp(name,SWOFTY_EVENT_SESSION_END)==0)return int(SWOFTY_ASSET_UNAVAILABLE);
        event_callbacks.emplace(name, fn);
        return int(SWOFTY_ASSET_OK);
    };
    events.on_frame = [](SwoftyFrameFn fn, void*, uint32_t*) -> int { tick = fn; return SWOFTY_ASSET_OK; };
    SwoftyApi api{};
    api.version = SWOFTY_API_VERSION;
    static std::map<std::string,std::string> saved;
    static unsigned restored=0;
    SwoftyStorage storage{};
    storage.write=[](const char* key,const void* data,size_t len)->int{
        saved[key]=std::string(static_cast<const char*>(data),len);
        return SWOFTY_ASSET_OK;
    };
    storage.read=[](const char* key,void* data,size_t cap,size_t* len)->int{
        auto it=saved.find(key);
        if(it==saved.end() || it->second.size()>cap)return SWOFTY_ASSET_UNAVAILABLE;
        *len=it->second.size();
        std::memcpy(data,it->second.data(),*len);
        ++restored;
        return SWOFTY_ASSET_OK;
    };
    api.storage=&storage;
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
        else if(std::strcmp(id,"straight_assist")==0) out->toggle=assist;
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
    fire(SWOFTY_EVENT_PAUSE);
    advance(5);
    fire(SWOFTY_EVENT_RESUME);
    advance(12);
    assert(last_player_row.find("learned_laps=")!=std::string::npos);
    coherent=false;
    advance(1);
    coherent=true;
    advance(12);
    assert(last_player_row.find("learned_laps=")!=std::string::npos);
    track_length_m+=20;
    percent=99;
    advance(12);
    assert(last_player_row.find("learned_laps=")==std::string::npos);

    const auto ops = fake_ops();
    swofty::detail::set_car_ops_table(&ops);
    test_assist();
    test_race_controls();
    test_ai_race_controls();
    test_qualifying_controls();
    test_eligibility();
    test_signed_power_and_line();
    test_flying_start();
    test_trace();
#ifdef SWOFTY_CAR_FLAG_OVERTAKE_KNOWN
    test_overtake_trace(api);
#endif
    test_ai_tactics();
    test_grid(22,70);
    test_grid(SWOFTY_LIVE_MAX_CARS,6);
    if constexpr(swofty::live::max_cars>32)test_grid(swofty::live::max_cars,6);

    assert(!saved.empty());
    const auto reads=restored;
    track_length_m-=20;
    fire(SWOFTY_EVENT_SESSION_START);
    advance(1);
    assert(restored==reads+1);
    fire(SWOFTY_EVENT_SESSION_END);

    // Simulate an unavailable lifecycle event on startup. Still observe,
    // but do not leave the core with a layer that cannot be cleaned up.
    refuse_end_event=true;
    load_addon();
    fire(SWOFTY_EVENT_SESSION_START);
    mfd_index=0;
    const auto previous_rows=player_rows;
    advance(15);
    assert(player_rows>previous_rows && tokens.empty());
    assert(last_player_row.find("gate=lifecycle")!=std::string::npos);
    swofty::detail::set_car_ops_table(nullptr);
    swofty::hud::mfd::detail::set_table(nullptr);
}
