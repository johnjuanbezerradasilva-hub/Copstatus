#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(local.emergencyfix, EmergencyFix, 1.1, user)

#define COOLDOWN_MS 8000

static void* g_lib = nullptr;
#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

struct Vec3 { float x, y, z; };

typedef int   (*GetDefModel_t)();
typedef void  (*RequestModel_t)(int model, int flags);
typedef void  (*LoadModels_t)(bool onlyPriority);
typedef void* (*CreateCar_t)(int modelId, Vec3 pos, uint8_t bMissionCar);
typedef void  (*AddOcc_t)(void* veh);
typedef void* (*GetAccMgr_t)();
typedef void  (*ReportAcc_t)(void* mgr, void* ped);
typedef void* (*TaskNew_t)(unsigned size);
typedef void  (*SetTask_t)(void* taskMgr, void* task, int priority, bool force);
typedef void* (*DriveToCtor_t)(void* self, void* veh, const Vec3& target, float speed, int u1, int model, float rad, int style);
typedef void* (*LeaveCarCtor_t)(void* self, void* veh, int door, int delay, bool sensible, bool force);
typedef uint8_t (*IsAlive_t)(void* ped);

static GetDefModel_t  GetMedicModel;
static GetDefModel_t  GetFiremanModel;
static RequestModel_t StreamRequestModel;
static LoadModels_t   StreamLoadAll;
static CreateCar_t    CarCtrlCreateCar;
static AddOcc_t       CarAIAddAmbOcc;
static AddOcc_t       CarAIAddFireOcc;
static GetAccMgr_t    GetAccidentMgr;
static ReportAcc_t    AccidentReport;
static TaskNew_t      TaskNew;
static SetTask_t      TaskMgrSetTask;
static DriveToCtor_t  DriveToCtor;
static LeaveCarCtor_t LeaveCarCtor;
static IsAlive_t      PedIsAlive;

static uint32_t* g_timeMs  = nullptr;
static uint8_t** g_pedPool = nullptr;
static uint8_t** g_vehPool = nullptr;

struct EmergUnit { bool active; void* veh; Vec3 target; uint32_t deadlineMs; };

static EmergUnit g_ambUnit  = {};
static EmergUnit g_fireUnit = {};
static bool      g_pendingAmb   = false;
static bool      g_pendingFire  = false;
static Vec3      g_ambPos       = {};
static Vec3      g_firePos      = {};
static void*     g_ambVictim    = nullptr;
static uint32_t  g_lastAmbMs    = 0;
static uint32_t  g_lastFireMs   = 0;
static uint32_t  g_lastTickMs   = 0;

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

static void SpawnEmergency(EmergUnit* unit, int vehModel, int pedModel, AddOcc_t addOcc, const Vec3& target, float offX, float offY, uint32_t now)
{
    StreamRequestModel(vehModel, 2);
    StreamRequestModel(pedModel, 2);
    StreamLoadAll(false);

    Vec3 spawnPos = { target.x + offX, target.y + offY, target.z + 1.0f };
    void* veh = CarCtrlCreateCar(vehModel, spawnPos, 1);
    if(!veh) return;

    *(uint8_t*)((uint8_t*)veh + 0x431) |= 0x80; // sirene ligada
    if(addOcc) addOcc(veh);

    void* drv = *(void**)((uint8_t*)veh + 0x464);
    if(drv && TaskNew && DriveToCtor)
    {
        void* t = TaskNew(0x80);
        if(t) { DriveToCtor(t, veh, target, 22.0f, 0, -1, 6.0f, 2); SetPrimaryTask(drv, t); }
    }

    unit->active = true;
    unit->veh = veh;
    unit->target = target;
    unit->deadlineMs = now + 15000;
}

static void CheckArrival(EmergUnit* unit, uint32_t now)
{
    if(!unit->active) return;
    if(!IsValidVeh(unit->veh)) { unit->active = false; return; }

    Vec3 vp; GetPos(unit->veh, &vp);
    if(Dist2(vp, unit->target) <= 16.0f * 16.0f || now >= unit->deadlineMs)
    {
        void* drv  = *(void**)((uint8_t*)unit->veh + 0x464);
        void* pass = *(void**)((uint8_t*)unit->veh + 0x468);
        if(IsValidPed(drv))
        {
            void* t = TaskNew(0x60);
            if(t) { LeaveCarCtor(t, unit->veh, 0, 0, true, false); SetPrimaryTask(drv, t); }
        }
        if(IsValidPed(pass))
        {
            void* t = TaskNew(0x60);
            if(t) { LeaveCarCtor(t, unit->veh, 0, 0, true, false); SetPrimaryTask(pass, t); }
        }
        unit->active = false;
    }
}

DECL_HOOKv(EventDamage_ComputeDeathAnim, void* self, void* victim, bool bUnk)
{
    EventDamage_ComputeDeathAnim(self, victim, bUnk);

    if(!victim || !g_timeMs || g_pendingAmb) return;
    if(*(int*)((uint8_t*)victim + 0x59C) == 0) return;

    uint32_t now = *g_timeMs;
    if(g_lastAmbMs && (now - g_lastAmbMs) < COOLDOWN_MS) return;

    GetPos(victim, &g_ambPos);
    g_ambVictim = victim;
    g_pendingAmb = true;
    g_lastAmbMs = now;
}

