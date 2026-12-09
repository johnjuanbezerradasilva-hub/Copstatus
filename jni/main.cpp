#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(local.policeinv, PoliceInvestigation, 1.2, user)

static void* g_lib = nullptr;
#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

struct Vec3 { float x, y, z; };

typedef bool    (*IsOnMission_t)();
typedef void*   (*FindPlayerWanted_t)(int playerId);
typedef uint8_t (*IsAlive_t)(void* ped);
typedef void    (*PedSay_t)(void* ped, uint16_t phrase, uint32_t delay, float prob, uint8_t overrideSil, uint8_t forceAudible, uint8_t frontEnd);
typedef void    (*GiveWeapon_t)(void* ped, int weap, uint32_t ammo, bool likeUnused);
typedef void    (*SetCurWeapon_t)(void* ped, int weap);
typedef void    (*RequestModel_t)(int model, int flags);
typedef void    (*LoadModels_t)(bool onlyPriority);
typedef void*   (*CreateCar_t)(int modelId, Vec3 pos, uint8_t bMissionCar);
typedef void*   (*PedNew_t)(unsigned size);
typedef void*   (*CopPedCtor_t)(void* self, int copType);
typedef void    (*WorldAdd_t)(void* ent);
typedef void    (*FindNthNode_t)(void* paths, Vec3 pos, uint8_t nodeType, float maxDist, bool ignOff, bool ignWater, int nth, bool boats, bool unk, uint32_t* outNode);
typedef void    (*FindNodeCoors_t)(Vec3* sretOut, void* paths, uint32_t nodeAddr, bool* outOk);
typedef void*   (*TaskNew_t)(unsigned size);
typedef void    (*SetTask_t)(void* taskMgr, void* task, int priority, bool force);
typedef void*   (*GetActiveTask_t)(void* taskMgr);
typedef void*   (*SetInDrvCtor_t)(void* self, void* veh, void* lineUp);
typedef bool    (*SetInDrvProc_t)(void* self, void* ped);
typedef void*   (*SetInPassCtor_t)(void* self, void* veh, int door, void* lineUp);
typedef bool    (*SetInPassProc_t)(void* self, void* ped);
typedef void*   (*DriveToCtor_t)(void* self, void* veh, const Vec3& target, float speed, int u1, int model, float rad, int style);
typedef void*   (*LeaveCarCtor_t)(void* self, void* veh, int door, int delay, bool sensible, bool force);
typedef void*   (*RunAnimCtor_t)(void* self, const char* anim, const char* ifp, int flags, float blend, int timeMs, bool noInt, bool seq, bool off, bool hold);
typedef void*   (*TurnFaceCtor_t)(void* self, void* target, float angle, float f2);
typedef void*   (*GoToPointCtor_t)(void* self, int moveState, const Vec3& pos, float radius, float f2, bool b1, bool b2);
typedef void    (*AddMsgJumpQ_t)(const char* key, uint16_t* text, uint32_t timeMs, uint16_t flag, bool prevBrief);

static IsOnMission_t      ScriptsOnMission;
static FindPlayerWanted_t FindPlayerWanted;
static IsAlive_t          PedIsAlive;
static PedSay_t           PedSay;
static GiveWeapon_t       PedGiveWeapon;
static SetCurWeapon_t     PedSetCurrentWeapon;
static RequestModel_t     StreamRequestModel;
static LoadModels_t       StreamLoadAll;
static CreateCar_t        CarCtrlCreateCar;
static PedNew_t           PedNew;
static CopPedCtor_t       CopPedCtor;
static WorldAdd_t         WorldAdd;
static FindNthNode_t      PathFindNthNode;
static FindNodeCoors_t    PathFindNodeCoors;
static TaskNew_t          TaskNew;
static SetTask_t          TaskMgrSetTask;
static GetActiveTask_t    TaskMgrGetActive;
static SetInDrvCtor_t     SetInDrvCtor;
static SetInDrvProc_t     SetInDrvProc;
static SetInPassCtor_t    SetInPassCtor;
static SetInPassProc_t    SetInPassProc;
static DriveToCtor_t      DriveToCtor;
static LeaveCarCtor_t     LeaveCarCtor;
static RunAnimCtor_t      RunAnimCtor;
static TurnFaceCtor_t     TurnFaceCtor;
static GoToPointCtor_t    GoToPointCtor;
static AddMsgJumpQ_t      MessagesAddJumpQ;

