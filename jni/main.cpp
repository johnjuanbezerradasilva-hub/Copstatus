#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>
#include <math.h>

MYMODCFG(local.dynamicpursuit, DynamicPursuit, 1.0, user)

#define SCAN_MS          500
#define ORDER_CD_MS      2200
#define SIGHT_COP_DIST   75.0f
#define SIGHT_HELI_DIST  135.0f
#define DISGUISE_DIST    8.0f
#define BASE_EVADE_MS    15000
#define EXTRA_EVADE_MS   7000
#define HELI_ORBIT_R     38.0f
#define PED_TYPE_COP     6

struct CVector { float x, y, z; };
typedef uint8_t (*Bool1_t)(void*);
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

static Bool1_t IsAlive;
static Wanted_t FindWanted;
static SetWanted_t SetWantedLevel;
static Help_t SetHelp;
static Los_t LineOfSightClear;
static TaskNew_t TaskNew;
static DrivePt_t DrivePtC;
static GoToPt_t GoToStandC;
static KillPed_t KillPedC;
static SetTask_t SetTask;
static HeliSteer_t HeliToCoors = nullptr;
static uint32_t *g_timeMs = nullptr, g_vtAuto = 0, g_vtHeli = 0;
static uint8_t **g_pedPool = nullptr, **g_vehPool = nullptr;

static void* g_lastPlayer = nullptr;
static uint8_t* g_knownVeh = nullptr;
static uint32_t g_lastScan = 0, g_evadeStart = 0, g_lastOrder = 0, g_lastMsg = 0;
static bool g_searching = false, g_disguised = false, g_hadSight = false;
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

static bool GivePrimary(void* p, void* t) {
    uint8_t* in = Intel(p); if(!in || !t) return false;
    SetTask(in + 4, t, 3, false); return true;
}

static bool HasSight(const CVector& from, const CVector& to, float maxD) {
    if(maxD <= 0.0f) return false;
    float dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
    if(dx*dx + dy*dy + dz*dz > maxD*maxD) return false;
    CVector a = {from.x, from.y, from.z + 0.8f}, b = {to.x, to.y, to.z + 0.8f};
    return LineOfSightClear(&a, &b, true, true, false, true, false, false, false) != 0;
}

static void OrbitSearchHeli(void* heli) {
    float ang = (float)(*g_timeMs) * 0.0007f;
    CVector* dst = (CVector*)((uint8_t*)heli + 0x3F0);
    dst->x = g_lastSeen.x + cosf(ang) * HELI_ORBIT_R;
    dst->y = g_lastSeen.y + sinf(ang) * HELI_ORBIT_R;
    dst->z = g_lastSeen.z + 32.0f;
    HeliToCoors(heli);
}

DECL_HOOKv(SteerHeliFlyAway, void* heli)
{
    if(g_searching && HeliToCoors) { OrbitSearchHeli(heli); return; }
    SteerHeliFlyAway(heli);
}

