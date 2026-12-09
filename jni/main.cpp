#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(local.groveraids, PoliceGroveStreetRaids, 1.1, user)

// ===================== CONFIGURACAO =====================
#define RAID_INTERVAL_MS  45000  // Intervalo entre invasoes (ms)
#define RAID_DURATION_MS  50000  // Duracao maxima da invasao (ms)
#define STAT_RESPECT      64
// ========================================================

static void* g_lib = nullptr;
#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

struct Vec3 { float x, y, z; };

typedef bool    (*IsOnMission_t)();
typedef uint8_t (*IsAlive_t)(void* ped);
typedef void    (*GiveWeapon_t)(void* ped, int weap, uint32_t ammo, bool likeUnused);
typedef void    (*SetCurWeapon_t)(void* ped, int weap);
typedef void    (*RequestModel_t)(int model, int flags);
typedef void    (*LoadModels_t)(bool onlyPriority);
typedef void*   (*CreateCar_t)(int modelId, Vec3 pos, uint8_t bMissionCar);
typedef void*   (*PedNew_t)(unsigned size);
typedef void*   (*CopPedCtor_t)(void* self, int copType);
typedef void    (*WorldAdd_t)(void* ent);
typedef void    (*AddCriminal_t)(void* cop, void* ped);
typedef void    (*FindNthNode_t)(void* paths, Vec3 pos, uint8_t nodeType, float maxDist, bool ignOff, bool ignWater, int nth, bool boats, bool unk, uint32_t* outNode);
typedef void    (*FindNodeCoors_t)(Vec3* sretOut, void* paths, uint32_t nodeAddr, bool* outOk);
typedef void*   (*TaskNew_t)(unsigned size);
typedef void    (*SetTask_t)(void* taskMgr, void* task, int priority, bool force);
typedef void*   (*FindTask_t)(void* taskMgr, int taskType);
typedef void*   (*SetInDrvCtor_t)(void* self, void* veh, void* lineUp);
typedef bool    (*SetInDrvProc_t)(void* self, void* ped);
typedef void*   (*SetInPassCtor_t)(void* self, void* veh, int door, void* lineUp);
typedef bool    (*SetInPassProc_t)(void* self, void* ped);
typedef void*   (*DriveToCtor_t)(void* self, void* veh, const Vec3& target, float speed, int u1, int model, float rad, int style);
typedef void*   (*LeaveCarCtor_t)(void* self, void* veh, int door, int delay, bool sensible, bool force);
typedef void*   (*KillPedCtor_t)(void* self, void* target, int time, uint32_t f1, uint32_t f2, uint32_t f3, int unk);
typedef void    (*AddMsgJumpQ_t)(const char* key, uint16_t* text, uint32_t timeMs, uint16_t flag, bool prevBrief);
typedef void    (*StatMod_t)(uint16_t stat, float amount);

static IsOnMission_t   ScriptsOnMission;
static IsAlive_t       PedIsAlive;
static GiveWeapon_t    PedGiveWeapon;
static SetCurWeapon_t  PedSetCurrentWeapon;
static RequestModel_t  StreamRequestModel;
static LoadModels_t    StreamLoadAll;
static CreateCar_t     CarCtrlCreateCar;
static PedNew_t        PedNew;
static CopPedCtor_t    CopPedCtor;
static WorldAdd_t      WorldAdd;
static AddCriminal_t   CopAddCriminal;
static FindNthNode_t   PathFindNthNode;
static FindNodeCoors_t PathFindNodeCoors;
static TaskNew_t       TaskNew;
static SetTask_t       TaskMgrSetTask;
static FindTask_t      TaskMgrFindActive;
static SetInDrvCtor_t  SetInDrvCtor;
static SetInDrvProc_t  SetInDrvProc;
static SetInPassCtor_t SetInPassCtor;
static SetInPassProc_t SetInPassProc;
static DriveToCtor_t   DriveToCtor;
static LeaveCarCtor_t  LeaveCarCtor;
static KillPedCtor_t   KillPedCtor;
static AddMsgJumpQ_t   MessagesAddJumpQ;
static StatMod_t       StatsIncrement;
static StatMod_t       StatsDecrement;

static void*     g_thePaths = nullptr;
static uint32_t* g_timeMs   = nullptr;
static uint8_t** g_pedPool  = nullptr;
static uint8_t** g_vehPool  = nullptr;

