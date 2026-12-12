#pragma once
#include <mod/amlmod.h>
#include <stdint.h>

static constexpr size_t PED_STRIDE       = 0x7CC;
static constexpr size_t VEH_STRIDE       = 0xA2C;
static constexpr size_t OFF_ENT_MATRIX   = 0x14;
static constexpr size_t OFF_ENT_MODEL    = 0x22;
static constexpr size_t OFF_PED_INTEL    = 0x440;
static constexpr size_t OFF_PED_VEHICLE  = 0x590;
static constexpr size_t OFF_PED_TYPE     = 0x59C;
static constexpr size_t OFF_VEH_DRIVER   = 0x464;
static constexpr size_t OFF_WANTED_LEVEL = 0x2C;
static constexpr int    PEDTYPE_COP      = 6;
static constexpr int    MODEL_POLMAV     = 497;
static constexpr int    MODEL_VCNMAV     = 488;

typedef void     (*FindPlayerCoors_t)(float*, int);
typedef void*    (*FindPlayerWanted_t)(int);
typedef uint8_t  (*CanSeeEntity_t)(void*, void*, float);
typedef uint8_t  (*GetIsLOSClear_t)(const float*, const float*, bool, bool, bool, bool, bool, bool, bool);
typedef void     (*SetWantedLevel_t)(void*, int);
typedef uint8_t  (*IsAlive_t)(void*);
typedef void     (*SetHelpMessage_t)(const char*, uint16_t*, bool, bool, bool, unsigned);
typedef void*    (*TaskNew_t)(unsigned);
typedef void*    (*GoToCtor_t)(void*, int, const float*, float, float, bool, bool);
typedef void     (*AddTaskPrimary_t)(void*, void*, bool);
typedef void     (*CarGoToCoors_t)(void*, float*, int, bool);
typedef void     (*JoinRoadGoto_t)(void*, const float*, bool, bool);
typedef uint32_t (*FindNodeClosest_t)(void*, float, float, float, uint8_t, float, bool, bool, bool, bool, bool);
typedef void     (*FindNodeCoors_t)(float*, void*, uint32_t, bool*);
typedef void     (*FlyHeliFixed_t)(void*, float, float, float, float, bool);
typedef void     (*RequestModel_t)(int, int);
typedef void     (*LoadModels_t)(bool);
typedef void*    (*CreateCarForScript_t)(int, float, float, float, bool);
typedef void     (*ProcessControl_t)(void*);
typedef void     (*SteerHeli_t)(void*);

namespace GameAPI
{
    inline void*                hGTASA = nullptr;
    inline FindPlayerCoors_t    FindPlayerCoors = nullptr;
    inline FindPlayerWanted_t   FindPlayerWanted = nullptr;
    inline CanSeeEntity_t       CanSeeEntity = nullptr;
    inline GetIsLOSClear_t      GetIsLineOfSightClear = nullptr;
    inline SetWantedLevel_t     SetWantedLevel = nullptr;
    inline IsAlive_t            IsAlive = nullptr;
    inline SetHelpMessage_t     SetHelpMessage = nullptr;
    inline TaskNew_t            TaskNew = nullptr;
    inline GoToCtor_t           GoToCtor = nullptr;
    inline AddTaskPrimary_t     AddTaskPrimary = nullptr;
    inline CarGoToCoors_t       GetCarToGoToCoors = nullptr;
    inline JoinRoadGoto_t       JoinCarWithRoadGoto = nullptr;
    inline FindNodeClosest_t    FindNodeClosestToCoors = nullptr;
    inline FindNodeCoors_t      FindNodeCoorsForScript = nullptr;
    inline FlyHeliFixed_t       FlyAIHeliToTargetFixed = nullptr;
    inline RequestModel_t       RequestModel = nullptr;
    inline LoadModels_t         LoadAllRequestedModels = nullptr;
    inline CreateCarForScript_t CreateCarForScript = nullptr;
    inline uint32_t*            pTimeMs = nullptr;
    inline uint8_t**            pPedPool = nullptr;
    inline uint8_t**            pVehPool = nullptr;
    inline void*                pThePaths = nullptr;

    inline ProcessControl_t     origProcessControl = nullptr;
    inline SteerHeli_t          origSteerPoliceHeli = nullptr;
    inline SteerHeli_t          origSteerKeepInView = nullptr;
    inline SteerHeli_t          origSteerFlyAway = nullptr;

