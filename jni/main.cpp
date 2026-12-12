#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <string.h>

MYMODCFG(local.advancedpolice, AdvancedPolice, 1.0, user)

// ===================== AJUSTES (edite aqui) =====================
// ETAPA 4 = memoria policial + persistencia + policiais a pe e viaturas investigam o ultimo local
#define STAGE              4
#define SCAN_MS            350
#define SEE_RANGE          38.0f   // Reduzido de 60m para 38m (mais facil despistar virando a esquina)
#define SIGHT_ARC          1.35f   // Cone de visao frontal (~77 graus) em vez de visao quase lateral
#define LOST_MS            1800    // 1.8s fora de visao ja inicia a busca (antes era 4.0s)
#define GRACE_MS           2000
#define MSG_GAP_MS         1500
#define FAR_DIST           95.0f
#define MAX_PROJECT        40.0f
#define INVESTIGATE_RADIUS 90.0f
#define ORDER_GAP_MS       6000
static const uint32_t kSearchSec[7]     = { 0, 15, 25, 35, 50, 65, 80 };
static const int      kInvestigators[7] = { 0, 1, 2, 3, 4, 5, 6 };
// ================================================================

#define PED_STRIDE   0x7CC
#define VEH_STRIDE   0xA2C
#define OFF_PEDTYPE  0x59C
#define OFF_VEHICLE  0x590
#define T_COP        6
#define MAXORD       24

typedef void    (*FindPlayerCoors_t)(float* out, int id);
typedef void*   (*FindPlayerPed_t)(int);
typedef void*   (*FindPlayerWanted_t)(int);
typedef uint8_t (*CanSee_t)(void* ped, void* entity, float arc);
typedef uint8_t (*LineOfSight_t)(const float* origin, const float* target, bool buildings, bool vehicles, bool peds, bool objects, bool dummies, bool doSeeThroughCheck, bool doCameraIgnoreCheck);
typedef void    (*SetWanted_t)(void* wanted, int level);
typedef uint8_t (*IsAlive_t)(void* ped);
typedef int     (*GetPedRef_t)(void*);
typedef void    (*Help_t)(const char*, uint16_t*, bool, bool, bool, unsigned);
typedef void*   (*TaskNew_t)(unsigned);
typedef void*   (*GoTo_t)(void* self, int moveState, const float* pos, float radius, float slow, bool a, bool b);
typedef void    (*AddTask_t)(void* intelligence, void* task, bool);
typedef void    (*CarGoTo_t)(void* veh, float* pos, int style, bool straight);

static FindPlayerCoors_t  FindPlayerCoors;
static FindPlayerPed_t    FindPlayerPed;
static FindPlayerWanted_t FindPlayerWanted;
static CanSee_t           CanSeeEntity;
static LineOfSight_t      GetIsLineOfSightClear;
static SetWanted_t        SetWantedLevel;
static IsAlive_t          IsAlive;
static GetPedRef_t        GetPedRef;
static Help_t             SetHelpMessage;
static TaskNew_t          TaskNew;
static GoTo_t             GoToCtor;
static AddTask_t          AddTaskPrimaryMaybeInGroup;
static CarGoTo_t          GetCarToGoToCoors;
static uint32_t*          g_timeMs  = nullptr;
static uint8_t**          g_pedPool = nullptr;

enum { S_IDLE = 0, S_CHASE = 1, S_SEARCH = 2 };
struct Memory
{
    float    pos[3];
    float    prev[3];
    float    dir[3];
    float    speed;
    uint32_t seenMs;
    uint8_t* veh;
    int      vehModel;
    bool     vehChangedUnseen;
};
static Memory   g_mem;
static int      g_state       = S_IDLE;
static uint32_t g_lostAt      = 0;
static uint32_t g_searchStart = 0;
static int      g_searchLevel = 0;
static bool     g_announcedSearch = false;
static uint32_t g_lastScan    = 0;
static uint32_t g_lastMsg     = 0;
static char     g_pending[64] = "";
static void*    g_lastPlayer  = nullptr;
static void*    g_wanted      = nullptr;
static uint32_t g_lastOrder   = 0;

struct Ord { int handle; uint32_t ms; };
static Ord g_ord[MAXORD];

static void GetPos(void* ent, float* out)
{
    uint8_t* e = (uint8_t*)ent;
    uint8_t* m = *(uint8_t**)(e + 0x14);
    const float* p = m ? (const float*)(m + 0x30) : (const float*)(e + 4);
    out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
}