static void*     g_thePaths = nullptr;
static uint32_t* g_timeMs   = nullptr;
static uint8_t** g_pedPool  = nullptr;
static uint8_t** g_vehPool  = nullptr;

enum InvState { INV_NONE = 0, INV_DRIVING, INV_EXITING, INV_SCENE, INV_WITNESS, INV_VEHICLE };

struct Unit { void* veh; void* drv; void* pass; };

struct Investigation
{
    bool     active;
    int      state;
    Vec3     scenePos;
    Unit     units[2];
    void*    witness;
    void*    suspectVeh;
    uint32_t startMs;
    uint32_t nextStepMs;
};

static Investigation g_inv = {};
static bool g_pendingSpawn = false;
static Vec3 g_pendingPos = {};
static uint32_t g_lastGunshotMs = 0;
static uint32_t g_lastTickMs = 0;
static uint32_t g_lastNotifyMs = 0;

static void Notify(const char* txt)
{
    if(!MessagesAddJumpQ || !g_timeMs) return;
    uint32_t now = *g_timeMs;
    if(g_lastNotifyMs && (now - g_lastNotifyMs) < 2500) return;
    g_lastNotifyMs = now;

    uint16_t wide[96];
    int i = 0;
    for(; txt[i] && i < 95; ++i) wide[i] = (uint16_t)(uint8_t)txt[i];
    wide[i] = 0;
    MessagesAddJumpQ("POLINV", wide, 2500, 0, false);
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
    uint8_t* objects = *(uint8_t**)(pool + 0);
    uint8_t* flags   = *(uint8_t**)(pool + 4);
    int size         = *(int*)(pool + 8);
    if(!objects || !flags || size <= 0) return false;
    if(size > 140) size = 140;

    for(int i = 0; i < size; ++i)
    {
        if(flags[i] & 0x80) continue;
        if(objects + (size_t)i * 0x7CC == target) return PedIsAlive(target) != 0;
    }
    return false;
}

