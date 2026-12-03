#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>
#include <math.h>

MYMODCFG(local.copkillerresponse, CopKillerResponse, 1.0, user)

#define MAX_EVENTS   2
#define SCAN_MS      500
#define SPAWN_DIST   48.0f
#define ENGAGE_DIST  18.0f
#define PED_TYPE_COP 6

struct CVector { float x, y, z; };
typedef uint8_t (*Bool1_t)(void*);
typedef int     (*GetRef_t)(void*);
typedef void*   (*GetEnt_t)(int);
typedef void    (*ReqMdl_t)(int, int);
typedef void    (*LoadMdls_t)(bool);
typedef float   (*GroundZ_t)(float, float);
typedef void*   (*MakeCar_t)(int, CVector, uint8_t);
typedef void*   (*AddPed_t)(int, uint32_t, const CVector*, bool);
typedef void    (*Help_t)(const char*, uint16_t*, bool, bool, bool, unsigned);
typedef void*   (*TaskNew_t)(unsigned);
typedef void*   (*DrivePt_t)(void*, void*, const CVector*, float, int, int, float, int);
typedef void*   (*LeaveCar_t)(void*, void*, int, int, bool, bool);
typedef void*   (*KillPed_t)(void*, void*, int, uint32_t, uint32_t, uint32_t, int);
typedef void    (*SetTask_t)(void*, void*, int, bool);
typedef void*   (*InDrvC_t)(void*, void*, void*);
typedef void*   (*InPasC_t)(void*, void*, int, void*);
typedef uint8_t (*TaskProc_t)(void*, void*);
typedef void*   (*TaskDtor_t)(void*);

static Bool1_t IsAlive; static GetRef_t GetPedRef, GetVehRef; static GetEnt_t GetPedH, GetVehH;
static ReqMdl_t ReqModel; static LoadMdls_t LoadModels; static GroundZ_t FindGroundZ;
static MakeCar_t CreateCar; static AddPed_t PopAddPed; static Help_t SetHelp;
static TaskNew_t TaskNew; static DrivePt_t DrivePtC; static LeaveCar_t LeaveCarC; static KillPed_t KillPedC;
static SetTask_t SetTask;
static InDrvC_t InDrvC; static TaskProc_t InDrvP; static TaskDtor_t InDrvD;
static InPasC_t InPasC; static TaskProc_t InPasP; static TaskDtor_t InPasD;
static uint32_t* g_timeMs = nullptr; static uint8_t** g_pedPool = nullptr;

static void* g_lastPlayer = nullptr;
static uint32_t g_lastScan = 0;

struct SquadUnit { int vehRef, cop1Ref, cop2Ref; bool dismounted; };
struct Event { int killerRef; uint32_t orderMs, endMs; SquadUnit units[3]; };
static Event g_ev[MAX_EVENTS];

static void Say(const char* txt) {
    if(!SetHelp || !txt) return;
    uint16_t w[96]; int i = 0;
    for(; txt[i] && i < 95; ++i) w[i] = (uint16_t)(uint8_t)txt[i];
    w[i] = 0; SetHelp("CKRESP", w, true, false, false, 3000);
}
static void GetPos(void* e, CVector* o) {
    uint8_t* m = *(uint8_t**)((uint8_t*)e + 0x14);
    const float* p = m ? (const float*)(m + 0x30) : (const float*)((uint8_t*)e + 4);
    o->x = p[0]; o->y = p[1]; o->z = p[2];
}
static inline uint8_t* Veh(void* p) { return *(uint8_t**)((uint8_t*)p + 0x590); }
static inline int PedType(void* p) { return *(int*)((uint8_t*)p + 0x59C); }
static void GivePrimary(void* p, void* t) { uint8_t* in = *(uint8_t**)((uint8_t*)p + 0x440); if(in && t) SetTask(in + 4, t, 3, false); }
static void WarpDrv(void* p, void* v) { alignas(8) uint8_t b[0x80]; InDrvC(b, v, nullptr); InDrvP(b, p); InDrvD(b); }
static void WarpPas(void* p, void* v, int s) { alignas(8) uint8_t b[0x80]; InPasC(b, v, s, nullptr); InPasP(b, p); InPasD(b); }

