#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>
#include <math.h>

MYMODCFG(local.crimesystem, CrimeSystem, 1.0, user)

// Configuracoes equivalentes ao csystem.ini
#define MARKERS_ENABLED  1
#define TIPOFF_ENABLED   1
#define SCAN_MS          450
#define ORDER_CD_MS      2000
#define SIGHT_COP_DIST   75.0f
#define SIGHT_HELI_DIST  140.0f
#define TIPOFF_DIST      18.0f
#define ESCAPE_AREA_DIST 105.0f
#define BASE_EVADE_MS    16000
#define EXTRA_EVADE_MS   6000
#define MAX_BLIPS        12

struct CVector { float x, y, z; };
typedef uint8_t (*Bool1_t)(void*);
typedef int     (*GetRef_t)(void*);
typedef void*   (*GetPedH_t)(int);
typedef void*   (*GetPad_t)(int);
typedef uint8_t (*GetWep_t)(void*, void*, bool);
typedef uint8_t (*CarGun_t)(void*, bool, bool);
typedef void*   (*Wanted_t)(int);
typedef void    (*SetWanted_t)(void*, int);
typedef void    (*Help_t)(const char*, uint16_t*, bool, bool, bool, unsigned);
typedef void    (*AddMsgQ_t)(const char*, uint16_t*, uint32_t, uint16_t, bool);
typedef uint8_t (*Los_t)(const CVector*, const CVector*, bool, bool, bool, bool, bool, bool, bool);
typedef int     (*EntBlip_t)(int, int, uint32_t, int, char*);
typedef void    (*BlipCol_t)(int, uint32_t);
typedef void    (*BlipScl_t)(int, int);
typedef void    (*ClrBlip_t)(int);
typedef void*   (*TaskNew_t)(unsigned);
typedef void*   (*DrivePt_t)(void*, void*, const CVector*, float, int, int, float, int);
typedef void*   (*GoToPt_t)(void*, int, const CVector*, float, float, bool, bool);
typedef void*   (*KillPed_t)(void*, void*, int, uint32_t, uint32_t, uint32_t, int);
typedef void    (*SetTask_t)(void*, void*, int, bool);
typedef void    (*HeliSteer_t)(void*);

static Bool1_t IsAlive; static GetRef_t GetPedRef; static GetPedH_t GetPedH;
static GetPad_t GetPad; static GetWep_t GetWeapon; static CarGun_t GetCarGunFired;
static Wanted_t FindWanted; static SetWanted_t SetWantedLevel, SetWantedNoDrop;
static Help_t SetHelp; static AddMsgQ_t AddMsgQ; static Los_t LineOfSightClear;
static EntBlip_t SetEntBlip; static BlipCol_t ChangeBlipCol; static BlipScl_t ChangeBlipScl; static ClrBlip_t ClearBlip;
static TaskNew_t TaskNew; static DrivePt_t DrivePtC; static GoToPt_t GoToStandC;
static KillPed_t KillPedC; static SetTask_t SetTask; static HeliSteer_t HeliToCoors = nullptr;
static uint32_t *g_timeMs = nullptr, g_vtAuto = 0, g_vtBike = 0, g_vtHeli = 0;
static uint8_t **g_pedPool = nullptr, **g_vehPool = nullptr;

// Estado: 0=Inocente, 1=Disturbio/Crime, 2=Procurando, 3=FugindoBusca, 4=Denuncia, 5=AVista, 6=Heli, 7=Comprometido
static void* g_lastPlayer = nullptr;
static uint32_t g_lastScan = 0, g_evadeProgress = 0, g_lastOrder = 0, g_lastStatusMs = 0, g_tipStartMs = 0;
static int g_status = 0, g_lastShownStatus = -1, g_lastStars = 0, g_patrolStep = 0, g_tipPedRef = 0;
static bool g_searching = false, g_areaHintShown = false;
static CVector g_lastSeen = {0, 0, 0};

struct CopBlip { int pedRef, blipId; uint32_t col; };
static CopBlip g_blips[MAX_BLIPS];

static void ToW(const char* s, uint16_t* w, int mx) {
    int i = 0; for(; s[i] && i < mx - 1; ++i) w[i] = (uint16_t)(uint8_t)s[i]; w[i] = 0;
}
static void Say(const char* txt) { uint16_t w[128]; ToW(txt, w, 128); SetHelp("CRSYS", w, true, false, false, 2600); }
static void Sub(const char* txt) { uint16_t w[140]; ToW(txt, w, 140); AddMsgQ(nullptr, w, 4000, 0, false); }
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
static void GivePrimary(void* p, void* t) { uint8_t* in = Intel(p); if(in && t) SetTask(in + 4, t, 3, false); }