static const Vec3 GROVE_CENTER = { 2495.0f, -1668.0f, 13.3f };

enum RaidState { RAID_IDLE = 0, RAID_DRIVING, RAID_COMBAT };
struct Unit { void* veh; void* drv; void* pass; };

struct RaidManager
{
    int      state;
    Unit     units[4]; // 3 viaturas + 1 caminhao SWAT
    uint32_t startMs;
    uint32_t arriveDeadlineMs;
    uint32_t nextAllowedMs;
    uint32_t lastTickMs;
};

static RaidManager g_raid = {};

static void Notify(const char* txt)
{
    if(!MessagesAddJumpQ) return;
    uint16_t wide[96];
    int i = 0;
    for(; txt[i] && i < 95; ++i) wide[i] = (uint16_t)(uint8_t)txt[i];
    wide[i] = 0;
    MessagesAddJumpQ("GRVRAID", wide, 3000, 0, false);
}

static void GetPos(void* ent, Vec3* out)
{
    uint8_t* e = (uint8_t*)ent;
    uint8_t* m = *(uint8_t**)(e + 0x14);
    const float* p = m ? (const float*)(m + 0x30) : (const float*)(e + 4);
    out->x = p[0]; out->y = p[1]; out->z = p[2];
}

static float Dist2(const Vec3& a, const Vec3& b)
{
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

static bool IsValidPed(void* target)
{
    if(!target || !g_pedPool || !*g_pedPool) return false;
    uint8_t* pool = *g_pedPool;
    uint8_t* obj = *(uint8_t**)(pool + 0);
    uint8_t* flg = *(uint8_t**)(pool + 4);
    int sz = *(int*)(pool + 8);
    if(!obj || !flg || sz <= 0) return false;
    if(sz > 140) sz = 140;
    for(int i = 0; i < sz; ++i)
    {
        if(flg[i] & 0x80) continue;
        if(obj + (size_t)i * 0x7CC == target) return PedIsAlive(target) != 0;
    }
    return false;
}

static bool IsValidVeh(void* target)
{
    if(!target || !g_vehPool || !*g_vehPool) return false;
    uint8_t* pool = *g_vehPool;
    uint8_t* obj = *(uint8_t**)(pool + 0);
    uint8_t* flg = *(uint8_t**)(pool + 4);
    int sz = *(int*)(pool + 8);
    if(!obj || !flg || sz <= 0) return false;
    if(sz > 110) sz = 110;
    for(int i = 0; i < sz; ++i)
    {
        if(flg[i] & 0x80) continue;
        if(obj + (size_t)i * 0xA2C == target) return true;
    }
    return false;
}

static void SetPrimaryTask(void* ped, void* task)
{
    if(!ped || !task) return;
    void* intel = *(void**)((uint8_t*)ped + 0x440);
    if(!intel) return;
    TaskMgrSetTask((uint8_t*)intel + 4, task, 3, false);
}

static void* SpawnCop(int copType, int weap, uint32_t ammo)
{
    void* cop = PedNew(0x7CC);
    if(!cop) return nullptr;
    CopPedCtor(cop, copType);
    WorldAdd(cop);
    PedGiveWeapon(cop, weap, ammo, true);
    PedSetCurrentWeapon(cop, weap);
    return cop;
}

static Unit SpawnUnit(int vehModel, int copType, int w1, int w2, int nthNode, float offX, float offY)
{
    Unit u = {};
    Vec3 spawnPos = { GROVE_CENTER.x + offX, GROVE_CENTER.y + offY, GROVE_CENTER.z + 0.5f };

    if(g_thePaths && PathFindNthNode && PathFindNodeCoors)
    {
        uint32_t nodeAddr = 0;
        PathFindNthNode(g_thePaths, GROVE_CENTER, 0, 140.0f, false, true, nthNode, false, false, &nodeAddr);
        if(nodeAddr)
        {
            Vec3 nodePos = {};
            bool ok = false;
            PathFindNodeCoors(&nodePos, g_thePaths, nodeAddr, &ok);
            if(ok) { spawnPos = nodePos; spawnPos.z += 0.5f; }
        }
    }

    u.veh = CarCtrlCreateCar(vehModel, spawnPos, 1);
    if(!u.veh) return u;
    *(uint8_t*)((uint8_t*)u.veh + 0x431) |= 0x80; // sirene ligada

    u.drv  = SpawnCop(copType, w1, 180);
    u.pass = SpawnCop(copType, w2, 180);

    if(u.drv)
    {
        void* sit = TaskNew(0x40);
        if(sit) { SetInDrvCtor(sit, u.veh, nullptr); SetInDrvProc(sit, u.drv); }
        void* drv = TaskNew(0x80);
        if(drv) { DriveToCtor(drv, u.veh, GROVE_CENTER, 20.0f, 0, -1, 0, 2); SetPrimaryTask(u.drv, drv); }
    }
    if(u.pass)
    {
        void* sit = TaskNew(0x40);
        if(sit) { SetInPassCtor(sit, u.veh, 0, nullptr); SetInPassProc(sit, u.pass); }
    }
    return u;
}

static int CountAliveGroveNearCenter()
{
    if(!g_pedPool || !*g_pedPool) return 0;
    uint8_t* pool = *g_pedPool;
    uint8_t* obj = *(uint8_t**)(pool + 0);
    uint8_t* flg = *(uint8_t**)(pool + 4);
    int sz = *(int*)(pool + 8);
    if(!obj || !flg || sz <= 0) return 0;
    if(sz > 140) sz = 140;

    int count = 0;
    for(int i = 0; i < sz; ++i)
    {
        if(flg[i] & 0x80) continue;
        uint8_t* ped = obj + (size_t)i * 0x7CC;
        if(*(int*)(ped + 0x59C) != 8 || !PedIsAlive(ped)) continue;
        Vec3 pp; GetPos(ped, &pp);
        if(Dist2(pp, GROVE_CENTER) <= 55.0f * 55.0f) ++count;
    }
    return count;
}

static void StartRaid(uint32_t now)
{
    if(!StreamRequestModel || !StreamLoadAll || !CarCtrlCreateCar || !PedNew || !CopPedCtor) return;

    StreamRequestModel(596, 2); // copcarla
    StreamRequestModel(427, 2); // enforcer (caminhao SWAT)
    StreamRequestModel(280, 2); // lapd1
    StreamRequestModel(285, 2); // swat
    StreamRequestModel(346, 2); // 9mm
    StreamRequestModel(349, 2); // shotgun
    StreamRequestModel(353, 2); // MP5
    StreamRequestModel(356, 2); // M4
    StreamLoadAll(false);

    g_raid.units[0] = SpawnUnit(596, 0, 22, 25,  9, -55.0f,  10.0f);
    g_raid.units[1] = SpawnUnit(596, 0, 22, 25, 14, -65.0f, -15.0f);
    g_raid.units[2] = SpawnUnit(596, 0, 22, 25, 19, -75.0f,  20.0f);
    g_raid.units[3] = SpawnUnit(427, 4, 29, 31, 24, -85.0f, -25.0f); // SWAT

    bool anySpawned = false;
    for(int k = 0; k < 4; ++k) if(g_raid.units[k].veh) anySpawned = true;
    if(!anySpawned) { g_raid.nextAllowedMs = now + 10000; return; }

    g_raid.state = RAID_DRIVING;
    g_raid.startMs = now;
    g_raid.arriveDeadlineMs = now + 15000;
    Notify("POLICE RAID IN PROGRESS!");
}

static void EndRaid(uint32_t now, bool policeDefeated, void* playerPed)
{
    g_raid.state = RAID_IDLE;
    g_raid.nextAllowedMs = now + RAID_INTERVAL_MS;

    if(policeDefeated)
    {
        if(StatsIncrement) StatsIncrement(STAT_RESPECT, 50.0f);
        Notify("GROVE DEFENDED! +RESPECT");
        return;
    }

    int aliveGrove = CountAliveGroveNearCenter();
    Vec3 cjPos; GetPos(playerPed, &cjPos);
    bool cjFar = (Dist2(cjPos, GROVE_CENTER) > 65.0f * 65.0f);

    if(aliveGrove == 0 || cjFar)
    {
        if(StatsDecrement) StatsDecrement(STAT_RESPECT, 50.0f);
        Notify("GROVE LOST! -RESPECT");
    }
    else
    {
        Notify("POLICE OPERATION ENDED!");
    }
}

static void OrderExitCar(void* cop, void* veh)
{
    if(!IsValidPed(cop) || !IsValidVeh(veh)) return;
    if(!*(void**)((uint8_t*)cop + 0x590)) return;
    void* t = TaskNew(0x60);
    if(t) { LeaveCarCtor(t, veh, 0, 0, true, false); SetPrimaryTask(cop, t); }
}

static void CoordinateShootout()
{
    if(!g_pedPool || !*g_pedPool) return;
    uint8_t* pool = *g_pedPool;
    uint8_t* obj = *(uint8_t**)(pool + 0);
    uint8_t* flg = *(uint8_t**)(pool + 4);
    int sz = *(int*)(pool + 8);
    if(!obj || !flg || sz <= 0) return;
    if(sz > 140) sz = 140;

    void* cops[24];  int nCops = 0;
    void* grove[24]; int nGrove = 0;

    for(int i = 0; i < sz; ++i)
    {
        if(flg[i] & 0x80) continue;
        uint8_t* ped = obj + (size_t)i * 0x7CC;
        if(*(void**)(ped + 0x590) || !PedIsAlive(ped)) continue;

        Vec3 pp; GetPos(ped, &pp);
        if(Dist2(pp, GROVE_CENTER) > 55.0f * 55.0f) continue;

        int pt = *(int*)(ped + 0x59C);
        if(pt == 6 && nCops < 24) cops[nCops++] = ped;
        else if(pt == 8 && nGrove < 24) grove[nGrove++] = ped;
    }

    if(nCops == 0 || nGrove == 0) return;

    for(int i = 0; i < nCops; ++i)
    {
        uint8_t* intel = *(uint8_t**)((uint8_t*)cops[i] + 0x440);
        if(!intel || TaskMgrFindActive(intel + 4, 1000)) continue;

        Vec3 cp; GetPos(cops[i], &cp);
        void* best = nullptr; float bestD2 = 60.0f * 60.0f;
        for(int j = 0; j < nGrove; ++j)
        {
            Vec3 gp; GetPos(grove[j], &gp);
            float d2 = Dist2(cp, gp);
            if(d2 < bestD2) { bestD2 = d2; best = grove[j]; }
        }
        if(best)
        {
            if(CopAddCriminal) CopAddCriminal(cops[i], best);
            void* kt = TaskNew(0x90);
            if(kt) { KillPedCtor(kt, best, 0, 0, 0, 0, -1); SetPrimaryTask(cops[i], kt); }
        }
    }

    for(int i = 0; i < nGrove; ++i)
    {
        uint8_t* intel = *(uint8_t**)((uint8_t*)grove[i] + 0x440);
        if(!intel || TaskMgrFindActive(intel + 4, 1000)) continue;

        Vec3 gp; GetPos(grove[i], &gp);
        void* best = nullptr; float bestD2 = 60.0f * 60.0f;
        for(int j = 0; j < nCops; ++j)
        {
            Vec3 cp; GetPos(cops[j], &cp);
            float d2 = Dist2(gp, cp);
            if(d2 < bestD2) { bestD2 = d2; best = cops[j]; }
        }
        if(best)
        {
            void* kt = TaskNew(0x90);
            if(kt) { KillPedCtor(kt, best, 0, 0, 0, 0, -1); SetPrimaryTask(grove[i], kt); }
        }
    }
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);

    if(!g_timeMs) return;
    uint32_t now = *g_timeMs;
    if((now - g_raid.lastTickMs) < 700) return;
    g_raid.lastTickMs = now;

    if(ScriptsOnMission && ScriptsOnMission())
    {
        if(g_raid.state != RAID_IDLE) g_raid.state = RAID_IDLE;
        return;
    }

    if(g_raid.state == RAID_IDLE)
    {
        if(now < g_raid.nextAllowedMs) return;
        Vec3 cjPos; GetPos(self, &cjPos);
        if(Dist2(cjPos, GROVE_CENTER) <= 160.0f * 160.0f)
            StartRaid(now);
        return;
    }

    if(g_raid.state == RAID_DRIVING)
    {
        bool arrived = (now >= g_raid.arriveDeadlineMs);
        for(int k = 0; k < 4; ++k)
        {
            if(!IsValidVeh(g_raid.units[k].veh)) continue;
            Vec3 vp; GetPos(g_raid.units[k].veh, &vp);
            if(Dist2(vp, GROVE_CENTER) <= 24.0f * 24.0f) arrived = true;
        }
        if(arrived)
        {
            for(int k = 0; k < 4; ++k)
            {
                OrderExitCar(g_raid.units[k].drv, g_raid.units[k].veh);
                OrderExitCar(g_raid.units[k].pass, g_raid.units[k].veh);
            }
            g_raid.state = RAID_COMBAT;
            Notify("POLICE UNITS ARRIVED AT GROVE STREET!");
        }
        return;
    }

    if(g_raid.state == RAID_COMBAT)
    {
        bool anyCopAlive = false;
        for(int k = 0; k < 4; ++k)
            if(IsValidPed(g_raid.units[k].drv) || IsValidPed(g_raid.units[k].pass))
                anyCopAlive = true;

        if(!anyCopAlive)
        {
            EndRaid(now, true, self);
            return;
        }
        if((now - g_raid.startMs) >= RAID_DURATION_MS)
        {
            EndRaid(now, false, self);
            return;
        }
        CoordinateShootout();
    }
}

