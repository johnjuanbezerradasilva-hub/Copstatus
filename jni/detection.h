#pragma once
#include "game_api.h"

static constexpr float FOOT_SEE_RANGE = 40.0f;
static constexpr float HELI_SEE_RANGE = 75.0f;
static constexpr float SIGHT_ARC_RAD  = 1.40f;

inline bool UnitSeesPlayer(void* unit, void* player, const float* pPos, bool isHeli)
{
    float uPos[3];
    GetEntityPos(unit, uPos);
    float maxD = isHeli ? HELI_SEE_RANGE : FOOT_SEE_RANGE;
    if (DistSq3D(uPos, pPos) > maxD * maxD) return false;
    if (!isHeli && !GameAPI::CanSeeEntity(unit, player, SIGHT_ARC_RAD)) return false;

    float eyeU[3] = { uPos[0], uPos[1], uPos[2] + (isHeli ? -1.2f : 0.65f) };
    float eyeP[3] = { pPos[0], pPos[1], pPos[2] + 0.55f };
    return GameAPI::GetIsLineOfSightClear(eyeU, eyeP, true, true, false, true, false, false, false) != 0;
}

inline bool ScanPoliceDetection(void* player, const float* pPos)
{
    if (uint8_t* pp = GameAPI::pPedPool ? *GameAPI::pPedPool : nullptr)
    {
        uint8_t* objs = *(uint8_t**)(pp + 0), *flags = *(uint8_t**)(pp + 4);
        int sz = *(int*)(pp + 8);
        if (objs && flags && sz > 0)
        {
            if (sz > 140) sz = 140;
            for (int i = 0; i < sz; ++i)
            {
                if (flags[i] & 0x80) continue;
                uint8_t* p = objs + (size_t)i * PED_STRIDE;
                if (*(int*)(p + OFF_PED_TYPE) == PEDTYPE_COP && GameAPI::IsAlive(p) && UnitSeesPlayer(p, player, pPos, false))
                    return true;
            }
        }
    }
    if (uint8_t* vp = GameAPI::pVehPool ? *GameAPI::pVehPool : nullptr)
    {
        uint8_t* objs = *(uint8_t**)(vp + 0), *flags = *(uint8_t**)(vp + 4);
        int sz = *(int*)(vp + 8);
        if (objs && flags && sz > 0)
        {
            if (sz > 110) sz = 110;
            for (int i = 0; i < sz; ++i)
            {
                if (flags[i] & 0x80) continue;
                uint8_t* v = objs + (size_t)i * VEH_STRIDE;
                uint16_t mdl = GetEntityModel(v);
                if ((mdl == MODEL_POLMAV || mdl == MODEL_VCNMAV) && UnitSeesPlayer(v, player, pPos, true))
                    return true;
            }
        }
    }
    return false;
}