DECL_HOOKv(SteerHeliAsPolice, void* heli)
{
    if(g_searching && HeliToCoors) { OrbitSearchHeli(heli); return; }
    SteerHeliAsPolice(heli);
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);
    uint32_t now = *g_timeMs;
    if(self != g_lastPlayer || now < g_lastScan) {
        g_lastPlayer = self; g_lastScan = now; g_evadeStart = 0;
        g_searching = false; g_disguised = false; g_hadSight = false; g_knownVeh = nullptr;
        return;
    }
    if(now - g_lastScan < SCAN_MS) return;
    g_lastScan = now;

    uint8_t* w = (uint8_t*)FindWanted(-1);
    int stars = w ? *(int*)(w + 0x2C) : 0;
    if(stars <= 0) {
        g_evadeStart = 0; g_searching = false; g_disguised = false; g_hadSight = false; g_knownVeh = nullptr;
        return;
    }

    CVector pPos; GetPos(self, &pPos);
    uint8_t* pVeh = Veh(self);
    uint8_t* pMat = *(uint8_t**)((uint8_t*)(pVeh ? (void*)pVeh : self) + 0x14);
    const float* pRgt = pMat ? (const float*)(pMat + 0x00) : nullptr;
    const float* pFwd = pMat ? (const float*)(pMat + 0x10) : nullptr;

    if(g_hadSight && pVeh && pVeh != g_knownVeh) {
        if(!g_disguised) {
            g_disguised = true;
            if(now - g_lastMsg > 2500) { Say("Veiculo desconhecido! Policia nao te reconhece."); g_lastMsg = now; }
        }
    } else if(!pVeh || pVeh == g_knownVeh) {
        g_disguised = false;
    }

    float copRange = g_disguised ? DISGUISE_DIST : SIGHT_COP_DIST;
    float heliRange = g_disguised ? 0.0f : SIGHT_HELI_DIST;

    uint8_t* pp = g_pedPool ? *g_pedPool : nullptr;
    uint8_t* vp = g_vehPool ? *g_vehPool : nullptr;
    bool spotted = false;

    if(pp) {
        uint8_t* obj = *(uint8_t**)pp, *flg = *(uint8_t**)(pp + 4); int sz = *(int*)(pp + 8);
        if(obj && flg && sz > 0) {
            if(sz > 140) sz = 140;
            for(int i = 0; i < sz; ++i) {
                if(flg[i] & 0x80) continue;
                uint8_t* p = obj + (size_t)i * 0x7CC;
                if(p == self || !IsAlive(p) || PedType(p) != PED_TYPE_COP) continue;
                CVector cPos; GetPos(p, &cPos);
                if(HasSight(cPos, pPos, copRange)) { spotted = true; break; }
            }
        }
    }

    if(!spotted && vp && heliRange > 0.0f) {
        uint8_t* vObj = *(uint8_t**)vp, *vFlg = *(uint8_t**)(vp + 4); int vSz = *(int*)(vp + 8);
        if(vObj && vFlg && vSz > 0) {
            if(vSz > 110) vSz = 110;
            for(int i = 0; i < vSz; ++i) {
                if(vFlg[i] & 0x80) continue;
                uint8_t* v = vObj + (size_t)i * 0xA2C;
                if(*(uint32_t*)v != g_vtHeli) continue;
                CVector hPos; GetPos(v, &hPos);
                if(HasSight(hPos, pPos, heliRange)) { spotted = true; break; }
            }
        }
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
            SetWantedLevel(w, 0);
            g_evadeStart = 0; g_searching = false; g_disguised = false; g_hadSight = false; g_knownVeh = nullptr;
            Say("Voce despistou a policia!");
            return;
        }
    }

    if(now - g_lastOrder < ORDER_CD_MS || !pp) return;
    g_lastOrder = now;

    static const float offX[4] = { 16.0f, -16.0f,  0.0f,  0.0f };
    static const float offY[4] = {  0.0f,   0.0f, 16.0f, -16.0f };
    float speed = 28.0f + stars * 3.5f;
    int unit = 0;

    uint8_t* obj = *(uint8_t**)pp, *flg = *(uint8_t**)(pp + 4); int sz = *(int*)(pp + 8);
    if(!obj || !flg || sz <= 0) return; if(sz > 140) sz = 140;

    for(int i = 0; i < sz; ++i) {
        if(flg[i] & 0x80) continue;
        uint8_t* p = obj + (size_t)i * 0x7CC;
        if(p == self || !IsAlive(p) || PedType(p) != PED_TYPE_COP) continue;

        uint8_t* cv = Veh(p);
        int role = unit++ & 3;
        CVector dst = g_searching ? g_lastSeen : pPos;

        if(cv && Drv(cv) == p && *(uint32_t*)cv == g_vtAuto) {
            if(spotted) {
                if(role == 0 && pFwd) { dst.x += pFwd[0]*15.0f; dst.y += pFwd[1]*15.0f; }
                else if(role == 1 && pRgt) { dst.x += pRgt[0]*12.0f; dst.y += pRgt[1]*12.0f; }
                else if(role == 2 && pRgt) { dst.x -= pRgt[0]*12.0f; dst.y -= pRgt[1]*12.0f; }
            } else {
                dst.x += offX[role]; dst.y += offY[role];
            }
            void* t = TaskNew(0x90);
            if(t) { DrivePtC(t, cv, &dst, speed, 0, 0, 8.0f, 2); GivePrimary(p, t); }
        } else if(!cv) {
            if(spotted) {
                void* t = TaskNew(0x90);
                if(t) { KillPedC(t, self, -1, 0, 0, 0, 1); GivePrimary(p, t); }
            } else {
                dst.x += offX[role] * 0.6f; dst.y += offY[role] * 0.6f;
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
    SYM(FindWanted, Wanted_t, "_Z16FindPlayerWantedi");
    SYM(SetWantedLevel, SetWanted_t, "_ZN7CWanted14SetWantedLevelEi");
    SYM(SetHelp, Help_t, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    SYM(LineOfSightClear, Los_t, "_ZN6CWorld21GetIsLineOfSightClearERK7CVectorS2_bbbbbbb");
    SYM(g_timeMs, uint32_t*, "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool, uint8_t**, "_ZN6CPools11ms_pPedPoolE");
    SYM(g_vehPool, uint8_t**, "_ZN6CPools15ms_pVehiclePoolE");
    uint32_t vtA = (uint32_t)aml->GetSym(h, "_ZTV11CAutomobile");
    uint32_t vtH = (uint32_t)aml->GetSym(h, "_ZTV5CHeli");
    if(!vtA || !vtH) return; g_vtAuto = vtA + 8; g_vtHeli = vtH + 8;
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