DECL_HOOKp(FireMgr_StartFirePos, void* self, Vec3 pos, float size, uint8_t u1, void* creator, uint32_t time, int8_t gen, uint8_t u2)
{
    void* res = FireMgr_StartFirePos(self, pos, size, u1, creator, time, gen, u2);
    if(res && g_timeMs && !g_pendingFire)
    {
        uint32_t now = *g_timeMs;
        if(!g_lastFireMs || (now - g_lastFireMs) >= COOLDOWN_MS)
        {
            g_firePos = pos;
            g_pendingFire = true;
            g_lastFireMs = now;
        }
    }
    return res;
}

DECL_HOOKp(FireMgr_StartFireEnt, void* self, void* target, void* creator, float size, uint8_t u1, uint32_t time, int8_t gen)
{
    void* res = FireMgr_StartFireEnt(self, target, creator, size, u1, time, gen);
    if(res && target && g_timeMs && !g_pendingFire)
    {
        uint32_t now = *g_timeMs;
        if(!g_lastFireMs || (now - g_lastFireMs) >= COOLDOWN_MS)
        {
            GetPos(target, &g_firePos);
            g_pendingFire = true;
            g_lastFireMs = now;
        }
    }
    return res;
}

DECL_HOOKv(Scripts_Process)
{
    Scripts_Process();

    if(!g_timeMs) return;
    uint32_t now = *g_timeMs;

    if(g_pendingAmb)
    {
        g_pendingAmb = false;
        if(GetAccidentMgr && AccidentReport && g_ambVictim)
        {
            void* mgr = GetAccidentMgr();
            if(mgr) AccidentReport(mgr, g_ambVictim);
        }
        int medic = GetMedicModel ? GetMedicModel() : 274;
        SpawnEmergency(&g_ambUnit, 416, medic, CarAIAddAmbOcc, g_ambPos, 35.0f, 15.0f, now);
    }

    if(g_pendingFire)
    {
        g_pendingFire = false;
        int fireman = GetFiremanModel ? GetFiremanModel() : 277;
        SpawnEmergency(&g_fireUnit, 407, fireman, CarAIAddFireOcc, g_firePos, -35.0f, -15.0f, now);
    }

    if((now - g_lastTickMs) >= 600)
    {
        g_lastTickMs = now;
        CheckArrival(&g_ambUnit, now);
        CheckArrival(&g_fireUnit, now);
    }
}

extern "C" void OnModLoad()
{
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(GetMedicModel,      "_ZN10CStreaming20GetDefaultMedicModelEv");
    SYM(GetFiremanModel,    "_ZN10CStreaming22GetDefaultFiremanModelEv");
    SYM(StreamRequestModel, "_ZN10CStreaming12RequestModelEii");
    SYM(StreamLoadAll,      "_ZN10CStreaming22LoadAllRequestedModelsEb");
    SYM(CarCtrlCreateCar,   "_ZN8CCarCtrl18CreateCarForScriptEi7CVectorh");
    SYM(CarAIAddAmbOcc,     "_ZN6CCarAI21AddAmbulanceOccupantsEP8CVehicle");
    SYM(CarAIAddFireOcc,    "_ZN6CCarAI21AddFiretruckOccupantsEP8CVehicle");
    SYM(GetAccidentMgr,     "_Z18GetAccidentManagerv");
    SYM(AccidentReport,     "_ZN16CAccidentManager14ReportAccidentEP4CPed");
    SYM(TaskNew,            "_ZN5CTasknwEj");
    SYM(TaskMgrSetTask,     "_ZN12CTaskManager7SetTaskEP5CTaskib");
    SYM(DriveToCtor,        "_ZN24CTaskComplexDriveToPointC1EP8CVehicleRK7CVectorfiifi");
    SYM(LeaveCarCtor,       "_ZN20CTaskComplexLeaveCarC1EP8CVehicleiibb");
    SYM(PedIsAlive,         "_ZNK4CPed7IsAliveEv");

    SYM(g_timeMs,  "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool, "_ZN6CPools11ms_pPedPoolE");
    SYM(g_vehPool, "_ZN6CPools15ms_pVehiclePoolE");

    HOOK(EventDamage_ComputeDeathAnim, aml->GetSym(g_lib, "_ZN12CEventDamage16ComputeDeathAnimEP4CPedb"));
    HOOK(FireMgr_StartFirePos,         aml->GetSym(g_lib, "_ZN12CFireManager9StartFireE7CVectorfhP7CEntityjah"));
    HOOK(FireMgr_StartFireEnt,         aml->GetSym(g_lib, "_ZN12CFireManager9StartFireEP7CEntityS1_fhja"));
    HOOK(Scripts_Process,              aml->GetSym(g_lib, "_ZN11CTheScripts7ProcessEv"));
}
