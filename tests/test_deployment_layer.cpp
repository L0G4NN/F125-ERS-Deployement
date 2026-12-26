#include "deployment_layer.hpp"

#include <cassert>
#include <cstring>
#include <limits>
#include <map>
#include <vector>

namespace {
constexpr uint32_t gear_field(uint32_t mode, uint32_t gear) {
    return SWOFTY_CAR_ERS_GEAR_BASE + mode * 8 + gear - 1;
}

struct FakeCar {
    bool ai{};
    std::array<float, 32> cells{};
    float& cell(uint32_t mode, uint32_t gear) {
        return cells[gear_field(mode, gear) - SWOFTY_CAR_ERS_GEAR_BASE];
    }
};

struct FakeOps {
    struct Token {
        uint32_t index{};
        FakeCar* car{};
        uint32_t field{};
        float base{}, written{};
    };
    static inline FakeOps* instance{};
    SwoftyCarOps table{};
    std::array<FakeCar*, ers::vehicle_slots> cars{};
    std::map<uint32_t, Token> tokens;
    std::vector<Token> pending;
    uint32_t next_token{1}, release_error{}, last_index{}, last_field{};
    int layers{}, removals{}, lookups{};
    bool ready{true}, fields_known{true}, wrong_id{}, reads{true}, deferred_apply{},
         deferred_release{}, failed_apply{}, wrong_readback{};

    FakeOps() {
        instance = this;
        table.version = 5;
        table.available = [] { return int(instance->ready); };
        table.car = [](uint32_t index, void** handle, uint32_t* ai) -> int {
            const auto car = instance->cars.at(index);
            if (!car) return SWOFTY_ASSET_LATE;
            if (handle) *handle = car;
            if (ai) *ai = car->ai;
            return SWOFTY_ASSET_OK;
        };
        table.get = [](uint32_t index, const void* handle, uint32_t field, float* value) -> int {
            const auto car = instance->cars.at(index);
            assert(handle);
            if (car != handle) return SWOFTY_ASSET_LATE;
            if (!instance->reads) return SWOFTY_ASSET_UNAVAILABLE;
            *value = cell(car, field);
            return SWOFTY_ASSET_OK;
        };
        table.set = [](uint32_t, const void*, uint32_t, float) -> int {
            assert(false);
            return SWOFTY_ASSET_INVALID;
        };
        table.field = [](const char* path, uint32_t* field) -> int {
            ++instance->lookups;
            if (!instance->fields_known) return SWOFTY_ASSET_INVALID;
            const char* medium = "ers.medium.gear_";
            const char* hotlap = "ers.hotlap.gear_";
            const bool is_medium = std::strncmp(path, medium, std::strlen(medium)) == 0;
            assert(is_medium || std::strncmp(path, hotlap, std::strlen(hotlap)) == 0);
            const char gear = path[std::strlen(medium)];
            assert(gear >= '1' && gear <= '8');
            *field = instance->wrong_id ? SWOFTY_CAR_ERS_MAX_DEPLOY_POWER :
                                          gear_field(is_medium ? 1 : 3, gear - '0');
            return SWOFTY_ASSET_OK;
        };
        table.layer = [](const char* owner, uint32_t index, uint32_t field, uint32_t op, float value,
                         int32_t, uint32_t* token) -> int {
            auto& self = *instance;
            const auto car = self.cars.at(index);
            auto& fraction = cell(car, field);
            assert(car && owner && *owner && ((op == SWOFTY_CAR_OP_SCALE && fraction > 0) || (op == SWOFTY_CAR_OP_SET && value > 0 && value <= 1)));
            ++self.layers;
            self.last_index = index;
            self.last_field = field;
            *token = self.next_token++;
            const float base = fraction;
            if (!self.deferred_apply) fraction = self.wrong_readback ? base*0.91f : (op == SWOFTY_CAR_OP_SET ? value : base*value);
            self.tokens.emplace(*token, Token{index, car, field, base, fraction});
            return self.failed_apply ? SWOFTY_ASSET_UNAVAILABLE : SWOFTY_ASSET_OK;
        };
        table.unlayer = [](uint32_t id) -> int {
            auto& self = *instance;
            ++self.removals;
            if (self.release_error == id) return SWOFTY_ASSET_LATE;
            const auto it = self.tokens.find(id);
            if (it == self.tokens.end()) return SWOFTY_ASSET_INVALID;
            const auto saved = it->second;
            if (self.deferred_release) self.pending.push_back(saved);
            else self.restore(saved);
            self.tokens.erase(it);
            return SWOFTY_ASSET_OK;
        };
    }