static bool HasRealLineOfSight(void* cop, void* player, const float* copPos, const float* playerPos)
{
    if(!CanSeeEntity(cop, player, SIGHT_ARC)) return false;

    if(GetIsLineOfSightClear)
    {
        float eyeCop[3] = { copPos[0], copPos[1], copPos[2] + 0.65f };
        float eyePly[3] = { playerPos[0], playerPos[1], playerPos[2] + 0.55f };
        // Bloqueia visao por predios, veiculos e objetos solidos
        if(!GetIsLineOfSightClear(eyeCop, eyePly, true, true, false, true, false, false, false))
            return false;
    }
    return true;
}

static void ShowNow(const char* txt, uint32_t now)
{
    uint16_t wide[64];
    int i = 0;
    for(; txt[i] && i < 63; ++i) wide[i] = (uint16_t)(uint8_t)txt[i];
    wide[i] = 0;
    SetHelpMessage("APOLC", wide, true, false, false, 3500);
    g_lastMsg = now;
}
static void PostMsg(const char* txt, uint32_t now)
{
    if(now - g_lastMsg >= MSG_GAP_MS && g_pending[0] == 0) { ShowNow(txt, now); return; }
    strncpy(g_pending, txt, sizeof(g_pending) - 1);
    g_pending[sizeof(g_pending) - 1] = 0;
}
static void FlushPending(uint32_t now)
{
    if(g_pending[0] && now - g_lastMsg >= MSG_GAP_MS) { ShowNow(g_pending, now); g_pending[0] = 0; }
}

static void ResetAll()
{
    memset(&g_mem, 0, sizeof(g_mem));
    memset(g_ord, 0, sizeof(g_ord));
    g_state = S_IDLE; g_lostAt = 0; g_searchStart = 0; g_searchLevel = 0;
    g_announcedSearch = false; g_pending[0] = 0; g_lastOrder = 0;
}

static Ord* OrdFor(int handle, bool create)
{
    for(int i = 0; i < MAXORD; ++i) if(g_ord[i].handle == handle) return &g_ord[i];
    if(!create) return nullptr;
    Ord* o = &g_ord[0];
    for(int i = 0; i < MAXORD; ++i) { if(g_ord[i].handle == 0) { o = &g_ord[i]; break; } if(g_ord[i].ms < o->ms) o = &g_ord[i]; }
    o->handle = handle; o->ms = 0;
    return o;
}

#if STAGE >= 3
static void SearchPoint(uint32_t now, float* out)
{
    float since = (float)(now - g_mem.seenMs) / 1000.0f;
    float d = g_mem.speed * since;
    if(d > MAX_PROJECT) d = MAX_PROJECT;
    out[0] = g_mem.pos[0] + g_mem.dir[0] * d;
    out[1] = g_mem.pos[1] + g_mem.dir[1] * d;
    out[2] = g_mem.pos[2];
}

static void SendInvestigators(uint32_t now, int level)
{
    uint8_t* pool = g_pedPool ? *g_pedPool : nullptr;
    if(!pool) return;
    uint8_t* objects = *(uint8_t**)(pool + 0);
    uint8_t* flags   = *(uint8_t**)(pool + 4);
    int size         = *(int*)(pool + 8);
    if(!objects || !flags || size <= 0) return;
    if(size > 140) size = 140;

    float target[3];
    SearchPoint(now, target);
    int maxSend = kInvestigators[level];
    int sent = 0;
    for(int i = 0; i < size && sent < maxSend; ++i)
    {
        if(flags[i] & 0x80) continue;
        uint8_t* p = objects + (size_t)i * PED_STRIDE;
        if(*(int*)(p + OFF_PEDTYPE) != T_COP) continue;
        if(!IsAlive(p)) continue;
        float pp[3]; GetPos(p, pp);
        float dx = pp[0] - target[0], dy = pp[1] - target[1];
        if(dx * dx + dy * dy > INVESTIGATE_RADIUS * INVESTIGATE_RADIUS) continue;

        uint8_t* veh = *(uint8_t**)(p + OFF_VEHICLE);
        Ord* o = OrdFor(GetPedRef(p), true);
        if(now - o->ms < ORDER_GAP_MS) continue;

        float spread = 6.0f * (float)(sent + 1);
        float pt[3] = { target[0] + ((sent & 1) ? spread : -spread), target[1] + ((sent & 2) ? spread : -spread), target[2] };

        if(!veh)
        {
            void* intel = *(void**)(p + 0x440);
            if(!intel) continue;
            void* t = TaskNew(0x80);
            if(!t) continue;
            GoToCtor(t, 5, pt, 3.0f, 3.0f, false, false);
            AddTaskPrimaryMaybeInGroup(intel, t, false);
        }
        else
        {
#if STAGE >= 4
            if(*(void**)(veh + 0x464) != p) continue;
            GetCarToGoToCoors(veh, pt, 0, false);
#else
            continue;
#endif
        }
        o->ms = now;
        ++sent;
    }
}
#endif

