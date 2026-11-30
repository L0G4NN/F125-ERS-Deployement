#pragma once
// Read-only capability diagnostic. No call to set, layer, unlayer or memory write.
#include <swofty_api.h>
#include <swofty/mixin.hpp>
#include <swofty/live.hpp>
#include <cmath>
namespace ers {
inline void probe_car_ops(const swofty::live::Car& c){
#if defined(_WIN32) && defined(SWOFTY_CAR_ERS_MAX_DEPLOY_POWER) && defined(SWOFTY_CAR_ERS_GEAR_BASE)
    auto module=GetModuleHandleW(L"swofty_core.dll");
    auto resolve=module?reinterpret_cast<SwoftyCoreCarOpsFn>(GetProcAddress(module,"SwoftyCoreCarOps")):nullptr;
    const auto* api=resolve?resolve():nullptr;
    if(!api||api->version<1||!api->available||!api->available()||!api->car||!api->get){
        swofty::log("[adaptive-ers-probe] car=%u car_ops unavailable",c.vehicle);return;
    }
    // Header documents ERS fields as v7 while the table macro may still say v5.
    // A lower version is deliberately reported as unverified, not probed with writes.
    if(api->version<7){
        swofty::log("[adaptive-ers-probe] car=%u car_ops_version=%u ERS capability unverified (needs documented v7)",c.vehicle,api->version);return;
    }
    void* handle=nullptr;uint32_t ai=0;
    if(api->car(c.vehicle,&handle,&ai)!=SWOFTY_ASSET_OK||!handle||ai!=uint32_t(swofty::live::ai_driving(c))){
        swofty::log("[adaptive-ers-probe] car=%u car_ops identity unavailable",c.vehicle);return;
    }
    float max_w=0,deploy_limit=0,harvest_limit=0;
    int max_result=api->get(c.vehicle,handle,SWOFTY_CAR_ERS_MAX_DEPLOY_POWER,&max_w);
    int dep_result=api->get(c.vehicle,handle,SWOFTY_CAR_ERS_DEPLOY_LIMIT,&deploy_limit);
    int har_result=api->get(c.vehicle,handle,SWOFTY_CAR_ERS_HARVEST_LIMIT,&harvest_limit);
    unsigned positive=0,negative=0,available=0;
    for(unsigned gear=0;gear<8;++gear){
        float fraction=0;
        if(api->get(c.vehicle,handle,SWOFTY_CAR_ERS_GEAR_BASE+8+gear,&fraction)==SWOFTY_ASSET_OK&&std::isfinite(fraction)){
            ++available;if(fraction>0)++positive;if(fraction<0)++negative;
        }
    }
    swofty::log("[adaptive-ers-probe] car=%u ai=%u version=%u max_rc=%d max_w=%.0f deploy_limit_rc=%d deploy_limit_j=%.0f harvest_limit_rc=%d harvest_limit_j=%.0f medium_gear_cells=%u positive=%u negative=%u writes=disabled",c.vehicle,ai,api->version,max_result,max_w,dep_result,deploy_limit,har_result,harvest_limit,available,positive,negative);
#else
    (void)c;
    swofty::log("[adaptive-ers-probe] ERS car-ops fields absent in SDK");
#endif
}
}
