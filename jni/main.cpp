#include "game_api.h"
#include "detection.h"
#include "search_units.h"
#include <string.h>

MYMOD(local.policehideseek, PoliceHideAndSeek, 1.0, "User")

static constexpr uint32_t kSearchSec[7] = { 0, 18, 28, 40, 55, 70, 90 };
static uint32_t g_lastMsg = 0;
static char     g_pending[64] = {0};

static void PostHud(const char* txt, uint32_t now)
{
    if (now - g_lastMsg >= 1400 && !g_pending[0]) {
        uint16_t w[64]; int i = 0;
        for (; txt[i] && i < 63; ++i) w[i] = (uint16_t)(uint8_t)txt[i];
        w[i] = 0;
        GameAPI::SetHelpMessage("PHS", w, true, false, false, 3200);
        g_lastMsg = now;
    } else {
        strncpy(g_pending, txt, 63); g_pending[63] = 0;
    }
}

static void DeployNewsHeli(uint32_t now)
{
    if (g_ctx.newsSpawned || g_ctx.searchLevel < 4 || !GameAPI::CreateCarForScript) return;
    g_ctx.newsSpawned = true;
    GameAPI::RequestModel(MODEL_VCNMAV, 2);
    GameAPI::LoadAllRequestedModels(false);
    float a = RandRange(0, 6.283f);
    if (void* h = GameAPI::CreateCarForScript(MODEL_VCNMAV, g_ctx.lkp[0] + cosf(a)*75.0f, g_ctx.lkp[1] + sinf(a)*75.0f, g_ctx.lkp[2] + 42.0f, true)) {
        GetSlot(h);
        if (!g_ctx.airAnnounced) { g_ctx.airAnnounced = true; PostHud("POLICE: AIR SUPPORT DEPLOYED!", now); }
    }
}

static void Hook_PlayerControl(void* self)
{
    if (GameAPI::origProcessControl) GameAPI::origProcessControl(self);
    uint32_t now = GameAPI::pTimeMs ? *GameAPI::pTimeMs : 0;
    if (g_pending[0] && now - g_lastMsg >= 1400) { char b[64]; strncpy(b, g_pending, 64); g_pending[0] = 0; PostHud(b, now); }

    uint8_t* w = (uint8_t*)GameAPI::FindPlayerWanted(-1);
    int lvl = w ? *(int*)(w + OFF_WANTED_LEVEL) : 0;
    if (lvl <= 0) { g_ctx = SearchCtx{}; memset(g_units, 0, sizeof(g_units)); return; }
    if (lvl > 6) lvl = 6;
    if (now - g_ctx.lastScanMs < 350) return;
    g_ctx.lastScanMs = now;

    float pos[3] = {0, 0, 0};
    GameAPI::FindPlayerCoors(pos, -1);

    if (ScanPoliceDetection(self, pos)) {
        memcpy(g_ctx.lkp, pos, sizeof(pos));
        g_ctx.lostAtMs = 0;
        if (g_ctx.state == ST_ACTIVE_SEARCH || g_ctx.state == ST_PATROL || g_ctx.state == ST_SUSPECT_LOST) {
            PostHud("POLICE: SUSPECT SPOTTED!", now);
            PostHud("POLICE: PURSUIT RESUMED!", now);
            g_ctx.state = ST_PURSUIT_RESUMED;
        } else if (g_ctx.state == ST_IDLE) {
            PostHud("POLICE: UNITS DISPATCHED!", now);
            g_ctx.state = ST_PURSUIT;
        } else {
            g_ctx.state = ST_PURSUIT;
        }
        return;
    }

    if (g_ctx.state == ST_IDLE) { memcpy(g_ctx.lkp, pos, sizeof(pos)); g_ctx.state = ST_PURSUIT; }

    if (g_ctx.state == ST_PURSUIT || g_ctx.state == ST_PURSUIT_RESUMED) {
        if (!g_ctx.lostAtMs) g_ctx.lostAtMs = now;
        if (now - g_ctx.lostAtMs >= 1800) {
            g_ctx.state = ST_SUSPECT_LOST; g_ctx.searchStartMs = now; g_ctx.searchLevel = lvl;
            g_ctx.footAnnounced = g_ctx.airAnnounced = false;
            PostHud("POLICE: SUSPECT LOST!", now);
        }
        return;
    }

    if (g_ctx.state == ST_SUSPECT_LOST) {
        g_ctx.state = ST_ACTIVE_SEARCH;
        PostHud("POLICE: SEARCHING THE AREA!", now);
        if (lvl >= 4) DeployNewsHeli(now);
        bool footMsg = false;
        DispatchSearchUnits(now, lvl, footMsg);
        if (footMsg) PostHud("POLICE: OFFICERS SEARCHING ON FOOT!", now);
        g_ctx.lastUnitMs = now;
        return;
    }

    g_ctx.state = ST_PATROL;
    if (now - g_ctx.lastUnitMs >= 900) {
        bool footMsg = false;
        DispatchSearchUnits(now, lvl, footMsg);
        if (footMsg) PostHud("POLICE: OFFICERS SEARCHING ON FOOT!", now);
        g_ctx.lastUnitMs = now;
    }
    if (now - g_ctx.searchStartMs >= kSearchSec[g_ctx.searchLevel] * 1000u) {
        PostHud("POLICE: SEARCH OPERATION ENDED!", now);
        GameAPI::SetWantedLevel(w, 0);
        g_ctx = SearchCtx{}; memset(g_units, 0, sizeof(g_units));
    }
}

static void Hook_HeliPol(void* h)  { if (!OrbitHeliSearch(h, *GameAPI::pTimeMs) && GameAPI::origSteerPoliceHeli) GameAPI::origSteerPoliceHeli(h); }
static void Hook_HeliView(void* h) { if (!OrbitHeliSearch(h, *GameAPI::pTimeMs) && GameAPI::origSteerKeepInView) GameAPI::origSteerKeepInView(h); }
static void Hook_HeliAway(void* h) { if (!OrbitHeliSearch(h, *GameAPI::pTimeMs) && GameAPI::origSteerFlyAway)    GameAPI::origSteerFlyAway(h); }

extern "C" void OnModLoad()
{
    if (!GameAPI::ResolveAll()) return;
    auto hk = [](const char* sym, void* fn, void** orig) {
        if (uintptr_t a = aml->GetSym(GameAPI::hGTASA, sym)) aml->Hook((void*)a, fn, orig);
    };
    hk("_ZN10CPlayerPed14ProcessControlEv", (void*)Hook_PlayerControl, (void**)&GameAPI::origProcessControl);
    hk("_ZN8CCarCtrl23SteerAIHeliAsPoliceHeliEP11CAutomobile", (void*)Hook_HeliPol, (void**)&GameAPI::origSteerPoliceHeli);
    hk("_ZN8CCarCtrl29SteerAIHeliToKeepEntityInViewEP11CAutomobile", (void*)Hook_HeliView, (void**)&GameAPI::origSteerKeepInView);
    hk("_ZN8CCarCtrl31SteerAIHeliFlyingAwayFromPlayerEP11CAutomobile", (void*)Hook_HeliAway, (void**)&GameAPI::origSteerFlyAway);
}