    static float& cell(FakeCar* car, uint32_t field) {
        const auto index = field - SWOFTY_CAR_ERS_GEAR_BASE;
        assert(car && ((index >= 8 && index < 16) || (index >= 24 && index < 32)));
        return car->cells.at(index);
    }

    void restore(const Token& saved) {
        if (cars.at(saved.index) == saved.car && cell(saved.car, saved.field) == saved.written)
            cell(saved.car, saved.field) = saved.base;
    }

    void flush() {
        for (const auto& saved : pending) restore(saved);
        pending.clear();
    }
};

SwoftyLiveCar snapshot(uint32_t index, bool ai = false) {
    SwoftyLiveCar car{};
    car.have = SWOFTY_LIVE_HAVE_IDENT | SWOFTY_LIVE_HAVE_GEAR | SWOFTY_LIVE_HAVE_ERS_MODE;
    car.flags = SWOFTY_LIVE_CAR_RACER | (ai ? SWOFTY_LIVE_CAR_AI_DRIVING : SWOFTY_LIVE_CAR_PLAYER);
    car.vehicle = index;
    car.participant = index + 8;
    car.ers_mode = 1;
    car.gear = 3;
    return car;
}

void scoped_layers_and_stock_modes() {
    FakeOps api;
    FakeCar player, ai{true};
    api.cars.at(3) = &player;
    api.cars.at(5) = &ai;
    player.cell(0, 3) = -0.25f;
    player.cell(1, 3) = 0.5f;
    player.cell(1, 4) = 0.75f;
    player.cell(1, 5) = -0.5f;
    player.cell(2, 3) = 1.25f;
    player.cell(3, 3) = 0.75f;
    ai.cell(1, 3) = 0.5f;
    auto human = snapshot(3);
    auto computer = snapshot(5, true);
    ers::DeploymentLayers layers;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active);
    assert(layers.applied_scale(3) == 0.5f && layers.has_lease(3));
    assert(api.last_index == 3 && api.last_field == gear_field(1, 3));
    assert(player.cell(1, 3) == 0.25f && ai.cell(1, 3) == 0.5f);
    assert(player.cell(1, 4) == 0.75f && player.cell(1, 5) == -0.5f);
    assert(player.cell(0, 3) == -0.25f && player.cell(2, 3) == 1.25f && player.cell(3, 3) == 0.75f);
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active && api.layers == 1);
    assert(layers.apply(&api.table, computer, 0.75f) == ers::LayerStatus::active);
    assert(api.lookups == 1 && player.cell(1, 3) == 0.25f && ai.cell(1, 3) == 0.375f);
    human.gear = 4;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active);
    assert(player.cell(1, 3) == 0.5f && player.cell(1, 4) == 0.375f);
    human.gear = 5;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::no_positive_cell);
    assert(player.cell(1, 4) == 0.75f && player.cell(1, 5) == -0.5f);
    assert(!layers.has_lease(3) && layers.applied_scale(3) == 1);
    human.gear = 3;
    human.ers_mode = 3;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active);
    assert(api.last_field == gear_field(3, 3));
    assert(player.cell(3, 3) == 0.375f && player.cell(1, 3) == 0.5f);
    human.ers_mode = 2;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::native);
    assert(player.cell(3, 3) == 0.75f && player.cell(2, 3) == 1.25f);
    for (int mode : {0, -1, 4}) {
        human.ers_mode = mode;
        assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::native);
    }
    assert(ai.cell(1, 3) == 0.375f);
    assert(layers.clear() && api.tokens.empty() && ai.cell(1, 3) == 0.5f);
}