static bool HasSight(void* ent, const CVector& from, const CVector& to, float maxD, float zOff, bool cone) {
    float d2 = Dist2(from, to);
    if(maxD <= 0.0f || d2 > maxD*maxD) return false;
    if(cone && d2 > 144.0f) {
        uint8_t* m = *(uint8_t**)((uint8_t*)ent + 0x14);
        if(m) {
            const float* fwd = (const float*)(m + 0x10);
            float dx = to.x - from.x, dy = to.y - from.y;
            if((dx*fwd[0] + dy*fwd[1]) <= 0.2f * sqrtf(d2)) return false;
        }
    }
    CVector a = {from.x, from.y, from.z + zOff}, b = {to.x, to.y, to.z + 0.55f};
    return LineOfSightClear(&a, &b, true, false, false, true, true, false, false) != 0;
}

static void ClearAllBlips() {
    for(int i = 0; i < MAX_BLIPS; ++i) {
        if(g_blips[i].blipId != -1) { ClearBlip(g_blips[i].blipId); g_blips[i].blipId = -1; }
        g_blips[i].pedRef = 0;
    }
}

static void UpdateCopBlip(int pedRef, uint32_t col) {
#if MARKERS_ENABLED
    for(int i = 0; i < MAX_BLIPS; ++i) {
        if(g_blips[i].pedRef == pedRef && g_blips[i].blipId != -1) {
            if(g_blips[i].col != col) { ChangeBlipCol(g_blips[i].blipId, col); g_blips[i].col = col; }
            return;
        }
    }
    for(int i = 0; i < MAX_BLIPS; ++i) {
        if(!g_blips[i].pedRef) {
            int id = SetEntBlip(2, pedRef, col, 2, nullptr);
            if(id != -1) { ChangeBlipScl(id, 1); g_blips[i] = {pedRef, id, col}; }
            return;
        }
    }
#endif
}

static void OrbitSearchHeli(void* heli) {
    float ang = (float)(*g_timeMs) * 0.00075f;
    CVector* dst = (CVector*)((uint8_t*)heli + 0x3F0);
    dst->x = g_lastSeen.x + cosf(ang) * 40.0f;
    dst->y = g_lastSeen.y + sinf(ang) * 40.0f;
    dst->z = g_lastSeen.z + 32.0f;
    HeliToCoors(heli);
}
DECL_HOOKv(SteerHeliFlyAway, void* heli) { if(g_searching && HeliToCoors) OrbitSearchHeli(heli); else SteerHeliFlyAway(heli); }
DECL_HOOKv(SteerHeliAsPolice, void* heli) { if(g_searching && HeliToCoors) OrbitSearchHeli(heli); else SteerHeliAsPolice(heli); }

static const char* StatusText(int st, int stars) {
    switch(st) {
        case 1: return (stars >= 2) ? "Procurado: Crime Grave Reportado" : "Procurado: Disturbio Reportado";
        case 2: return "Procurado: Procurando na Area";
        case 3: return "Procurado: Fugindo da Busca";
        case 4: return "Procurado: Denuncia de Pedestre!";
        case 5: return "Procurado: A Vista (Hostil)";
        case 6: return "Procurado: Avistado pelo Helicoptero";
        case 7: return "Procurado: Local Comprometido!";
        default: return "Status: Inocente";
    }
}

