#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>
#include <math.h>

MYMODCFG(local.dynamicpursuit, DynamicPursuit, 1.0, user)

#define SCAN_MS          450
#define ORDER_CD_MS      2000
#define SIGHT_COP_DIST   75.0f
#define SIGHT_HELI_DIST  140.0f
#define DISGUISE_DIST    8.0f
#define GUNSHOT_DIST     90.0f
#define BASE_EVADE_MS    15000
#define EXTRA_EVADE_MS   7000
#define HELI_ORBIT_R     40.0f
#define PED_TYPE_COP     6

struct CVector { float x, y, z; };
typedef uint8_t (*Bool1_t)(void*);
typedef void*   (*GetPad_t)(int);
typedef uint8_t (*GetWep_t)(void*, void*, bool);
typedef uint8_t (*CarGun_t)(void*, bool, bool);
typedef void*   (*Wanted_t)(int);
typedef void    (*SetWanted_t)(void*, int);
typedef void    (*Help_t)(const char*, uint16_t*, bool, bool, bool, unsigned);
typedef uint8_t (*Los_t)(const CVector*, const CVector*, bool, bool, bool, bool, bool, bool, bool);
typedef void*   (*TaskNew_t)(unsigned);
typedef void*   (*DrivePt_t)(void*, void*, const CVector*, float, int, int, float, int);
typedef void*   (*GoToPt_t)(void*, int, const CVector*, float, float, bool, bool);
typedef void*   (*KillPed_t)(void*, void*, int, uint32_t, uint32_t, uint32_t, int);
typedef void    (*SetTask_t)(void*, void*, int, bool);
typedef void    (*HeliSteer_t)(void*);

static Bool1_t IsAlive; static GetPad_t GetPad;
static GetWep_t GetWeapon; static CarGun_t GetCarGunFired;
static Wanted_t FindWanted; static SetWanted_t SetWantedLevel, SetWantedNoDrop;
static Help_t SetHelp; static Los_t LineOfSightClear;
static TaskNew_t TaskNew; static DrivePt_t DrivePtC; static GoToPt_t GoToStandC;
static KillPed_t KillPedC; static SetTask_t SetTask; static HeliSteer_t HeliToCoors = nullptr;
static uint32_t *g_timeMs = nullptr, g_vtAuto = 0, g_vtBike = 0, g_vtHeli = 0;
static uint8_t **g_pedPool = nullptr, **g_vehPool = nullptr;

static void* g_lastPlayer = nullptr;
static uint8_t* g_knownVeh = nullptr;
static uint32_t g_lastScan = 0, g_evadeStart = 0, g_lastOrder = 0, g_lastMsg = 0;
static bool g_searching = false, g_disguised = false, g_hadSight = false;
static int g_lastStars = 0, g_patrolStep = 0;
static CVector g_lastSeen = {0, 0, 0};

static void Say(const char* txt) {
    uint16_t w[96]; int i = 0;
    for(; txt[i] && i < 95; ++i) w[i] = (uint16_t)(uint8_t)txt[i];
    w[i] = 0; SetHelp("DYNPUR", w, true, false, false, 3000);
}
static void GetPos(void* e, CVector* o) {
    uint8_t* m = *(uint8_t**)((uint8_t*)e + 0x14);
    const float* p = m ? (const float*)(m + 0x30) : (const float*)((uint8_t*)e + 4);
    o->x = p[0]; o->y = p[1]; o->z = p[2];
}
static inline void* Drv(uint8_t* v) { return *(void**)(v + 0x464); }
static inline uint8_t* Veh(void* p) { return *(uint8_t**)((uint8_t*)p + 0x590); }
static inline uint8_t* Intel(void* p) { return *(uint8_t**)((uint8_t*)p + 0x440); }
static inline int PedType(void* p) { return *(int*)((uint8_t*)p + 0x59C); }
static inline bool IsDriveVeh(uint8_t* v) { uint32_t vt = *(uint32_t*)v; return vt == g_vtAuto || vt == g_vtBike; }
static inline float Dist2(const CVector& a, const CVector& b) {
    float dx = a.x-b.x, dy = a.y-b.y, dz = a.z-b.z; return dx*dx + dy*dy + dz*dz;
}
static bool GivePrimary(void* p, void* t) {
    uint8_t* in = Intel(p); if(!in || !t) return false;
    SetTask(in + 4, t, 3, false); return true;
}
static bool HasSight(void* ent, const CVector& from, const CVector& to, float maxD, float zOff, bool checkCone) {
    float d2 = Dist2(from, to);
    if(maxD <= 0.0f || d2 > maxD*maxD) return false;
    if(checkCone && d2 > 144.0f) {
        uint8_t* m = *(uint8_t**)((uint8_t*)ent + 0x14);
        if(m) {
            const float* fwd = (const float*)(m + 0x10);
            float dx = to.x - from.x, dy = to.y - from.y;
            if((dx*fwd[0] + dy*fwd[1]) <= 0.2f * sqrtf(dx*dx + dy*dy)) return false;
        }
    }
    CVector a = {from.x, from.y, from.z + zOff}, b = {to.x, to.y, to.z + 0.55f};
    return LineOfSightClear(&a, &b, true, false, false, true, true, false, false) != 0;
}
static void OrbitSearchHeli(void* heli) {
    float ang = (float)(*g_timeMs) * 0.00075f;
    CVector* dst = (CVector*)((uint8_t*)heli + 0x3F0);
    dst->x = g_lastSeen.x + cosf(ang) * HELI_ORBIT_R;
    dst->y = g_lastSeen.y + sinf(ang) * HELI_ORBIT_R;
    dst->z = g_lastSeen.z + 32.0f;
    HeliToCoors(heli);
}