static bool IsValidVeh(void* target)
{
    if(!target || !g_vehPool || !*g_vehPool) return false;
    uint8_t* pool = *g_vehPool;
    uint8_t* objects = *(uint8_t**)(pool + 0);
    uint8_t* flags   = *(uint8_t**)(pool + 4);
    int size         = *(int*)(pool + 8);
    if(!objects || !flags || size <= 0) return false;
    if(size > 110) size = 110;

    for(int i = 0; i < size; ++i)
    {
        if(flags[i] & 0x80) continue;
        if(objects + (size_t)i * 0xA2C == target) return true;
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

static bool IsPedIdle(void* ped)
{
    void* intel = *(void**)((uint8_t*)ped + 0x440);
    if(!intel) return false;
    return TaskMgrGetActive((uint8_t*)intel + 4) == nullptr;
}

static void* SpawnArmedCop(int weap, uint32_t ammo)
{
    void* cop = PedNew(0x7CC);
    if(!cop) return nullptr;
    CopPedCtor(cop, 0);
    WorldAdd(cop);
    PedGiveWeapon(cop, weap, ammo, true);
    PedSetCurrentWeapon(cop, weap);
    return cop;
}

static Unit SpawnPoliceUnit(const Vec3& scenePos, int nthNode, float offX, float offY)
{
    Unit u = {};
    Vec3 spawnPos = { scenePos.x + offX, scenePos.y + offY, scenePos.z + 1.0f };

    if(g_thePaths && PathFindNthNode && PathFindNodeCoors)
    {
        uint32_t nodeAddr = 0;
        PathFindNthNode(g_thePaths, scenePos, 0, 120.0f, false, true, nthNode, false, false, &nodeAddr);
        if(nodeAddr)
        {
            Vec3 nodePos = {};
            bool ok = false;
            PathFindNodeCoors(&nodePos, g_thePaths, nodeAddr, &ok);
            if(ok) { spawnPos = nodePos; spawnPos.z += 0.5f; }
        }
    }

    u.veh = CarCtrlCreateCar(596, spawnPos, 1);
    if(!u.veh) return u;

    *(uint8_t*)((uint8_t*)u.veh + 0x431) |= 0x80; // sirene ligada

    u.drv  = SpawnArmedCop(22, 150); // Pistola 9mm
    u.pass = SpawnArmedCop(25, 40);  // Shotgun

    if(u.drv)
    {
        void* sit = TaskNew(0x40);
        if(sit) { SetInDrvCtor(sit, u.veh, nullptr); SetInDrvProc(sit, u.drv); }
        void* drvTask = TaskNew(0x80);
        if(drvTask) { DriveToCtor(drvTask, u.veh, scenePos, 20.0f, 0, -1, 0, 2); SetPrimaryTask(u.drv, drvTask); }
    }
    if(u.pass)
    {
        void* sit = TaskNew(0x40);
        if(sit) { SetInPassCtor(sit, u.veh, 0, nullptr); SetInPassProc(sit, u.pass); }
    }
    return u;
}

static void LaunchDispatch(const Vec3& pos)
{
    if(!StreamRequestModel || !StreamLoadAll || !CarCtrlCreateCar || !PedNew || !CopPedCtor) return;

    StreamRequestModel(596, 2); // copcarla
    StreamRequestModel(280, 2); // lapd1
    StreamRequestModel(346, 2); // 9mm
    StreamRequestModel(349, 2); // shotgun
    StreamLoadAll(false);

    g_inv = {};
    g_inv.active = true;
    g_inv.state = INV_DRIVING;
    g_inv.scenePos = pos;
    g_inv.startMs = *g_timeMs;
    g_inv.nextStepMs = g_inv.startMs + 14000;

    g_inv.units[0] = SpawnPoliceUnit(pos, 7, 35.0f, 15.0f);
    g_inv.units[1] = SpawnPoliceUnit(pos, 13, -35.0f, -15.0f);

    if(!g_inv.units[0].veh && !g_inv.units[1].veh) { g_inv.active = false; return; }

    if(g_pedPool && *g_pedPool)
    {
        uint8_t* pool = *g_pedPool;
        uint8_t* obj = *(uint8_t**)(pool + 0);
        uint8_t* flg = *(uint8_t**)(pool + 4);
        int sz = *(int*)(pool + 8);
        if(sz > 140) sz = 140;
        float bestD2 = 20.0f * 20.0f;
        for(int i = 0; i < sz; ++i)
        {
            if(flg[i] & 0x80) continue;
            uint8_t* ped = obj + (size_t)i * 0x7CC;
            int pt = *(int*)(ped + 0x59C);
            if((pt == 4 || pt == 5) && !*(void**)(ped + 0x590) && PedIsAlive(ped))
            {
                Vec3 pp; GetPos(ped, &pp);
                float d2 = Dist2(pp, pos);
                if(d2 < bestD2) { bestD2 = d2; g_inv.witness = ped; }
            }
        }
    }

    if(g_vehPool && *g_vehPool)
    {
        uint8_t* vp = *g_vehPool;
        uint8_t* vo = *(uint8_t**)(vp + 0);
        uint8_t* vf = *(uint8_t**)(vp + 4);
        int vs = *(int*)(vp + 8);
        if(vs > 110) vs = 110;
        float bestD2 = 16.0f * 16.0f;
        for(int i = 0; i < vs; ++i)
        {
            if(vf[i] & 0x80) continue;
            uint8_t* v = vo + (size_t)i * 0xA2C;
            if(v == g_inv.units[0].veh || v == g_inv.units[1].veh) continue;
            Vec3 vpPos; GetPos(v, &vpPos);
            float d2 = Dist2(vpPos, pos);
            if(d2 < bestD2) { bestD2 = d2; g_inv.suspectVeh = v; }
        }
    }

    Notify("Police investigation started.");
}

static void OrderExitCar(void* cop, void* veh)
{
    if(!IsValidPed(cop) || !IsValidVeh(veh)) return;
    if(!*(void**)((uint8_t*)cop + 0x590)) return;
    void* t = TaskNew(0x60);
    if(t) { LeaveCarCtor(t, veh, 0, 0, true, false); SetPrimaryTask(cop, t); }
}

DECL_HOOKv(ComputeDamageResponse, void* self, void* victim, void* dmgResp, bool bUnk)
{
    ComputeDamageResponse(self, victim, dmgResp, bUnk);

    if(!g_timeMs || !self) return;
    int weap = *(int*)((uint8_t*)self + 0x08);
    if(weap >= 22 && weap <= 38) g_lastGunshotMs = *g_timeMs;
}

DECL_HOOKv(EventDamage_ComputeDeathAnim, void* self, void* victim, bool bUnk)
{
    EventDamage_ComputeDeathAnim(self, victim, bUnk);

    if(!victim || !g_timeMs || g_inv.active || g_pendingSpawn) return;
    if(ScriptsOnMission && ScriptsOnMission()) return;

    int pt = *(int*)((uint8_t*)victim + 0x59C);
    if(pt == 0 || pt == 6) return;

    if((*g_timeMs - g_lastGunshotMs) > 1500) return;

    GetPos(victim, &g_pendingPos);
    g_pendingSpawn = true;
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);

    if(!g_timeMs) return;
    uint32_t now = *g_timeMs;

    if(g_pendingSpawn)
    {
        g_pendingSpawn = false;
        LaunchDispatch(g_pendingPos);
        return;
    }

    if(!g_inv.active || (now - g_lastTickMs) < 500) return;
    g_lastTickMs = now;

    if(ScriptsOnMission && ScriptsOnMission()) { g_inv.active = false; return; }
    if((now - g_inv.startMs) >= 42000)
    {
        g_inv.active = false;
        Notify("Investigation completed.");
        return;
    }

    void* leadCop = IsValidPed(g_inv.units[0].drv) ? g_inv.units[0].drv :
                    (IsValidPed(g_inv.units[1].drv) ? g_inv.units[1].drv : nullptr);
    if(!leadCop) { g_inv.active = false; return; }

    if(g_inv.state == INV_DRIVING)
    {
        bool anyClose = (now >= g_inv.nextStepMs);
        for(int k = 0; k < 2; ++k)
        {
            if(!IsValidVeh(g_inv.units[k].veh)) continue;
            Vec3 vp; GetPos(g_inv.units[k].veh, &vp);
            if(Dist2(vp, g_inv.scenePos) <= 16.0f * 16.0f) anyClose = true;
        }
        if(anyClose)
        {
            for(int k = 0; k < 2; ++k)
            {
                OrderExitCar(g_inv.units[k].drv, g_inv.units[k].veh);
                OrderExitCar(g_inv.units[k].pass, g_inv.units[k].veh);
            }
            g_inv.state = INV_EXITING;
            g_inv.nextStepMs = now + 3500;
        }
    }
    else if(g_inv.state == INV_EXITING && now >= g_inv.nextStepMs)
    {
        g_inv.state = INV_SCENE;
        g_inv.nextStepMs = now + 6000;
        for(int k = 0; k < 2; ++k)
        {
            void* cops[2] = { g_inv.units[k].drv, g_inv.units[k].pass };
            for(int c = 0; c < 2; ++c)
            {
                if(!IsValidPed(cops[c]) || *(void**)((uint8_t*)cops[c] + 0x590)) continue;
                void* go = TaskNew(0x60);
                if(go) { GoToPointCtor(go, 4, g_inv.scenePos, 2.5f, 0.5f, false, false); SetPrimaryTask(cops[c], go); }
            }
        }
        Notify("Police investigating suspicious activity.");
    }
    else if(g_inv.state == INV_SCENE && now >= g_inv.nextStepMs)
    {
        if(IsPedIdle(leadCop))
        {
            void* anim = TaskNew(0x80);
            if(anim) { RunAnimCtor(anim, "roadcross", "PED", 4, 4.0f, 3500, false, false, false, false); SetPrimaryTask(leadCop, anim); }
        }
        if(IsValidPed(g_inv.witness))
        {
            g_inv.state = INV_WITNESS;
            g_inv.nextStepMs = now + 5500;
            void* cop2 = IsValidPed(g_inv.units[0].pass) ? g_inv.units[0].pass : leadCop;
            if(IsPedIdle(cop2))
            {
                void* turn = TaskNew(0x40);
                if(turn) { TurnFaceCtor(turn, g_inv.witness, 0.0f, 0.2f); SetPrimaryTask(cop2, turn); }
                void* anim = TaskNew(0x80);
                if(anim) { RunAnimCtor(anim, "factalk", "PED", 4, 4.0f, 3500, false, false, false, false); SetPrimaryTask(cop2, anim); }
                if(PedSay) PedSay(cop2, 42, 0, 1.0f, 0, 0, 0);
            }
        }
        else if(IsValidVeh(g_inv.suspectVeh))
        {
            g_inv.state = INV_VEHICLE;
            g_inv.nextStepMs = now + 5000;
            Vec3 vp; GetPos(g_inv.suspectVeh, &vp);
            void* go = TaskNew(0x60);
            if(go) { GoToPointCtor(go, 4, vp, 3.0f, 0.5f, false, false); SetPrimaryTask(leadCop, go); }
        }
        else
        {
            g_inv.active = false;
            Notify("Investigation completed.");
        }
    }
    else if((g_inv.state == INV_WITNESS || g_inv.state == INV_VEHICLE) && now >= g_inv.nextStepMs)
    {
        g_inv.active = false;
        Notify("Investigation completed.");
    }
}

extern "C" void OnModLoad()
{
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(ScriptsOnMission,   "_ZN11CTheScripts18IsPlayerOnAMissionEv");
    SYM(FindPlayerWanted,   "_Z16FindPlayerWantedi");
    SYM(PedIsAlive,         "_ZNK4CPed7IsAliveEv");
    SYM(PedSay,             "_ZN4CPed3SayEtjfhhh");
    SYM(PedGiveWeapon,      "_ZN4CPed10GiveWeaponE11eWeaponTypejb");
    SYM(PedSetCurrentWeapon,"_ZN4CPed16SetCurrentWeaponE11eWeaponType");
    SYM(StreamRequestModel, "_ZN10CStreaming12RequestModelEii");
    SYM(StreamLoadAll,      "_ZN10CStreaming22LoadAllRequestedModelsEb");
    SYM(CarCtrlCreateCar,   "_ZN8CCarCtrl18CreateCarForScriptEi7CVectorh");
    SYM(PedNew,             "_ZN4CPednwEj");
    SYM(CopPedCtor,         "_ZN7CCopPedC1E8eCopType");
    SYM(WorldAdd,           "_ZN6CWorld3AddEP7CEntity");
    SYM(PathFindNthNode,    "_ZN9CPathFind25FindNthNodeClosestToCoorsE7CVectorhfbbibbP12CNodeAddress");
    SYM(PathFindNodeCoors,  "_ZN9CPathFind22FindNodeCoorsForScriptE12CNodeAddressPb");
    SYM(TaskNew,            "_ZN5CTasknwEj");
    SYM(TaskMgrSetTask,     "_ZN12CTaskManager7SetTaskEP5CTaskib");
    SYM(TaskMgrGetActive,   "_ZNK12CTaskManager13GetActiveTaskEv");
    SYM(SetInDrvCtor,       "_ZN30CTaskSimpleCarSetPedInAsDriverC1EP8CVehicleP28CTaskUtilityLineUpPedWithCar");
    SYM(SetInDrvProc,       "_ZN30CTaskSimpleCarSetPedInAsDriver10ProcessPedEP4CPed");
    SYM(SetInPassCtor,      "_ZN33CTaskSimpleCarSetPedInAsPassengerC1EP8CVehicleiP28CTaskUtilityLineUpPedWithCar");
    SYM(SetInPassProc,      "_ZN33CTaskSimpleCarSetPedInAsPassenger10ProcessPedEP4CPed");
    SYM(DriveToCtor,        "_ZN24CTaskComplexDriveToPointC1EP8CVehicleRK7CVectorfiifi");
    SYM(LeaveCarCtor,       "_ZN20CTaskComplexLeaveCarC1EP8CVehicleiibb");
    SYM(RunAnimCtor,        "_ZN23CTaskSimpleRunNamedAnimC1EPKcS1_ifibbbb");
    SYM(TurnFaceCtor,       "_ZN35CTaskComplexTurnToFaceEntityOrCoordC1EP7CEntityff");
    SYM(GoToPointCtor,      "_ZN34CTaskComplexGoToPointAndStandStillC1EiRK7CVectorffbb");
    SYM(MessagesAddJumpQ,   "_ZN9CMessages15AddMessageJumpQEPKcPtjtb");

    g_thePaths = (void*)aml->GetSym(g_lib, "ThePaths");
    SYM(g_timeMs,  "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool, "_ZN6CPools11ms_pPedPoolE");
    SYM(g_vehPool, "_ZN6CPools15ms_pVehiclePoolE");

    HOOK(ComputeDamageResponse,       aml->GetSym(g_lib, "_ZN28CPedDamageResponseCalculator21ComputeDamageResponseEP4CPedR18CPedDamageResponseb"));
    HOOK(EventDamage_ComputeDeathAnim, aml->GetSym(g_lib, "_ZN12CEventDamage16ComputeDeathAnimEP4CPedb"));
    HOOK(PlayerPed_ProcessControl,    aml->GetSym(g_lib, "_ZN10CPlayerPed14ProcessControlEv"));
}
