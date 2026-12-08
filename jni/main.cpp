#include <mod/amlmod.h>
#include <mod/logger.h>
#include <stdint.h>
#include <math.h>

MYMOD(net.johnjuan.dynamicpursuit, DynamicPursuit, 1.3, JohnJuan)

struct CVector { float x, y, z; };
struct CPool { uint8_t* objects; uint8_t* flags; int size; int firstFree; };

static void* g_lib = nullptr;
static CPool** pPedPool = nullptr;
static CPool** pVehPool = nullptr;
static uint32_t* pTimeMs = nullptr;

static void* (*FindPlayerWanted)(int) = nullptr;
static void  (*SetWantedLevel)(void*, int) = nullptr;
static bool  (*IsAlive)(void*) = nullptr;
static void* (*GetPad)(int) = nullptr;
static bool  (*GetWeapon)(void*, void*, bool) = nullptr;
static bool  (*LineOfSightClear)(const CVector&, const CVector&, bool, bool, bool, bool, bool, bool, bool) = nullptr;
static void  (*SetHelpMsg)(const char*, uint16_t*, bool, bool, bool, uint32_t) = nullptr;

enum PursuitState { PS_NONE = 0, PS_VISUAL = 1, PS_EVADING = 2 };
static PursuitState g_state = PS_NONE;
static CVector g_lastSeen = {0, 0, 0};
static CVector g_lastVel = {0, 0, 0};
static uint32_t g_lastSeenMs = 0;
static void* g_knownVeh = nullptr;
static bool g_disguised = false;
static float g_searchAngle = 0.0f;

static inline uint16_t ModelId(void* e) { return *(uint16_t*)((uint8_t*)e + 0x26); }
static inline int PedType(void* p) { return *(int*)((uint8_t*)p + 0x59C); }
static inline void* Veh(void* p) { return *(void**)((uint8_t*)p + 0x590); }
static inline void* Drv(void* v) { return *(void**)((uint8_t*)v + 0x464); }
static inline int WantedLvl(void* w) { return *(int*)((uint8_t*)w + 0x2C); }
static inline CVector Speed(void* e) { return *(CVector*)((uint8_t*)e + 0x44); }
static inline CVector Pos(void* e) {
    uint8_t* m = *(uint8_t**)((uint8_t*)e + 0x14);
    if(m) return *(CVector*)(m + 0x30);
    return *(CVector*)((uint8_t*)e + 0x04);
}
static inline float Dist2(const CVector& a, const CVector& b) {
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx*dx + dy*dy + dz*dz;
}
static inline bool IsHeliModel(uint16_t m) { return m == 497 || m == 488; }

static bool IsPoliceVeh(void* v) {
    uint16_t m = ModelId(v);
    if(m == 488 || m == 497 || m == 523 || m == 596 || m == 597 || m == 598 || m == 599 || m == 601 || m == 427 || m == 490) return true;
    void* d = Drv(v);
    return d && PedType(d) == 6;
}

static void OverrideHeliTarget(void* heli) {
    if(!heli || g_state != PS_EVADING) return;
    g_searchAngle += 0.015f;
    CVector* dst = (CVector*)((uint8_t*)heli + 0x3F0);
    dst->x = g_lastSeen.x + cosf(g_searchAngle) * 55.0f;
    dst->y = g_lastSeen.y + sinf(g_searchAngle) * 55.0f;
    dst->z = g_lastSeen.z + 32.0f;
}

DECL_HOOKv(HeliFlyAwayHook, void* heli) { HeliFlyAwayHook(heli); OverrideHeliTarget(heli); }
DECL_HOOKv(HeliAsPoliceHook, void* heli) { HeliAsPoliceHook(heli); OverrideHeliTarget(heli); }
DECL_HOOKv(HeliKeepViewHook, void* heli) { HeliKeepViewHook(heli); OverrideHeliTarget(heli); }
DECL_HOOKv(HeliFollowHook, void* heli) { HeliFollowHook(heli); OverrideHeliTarget(heli); }

static void RedirectPursuitVeh(void* v, int idx) {
    CVector* dst = (CVector*)((uint8_t*)v + 0x3F0);
    float spd = sqrtf(g_lastVel.x*g_lastVel.x + g_lastVel.y*g_lastVel.y);
    float lead = spd * 2.5f;
    if(lead > 35.0f) lead = 35.0f;
    float ang = g_searchAngle + (idx % 5) * 1.25f;
    float r = (idx % 2 == 0) ? 18.0f : 42.0f;
    dst->x = g_lastSeen.x + g_lastVel.x * lead + cosf(ang) * r;
    dst->y = g_lastSeen.y + g_lastVel.y * lead + sinf(ang) * r;
    dst->z = g_lastSeen.z;
}

DECL_HOOKv(AutoCtrlHook, void* v) {
    AutoCtrlHook(v);
    if(g_state == PS_EVADING && v && IsPoliceVeh(v) && !IsHeliModel(ModelId(v))) RedirectPursuitVeh(v, (int)(uintptr_t)v);
}

DECL_HOOKv(BikeCtrlHook, void* v) {
    BikeCtrlHook(v);
    if(g_state == PS_EVADING && v && IsPoliceVeh(v)) RedirectPursuitVeh(v, (int)(uintptr_t)v);
}

