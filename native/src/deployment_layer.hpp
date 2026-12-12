#pragma once

#include <swofty_api.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace ers {
enum class LayerStatus {
    native,
    active,
    unavailable,
    identity_mismatch,
    no_positive_cell,
    apply_failed,
    cleanup_pending
};

inline const char* name(LayerStatus status) {
    switch (status) {
        case LayerStatus::native: return "native";
        case LayerStatus::active: return "active";
        case LayerStatus::unavailable: return "unavailable";
        case LayerStatus::identity_mismatch: return "identity_mismatch";
        case LayerStatus::no_positive_cell: return "no_positive_cell";
        case LayerStatus::apply_failed: return "apply_failed";
        case LayerStatus::cleanup_pending: return "cleanup_pending";
    }
    return "unknown";
}

// Call on the flow thread with the current live vehicle snapshot. The caller owns
// lifecycle cleanup on invalid samples, car rebuild, session transitions, and unload.
class DeploymentLayers {
    struct Lease {
        const SwoftyCarOps* ops{};
        const void* handle{};
        uint32_t participant{}, field{}, token{};
        uint8_t driver_flags{};
        float scale{1}, floor{}, original{};
        std::optional<float> written;
        bool removing{};
    };
    struct Slot {
        Lease lease{};
        LayerStatus status{LayerStatus::native};
    };
    static constexpr uint8_t driver_mask = SWOFTY_LIVE_CAR_PLAYER | SWOFTY_LIVE_CAR_AI_DRIVING;
    static constexpr char owner[] = "l0g4nn.adaptive-ers-2026/deployment";
    static constexpr std::array<const char*, 16> paths{
        "ers.medium.gear_1", "ers.medium.gear_2", "ers.medium.gear_3", "ers.medium.gear_4",
        "ers.medium.gear_5", "ers.medium.gear_6", "ers.medium.gear_7", "ers.medium.gear_8",
        "ers.hotlap.gear_1", "ers.hotlap.gear_2", "ers.hotlap.gear_3", "ers.hotlap.gear_4",
        "ers.hotlap.gear_5", "ers.hotlap.gear_6", "ers.hotlap.gear_7", "ers.hotlap.gear_8"
    };
    std::array<Slot, SWOFTY_LIVE_MAX_CARS> slots_{};
    const SwoftyCarOps* field_ops_{};
    std::array<uint32_t, paths.size()> fields_{};

    static bool available(const SwoftyCarOps* ops) {
        // Layer functions are v2. The tagged 1.10.93 core reports v5 and resolves
        // ERS fields through the same table, despite the SDK's v7 field heading.
        return ops && ops->version >= 2 && ops->available && ops->car && ops->get && ops->field &&
               ops->layer && ops->unlayer && ops->available() == 1;
    }

    uint32_t field(const SwoftyCarOps* ops, int mode, int gear) {
        if (field_ops_ != ops) {
            field_ops_ = ops;
            fields_.fill(0);
        }
        const size_t index = (mode == 3 ? 8 : 0) + gear - 1;
        auto& id = fields_[index];
        if (!id) {
            uint32_t resolved = 0;
            const uint32_t expected = SWOFTY_CAR_ERS_GEAR_BASE + mode * 8 + gear - 1;
            if (ops->field(paths[index], &resolved) == SWOFTY_ASSET_OK && resolved == expected)
                id = resolved;
        }
        return id;
    }

    static const void* current_handle(const SwoftyCarOps* ops, const SwoftyLiveCar& car) {
        void* handle = nullptr;
        uint32_t is_ai = 0;
        if (ops->car(car.vehicle, &handle, &is_ai) != SWOFTY_ASSET_OK ||
            is_ai != uint32_t((car.flags & SWOFTY_LIVE_CAR_AI_DRIVING) != 0))
            return nullptr;
        return handle;
    }

    static std::optional<float> read_cell(const SwoftyCarOps* ops, uint32_t vehicle,
                                          const void* handle, uint32_t field) {
        float value = 0;
        if (ops->get(vehicle, handle, field, &value) != SWOFTY_ASSET_OK || !std::isfinite(value) ||
            value < -1 || value > 2)
            return std::nullopt;
        return value;
    }