static void Think(void* self, uint32_t now)
{
    uint8_t* ped = (uint8_t*)self;
    uint8_t* w = (uint8_t*)FindPlayerWanted(-1);
    if(!w) return;
    g_wanted = w;
    int level = *(int*)(w + 0x2C);
    if(level < 0) level = 0;
    if(level > 6) level = 6;

    if(level == 0)
    {
        if(g_state != S_IDLE) ResetAll();
        return;
    }

    float pos[3] = {0, 0, 0};
    FindPlayerCoors(pos, -1);
    uint8_t* pv = *(uint8_t**)(ped + OFF_VEHICLE);

    bool seen = false;
    float nearest = 1e9f;
    {
        uint8_t* pool = g_pedPool ? *g_pedPool : nullptr;
        if(pool)
        {
            uint8_t* objects = *(uint8_t**)(pool + 0);
            uint8_t* flags   = *(uint8_t**)(pool + 4);
            int size         = *(int*)(pool + 8);
            if(objects && flags && size > 0)
            {
                if(size > 140) size = 140;
                int checks = 0;
                for(int i = 0; i < size; ++i)
                {
                    if(flags[i] & 0x80) continue;
                    uint8_t* p = objects + (size_t)i * PED_STRIDE;
                    if(p == ped) continue;
                    if(*(int*)(p + OFF_PEDTYPE) != T_COP) continue;
                    if(!IsAlive(p)) continue;
                    float cp[3]; GetPos(p, cp);
                    float dx = cp[0] - pos[0], dy = cp[1] - pos[1], dz = cp[2] - pos[2];
                    float d2 = dx * dx + dy * dy + dz * dz;
                    if(d2 < nearest) nearest = d2;
                    if(d2 > SEE_RANGE * SEE_RANGE) continue;
                    if(!seen && checks < 20)
                    {
                        ++checks;
                        if(HasRealLineOfSight(p, self, cp, pos)) seen = true;
                    }
                }
            }
        }
    }
    nearest = (nearest < 1e8f) ? sqrtf(nearest) : 1e9f;

    if(seen)
    {
        float dx = pos[0] - g_mem.pos[0], dy = pos[1] - g_mem.pos[1];
        float len = sqrtf(dx * dx + dy * dy);
        if(g_mem.seenMs != 0 && len > 0.5f)
        {
            float dt = (float)(now - g_mem.seenMs) / 1000.0f;
            if(dt > 0.05f) g_mem.speed = len / dt;
            g_mem.dir[0] = dx / len; g_mem.dir[1] = dy / len; g_mem.dir[2] = 0;
        }
        g_mem.prev[0] = g_mem.pos[0]; g_mem.prev[1] = g_mem.pos[1]; g_mem.prev[2] = g_mem.pos[2];
        g_mem.pos[0] = pos[0]; g_mem.pos[1] = pos[1]; g_mem.pos[2] = pos[2];
        g_mem.seenMs = now;
    }

    if(pv != g_mem.veh)
    {
        if(g_mem.seenMs != 0)
        {
            if(seen) PostMsg("POLICE: SUSPECT VEHICLE IDENTIFIED!", now);
            else     g_mem.vehChangedUnseen = true;
        }
        if(seen || g_mem.seenMs == 0) { g_mem.veh = pv; g_mem.vehModel = pv ? *(uint16_t*)(pv + 0x26) : -1; }
    }

    switch(g_state)
    {
    case S_IDLE:
        if(seen)
        {
            g_state = S_CHASE; g_announcedSearch = false;
            g_mem.veh = pv; g_mem.vehModel = pv ? *(uint16_t*)(pv + 0x26) : -1;
            PostMsg("POLICE: SUSPECT SPOTTED!", now);
        }
        break;

    case S_CHASE:
        if(seen) { g_lostAt = 0; break; }
        if(g_lostAt == 0) g_lostAt = now;
        if(now - g_lostAt >= LOST_MS)
        {
            g_state = S_SEARCH; g_searchStart = now; g_searchLevel = level; g_announcedSearch = false;
            PostMsg("POLICE: SUSPECT LOST!", now);
        }
        break;

    case S_SEARCH:
    {
        if(seen)
        {
            g_state = S_CHASE; g_lostAt = 0; g_announcedSearch = false;
            float dx = pos[0] - g_mem.prev[0], dy = pos[1] - g_mem.prev[1];
            bool relocated = g_mem.vehChangedUnseen || (dx * dx + dy * dy > 60.0f * 60.0f);
            g_mem.vehChangedUnseen = false;
            g_mem.veh = pv; g_mem.vehModel = pv ? *(uint16_t*)(pv + 0x26) : -1;
            PostMsg(relocated ? "POLICE: SUSPECT RELOCATED!" : "POLICE: SUSPECT FOUND!", now);
            break;
        }
        if(!g_announcedSearch && now - g_lostAt >= LOST_MS + GRACE_MS)
        {
            g_announcedSearch = true;
            PostMsg("POLICE: SEARCHING THE AREA!", now);
        }
#if STAGE >= 3
        if(now - g_lastOrder >= 3000) { g_lastOrder = now; SendInvestigators(now, level); }
#endif
#if STAGE >= 2
        if(level < g_searchLevel) { SetWantedLevel(w, g_searchLevel); level = g_searchLevel; }

        uint32_t need = kSearchSec[g_searchLevel] * 1000u;
        uint32_t elapsed = now - g_searchStart;
        if(nearest > FAR_DIST) elapsed *= 2;
        if(elapsed >= need)
        {
            PostMsg("POLICE: SEARCH OPERATION ENDED!", now);
            int newLevel = g_searchLevel - 1;
            SetWantedLevel(w, newLevel);
            if(newLevel <= 0) { ResetAll(); }
            else { g_searchLevel = newLevel; g_searchStart = now; g_announcedSearch = true; }
        }
#endif
        break;
    }
    }
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);

    uint32_t now = *g_timeMs;
    if(self != g_lastPlayer || now < g_lastScan) { g_lastPlayer = self; g_lastScan = now; ResetAll(); return; }