DECL_HOOKv(PlayerControlHook, void* player) {
    PlayerControlHook(player);
    if(!player || !pTimeMs || !FindPlayerWanted || !SetWantedLevel) return;

    void* wanted = FindPlayerWanted(0);
    int stars = wanted ? WantedLvl(wanted) : 0;
    uint32_t now = *pTimeMs;

    if(stars <= 0) {
        g_state = PS_NONE;
        g_knownVeh = nullptr;
        g_disguised = false;
        return;
    }

    CVector pPos = Pos(player);
    void* curVeh = Veh(player);
    void* pad = GetPad ? GetPad(0) : nullptr;
    bool firing = pad && GetWeapon && GetWeapon(pad, player, false);

    if(curVeh != g_knownVeh) {
        if(curVeh && g_state == PS_EVADING && !firing) {
            if(!g_disguised) {
                g_disguised = true;
                if(SetHelpMsg) SetHelpMsg("Vehicle unrecognized - lay low!", nullptr, true, false, false, 0);
            }
        } else if(curVeh && g_state == PS_VISUAL) {
            g_knownVeh = curVeh;
            g_disguised = false;
        }
    }
    if(firing && g_disguised) {
        g_disguised = false;
        g_knownVeh = curVeh;
        if(SetHelpMsg) SetHelpMsg("Gunfire broke your cover!", nullptr, true, false, false, 0);
    }

    bool hasLOS = false;
    CVector eyeTarget = pPos; eyeTarget.z += 0.55f;

    if(pPedPool && *pPedPool) {
        CPool* pp = *pPedPool;
        for(int i = 0; i < pp->size && !hasLOS; ++i) {
            if(pp->flags[i] & 0x80) continue;
            void* ped = pp->objects + i * 0x7CC;
            if(ped == player || PedType(ped) != 6 || !IsAlive(ped)) continue;
            void* pv = Veh(ped);
            CVector src = pv ? Pos(pv) : Pos(ped);
            src.z += (pv && IsHeliModel(ModelId(pv))) ? -2.5f : 0.55f;
            if(Dist2(src, eyeTarget) < 6400.0f && LineOfSightClear(src, eyeTarget, true, false, false, true, true, false, false)) {
                hasLOS = true;
            }
        }
    }

    if(!hasLOS && pVehPool && *pVehPool) {
        CPool* vp = *pVehPool;
        for(int i = 0; i < vp->size && !hasLOS; ++i) {
            if(vp->flags[i] & 0x80) continue;
            void* v = vp->objects + i * 0xA2C;
            if(!IsPoliceVeh(v)) continue;
            CVector src = Pos(v);
            src.z += IsHeliModel(ModelId(v)) ? -2.5f : 0.55f;
            if(Dist2(src, eyeTarget) < 8100.0f && LineOfSightClear(src, eyeTarget, true, false, false, true, true, false, false)) {
                hasLOS = true;
            }
        }
    }

    if(hasLOS || firing) {
        g_lastSeen = pPos;
        g_lastVel = curVeh ? Speed(curVeh) : Speed(player);
        g_lastSeenMs = now;
        if(curVeh) g_knownVeh = curVeh;
        if(g_disguised) {
            g_disguised = false;
            if(SetHelpMsg) SetHelpMsg("Vehicle spotted by police!", nullptr, true, false, false, 0);
        }
        if(g_state != PS_VISUAL) {
            g_state = PS_VISUAL;
            if(SetHelpMsg) SetHelpMsg("Wanted: Police have visual!", nullptr, true, false, false, 0);
        }
    } else {
        if(g_state == PS_VISUAL || g_state == PS_NONE) {
            g_state = PS_EVADING;
            if(g_lastSeenMs == 0) { g_lastSeen = pPos; g_lastSeenMs = now; }
            if(SetHelpMsg) SetHelpMsg("Police lost visual - evading...", nullptr, true, false, false, 0);
        }
        g_searchAngle += 0.02f;
        uint32_t clearDelay = (uint32_t)(12000 + stars * 4000);
        if(g_disguised) clearDelay /= 2;
        if(now - g_lastSeenMs >= clearDelay) {
            SetWantedLevel(wanted, 0);
            g_state = PS_NONE;
            g_disguised = false;
            g_knownVeh = nullptr;
            if(SetHelpMsg) SetHelpMsg("Pursuit evaded - wanted cleared!", nullptr, true, false, false, 0);
        }
    }
}

#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

extern "C" void OnModLoad() {
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(pPedPool, "_ZN6CPools11ms_pPedPoolE");
    SYM(pVehPool, "_ZN6CPools15ms_pVehiclePoolE");
    SYM(pTimeMs, "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(FindPlayerWanted, "_Z16FindPlayerWantedi");
    SYM(SetWantedLevel, "_ZN7CWanted14SetWantedLevelEi");
    SYM(IsAlive, "_ZNK4CPed7IsAliveEv");
    SYM(GetPad, "_ZN4CPad6GetPadEi");
    SYM(GetWeapon, "_ZN4CPad9GetWeaponEP4CPedb");
    SYM(LineOfSightClear, "_ZN6CWorld21GetIsLineOfSightClearERK7CVectorS2_bbbbbbb");
    SYM(SetHelpMsg, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");

    HOOKSYM(HeliFlyAwayHook, g_lib, "_ZN8CCarCtrl31SteerAIHeliFlyingAwayFromPlayerEP11CAutomobile");
    HOOKSYM(HeliAsPoliceHook, g_lib, "_ZN8CCarCtrl23SteerAIHeliAsPoliceHeliEP11CAutomobile");
    HOOKSYM(HeliKeepViewHook, g_lib, "_ZN8CCarCtrl29SteerAIHeliToKeepEntityInViewEP11CAutomobile");
    HOOKSYM(HeliFollowHook, g_lib, "_ZN8CCarCtrl25SteerAIHeliToFollowEntityEP11CAutomobile");
    HOOKSYM(AutoCtrlHook, g_lib, "_ZN11CAutomobile14ProcessControlEv");
    HOOKSYM(BikeCtrlHook, g_lib, "_ZN5CBike14ProcessControlEv");
    HOOKSYM(PlayerControlHook, g_lib, "_ZN10CPlayerPed14ProcessControlEv");
}