DECL_HOOKv(SteerHeliFlyAway, void* heli) {
    if(g_searching && HeliToCoors) { OrbitSearchHeli(heli); return; }
    SteerHeliFlyAway(heli);
}
DECL_HOOKv(SteerHeliAsPolice, void* heli) {
    if(g_searching && HeliToCoors) { OrbitSearchHeli(heli); return; }
    SteerHeliAsPolice(heli);
}

static void ClearPursuitState() {
    g_evadeStart = 0; g_searching = false; g_disguised = false;
    g_hadSight = false; g_knownVeh = nullptr; g_lastStars = 0;
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);
    uint32_t now = *g_timeMs;
    if(self != g_lastPlayer || now < g_lastScan) {
        g_lastPlayer = self; g_lastScan = now; ClearPursuitState(); return;
    }
    if(now - g_lastScan < SCAN_MS) return;
    g_lastScan = now;

    uint8_t* w = (uint8_t*)FindWanted(-1);
    int stars = w ? *(int*)(w + 0x2C) : 0;
    if(stars <= 0) {
        if(g_searching && g_lastStars > 0 && w) {
            SetWantedNoDrop(w, g_lastStars);
            stars = g_lastStars;
        } else { ClearPursuitState(); return; }
    } else g_lastStars = stars;

    CVector pPos; GetPos(self, &pPos);
    uint8_t* pVeh = Veh(self);
    void* refEnt = pVeh ? (void*)pVeh : self;
    uint8_t* pMat = *(uint8_t**)((uint8_t*)refEnt + 0x14);
    const float* pRgt = pMat ? (const float*)(pMat + 0x00) : nullptr;
    const float* pFwd = pMat ? (const float*)(pMat + 0x10) : nullptr;
    const float* pVel = (const float*)((uint8_t*)refEnt + 0x44);
    float spd = sqrtf(pVel[0]*pVel[0] + pVel[1]*pVel[1]);

    if(g_hadSight && pVeh && pVeh != g_knownVeh) {
        if(!g_disguised) {
            g_disguised = true;
            if(now - g_lastMsg > 2500) { Say("Veiculo desconhecido! Policia nao te reconhece."); g_lastMsg = now; }
        }
    } else if(!pVeh || pVeh == g_knownVeh) g_disguised = false;

    void* pad = GetPad(0);
    bool firing = pad && (GetWeapon(pad, self, false) || GetCarGunFired(pad, false, false));

    uint8_t *pp = g_pedPool ? *g_pedPool : nullptr, *vp = g_vehPool ? *g_vehPool : nullptr;
    bool spotted = false, copNearShot = false;
    float copRange = g_disguised ? DISGUISE_DIST : SIGHT_COP_DIST;
    float heliRange = g_disguised ? 0.0f : SIGHT_HELI_DIST;

    if(pp) {
        uint8_t *obj = *(uint8_t**)pp, *flg = *(uint8_t**)(pp + 4); int sz = *(int*)(pp + 8);
        if(obj && flg && sz > 0) {
            if(sz > 140) sz = 140;
            for(int i = 0; i < sz; ++i) {
                if(flg[i] & 0x80) continue;
                uint8_t* p = obj + (size_t)i * 0x7CC;
                if(p == self || !IsAlive(p) || PedType(p) != PED_TYPE_COP) continue;
                uint8_t* cv = Veh(p);
                void* sightEnt = cv ? (void*)cv : p;
                CVector cPos; GetPos(sightEnt, &cPos);
                if(firing && Dist2(cPos, pPos) <= GUNSHOT_DIST * GUNSHOT_DIST) copNearShot = true;
                if(HasSight(sightEnt, cPos, pPos, copRange, 0.55f, true)) { spotted = true; break; }
            }
        }
    }
    if(!spotted && vp && heliRange > 0.0f) {
        uint8_t *vObj = *(uint8_t**)vp, *vFlg = *(uint8_t**)(vp + 4); int vSz = *(int*)(vp + 8);
        if(vObj && vFlg && vSz > 0) {
            if(vSz > 110) vSz = 110;
            for(int i = 0; i < vSz; ++i) {
                if(vFlg[i] & 0x80) continue;
                uint8_t* v = vObj + (size_t)i * 0xA2C;
                if(*(uint32_t*)v != g_vtHeli) continue;
                CVector hPos; GetPos(v, &hPos);
                if(HasSight(v, hPos, pPos, heliRange, -2.5f, false)) { spotted = true; break; }
            }
        }
    }
    if(g_disguised && firing && copNearShot) {
        g_disguised = false; g_knownVeh = pVeh; spotted = true;
        if(now - g_lastMsg > 2500) { Say("Tiros! Policia identificou seu veiculo!"); g_lastMsg = now; }
    }

    if(spotted) {
        g_hadSight = true; g_knownVeh = pVeh; g_disguised = false;
        g_lastSeen = pPos; g_evadeStart = 0;
        if(g_searching) {
            g_searching = false;
            if(now - g_lastMsg > 3000) { Say("Policia avistou voce!"); g_lastMsg = now; }
        }
    } else {
        if(!g_evadeStart) {
            g_evadeStart = now;
            if(g_lastSeen.x == 0 && g_lastSeen.y == 0) g_lastSeen = pPos;
            g_searching = true;
            if(!g_disguised && now - g_lastMsg > 3000) { Say("Fora de vista! Policia procurando na area..."); g_lastMsg = now; }
        }
        uint32_t evadeLimit = (uint32_t)(BASE_EVADE_MS + stars * EXTRA_EVADE_MS);
        if(now - g_evadeStart >= evadeLimit) {
            SetWantedLevel(w, 0); ClearPursuitState();
            Say("Voce despistou a policia!"); return;
        }
    }

    if(now - g_lastOrder < ORDER_CD_MS || !pp) return;
    g_lastOrder = now; ++g_patrolStep;

    float pursuitSpd = 28.0f + stars * 3.8f;
    float lead = 12.0f + (spd > 0.6f ? 14.0f : spd * 20.0f);
    int unit = 0;

    uint8_t *obj = *(uint8_t**)pp, *flg = *(uint8_t**)(pp + 4); int sz = *(int*)(pp + 8);
    if(!obj || !flg || sz <= 0) return; if(sz > 140) sz = 140;

    for(int i = 0; i < sz; ++i) {
        if(flg[i] & 0x80) continue;
        uint8_t* p = obj + (size_t)i * 0x7CC;
        if(p == self || !IsAlive(p) || PedType(p) != PED_TYPE_COP) continue;

        uint8_t* cv = Veh(p);
        int role = unit++ & 3;
        CVector dst = g_searching ? g_lastSeen : pPos;

        if(cv && Drv(cv) == p && IsDriveVeh(cv)) {
            if(spotted) {
                if(role == 0 && pFwd)      { dst.x += pFwd[0]*lead; dst.y += pFwd[1]*lead; }
                else if(role == 1 && pRgt) { dst.x += pRgt[0]*10.0f; dst.y += pRgt[1]*10.0f; }
                else if(role == 2 && pRgt) { dst.x -= pRgt[0]*10.0f; dst.y -= pRgt[1]*10.0f; }
            } else {
                float ang = (role * 1.57f) + (g_patrolStep * 0.45f);
                float rad = (stars >= 3) ? 38.0f : 26.0f;
                dst.x += cosf(ang) * rad; dst.y += sinf(ang) * rad;
            }
            void* t = TaskNew(0x90);
            if(t) { DrivePtC(t, cv, &dst, g_searching ? 24.0f : pursuitSpd, 0, 0, spotted ? 4.0f : 8.0f, 2); GivePrimary(p, t); }
        } else if(!cv) {
            if(spotted) {
                void* t = TaskNew(0x90);
                if(t) { KillPedC(t, self, -1, 0, 0, 0, 1); GivePrimary(p, t); }
            } else {
                float ang = (role * 1.57f) + (g_patrolStep * 0.35f);
                dst.x += cosf(ang) * 14.0f; dst.y += sinf(ang) * 14.0f;
                void* t = TaskNew(0x80);
                if(t) { GoToStandC(t, 4, &dst, 1.5f, 2.0f, false, false); GivePrimary(p, t); }
            }
        }
    }
}