#if STAGE >= 2
    if(g_state == S_SEARCH && g_wanted)
    {
        int lv = *(int*)((uint8_t*)g_wanted + 0x2C);
        if(lv > 0 && lv < g_searchLevel) SetWantedLevel(g_wanted, g_searchLevel);
    }
#endif

    FlushPending(now);
    if(now - g_lastScan < SCAN_MS) return;
    g_lastScan = now;
    if(!FindPlayerPed(-1)) return;
    Think(self, now);
}

extern "C" void OnModLoad()
{
    void* h = aml->GetLibHandle("libGTASA.so");
    if(!h) return;

    FindPlayerCoors       = (FindPlayerCoors_t)aml->GetSym(h, "_Z15FindPlayerCoorsi");
    FindPlayerPed         = (FindPlayerPed_t)aml->GetSym(h, "_Z13FindPlayerPedi");
    FindPlayerWanted      = (FindPlayerWanted_t)aml->GetSym(h, "_Z16FindPlayerWantedi");
    CanSeeEntity          = (CanSee_t)aml->GetSym(h, "_ZN4CPed12CanSeeEntityEP7CEntityf");
    GetIsLineOfSightClear = (LineOfSight_t)aml->GetSym(h, "_ZN6CWorld21GetIsLineOfSightClearERK7CVectorS2_bbbbbbb");
    SetWantedLevel        = (SetWanted_t)aml->GetSym(h, "_ZN7CWanted14SetWantedLevelEi");
    IsAlive               = (IsAlive_t)aml->GetSym(h, "_ZNK4CPed7IsAliveEv");
    GetPedRef             = (GetPedRef_t)aml->GetSym(h, "_ZN6CPools9GetPedRefEP4CPed");
    SetHelpMessage        = (Help_t)aml->GetSym(h, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    g_timeMs              = (uint32_t*)aml->GetSym(h, "_ZN6CTimer22m_snTimeInMillisecondsE");
    g_pedPool             = (uint8_t**)aml->GetSym(h, "_ZN6CPools11ms_pPedPoolE");
    void* pc              = (void*)aml->GetSym(h, "_ZN10CPlayerPed14ProcessControlEv");
#if STAGE >= 3
    TaskNew               = (TaskNew_t)aml->GetSym(h, "_ZN5CTasknwEj");
    GoToCtor              = (GoTo_t)aml->GetSym(h, "_ZN34CTaskComplexGoToPointAndStandStillC1EiRK7CVectorffbb");
    AddTaskPrimaryMaybeInGroup = (AddTask_t)aml->GetSym(h, "_ZN16CPedIntelligence26AddTaskPrimaryMaybeInGroupEP5CTaskb");
    if(!TaskNew || !GoToCtor || !AddTaskPrimaryMaybeInGroup) return;
#endif
#if STAGE >= 4
    GetCarToGoToCoors     = (CarGoTo_t)aml->GetSym(h, "_ZN6CCarAI17GetCarToGoToCoorsEP8CVehicleP7CVectorib");
    if(!GetCarToGoToCoors) return;
#endif
    if(!FindPlayerCoors || !FindPlayerPed || !FindPlayerWanted || !CanSeeEntity || !SetWantedLevel || !IsAlive ||
       !GetPedRef || !SetHelpMessage || !g_timeMs || !g_pedPool || !pc) return;

    HOOKSYM(PlayerPed_ProcessControl, h, "_ZN10CPlayerPed14ProcessControlEv");
}