void unsupported_and_wrong_identity() {
    FakeOps api;
    FakeCar player;
    api.cars.at(0) = &player;
    auto human = snapshot(0);
    ers::DeploymentLayers layers;
    player.cell(1, 3) = 0.5f;
    assert(layers.apply(nullptr, human, 0.5f) == ers::LayerStatus::unavailable);
    api.table.version = 1;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::unavailable);
    api.table.version = 5;
    const auto remove_layer = api.table.unlayer;
    api.table.unlayer = nullptr;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::unavailable);
    api.table.unlayer = remove_layer;
    api.ready = false;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::unavailable);
    api.ready = true;
    api.fields_known = false;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::unavailable);
    api.fields_known = true;
    api.wrong_id = true;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::unavailable);
    api.wrong_id = false;
    api.reads = false;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::unavailable);
    api.reads = true;
    player.ai = true;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::identity_mismatch);
    player.ai = false;
    human.have &= ~SWOFTY_LIVE_HAVE_GEAR;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::native);
    human = snapshot(0);
    human.flags |= SWOFTY_LIVE_CAR_AI_DRIVING;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::native);
    human = snapshot(0);
    for (const int gear : {-1, 0, 9}) {
        human.gear = gear;
        assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::native);
    }
    human.gear = 3;
    assert(layers.apply(&api.table, human, std::numeric_limits<float>::infinity()) == ers::LayerStatus::native);
    assert(layers.apply(&api.table, human, -1) == ers::LayerStatus::native);
    assert(layers.apply(&api.table, human, 1.01f) == ers::LayerStatus::native);
    assert(api.layers == 0);
    player.cell(1, 3) = std::numeric_limits<float>::quiet_NaN();
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::unavailable);
    player.cell(1, 3) = 0;
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::no_positive_cell);
    player.cell(1, 3) = 0.5f;
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::active);
    assert(layers.applied_scale(0) == 0 && layers.has_lease(0) && player.cell(1, 3) == 0);
    assert(layers.apply(&api.table, human, 1.01f) == ers::LayerStatus::native);
    assert(player.cell(1, 3) == 0.5f && api.tokens.empty());
    player.ai = true;
    human = snapshot(0, true);
    human.flags &= ~SWOFTY_LIVE_CAR_RACER;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::native);
    human.flags |= SWOFTY_LIVE_CAR_RACER;
    human.have |= SWOFTY_LIVE_HAVE_GARAGE;
    human.garage = SWOFTY_LIVE_GARAGE_SAFETY_CAR;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::native);
    human = snapshot(0);
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::identity_mismatch);
    player.ai = false;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active);
    assert(layers.apply(&api.table, human, 1) == ers::LayerStatus::native);
    assert(player.cell(1, 3) == 0.5f && api.tokens.empty());
}

void removal_after_vehicle_change() {
    FakeOps api;
    FakeCar initial, replacement;
    initial.cell(1, 3) = 0.5f;
    replacement.cell(1, 3) = 0.25f;
    api.cars.at(0) = &initial;
    auto human = snapshot(0);
    ers::DeploymentLayers layers;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active);
    api.cars.at(0) = &replacement;
    ++human.participant;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::identity_mismatch);
    assert(api.tokens.empty() && replacement.cell(1, 3) == 0.25f);
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active);
    ++human.participant;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::identity_mismatch);
    assert(api.tokens.empty() && replacement.cell(1, 3) == 0.25f);
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::active);
    api.cars.at(0) = nullptr;
    assert(!layers.clear(0));
    assert(api.tokens.empty() && layers.status(0)==ers::LayerStatus::cleanup_pending);
    const auto removals=api.removals;
    api.cars.at(0)=&replacement;
    assert(layers.apply(&api.table,human,0.5f)==ers::LayerStatus::cleanup_pending);
    assert(api.tokens.empty() && api.removals==removals);
    replacement.cell(1,3)=0.25f;
    assert(layers.clear(0) && !layers.has_lease(0));
}