    inline bool ResolveAll()
    {
        hGTASA = (void*)aml->GetLib("libGTASA.so");
        if (!hGTASA) return false;
        FindPlayerCoors        = (FindPlayerCoors_t)   aml->GetSym(hGTASA, "_Z15FindPlayerCoorsi");
        FindPlayerWanted       = (FindPlayerWanted_t)  aml->GetSym(hGTASA, "_Z16FindPlayerWantedi");
        CanSeeEntity           = (CanSeeEntity_t)      aml->GetSym(hGTASA, "_ZN4CPed12CanSeeEntityEP7CEntityf");
        GetIsLineOfSightClear  = (GetIsLOSClear_t)     aml->GetSym(hGTASA, "_ZN6CWorld21GetIsLineOfSightClearERK7CVectorS2_bbbbbbb");
        SetWantedLevel         = (SetWantedLevel_t)    aml->GetSym(hGTASA, "_ZN7CWanted14SetWantedLevelEi");
        IsAlive                = (IsAlive_t)           aml->GetSym(hGTASA, "_ZNK4CPed7IsAliveEv");
        SetHelpMessage         = (SetHelpMessage_t)    aml->GetSym(hGTASA, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
        TaskNew                = (TaskNew_t)           aml->GetSym(hGTASA, "_ZN5CTasknwEj");
        GoToCtor               = (GoToCtor_t)          aml->GetSym(hGTASA, "_ZN34CTaskComplexGoToPointAndStandStillC1EiRK7CVectorffbb");
        AddTaskPrimary         = (AddTaskPrimary_t)    aml->GetSym(hGTASA, "_ZN12CTaskManager7SetTaskEP5CTaskib");
        GetCarToGoToCoors      = (CarGoToCoors_t)      aml->GetSym(hGTASA, "_ZN6CCarAI17GetCarToGoToCoorsEP8CVehicleP7CVectorib");
        JoinCarWithRoadGoto    = (JoinRoadGoto_t)      aml->GetSym(hGTASA, "_ZN8CCarCtrl30JoinCarWithRoadSystemGotoCoorsEP8CVehicleRK7CVectorbb");
        FindNodeClosestToCoors = (FindNodeClosest_t)   aml->GetSym(hGTASA, "_ZN9CPathFind22FindNodeClosestToCoorsE7CVectorhfbbbbb");
        FindNodeCoorsForScript = (FindNodeCoors_t)     aml->GetSym(hGTASA, "_ZN9CPathFind22FindNodeCoorsForScriptE12CNodeAddressPb");
        FlyAIHeliToTargetFixed = (FlyHeliFixed_t)      aml->GetSym(hGTASA, "_ZN8CCarCtrl34FlyAIHeliToTarget_FixedOrientationEP5CHelif7CVectorb");
        RequestModel           = (RequestModel_t)      aml->GetSym(hGTASA, "_ZN10CStreaming12RequestModelEii");
        LoadAllRequestedModels = (LoadModels_t)        aml->GetSym(hGTASA, "_ZN10CStreaming22LoadAllRequestedModelsEb");
        CreateCarForScript     = (CreateCarForScript_t)aml->GetSym(hGTASA, "_ZN8CCarCtrl18CreateCarForScriptEi7CVectorh");
        pTimeMs   = (uint32_t*)aml->GetSym(hGTASA, "_ZN6CTimer22m_snTimeInMillisecondsE");
        pPedPool  = (uint8_t**)aml->GetSym(hGTASA, "_ZN6CPools11ms_pPedPoolE");
        pVehPool  = (uint8_t**)aml->GetSym(hGTASA, "_ZN6CPools15ms_pVehiclePoolE");
        pThePaths = (void*)    aml->GetSym(hGTASA, "ThePaths");
        return FindPlayerCoors && FindPlayerWanted && CanSeeEntity && GetIsLineOfSightClear &&
               SetWantedLevel && IsAlive && SetHelpMessage && pTimeMs && pPedPool && pVehPool;
    }
}

inline void GetEntityPos(void* ent, float* out)
{
    uint8_t* e = (uint8_t*)ent;
    uint8_t* m = *(uint8_t**)(e + OFF_ENT_MATRIX);
    const float* p = m ? (const float*)(m + 0x30) : (const float*)(e + 4);
    out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
}
inline uint16_t GetEntityModel(void* ent) { return *(uint16_t*)((uint8_t*)ent + OFF_ENT_MODEL); }
inline float DistSq3D(const float* a, const float* b) {
    float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dy * dy + dz * dz;
}