    static bool matches(float actual, float target) {
        if (target == 0) return actual == 0 && !std::signbit(actual);
        return std::abs(actual - target) <= std::numeric_limits<float>::epsilon() * 4 *
               std::max(std::abs(actual), std::abs(target));
    }

    static bool same_cell(float first, float second) {
        return first == second && std::signbit(first) == std::signbit(second);
    }

    LayerStatus fallback(uint32_t vehicle, LayerStatus status) {
        auto& slot = slots_[vehicle];
        if (clear(vehicle)) slot.status = status;
        return slot.status;
    }

public:
    DeploymentLayers() = default;
    DeploymentLayers(const DeploymentLayers&) = delete;
    DeploymentLayers& operator=(const DeploymentLayers&) = delete;

    LayerStatus status(uint32_t vehicle) const {
        return vehicle < slots_.size() ? slots_[vehicle].status : LayerStatus::identity_mismatch;
    }

    bool has_lease(uint32_t vehicle) const {
        return vehicle < slots_.size() && slots_[vehicle].lease.ops;
    }

    float applied_scale(uint32_t vehicle) const {
        const auto state = status(vehicle);
        if (state == LayerStatus::cleanup_pending) return std::numeric_limits<float>::quiet_NaN();
        return state == LayerStatus::active ? slots_[vehicle].lease.scale : 1.0f;
    }

    float applied_floor(uint32_t vehicle) const {
        return status(vehicle)==LayerStatus::active ? slots_[vehicle].lease.floor : 0.f;
    }

    // A verified active layer is the only source of paired before/after readings.
    float gear_fraction(uint32_t vehicle, bool original) const {
        if(status(vehicle)!=LayerStatus::active)return std::numeric_limits<float>::quiet_NaN();
        const auto& lease=slots_[vehicle].lease;
        return original ? lease.original : lease.written.value_or(std::numeric_limits<float>::quiet_NaN());
    }

    bool clear(uint32_t vehicle) {
        if (vehicle >= slots_.size()) return false;
        auto& slot = slots_[vehicle];
        auto& lease = slot.lease;
        if (lease.ops) {
            lease.removing = true;
            slot.status = LayerStatus::cleanup_pending;
            if (lease.token) {
                // The remover is token-scoped. Call it even if the old car is gone,
                // since the registered layer would otherwise follow the reused slot.
                const int result = lease.ops->unlayer(lease.token);
                if (result != SWOFTY_ASSET_OK && result != SWOFTY_ASSET_INVALID) return false;
                lease.token = 0;
            }
            if (lease.written) {
                void* handle = nullptr;
                // An unavailable table or a gap between builds does not prove
                // that the old cell was restored. Never scale over a pending write.
                if (lease.ops->car(vehicle, &handle, nullptr) != SWOFTY_ASSET_OK || !handle) return false;
                if (handle == lease.handle) {
                    const auto current = read_cell(lease.ops, vehicle, lease.handle, lease.field);
                    // Unlayer can defer restoration until the next core frame.
                    if (!current || same_cell(*current, *lease.written)) return false;
                }
            }
        }
        slot = {};
        return true;
    }

    bool clear() {
        bool restored = true;
        for (uint32_t i = 0; i < slots_.size(); ++i)
            if (!clear(i)) restored = false;
        return restored;
    }