void partial_apply_and_cleanup() {
    FakeOps api;
    FakeCar player, other{true};
    api.cars.at(0) = &player;
    api.cars.at(1) = &other;
    player.cell(1, 3) = 0.5f;
    other.cell(1, 3) = 0.75f;
    auto human = snapshot(0);
    const auto computer = snapshot(1, true);
    ers::DeploymentLayers layers;
    api.deferred_apply = true;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::apply_failed);
    assert(api.tokens.empty() && !layers.has_lease(0) && player.cell(1, 3) == 0.5f);
    api.deferred_apply = false;
    api.wrong_readback = true;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::apply_failed);
    assert(api.tokens.empty() && player.cell(1, 3) == 0.5f);
    api.wrong_readback = false;
    api.failed_apply = true;
    api.release_error = api.next_token;
    assert(layers.apply(&api.table, human, 0.5f) == ers::LayerStatus::cleanup_pending);
    assert(layers.has_lease(0) && api.tokens.size() == 1 && player.cell(1, 3) == 0.25f);
    api.failed_apply = false;
    const auto cannot_replace = api.next_token;
    assert(layers.apply(&api.table, human, 0.75f) == ers::LayerStatus::cleanup_pending);
    assert(api.next_token == cannot_replace);
    assert(layers.apply(&api.table, computer, 0.5f) == ers::LayerStatus::active);
    assert(!layers.clear());
    assert(!layers.has_lease(1) && other.cell(1, 3) == 0.75f);
    api.release_error = 0;
    api.deferred_release = true;
    assert(!layers.clear(0));
    assert(api.tokens.empty() && layers.has_lease(0));
    const int removals = api.removals;
    assert(!layers.clear(0) && api.removals == removals);
    api.flush();
    assert(layers.clear(0) && !layers.has_lease(0) && player.cell(1, 3) == 0.5f);
}

void stale_token_and_game_reset() {
    FakeOps api;
    FakeCar player;
    api.cars.at(0) = &player;
    player.cell(1, 3) = 0.5f;
    player.cell(2, 3) = 1.0f;
    auto human = snapshot(0);
    ers::DeploymentLayers layers;
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::active);
    api.deferred_release = true;
    assert(api.table.unlayer(api.tokens.begin()->first) == SWOFTY_ASSET_OK);
    human.ers_mode = 2;
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::cleanup_pending);
    assert(layers.has_lease(0) && player.cell(1, 3) == 0 && player.cell(2, 3) == 1);
    const auto removals = api.removals;
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::cleanup_pending);
    assert(api.removals == removals);
    api.flush();
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::native);
    assert(!layers.has_lease(0) && player.cell(1, 3) == 0.5f && player.cell(2, 3) == 1);

    human.ers_mode = 1;
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::active);
    // The core reapplied the layer after an ERS rebuild with a new base.
    player.cell(1, 3) = -0.0f;
    api.tokens.begin()->second.base = -0.25f;
    api.tokens.begin()->second.written = -0.0f;
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::cleanup_pending);
    api.flush();
    assert(layers.apply(&api.table, human, 0) == ers::LayerStatus::no_positive_cell);
    assert(!layers.has_lease(0) && player.cell(1, 3) == -0.25f);
}
}

