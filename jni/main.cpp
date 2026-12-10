#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(local.gangblips, GangRadarBlips, 1.0, user)

static void* g_lib = nullptr;
#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

typedef uint8_t (*IsAlive_t)(void* ped);
typedef int     (*GetPedRef_t)(void* ped);
typedef int     (*SetEntityBlip_t)(int type, int entityHandle, uint32_t colour, int display, char* name);
typedef void    (*ChangeBlipScale_t)(int blipHandle, int scale);
typedef void    (*ChangeBlipCol_t)(int blipHandle, uint32_t colour);
typedef void    (*ClearBlip_t)(int blipHandle);

static IsAlive_t         PedIsAlive;
static GetPedRef_t       PoolsGetPedRef;
static SetEntityBlip_t   RadarSetEntityBlip;
static ChangeBlipScale_t RadarChangeScale;
static ChangeBlipCol_t   RadarChangeColour;
static ClearBlip_t       RadarClearBlip;

static uint32_t* g_timeMs  = nullptr;
static uint8_t** g_pedPool = nullptr;

#define MAX_TRACKED 48
struct TrackedGang { void* ped; int pedType; int blip; };
static TrackedGang g_tracked[MAX_TRACKED] = {};
static uint32_t g_lastTickMs = 0;

static bool IsGangType(int t)
{
    return (t >= 7 && t <= 16);
}

static uint32_t GetGangColour(int pedType)
{
    switch(pedType)
    {
        case 7:  return 0xC800C8FF; // Ballas (Roxo)
        case 8:  return 0x00C800FF; // Grove Street (Verde)
        case 9:  return 0xFFC800FF; // Vagos (Amarelo)
        case 10: return 0x00C8FFFF; // Rifa (Azul-claro)
        case 11: return 0xFF6400FF; // Da Nang Boys (Laranja)
        case 12: return 0xA0A0A0FF; // Mafia (Prata)
        case 13: return 0x2850FFFF; // Triads (Azul-escuro)
        case 14: return 0x00FFD0FF; // Aztecas (Turquesa)
        default: return 0xDC2828FF; // Outras gangues (Vermelho)
    }
}

static bool IsPedStillValidGang(void* target, int expectedType)
{
    if(!target || !g_pedPool || !*g_pedPool) return false;
    uint8_t* pool = *g_pedPool;
    uint8_t* obj  = *(uint8_t**)(pool + 0);
    uint8_t* flg  = *(uint8_t**)(pool + 4);
    int sz        = *(int*)(pool + 8);
    if(!obj || !flg || sz <= 0) return false;
    if(sz > 140) sz = 140;

    for(int i = 0; i < sz; ++i)
    {
        if(flg[i] & 0x80) continue;
        if(obj + (size_t)i * 0x7CC == target)
            return (*(int*)((uint8_t*)target + 0x59C) == expectedType) && (PedIsAlive(target) != 0);
    }
    return false;
}

static int FindTrackedIndex(void* ped)
{
    for(int i = 0; i < MAX_TRACKED; ++i)
        if(g_tracked[i].ped == ped) return i;
    return -1;
}

DECL_HOOKv(Scripts_Process)
{
    Scripts_Process();

    if(!g_timeMs || !g_pedPool || !*g_pedPool) return;
    uint32_t now = *g_timeMs;
    if((now - g_lastTickMs) < 350) return;
    g_lastTickMs = now;

    // 1. Remove blips de membros que morreram ou despawnaram
    for(int i = 0; i < MAX_TRACKED; ++i)
    {
        if(!g_tracked[i].ped) continue;
        if(!IsPedStillValidGang(g_tracked[i].ped, g_tracked[i].pedType))
        {
            if(g_tracked[i].blip >= 0 && RadarClearBlip)
                RadarClearBlip(g_tracked[i].blip);
            g_tracked[i] = { nullptr, 0, -1 };
        }
    }

    // 2. Adiciona blips para novos membros carregados (a pe ou em veiculos)
    uint8_t* pool = *g_pedPool;
    uint8_t* obj  = *(uint8_t**)(pool + 0);
    uint8_t* flg  = *(uint8_t**)(pool + 4);
    int sz        = *(int*)(pool + 8);
    if(!obj || !flg || sz <= 0) return;
    if(sz > 140) sz = 140;

    for(int i = 0; i < sz; ++i)
    {
        if(flg[i] & 0x80) continue;
        uint8_t* ped = obj + (size_t)i * 0x7CC;
        int pt = *(int*)(ped + 0x59C);
        if(!IsGangType(pt) || !PedIsAlive(ped)) continue;
        if(FindTrackedIndex(ped) >= 0) continue;

        int freeSlot = -1;
        for(int k = 0; k < MAX_TRACKED; ++k)
            if(!g_tracked[k].ped) { freeSlot = k; break; }
        if(freeSlot < 0) break;

        int ref = PoolsGetPedRef(ped);
        int blip = RadarSetEntityBlip(2, ref, 5, 3, nullptr); // 2=BLIP_CHAR, 3=BLIP_DISPLAY_BOTH
        if(blip >= 0)
        {
            RadarChangeScale(blip, 2); // Tamanho normal (sem ser pequeno)
            RadarChangeColour(blip, GetGangColour(pt));
            g_tracked[freeSlot] = { ped, pt, blip };
        }
    }
}

extern "C" void OnModLoad()
{
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(PedIsAlive,         "_ZNK4CPed7IsAliveEv");
    SYM(PoolsGetPedRef,     "_ZN6CPools9GetPedRefEP4CPed");
    SYM(RadarSetEntityBlip, "_ZN6CRadar13SetEntityBlipE9eBlipTypeij12eBlipDisplayPc");
    SYM(RadarChangeScale,   "_ZN6CRadar15ChangeBlipScaleEii");
    SYM(RadarChangeColour,  "_ZN6CRadar16ChangeBlipColourEij");
    SYM(RadarClearBlip,     "_ZN6CRadar15ClearActualBlipEi");

    SYM(g_timeMs,  "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(g_pedPool, "_ZN6CPools11ms_pPedPoolE");

    HOOK(Scripts_Process, aml->GetSym(g_lib, "_ZN11CTheScripts7ProcessEv"));
}
