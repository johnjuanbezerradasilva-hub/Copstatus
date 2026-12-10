#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(local.emergencyfix, EmergencyFix, 1.0, user)

#define COOLDOWN_MS 8000

static void* g_lib = nullptr;
#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

struct Vec3 { float x, y, z; };

typedef void (*StreamEmerg_t)(bool bLoad);
typedef void (*LoadModels_t)(bool onlyPriority);
typedef void (*GenOneEmerg_t)(uint32_t modelId, Vec3 pos);

static StreamEmerg_t StreamAmbulance;
static StreamEmerg_t StreamFireEngine;
static LoadModels_t  StreamLoadAll;
static GenOneEmerg_t GenEmergencyCar;

static uint32_t* g_timeMs        = nullptr;
static uint8_t*  g_allowEmerg    = nullptr;
static int*      g_numAmbulances = nullptr;
static int*      g_numFireTrucks = nullptr;

static bool     g_pendingAmb   = false;
static bool     g_pendingFire  = false;
static Vec3     g_ambPos       = {};
static Vec3     g_firePos      = {};
static uint32_t g_lastAmbMs    = 0;
static uint32_t g_lastFireMs   = 0;

static void GetPos(void* ent, Vec3* out)
{
    uint8_t* e = (uint8_t*)ent;
    uint8_t* m = *(uint8_t**)(e + 0x14);
    const float* p = m ? (const float*)(m + 0x30) : (const float*)(e + 4);
    out->x = p[0]; out->y = p[1]; out->z = p[2];
}

DECL_HOOKv(EventDamage_ComputeDeathAnim, void* self, void* victim, bool bUnk)
{
    EventDamage_ComputeDeathAnim(self, victim, bUnk);

    if(!victim || !g_timeMs || g_pendingAmb) return;
    if(*(int*)((uint8_t*)victim + 0x59C) == 0) return; // ignora CJ

    uint32_t now = *g_timeMs;
    if(g_lastAmbMs && (now - g_lastAmbMs) < COOLDOWN_MS) return;

    GetPos(victim, &g_ambPos);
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

    if(g_allowEmerg) *g_allowEmerg = 1;

    if(g_pendingAmb)
    {
        g_pendingAmb = false;
        if(!g_numAmbulances || *g_numAmbulances < 2)
        {
            if(StreamAmbulance && StreamLoadAll)
            {
                StreamAmbulance(true);
                StreamLoadAll(false);
            }
            if(GenEmergencyCar) GenEmergencyCar(416, g_ambPos);
        }
    }

    if(g_pendingFire)
    {
        g_pendingFire = false;
        if(!g_numFireTrucks || *g_numFireTrucks < 2)
        {
            if(StreamFireEngine && StreamLoadAll)
            {
                StreamFireEngine(true);
                StreamLoadAll(false);
            }
            if(GenEmergencyCar) GenEmergencyCar(407, g_firePos);
        }
    }
}

extern "C" void OnModLoad()
{
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(StreamAmbulance,  "_ZN10CStreaming23StreamAmbulanceAndMedicEb");
    SYM(StreamFireEngine, "_ZN10CStreaming26StreamFireEngineAndFiremanEb");
    SYM(StreamLoadAll,    "_ZN10CStreaming22LoadAllRequestedModelsEb");
    SYM(GenEmergencyCar,  "_ZN8CCarCtrl31GenerateOneEmergencyServicesCarEj7CVector");

    SYM(g_timeMs,        "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_allowEmerg,    "_ZN8CCarCtrl34bAllowEmergencyServicesToBeCreatedE");
    SYM(g_numAmbulances, "_ZN8CCarCtrl19NumAmbulancesOnDutyE");
    SYM(g_numFireTrucks, "_ZN8CCarCtrl19NumFireTrucksOnDutyE");

    HOOK(EventDamage_ComputeDeathAnim, aml->GetSym(g_lib, "_ZN12CEventDamage16ComputeDeathAnimEP4CPedb"));
    HOOK(FireMgr_StartFirePos,         aml->GetSym(g_lib, "_ZN12CFireManager9StartFireE7CVectorfhP7CEntityjah"));
    HOOK(FireMgr_StartFireEnt,         aml->GetSym(g_lib, "_ZN12CFireManager9StartFireEP7CEntityS1_fhja"));
    HOOK(Scripts_Process,              aml->GetSym(g_lib, "_ZN11CTheScripts7ProcessEv"));
}
