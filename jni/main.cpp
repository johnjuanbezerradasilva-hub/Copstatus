#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(local.policeinv, PoliceInvestigation, 1.0, user)

static void* g_lib = nullptr;
#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

struct Vec3 { float x, y, z; };

typedef bool    (*IsOnMission_t)();
typedef void*   (*FindPlayerWanted_t)(int playerId);
typedef uint8_t (*IsAlive_t)(void* ped);
typedef void    (*PedSay_t)(void* ped, uint16_t phrase, uint32_t delay, float prob, uint8_t overrideSil, uint8_t forceAudible, uint8_t frontEnd);
typedef void*   (*TaskNew_t)(unsigned size);
typedef void    (*SetTask_t)(void* taskMgr, void* task, int priority, bool force);
typedef void*   (*GetActiveTask_t)(void* taskMgr);
typedef void*   (*RunAnimCtor_t)(void* self, const char* anim, const char* ifp, int flags, float blend, int timeMs, bool noInt, bool seq, bool off, bool hold);
typedef void*   (*TurnFaceCtor_t)(void* self, void* target, float angle, float f2);
typedef void*   (*GoToPointCtor_t)(void* self, int moveState, const Vec3& pos, float radius, float f2, bool b1, bool b2);
typedef void    (*AddMsgJumpQ_t)(const char* key, uint16_t* text, uint32_t timeMs, uint16_t flag, bool prevBrief);

static IsOnMission_t      ScriptsOnMission;
static FindPlayerWanted_t FindPlayerWanted;
static IsAlive_t          PedIsAlive;
static PedSay_t           PedSay;
static TaskNew_t          TaskNew;
static SetTask_t          TaskMgrSetTask;
static GetActiveTask_t    TaskMgrGetActive;
static RunAnimCtor_t      RunAnimCtor;
static TurnFaceCtor_t     TurnFaceCtor;
static GoToPointCtor_t    GoToPointCtor;
static AddMsgJumpQ_t      MessagesAddJumpQ;

static uint32_t* g_timeMs  = nullptr;
static uint8_t** g_pedPool = nullptr;
static uint8_t** g_vehPool = nullptr;

enum InvState { INV_NONE = 0, INV_APPROACH, INV_SCENE, INV_WITNESS, INV_VEHICLE };

struct Investigation
{
    bool     active;
    int      state;
    Vec3     scenePos;
    void*    cop;
    void*    witness;
    void*    veh;
    uint32_t startMs;
    uint32_t nextStepMs;
};

static Investigation g_inv[4] = {};
static uint32_t g_lastTickMs = 0;
static uint32_t g_lastNotifyMs = 0;

