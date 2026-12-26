#pragma once
#include <swofty_api.h>
#include <cstdint>

namespace ers {
// The fixed-size order arrays keep their old bound even on the wide SDK.
#ifdef SWOFTY_LIVE_CARS
inline constexpr uint32_t vehicle_slots = SWOFTY_LIVE_CARS;
#else
inline constexpr uint32_t vehicle_slots = SWOFTY_LIVE_MAX_CARS;
#endif
static_assert(vehicle_slots <= 64);
constexpr uint64_t rebuild_bit(uint32_t id) {
    return id < vehicle_slots ? uint64_t{1} << id : 0;
}
}
