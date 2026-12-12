#pragma once
#include "game_api.h"
#include <math.h>
#include <string.h>

enum OpState { ST_IDLE = 0, ST_PURSUIT, ST_SUSPECT_LOST, ST_ACTIVE_SEARCH, ST_PATROL, ST_SPOTTED, ST_PURSUIT_RESUMED, ST_SEARCH_ENDED };

struct SearchCtx {
    OpState state = ST_IDLE;
    float lkp[3] = {0, 0, 0};
    uint32_t lostAtMs = 0, searchStartMs = 0, lastScanMs = 0, lastUnitMs = 0;
    int searchLevel = 0;
    bool footAnnounced = false, airAnnounced = false, newsSpawned = false;
};

struct UnitSlot { uintptr_t ptr = 0; uint32_t ms = 0; float angle = 0.0f, radius = 55.0f; };
inline SearchCtx g_ctx;
inline UnitSlot  g_units[32];
inline uint32_t  g_rng = 0x13579BDFu;

inline float RandRange(float lo, float hi) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return lo + (hi - lo) * ((float)(g_rng & 0xFFFFu) / 65535.0f);
}

inline UnitSlot* GetSlot(void* ptr) {
    uintptr_t k = (uintptr_t)ptr;
    for (auto& u : g_units) if (u.ptr == k) return &u;
    UnitSlot* best = &g_units[0];
    for (auto& u : g_units) { if (u.ptr == 0) { best = &u; break; } if (u.ms < best->ms) best = &u; }
    best->ptr = k; best->ms = 0; best->angle = RandRange(0.0f, 6.283f); best->radius = RandRange(45.0f, 80.0f);
    return best;
}

inline void DispatchSearchUnits(uint32_t now, int level, bool& footMsgOut) {
    static constexpr int kCars[7] = { 0, 1, 2, 3, 4, 5, 6 };
    static constexpr int kFoot[7] = { 0, 2, 3, 4, 5, 6, 8 };
    float rad = 55.0f + level * 14.0f;

    if (uint8_t* vp = GameAPI::pVehPool ? *GameAPI::pVehPool : nullptr; vp && GameAPI::GetCarToGoToCoors && GameAPI::pThePaths) {
        uint8_t* objs = *(uint8_t**)(vp + 0), *flags = *(uint8_t**)(vp + 4);
        int sz = *(int*)(vp + 8); if (sz > 110) sz = 110;
        for (int i = 0, sent = 0; i < sz && sent < kCars[level]; ++i) {
            if (flags[i] & 0x80) continue;
            uint8_t* v = objs + (size_t)i * VEH_STRIDE;
            void* drv = *(void**)(v + OFF_VEH_DRIVER);
            if (!drv || *(int*)((uint8_t*)drv + OFF_PED_TYPE) != PEDTYPE_COP || !GameAPI::IsAlive(drv)) continue;
            float vpPos[3]; GetEntityPos(v, vpPos);
            if (DistSq3D(vpPos, g_ctx.lkp) > 130.0f * 130.0f) continue;
            UnitSlot* sl = GetSlot(v);
            if (now - sl->ms < 4500) continue;
            float a = RandRange(0, 6.283f), d = RandRange(25.0f, rad);
            uint32_t node = GameAPI::FindNodeClosestToCoors(GameAPI::pThePaths, g_ctx.lkp[0] + cosf(a)*d, g_ctx.lkp[1] + sinf(a)*d, g_ctx.lkp[2], 0, 65.0f, false, false, false, false, false);
            float road[3]; bool ok = false;
            if (node && node != 0xFFFFFFFFu) GameAPI::FindNodeCoorsForScript(road, GameAPI::pThePaths, node, &ok);
            if (ok) {
                if (GameAPI::JoinCarWithRoadGoto) GameAPI::JoinCarWithRoadGoto(v, road, false, false);
                GameAPI::GetCarToGoToCoors(v, road, 0, false);
                sl->ms = now; ++sent;
            }
        }
    }

    if (uint8_t* pp = GameAPI::pPedPool ? *GameAPI::pPedPool : nullptr; pp && GameAPI::TaskNew && GameAPI::GoToCtor && GameAPI::AddTaskPrimary) {
        uint8_t* objs = *(uint8_t**)(pp + 0), *flags = *(uint8_t**)(pp + 4);
        int sz = *(int*)(pp + 8); if (sz > 140) sz = 140;
        int sent = 0;
        for (int i = 0; i < sz && sent < kFoot[level]; ++i) {
            if (flags[i] & 0x80) continue;
            uint8_t* p = objs + (size_t)i * PED_STRIDE;
            if (*(int*)(p + OFF_PED_TYPE) != PEDTYPE_COP || *(void**)(p + OFF_PED_VEHICLE) || !GameAPI::IsAlive(p)) continue;
            float pPos[3]; GetEntityPos(p, pPos);
            if (DistSq3D(pPos, g_ctx.lkp) > 130.0f * 130.0f) continue;
            UnitSlot* sl = GetSlot(p);
            if (now - sl->ms < 4500) continue;
            float a = RandRange(0, 6.283f), d = RandRange(12.0f, rad * 0.75f);
            float pt[3] = { g_ctx.lkp[0] + cosf(a)*d, g_ctx.lkp[1] + sinf(a)*d, g_ctx.lkp[2] };
            void* intel = *(void**)(p + OFF_PED_INTEL);
            void* task = intel ? GameAPI::TaskNew(0x80) : nullptr;
            if (!task) continue;
            GameAPI::GoToCtor(task, (sent & 1) ? 6 : 4, pt, 2.5f, 2.5f, false, false);
            GameAPI::AddTaskPrimary(intel, task, false);
            sl->ms = now; ++sent;
        }
        if (sent > 0 && !g_ctx.footAnnounced) { g_ctx.footAnnounced = true; footMsgOut = true; }
    }
}

inline bool OrbitHeliSearch(void* heli, uint32_t now) {
    if (g_ctx.state != ST_SUSPECT_LOST && g_ctx.state != ST_ACTIVE_SEARCH && g_ctx.state != ST_PATROL) return false;
    if (!GameAPI::FlyAIHeliToTargetFixed) return false;
    UnitSlot* sl = GetSlot(heli);
    bool isNews = (GetEntityModel(heli) == MODEL_VCNMAV);
    if (now - sl->ms >= 250) { sl->angle += isNews ? 0.08f : 0.11f; if (sl->angle > 6.283f) sl->angle -= 6.283f; sl->ms = now; }
    GameAPI::FlyAIHeliToTargetFixed(heli, sl->angle + 1.57f, g_ctx.lkp[0] + cosf(sl->angle)*sl->radius, g_ctx.lkp[1] + sinf(sl->angle)*sl->radius, g_ctx.lkp[2] + (isNews ? 44.0f : 34.0f), false);
    return true;
}
