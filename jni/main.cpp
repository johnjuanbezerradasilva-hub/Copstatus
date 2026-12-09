#include <mod/amlmod.h>
#include <mod/logger.h>
#include <stdint.h>
#include <stdlib.h>

MYMOD(net.johnjuan.strongpolice, StrongPoliceWeapons, 1.0, JohnJuan)

struct CPool { uint8_t* objects; uint8_t* flags; int size; int firstFree; };

static void* g_lib = nullptr;
static CPool** pPedPool = nullptr;
static uint32_t* pTimeMs = nullptr;

static void* (*FindPlayerPed)(int) = nullptr;
static bool  (*IsAlive)(void*) = nullptr;
static void  (*RequestModel)(int, int) = nullptr;
static void  (*LoadModels)(bool) = nullptr;
static int   (*GiveWeapon)(void*, int, uint32_t, bool) = nullptr;
static void  (*SetCurrentWeapon)(void*, int) = nullptr;

static bool g_modelsLoaded = false;
static uint32_t g_lastSweepMs = 0;

static const int STRONG_WEPS[]   = { 24, 25, 27, 29, 30, 31 };
static const int STRONG_MODELS[] = { 348, 349, 351, 353, 355, 356 };

static inline uint16_t ModelId(void* e) { return *(uint16_t*)((uint8_t*)e + 0x26); }
static inline int PedType(void* p) { return *(int*)((uint8_t*)p + 0x59C); }

static inline bool IsCop(void* p) {
    if(PedType(p) == 6) return true;
    uint16_t m = ModelId(p);
    return m >= 280 && m <= 288;
}

static bool HasStrongGun(void* ped) {
    uint8_t* weapons = (uint8_t*)ped + 0x5A4;
    for(int s = 1; s < 13; ++s) {
        int wt = *(int*)(weapons + s * 0x1C);
        for(int sw : STRONG_WEPS) {
            if(wt == sw) return true;
        }
    }
    return false;
}

static int PickStrongWeapon(void* ped) {
    uint32_t idx = ((uint32_t)(uintptr_t)ped >> 4) + (pTimeMs ? *pTimeMs : 0);
    return STRONG_WEPS[idx % (sizeof(STRONG_WEPS) / sizeof(STRONG_WEPS[0]))];
}

DECL_HOOK(int, GiveWeaponHook, void* ped, int weaponType, uint32_t ammo, bool unused) {
    void* player = FindPlayerPed ? FindPlayerPed(0) : nullptr;
    if(g_modelsLoaded && ped && ped != player && IsCop(ped)) {
        if(weaponType == 3 || weaponType == 22 || weaponType == 28 || weaponType == 32 || (weaponType >= 35 && weaponType <= 38)) {
            weaponType = PickStrongWeapon(ped);
            ammo = 300;
        }
    }
    return GiveWeaponHook(ped, weaponType, ammo, unused);
}

DECL_HOOKv(PlayerControlHook, void* player) {
    PlayerControlHook(player);
    if(!pPedPool || !*pPedPool || !pTimeMs || !SetCurrentWeapon) return;

    if(!g_modelsLoaded && RequestModel && LoadModels) {
        for(int m : STRONG_MODELS) RequestModel(m, 2);
        LoadModels(false);
        g_modelsLoaded = true;
    }

    uint32_t now = *pTimeMs;
    if(now - g_lastSweepMs < 600) return;
    g_lastSweepMs = now;

    CPool* pool = *pPedPool;
    for(int i = 0; i < pool->size; ++i) {
        if(pool->flags[i] & 0x80) continue;
        void* ped = pool->objects + i * 0x7CC;
        if(ped == player || !IsAlive(ped) || !IsCop(ped)) continue;

        if(!HasStrongGun(ped)) {
            int w = PickStrongWeapon(ped);
            GiveWeaponHook(ped, w, 300, true);
            SetCurrentWeapon(ped, w);
        }
    }
}

#define SYM(var, name) *(uintptr_t*)(&var) = aml->GetSym(g_lib, name)

extern "C" void OnModLoad() {
    g_lib = aml->GetLibHandle("libGTASA.so");
    if(!g_lib) return;

    SYM(pPedPool, "_ZN6CPools11ms_pPedPoolE");
    SYM(pTimeMs, "_ZN6CTimer22m_snTimeInMillisecondsE");
    SYM(FindPlayerPed, "_Z13FindPlayerPedi");
    SYM(IsAlive, "_ZNK4CPed7IsAliveEv");
    SYM(RequestModel, "_ZN10CStreaming12RequestModelEii");
    SYM(LoadModels, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    SYM(GiveWeapon, "_ZN4CPed10GiveWeaponE11eWeaponTypejb");
    SYM(SetCurrentWeapon, "_ZN4CPed16SetCurrentWeaponEi");

    HOOKSYM(GiveWeaponHook, g_lib, "_ZN4CPed10GiveWeaponE11eWeaponTypejb");
    HOOKSYM(PlayerControlHook, g_lib, "_ZN10CPlayerPed14ProcessControlEv");
}