extern "C" void OnModLoad()
{
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(ScriptsOnMission,   "_ZN11CTheScripts18IsPlayerOnAMissionEv");
    SYM(PedIsAlive,         "_ZNK4CPed7IsAliveEv");
    SYM(PedGiveWeapon,      "_ZN4CPed10GiveWeaponE11eWeaponTypejb");
    SYM(PedSetCurrentWeapon,"_ZN4CPed16SetCurrentWeaponE11eWeaponType");
    SYM(StreamRequestModel, "_ZN10CStreaming12RequestModelEii");
    SYM(StreamLoadAll,      "_ZN10CStreaming22LoadAllRequestedModelsEb");
    SYM(CarCtrlCreateCar,   "_ZN8CCarCtrl18CreateCarForScriptEi7CVectorh");
    SYM(PedNew,             "_ZN4CPednwEj");
    SYM(CopPedCtor,         "_ZN7CCopPedC1E8eCopType");
    SYM(WorldAdd,           "_ZN6CWorld3AddEP7CEntity");
    SYM(CopAddCriminal,     "_ZN7CCopPed17AddCriminalToKillEP4CPed");
    SYM(PathFindNthNode,    "_ZN9CPathFind25FindNthNodeClosestToCoorsE7CVectorhfbbibbP12CNodeAddress");
    SYM(PathFindNodeCoors,  "_ZN9CPathFind22FindNodeCoorsForScriptE12CNodeAddressPb");
    SYM(TaskNew,            "_ZN5CTasknwEj");
    SYM(TaskMgrSetTask,     "_ZN12CTaskManager7SetTaskEP5CTaskib");
    SYM(TaskMgrFindActive,  "_ZNK12CTaskManager20FindActiveTaskByTypeEi");
    SYM(SetInDrvCtor,       "_ZN30CTaskSimpleCarSetPedInAsDriverC1EP8CVehicleP28CTaskUtilityLineUpPedWithCar");
    SYM(SetInDrvProc,       "_ZN30CTaskSimpleCarSetPedInAsDriver10ProcessPedEP4CPed");
    SYM(SetInPassCtor,      "_ZN33CTaskSimpleCarSetPedInAsPassengerC1EP8CVehicleiP28CTaskUtilityLineUpPedWithCar");
    SYM(SetInPassProc,      "_ZN33CTaskSimpleCarSetPedInAsPassenger10ProcessPedEP4CPed");
    SYM(DriveToCtor,        "_ZN24CTaskComplexDriveToPointC1EP8CVehicleRK7CVectorfiifi");
    SYM(LeaveCarCtor,       "_ZN20CTaskComplexLeaveCarC1EP8CVehicleiibb");
    SYM(KillPedCtor,        "_ZN25CTaskComplexKillPedOnFootC1EP4CPedijjji");
    SYM(MessagesAddJumpQ,   "_ZN9CMessages15AddMessageJumpQEPKcPtjtb");
    SYM(StatsIncrement,     "_ZN6CStats13IncrementStatEtf");
    SYM(StatsDecrement,     "_ZN6CStats13DecrementStatEtf");

    g_thePaths = (void*)aml->GetSym(g_lib, "ThePaths");
    SYM(g_timeMs,  "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool, "_ZN6CPools11ms_pPedPoolE");
    SYM(g_vehPool, "_ZN6CPools15ms_pVehiclePoolE");

    HOOK(PlayerPed_ProcessControl, aml->GetSym(g_lib, "_ZN10CPlayerPed14ProcessControlEv"));
}