    LayerStatus apply(const SwoftyCarOps* ops, const SwoftyLiveCar& car, float scale, float floor = 0, bool sustained_recovery = false) {
        const auto vehicle = car.vehicle;
        if (vehicle >= slots_.size()) return LayerStatus::identity_mismatch;
        constexpr uint64_t required = SWOFTY_LIVE_HAVE_IDENT | SWOFTY_LIVE_HAVE_GEAR | SWOFTY_LIVE_HAVE_ERS_MODE;
        const uint8_t driver = car.flags & driver_mask;
        const bool safety_car = (car.have & SWOFTY_LIVE_HAVE_GARAGE) && car.garage == SWOFTY_LIVE_GARAGE_SAFETY_CAR;
        if ((car.have & required) != required || !(car.flags & SWOFTY_LIVE_CAR_RACER) || !driver || driver == driver_mask ||
            safety_car || (car.ers_mode != 1 && car.ers_mode != 3) || car.gear < 1 || car.gear > 8 || (scale == 1 && floor == 0) ||
            !(floor >= 0 && floor <= scale) ||
            !std::isfinite(scale) || scale < 0 || scale > 1)
            return fallback(vehicle, LayerStatus::native);
        if (!available(ops)) return fallback(vehicle, LayerStatus::unavailable);

        const auto handle = current_handle(ops, car);
        if (!handle) return fallback(vehicle, LayerStatus::identity_mismatch);
        auto& slot = slots_[vehicle];
        auto& lease = slot.lease;
        if (lease.ops && (ops != lease.ops || handle != lease.handle || car.participant != lease.participant ||
                          driver != lease.driver_flags))
            return fallback(vehicle, LayerStatus::identity_mismatch);

        const uint32_t id = field(ops, car.ers_mode, car.gear);
        if (!id) return fallback(vehicle, LayerStatus::unavailable);
        // Avoid removing and re-registering a layer when a different pair of
        // requests resolves to the same value and operation on the same cell.
        const bool continuing = lease.ops && !lease.removing && lease.field==id && lease.floor>0;
        const bool same_command = (lease.scale==scale && lease.floor==floor) ||
            (continuing && floor>0 && lease.written &&
             std::max(lease.original*scale,floor)==*lease.written &&
             (lease.floor>lease.original*lease.scale)==(floor>lease.original*scale));
        if (lease.ops && !lease.removing && lease.field == id && same_command) {
            const auto current = read_cell(ops, vehicle, handle, id);
            if (current && lease.written && same_cell(*current, *lease.written)) {
                lease.scale=scale;
                lease.floor=floor;
                return slot.status;
            }
            // A reset may reapply a zero multiplier to a newly negative native
            // cell. Keep its negative-zero write visible to deferred cleanup.
            if (current && scale == 0 && *current == 0) lease.written = current;
            return fallback(vehicle, LayerStatus::apply_failed);
        }
        // Once a floor takes effect, recovery may stop. Keep permission only
        // while replacing that same live floor on the same identity and gear.
        if (!clear(vehicle)) return slot.status;

        const auto base = read_cell(ops, vehicle, handle, id);
        if (!base) return fallback(vehicle, LayerStatus::unavailable);
        if ((*base <= 0 && floor == 0) || (*base < 0 && !sustained_recovery && !continuing))
            return fallback(vehicle, LayerStatus::no_positive_cell);
        // SET can lift a weak or signed cell where multiplication cannot.
        // Retain the larger of the scaled cell and the energy-limited floor.
        const float target = std::max(*base * scale, floor);
        if (target == *base)
            return fallback(vehicle, LayerStatus::native);
        if (current_handle(ops, car) != handle)
            return fallback(vehicle, LayerStatus::identity_mismatch);

        uint32_t token = 0;
        const bool lift=floor>0 && floor>*base*scale;
        const int result = ops->layer(owner, vehicle, id, lift ? SWOFTY_CAR_OP_SET : SWOFTY_CAR_OP_SCALE,
                                      lift ? floor : scale, 0, &token);
        const auto actual = read_cell(ops, vehicle, handle, id);
        if (token) {
            // Retain the token even when the write failed or readback was lost.
            const auto written = !actual ? std::optional<float>{target} :
                                 *actual != *base ? actual : std::nullopt;
            lease = {ops, handle, car.participant, id, token, driver, scale, floor, *base, written, false};
        }
        if (result != SWOFTY_ASSET_OK || !token || !actual || *actual == *base || !matches(*actual, target) ||
            current_handle(ops, car) != handle)
            return fallback(vehicle, LayerStatus::apply_failed);

        slot.status = LayerStatus::active;
        return slot.status;
    }
};
}