void floor_restoration(){
    FakeOps api;
    FakeCar car{true};
    api.cars.at(1)=&car;
    auto c=snapshot(1,true);
    ers::DeploymentLayers layers;
    auto& cell=car.cell(1,3);
    for(float original : {0.f,0.25f}){
        cell=original;
        assert(layers.apply(&api.table,c,1,0.75f)==ers::LayerStatus::active);
        assert(cell==0.75f && layers.applied_floor(1)==0.75f);
        int writes=api.layers;
        assert(layers.apply(&api.table,c,1,0.75f)==ers::LayerStatus::active && api.layers==writes);
        c.ers_mode=2;
        assert(layers.apply(&api.table,c,1,1)==ers::LayerStatus::native);
        assert(cell==original && api.tokens.empty());
        c.ers_mode=1;
    }
    for(float native : {0.25f,0.95f}){
        cell=native;
        assert(layers.apply(&api.table,c,0.5f,0.35f)==ers::LayerStatus::active);
        assert(cell==std::max(0.35f,native*0.5f));
        assert(layers.gear_fraction(1,true)==native && layers.gear_fraction(1,false)==cell);
        assert(layers.clear(1) && cell==native);
    }
    cell=0.2f;
    assert(layers.apply(&api.table,c,.8f,.5f)==ers::LayerStatus::active);
    const auto writes=api.layers;
    assert(layers.apply(&api.table,c,.7f,.5f)==ers::LayerStatus::active);
    assert(api.layers==writes && layers.applied_scale(1)==.7f && cell==.5f);
    assert(layers.clear(1) && cell==.2f);
    cell=0.95f;
    assert(layers.apply(&api.table,c,1,0.75f)==ers::LayerStatus::native && cell==0.95f);
    cell=-0.2f;
    assert(layers.apply(&api.table,c,1,1)==ers::LayerStatus::no_positive_cell && cell==-0.2f);
    assert(layers.apply(&api.table,c,1,0.75f,true)==ers::LayerStatus::active && cell==0.75f);
    assert(layers.apply(&api.table,c,1,0.75f)==ers::LayerStatus::active);
    assert(layers.apply(&api.table,c,1,0.60f)==ers::LayerStatus::active && cell==0.60f);
    car.cell(1,4)=-0.1f;
    c.gear=4;
    assert(layers.apply(&api.table,c,1,0.60f)==ers::LayerStatus::no_positive_cell);
    assert(cell==-0.2f && car.cell(1,4)==-0.1f && api.tokens.empty());
    c.gear=3;
    cell=0.25f;
    assert(layers.apply(&api.table,c,1,1.2f)==ers::LayerStatus::native);
    assert(layers.apply(&api.table,c,0.5f,1)==ers::LayerStatus::native);
    api.wrong_readback=true;
    assert(layers.apply(&api.table,c,1,1)==ers::LayerStatus::apply_failed);
    assert(api.tokens.empty() && cell==0.25f);
}

void highest_vehicle() {
    constexpr auto last=ers::vehicle_slots-1;
    static_assert(ers::rebuild_bit(last)==(uint64_t{1}<<last));
    static_assert(ers::rebuild_bit(last+1)==0 && ers::rebuild_bit(999)==0);
    FakeOps api;
    FakeCar driver{true};
    api.cars[last]=&driver;
    driver.cell(1,3)=.5f;
    ers::DeploymentLayers layers;
    assert(layers.apply(&api.table,snapshot(last,true),.5f)==ers::LayerStatus::active);
    assert(layers.has_lease(last) && !layers.has_lease(0) && driver.cell(1,3)==.25f);
    assert(layers.apply(&api.table,snapshot(last+1,true),.5f)==ers::LayerStatus::identity_mismatch);
    layers.clear();
    assert(api.tokens.empty() && driver.cell(1,3)==.5f);
}

int main() {
    highest_vehicle();
    floor_restoration();
    scoped_layers_and_stock_modes();
    unsupported_and_wrong_identity();
    removal_after_vehicle_change();
    partial_apply_and_cleanup();
    stale_token_and_game_reset();
}