static void Notify(const char* txt)
{
    if(!MessagesAddJumpQ || !g_timeMs) return;
    uint32_t now = *g_timeMs;
    if(g_lastNotifyMs && (now - g_lastNotifyMs) < 3000) return;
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

static bool IsCopAssigned(void* cop)
{
    for(int i = 0; i < 4; ++i)
        if(g_inv[i].active && g_inv[i].cop == cop) return true;
    return false;
}

static bool IsPedIdle(void* ped)
{
    void* intel = *(void**)((uint8_t*)ped + 0x440);
    if(!intel) return false;
    return TaskMgrGetActive((uint8_t*)intel + 4) == nullptr;
}

static void SetPrimaryTask(void* ped, void* task)
{
    if(!ped || !task) return;
    void* intel = *(void**)((uint8_t*)ped + 0x440);
    if(!intel) return;
    TaskMgrSetTask((uint8_t*)intel + 4, task, 3, false);
}

static void StartInvestigation(const Vec3& pos)
{
    if(!g_timeMs || !g_pedPool || !*g_pedPool) return;
    for(int i = 0; i < 4; ++i)
        if(g_inv[i].active && Dist2(g_inv[i].scenePos, pos) <= 45.0f * 45.0f) return;

    int freeIdx = -1;
    for(int i = 0; i < 4; ++i)
        if(!g_inv[i].active) { freeIdx = i; break; }
    if(freeIdx < 0) return;

    uint8_t* pool    = *g_pedPool;
    uint8_t* objects = *(uint8_t**)(pool + 0);
    uint8_t* flags   = *(uint8_t**)(pool + 4);
    int size         = *(int*)(pool + 8);
    if(!objects || !flags || size <= 0) return;
    if(size > 140) size = 140;

    void* bestCop = nullptr;
    float bestCopD2 = 65.0f * 65.0f;
    void* bestWit = nullptr;
    float bestWitD2 = 18.0f * 18.0f;

    for(int i = 0; i < size; ++i)
    {
        if(flags[i] & 0x80) continue;
        uint8_t* ped = objects + (size_t)i * 0x7CC;
        if(*(void**)(ped + 0x590)) continue;
        if(!PedIsAlive(ped)) continue;

        int pt = *(int*)(ped + 0x59C);
        Vec3 pp;
        GetPos(ped, &pp);
        float d2 = Dist2(pp, pos);

        if(pt == 6 && !IsCopAssigned(ped) && IsPedIdle(ped) && d2 < bestCopD2)
        {
            bestCopD2 = d2;
            bestCop = ped;
        }
        else if((pt == 4 || pt == 5) && d2 < bestWitD2)
        {
            bestWitD2 = d2;
            bestWit = ped;
        }
    }
    if(!bestCop) return;

    void* bestVeh = nullptr;
    float bestVehD2 = 15.0f * 15.0f;
    if(g_vehPool && *g_vehPool)
    {
        uint8_t* vp = *g_vehPool;
        uint8_t* vo = *(uint8_t**)(vp + 0);
        uint8_t* vf = *(uint8_t**)(vp + 4);
        int vs      = *(int*)(vp + 8);
        if(vo && vf && vs > 0)
        {
            if(vs > 110) vs = 110;
            for(int i = 0; i < vs; ++i)
            {
                if(vf[i] & 0x80) continue;
                uint8_t* v = vo + (size_t)i * 0xA2C;
                Vec3 vpPos;
                GetPos(v, &vpPos);
                float d2 = Dist2(vpPos, pos);
                if(d2 < bestVehD2) { bestVehD2 = d2; bestVeh = v; }
            }
        }
    }

    uint32_t now = *g_timeMs;
    Investigation& inv = g_inv[freeIdx];
    inv = { true, INV_APPROACH, pos, bestCop, bestWit, bestVeh, now, now + 8000 };

    void* go = TaskNew(0x60);
    if(go)
    {
        GoToPointCtor(go, 4, pos, 2.5f, 0.5f, false, false);
        SetPrimaryTask(bestCop, go);
    }
    Notify("Police investigation started.");
}

DECL_HOOKv(ComputeDamageResponse, void* self, void* victim, void* dmgResp, bool bUnk)
{
    ComputeDamageResponse(self, victim, dmgResp, bUnk);

    if(!victim || !FindPlayerWanted) return;
    if(ScriptsOnMission && ScriptsOnMission()) return;

    void* wanted = FindPlayerWanted(-1);
    if(wanted && *(int*)((uint8_t*)wanted + 0x2C) > 0) return;

    int pt = *(int*)((uint8_t*)victim + 0x59C);
    if(pt == 0) return; // ignora dano direto no CJ

    int weap = *(int*)((uint8_t*)self + 0x08);
    if(weap < 22 && PedIsAlive(victim)) return; // ignora empurroes sem gravidade

    Vec3 pos;
    GetPos(victim, &pos);
    StartInvestigation(pos);
}

DECL_HOOKv(PlayerPed_ProcessControl, void* self)
{
    PlayerPed_ProcessControl(self);

    if(!g_timeMs) return;
    uint32_t now = *g_timeMs;
    if((now - g_lastTickMs) < 500) return;
    g_lastTickMs = now;

    if(ScriptsOnMission && ScriptsOnMission())
    {
        for(int i = 0; i < 4; ++i) g_inv[i].active = false;
        return;
    }

    for(int i = 0; i < 4; ++i)
    {
        Investigation& inv = g_inv[i];
        if(!inv.active) continue;

        if(!IsValidPed(inv.cop) || (now - inv.startMs) >= 26000)
        {
            inv.active = false;
            Notify("Investigation completed.");
            continue;
        }

        if(!IsPedIdle(inv.cop) && inv.state != INV_APPROACH)
        {
            // Policial entrou em combate/tarefa prioritaria da IA original
            inv.active = false;
            continue;
        }

        Vec3 copPos;
        GetPos(inv.cop, &copPos);

        if(inv.state == INV_APPROACH)
        {
            if(Dist2(copPos, inv.scenePos) <= 4.5f * 4.5f || now >= inv.nextStepMs)
            {
                inv.state = INV_SCENE;
                inv.nextStepMs = now + 4500;
                void* anim = TaskNew(0x80);
                if(anim) { RunAnimCtor(anim, "roadcross", "PED", 4, 4.0f, 4000, false, false, false, false); SetPrimaryTask(inv.cop, anim); }
                Notify("Police investigating suspicious activity.");
            }
        }
        else if(inv.state == INV_SCENE && now >= inv.nextStepMs)
        {
            if(IsValidPed(inv.witness))
            {
                inv.state = INV_WITNESS;
                inv.nextStepMs = now + 5000;
                void* turnCop = TaskNew(0x40);
                if(turnCop) { TurnFaceCtor(turnCop, inv.witness, 0.0f, 0.2f); SetPrimaryTask(inv.cop, turnCop); }
                void* anim = TaskNew(0x80);
                if(anim) { RunAnimCtor(anim, "factalk", "PED", 4, 4.0f, 4000, false, false, false, false); SetPrimaryTask(inv.cop, anim); }
                if(PedSay) PedSay(inv.cop, 42, 0, 1.0f, 0, 0, 0);

                if(IsPedIdle(inv.witness))
                {
                    void* turnWit = TaskNew(0x40);
                    if(turnWit) { TurnFaceCtor(turnWit, inv.cop, 0.0f, 0.2f); SetPrimaryTask(inv.witness, turnWit); }
                }
            }
            else if(IsValidVeh(inv.veh))
            {
                inv.state = INV_VEHICLE;
                inv.nextStepMs = now + 4500;
                Vec3 vp; GetPos(inv.veh, &vp);
                void* go = TaskNew(0x60);
                if(go) { GoToPointCtor(go, 4, vp, 3.0f, 0.5f, false, false); SetPrimaryTask(inv.cop, go); }
            }
            else
            {
                inv.active = false;
                Notify("Investigation completed.");
            }
        }
        else if(inv.state == INV_WITNESS && now >= inv.nextStepMs)
        {
            if(IsValidVeh(inv.veh))
            {
                inv.state = INV_VEHICLE;
                inv.nextStepMs = now + 4500;
                Vec3 vp; GetPos(inv.veh, &vp);
                void* go = TaskNew(0x60);
                if(go) { GoToPointCtor(go, 4, vp, 3.0f, 0.5f, false, false); SetPrimaryTask(inv.cop, go); }
            }
            else
            {
                inv.active = false;
                Notify("Investigation completed.");
            }
        }
        else if(inv.state == INV_VEHICLE && now >= inv.nextStepMs)
        {
            inv.active = false;
            Notify("Investigation completed.");
        }
    }
}

extern "C" void OnModLoad()
{
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(ScriptsOnMission, "_ZN11CTheScripts18IsPlayerOnAMissionEv");
    SYM(FindPlayerWanted, "_Z16FindPlayerWantedi");
    SYM(PedIsAlive,       "_ZNK4CPed7IsAliveEv");
    SYM(PedSay,           "_ZN4CPed3SayEtjfhhh");
    SYM(TaskNew,          "_ZN5CTasknwEj");
    SYM(TaskMgrSetTask,   "_ZN12CTaskManager7SetTaskEP5CTaskib");
    SYM(TaskMgrGetActive, "_ZNK12CTaskManager13GetActiveTaskEv");
    SYM(RunAnimCtor,      "_ZN23CTaskSimpleRunNamedAnimC1EPKcS1_ifibbbb");
    SYM(TurnFaceCtor,     "_ZN35CTaskComplexTurnToFaceEntityOrCoordC1EP7CEntityff");
    SYM(GoToPointCtor,    "_ZN34CTaskComplexGoToPointAndStandStillC1EiRK7CVectorffbb");
    SYM(MessagesAddJumpQ, "_ZN9CMessages15AddMessageJumpQEPKcPtjtb");
    SYM(g_timeMs,         "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool,        "_ZN6CPools11ms_pPedPoolE");
    SYM(g_vehPool,        "_ZN6CPools15ms_pVehiclePoolE");

    HOOK(ComputeDamageResponse,    aml->GetSym(g_lib, "_ZN28CPedDamageResponseCalculator21ComputeDamageResponseEP4CPedR18CPedDamageResponseb"));
    HOOK(PlayerPed_ProcessControl, aml->GetSym(g_lib, "_ZN10CPlayerPed14ProcessControlEv"));
}