static bool IsPoolPed(void* ptr) {
    if(!ptr || !g_pedPool || !*g_pedPool) return false;
    uint8_t *pp = *g_pedPool, *obj = *(uint8_t**)pp, *flg = *(uint8_t**)(pp + 4); int sz = *(int*)(pp + 8);
    if(!obj || !flg || sz <= 0) return false; if(sz > 140) sz = 140;
    uintptr_t p = (uintptr_t)ptr, b = (uintptr_t)obj;
    if(p < b || p >= b + (uintptr_t)sz * 0x7CC || (p - b) % 0x7CC != 0) return false;
    return !(flg[(p - b) / 0x7CC] & 0x80);
}

static void SpawnPoliceResponse(Event& ev, void* killer, uint32_t now) {
    ReqModel(596, 2);
    ReqModel(280, 2);
    LoadModels(false);

    CVector kPos; GetPos(killer, &kPos);
    static const float angs[3] = { 0.0f, 2.094f, 4.188f };
    int spawned = 0;

    for(int i = 0; i < 3; ++i) {
        float x = kPos.x + cosf(angs[i]) * SPAWN_DIST;
        float y = kPos.y + sinf(angs[i]) * SPAWN_DIST;
        float z = FindGroundZ(x, y) + 0.6f;
        CVector sp = {x, y, z};

        void* car = CreateCar(596, sp, 1);
        if(!car) continue;
        void* c1 = PopAddPed(PED_TYPE_COP, 280, &sp, false);
        void* c2 = PopAddPed(PED_TYPE_COP, 280, &sp, false);
        if(c1) WarpDrv(c1, car);
        if(c2) WarpPas(c2, car, 0);

        ev.units[i] = { GetVehRef(car), c1 ? GetPedRef(c1) : 0, c2 ? GetPedRef(c2) : 0, false };
        if(c1) {
            void* dt = TaskNew(0x90);
            if(dt) { DrivePtC(dt, car, &kPos, 32.0f, 0, 0, 10.0f, 2); GivePrimary(c1, dt); }
        }
        ++spawned;
    }
    if(spawned > 0) Say("Policial morto! 3 viaturas enviadas contra o assassino!");
    ev.orderMs = now;
}