static void ResetState() {
    ClearAllBlips();
    g_evadeProgress = 0; g_searching = false; g_areaHintShown = false;
    g_lastStars = 0; g_tipPedRef = 0; g_tipStartMs = 0; g_status = 0;
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);
    uint32_t now = *g_timeMs;
    if(self != g_lastPlayer || now < g_lastScan) {
        g_lastPlayer = self; g_lastScan = now; g_lastShownStatus = -1; ResetState(); return;
    }
    if(now - g_lastScan < SCAN_MS) return;
    uint32_t dt = now - g_lastScan;
    g_lastScan = now;

    uint8_t* w = (uint8_t*)FindWanted(-1);
    int stars = w ? *(int*)(w + 0x2C) : 0;
    if(stars <= 0) {
        if(g_searching && g_lastStars > 0 && w) { SetWantedNoDrop(w, g_lastStars); stars = g_lastStars; }
        else {
            if(g_lastShownStatus > 0) { Say("Status: Inocente"); g_lastShownStatus = 0; }
            ResetState(); return;
        }
    } else g_lastStars = stars;

    // Limpa blips de policiais mortos
    for(int i = 0; i < MAX_BLIPS; ++i) {
        if(g_blips[i].pedRef) {
            void* cp = GetPedH(g_blips[i].pedRef);
            if(!cp || !IsAlive(cp)) { ClearBlip(g_blips[i].blipId); g_blips[i].blipId = -1; g_blips[i].pedRef = 0; }
        }
    }

    CVector pPos; GetPos(self, &pPos);
    uint8_t* pVeh = Veh(self);
    void* refEnt = pVeh ? (void*)pVeh : self;
    uint8_t* pMat = *(uint8_t**)((uint8_t*)refEnt + 0x14);
    const float* pRgt = pMat ? (const float*)(pMat + 0x00) : nullptr;
    const float* pFwd = pMat ? (const float*)(pMat + 0x10) : nullptr;

    uint8_t *pp = g_pedPool ? *g_pedPool : nullptr, *vp = g_vehPool ? *g_vehPool : nullptr;
    bool copSight = false, heliSight = false, tipOff = false;

    if(pp) {
        uint8_t *obj = *(uint8_t**)pp, *flg = *(uint8_t**)(pp + 4); int sz = *(int*)(pp + 8);
        if(obj && flg && sz > 0) {
            if(sz > 140) sz = 140;
            for(int i = 0; i < sz; ++i) {
                if(flg[i] & 0x80) continue;
                uint8_t* p = obj + (size_t)i * 0x7CC;
                if(p == self || !IsAlive(p)) continue;
                int pt = PedType(p);
                if(pt == 6) {
                    uint8_t* cv = Veh(p);
                    void* sEnt = cv ? (void*)cv : p;
                    CVector cPos; GetPos(sEnt, &cPos);
                    bool sees = HasSight(sEnt, cPos, pPos, SIGHT_COP_DIST, 0.55f, true);
                    if(sees) copSight = true;
                    if(Dist2(cPos, pPos) <= 10000.0f) UpdateCopBlip(GetPedRef(p), sees ? 0 : 3);
                }
#if TIPOFF_ENABLED
                else if(!copSight && (pt == 4 || pt == 5)) {
                    CVector cPos; GetPos(p, &cPos);
                    if(HasSight(p, cPos, pPos, TIPOFF_DIST, 0.55f, true)) {
                        int ref = GetPedRef(p);
                        if(g_tipPedRef != ref) { g_tipPedRef = ref; g_tipStartMs = now; }
                        else if(now - g_tipStartMs >= 2400) { tipOff = true; g_tipStartMs = now; }
                    }
                }
#endif
            }
        }
    }
    if(vp) {
        uint8_t *vObj = *(uint8_t**)vp, *vFlg = *(uint8_t**)(vp + 4); int vSz = *(int*)(vp + 8);
        if(vObj && vFlg && vSz > 0) {
            if(vSz > 110) vSz = 110;
            for(int i = 0; i < vSz; ++i) {
                if(vFlg[i] & 0x80) continue;
                uint8_t* v = vObj + (size_t)i * 0xA2C;
                if(*(uint32_t*)v != g_vtHeli) continue;
                CVector hPos; GetPos(v, &hPos);
                if(HasSight(v, hPos, pPos, SIGHT_HELI_DIST, -2.5f, false)) { heliSight = true; break; }
            }
        }
    }

    bool spotted = copSight || heliSight;
    if(spotted || tipOff) {
        g_lastSeen = pPos; g_evadeProgress = 0; g_searching = false; g_areaHintShown = false;
        g_status = copSight ? 5 : (heliSight ? 6 : 4);
    } else {
        if(!g_searching) {
            g_searching = true;
            if(g_lastSeen.x == 0 && g_lastSeen.y == 0) g_lastSeen = pPos;
            if(!g_areaHintShown) {
                g_areaHintShown = true;
                Sub("Saia da area onde foi visto pela ultima vez para perder a atencao mais rapido.");
            }
        }
        bool farFromArea = Dist2(pPos, g_lastSeen) > (ESCAPE_AREA_DIST * ESCAPE_AREA_DIST);
        g_status = farFromArea ? 3 : 2;
        g_evadeProgress += farFromArea ? (dt * 2) : dt;

        uint32_t evadeLimit = (uint32_t)(BASE_EVADE_MS + stars * EXTRA_EVADE_MS);
        if(g_evadeProgress >= evadeLimit) {
            SetWantedLevel(w, 0); ResetState();
            g_lastShownStatus = 0; Say("Status: Inocente"); return;
        }
    }

    if(g_status != g_lastShownStatus || now - g_lastStatusMs > 3000) {
        g_lastShownStatus = g_status; g_lastStatusMs = now;
        Say(StatusText(g_status, stars));
    }

    if(now - g_lastOrder < ORDER_CD_MS || !pp) return;
    g_lastOrder = now; ++g_patrolStep;

    float pursuitSpd = 28.0f + stars * 3.8f;
    int unit = 0;
    uint8_t *obj = *(uint8_t**)pp, *flg = *(uint8_t**)(pp + 4); int sz = *(int*)(pp + 8);
    if(!obj || !flg || sz <= 0) return; if(sz > 140) sz = 140;

    for(int i = 0; i < sz; ++i) {
        if(flg[i] & 0x80) continue;
        uint8_t* p = obj + (size_t)i * 0x7CC;
        if(p == self || !IsAlive(p) || PedType(p) != 6) continue;
        uint8_t* cv = Veh(p);
        int role = unit++ & 3;
        CVector dst = g_searching ? g_lastSeen : pPos;

        if(cv && Drv(cv) == p && IsDriveVeh(cv)) {
            if(spotted) {
                if(role == 0 && pFwd)      { dst.x += pFwd[0]*16.0f; dst.y += pFwd[1]*16.0f; }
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
                void* t = TaskNew(0x90); if(t) { KillPedC(t, self, -1, 0, 0, 0, 1); GivePrimary(p, t); }
            } else {
                float ang = (role * 1.57f) + (g_patrolStep * 0.35f);
                dst.x += cosf(ang) * 14.0f; dst.y += sinf(ang) * 14.0f;
                void* t = TaskNew(0x80); if(t) { GoToStandC(t, 4, &dst, 1.5f, 2.0f, false, false); GivePrimary(p, t); }
            }
        }
    }
}