#define SYM(v, t, n) if(!(v = (t)aml->GetSym(h, n))) return
extern "C" void OnModLoad()
{
    void* h = aml->GetLibHandle("libGTASA.so"); if(!h) return;
    SYM(IsAlive, Bool1_t, "_ZNK4CPed7IsAliveEv");
    SYM(GetPad, GetPad_t, "_ZN4CPad6GetPadEi");
    SYM(GetWeapon, GetWep_t, "_ZN4CPad9GetWeaponEP4CPedb");
    SYM(GetCarGunFired, CarGun_t, "_ZN4CPad14GetCarGunFiredEbb");
    SYM(FindWanted, Wanted_t, "_Z16FindPlayerWantedi");
    SYM(SetWantedLevel, SetWanted_t, "_ZN7CWanted14SetWantedLevelEi");
    SYM(SetWantedNoDrop, SetWanted_t, "_ZN7CWanted20SetWantedLevelNoDropEi");
    SYM(SetHelp, Help_t, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    SYM(LineOfSightClear, Los_t, "_ZN6CWorld21GetIsLineOfSightClearERK7CVectorS2_bbbbbbb");
    SYM(g_timeMs, uint32_t*, "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool, uint8_t**, "_ZN6CPools11ms_pPedPoolE");
    SYM(g_vehPool, uint8_t**, "_ZN6CPools15ms_pVehiclePoolE");
    uint32_t vtA = (uint32_t)aml->GetSym(h, "_ZTV11CAutomobile");
    uint32_t vtB = (uint32_t)aml->GetSym(h, "_ZTV5CBike");
    uint32_t vtH = (uint32_t)aml->GetSym(h, "_ZTV5CHeli");
    if(!vtA || !vtB || !vtH) return; g_vtAuto = vtA + 8; g_vtBike = vtB + 8; g_vtHeli = vtH + 8;
    SYM(TaskNew, TaskNew_t, "_ZN5CTasknwEj");
    SYM(DrivePtC, DrivePt_t, "_ZN24CTaskComplexDriveToPointC1EP8CVehicleRK7CVectorfiifi");
    SYM(GoToStandC, GoToPt_t, "_ZN34CTaskComplexGoToPointAndStandStillC1EiRK7CVectorffbb");
    SYM(KillPedC, KillPed_t, "_ZN25CTaskComplexKillPedOnFootC1EP4CPedijjji");
    SYM(SetTask, SetTask_t, "_ZN12CTaskManager7SetTaskEP5CTaskib");
    SYM(HeliToCoors, HeliSteer_t, "_ZN8CCarCtrl29SteerAIHeliTowardsTargetCoorsEP11CAutomobile");
    HOOKSYM(SteerHeliFlyAway, h, "_ZN8CCarCtrl31SteerAIHeliFlyingAwayFromPlayerEP11CAutomobile");
    HOOKSYM(SteerHeliAsPolice, h, "_ZN8CCarCtrl23SteerAIHeliAsPoliceHeliEP11CAutomobile");
    HOOKSYM(PlayerPed_ProcessControl, h, "_ZN10CPlayerPed14ProcessControlEv");
}