DECL_HOOKv(ComputeDamageResponse, void* self, void* victim, void* dmgResp, bool speak)
{
    ComputeDamageResponse(self, victim, dmgResp, speak);
    if(!self || !g_lastPlayer || !IsPoolPed(victim) || PedType(victim) != PED_TYPE_COP) return;
    if(IsAlive(victim) && *(float*)((uint8_t*)victim + 0x544) > 0.0f) return;

    void* atk = *(void**)self;
    if(!IsPoolPed(atk) || atk == g_lastPlayer || !IsAlive(atk) || PedType(atk) == PED_TYPE_COP) return;

    int kRef = GetPedRef(atk);
    for(int i = 0; i < MAX_EVENTS; ++i) if(g_ev[i].killerRef == kRef) return;
    for(int i = 0; i < MAX_EVENTS; ++i) {
        if(!g_ev[i].killerRef) {
            g_ev[i].killerRef = kRef;
            g_ev[i].endMs = *g_timeMs + 45000;
            g_ev[i].orderMs = 0;
            for(int u = 0; u < 3; ++u) g_ev[i].units[u] = {0, 0, 0, false};
            return;
        }
    }
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);
    uint32_t now = *g_timeMs;
    if(self != g_lastPlayer || now < g_lastScan) {
        g_lastPlayer = self; g_lastScan = now;
        for(int i = 0; i < MAX_EVENTS; ++i) g_ev[i].killerRef = 0;
        return;
    }
    if(now - g_lastScan < SCAN_MS) return;
    g_lastScan = now;

    for(int i = 0; i < MAX_EVENTS; ++i) {
        Event& ev = g_ev[i];
        if(!ev.killerRef) continue;
        void* killer = GetPedH(ev.killerRef);
        if(!killer || !IsAlive(killer) || now >= ev.endMs) { ev.killerRef = 0; continue; }

        if(!ev.orderMs) { SpawnPoliceResponse(ev, killer, now); continue; }
        if(now - ev.orderMs < 2000) continue;
        ev.orderMs = now;

        CVector kPos; GetPos(killer, &kPos);
        for(int u = 0; u < 3; ++u) {
            SquadUnit& su = ev.units[u];
            void* car = su.vehRef ? GetVehH(su.vehRef) : nullptr;
            void* c1 = su.cop1Ref ? GetPedH(su.cop1Ref) : nullptr;
            void* c2 = su.cop2Ref ? GetPedH(su.cop2Ref) : nullptr;
            if(!su.dismounted && car && c1 && IsAlive(c1)) {
                CVector vPos; GetPos(car, &vPos);
                float dx = kPos.x-vPos.x, dy = kPos.y-vPos.y;
                if(dx*dx + dy*dy <= ENGAGE_DIST * ENGAGE_DIST) {
                    su.dismounted = true;
                    if(Veh(c1)) { void* t = TaskNew(0x80); if(t) { LeaveCarC(t, car, 0, 0, true, false); GivePrimary(c1, t); } }
                    if(c2 && IsAlive(c2) && Veh(c2)) { void* t = TaskNew(0x80); if(t) { LeaveCarC(t, car, 0, 0, true, false); GivePrimary(c2, t); } }
                } else {
                    void* dt = TaskNew(0x90);
                    if(dt) { DrivePtC(dt, car, &kPos, 32.0f, 0, 0, 10.0f, 2); GivePrimary(c1, dt); }
                }
            } else {
                if(c1 && IsAlive(c1) && !Veh(c1)) { void* kt = TaskNew(0x90); if(kt) { KillPedC(kt, killer, -1, 0, 0, 0, 1); GivePrimary(c1, kt); } }
                if(c2 && IsAlive(c2) && !Veh(c2)) { void* kt = TaskNew(0x90); if(kt) { KillPedC(kt, killer, -1, 0, 0, 0, 1); GivePrimary(c2, kt); } }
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
    SYM(GetVehRef, GetRef_t, "_ZN6CPools13GetVehicleRefEP8CVehicle");
    SYM(GetPedH, GetEnt_t, "_ZN6CPools6GetPedEi");
    SYM(GetVehH, GetEnt_t, "_ZN6CPools10GetVehicleEi");
    SYM(ReqModel, ReqMdl_t, "_ZN10CStreaming12RequestModelEii");
    SYM(LoadModels, LoadMdls_t, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    SYM(FindGroundZ, GroundZ_t, "_ZN6CWorld19FindGroundZForCoordEff");
    SYM(CreateCar, MakeCar_t, "_ZN8CCarCtrl18CreateCarForScriptEi7CVectorh");
    SYM(PopAddPed, AddPed_t, "_ZN11CPopulation6AddPedE8ePedTypejRK7CVectorb");
    SYM(SetHelp, Help_t, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
    SYM(TaskNew, TaskNew_t, "_ZN5CTasknwEj");
    SYM(DrivePtC, DrivePt_t, "_ZN24CTaskComplexDriveToPointC1EP8CVehicleRK7CVectorfiifi");
    SYM(LeaveCarC, LeaveCar_t, "_ZN20CTaskComplexLeaveCarC1EP8CVehicleiibb");
    SYM(KillPedC, KillPed_t, "_ZN25CTaskComplexKillPedOnFootC1EP4CPedijjji");
    SYM(SetTask, SetTask_t, "_ZN12CTaskManager7SetTaskEP5CTaskib");
    SYM(InDrvC, InDrvC_t, "_ZN30CTaskSimpleCarSetPedInAsDriverC1EP8CVehicleP28CTaskUtilityLineUpPedWithCar");
    SYM(InDrvP, TaskProc_t, "_ZN30CTaskSimpleCarSetPedInAsDriver10ProcessPedEP4CPed");
    SYM(InDrvD, TaskDtor_t, "_ZN30CTaskSimpleCarSetPedInAsDriverD1Ev");
    SYM(InPasC, InPasC_t, "_ZN33CTaskSimpleCarSetPedInAsPassengerC1EP8CVehicleiP28CTaskUtilityLineUpPedWithCar");
    SYM(InPasP, TaskProc_t, "_ZN33CTaskSimpleCarSetPedInAsPassenger10ProcessPedEP4CPed");
    SYM(InPasD, TaskDtor_t, "_ZN33CTaskSimpleCarSetPedInAsPassengerD1Ev");
    SYM(g_timeMs, uint32_t*, "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool, uint8_t**, "_ZN6CPools11ms_pPedPoolE");

    HOOKSYM(ComputeDamageResponse, h, "_ZN28CPedDamageResponseCalculator21ComputeDamageResponseEP4CPedR18CPedDamageResponseb");
    HOOKSYM(PlayerPed_ProcessControl, h, "_ZN10CPlayerPed14ProcessControlEv");
}