#define SYM(v, t, n) if(!(v = (t)aml->GetSym(h, n))) return
extern "C" void OnModLoad()
{
    void* h = aml->GetLibHandle("libGTASA.so"); if(!h) return;
    SYM(IsAlive, Bool1_t, "_ZNK4CPed7IsAliveEv");
    SYM(GetPedRef, GetRef_t, "_ZN6CPools9GetPedRefEP4CPed");
    SYM(GetPedH, GetPedH_t, "_ZN6CPools6GetPedEi");
    SYM(GetPad, GetPad_t, "_ZN4CPad6GetPadEi");
    SYM(GetWeapon, GetWep_t, "_ZN4CPad9GetWeaponEP4CPedb");
    SYM(GetCarGunFired, CarGun_t, "_ZN4CPad14GetCarGunFiredEbb");
    SYM(FindWanted, Wanted_t, "_Z16FindPlayerWantedi");
    SYM(SetWantedLevel, SetWanted_t, "_ZN7CWanted14SetWantedLevelEi");
    SYM(SetWantedNoDrop, SetWanted_t, "_ZN7CWanted20SetWantedLevelNoDropEi");
    SYM(SetHelp, Help_t, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    SYM(AddMsgQ, AddMsgQ_t, "_ZN9CMessages15AddMessageJumpQEPKcPtjtb");
    SYM(LineOfSightClear, Los_t, "_ZN6CWorld21GetIsLineOfSightClearERK7CVectorS2_bbbbbbb");
    SYM(SetEntBlip, EntBlip_t, "_ZN6CRadar13SetEntityBlipE9eBlipTypeij12eBlipDisplayPc");
    SYM(ChangeBlipCol, BlipCol_t, "_ZN6CRadar16ChangeBlipColourEij");
    SYM(ChangeBlipScl, BlipScl_t, "_ZN6CRadar15ChangeBlipScaleEii");
    SYM(ClearBlip, ClrBlip_t, "_ZN6CRadar9ClearBlipEi");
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
    for(int i = 0; i < MAX_BLIPS; ++i) g_blips[i] = {0, -1, 0};
}
