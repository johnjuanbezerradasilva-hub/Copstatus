#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

MYMODCFG(local.copstatus, CopStatus, 2.1, user)

// ===================== AJUSTES (edite aqui) =====================
#define POS_X            50.0f
#define POS_Y           322.0f
#define TEXT_SCALE        0.6f
#define GIVEUP_SECONDS   60
#define FAR_DISTANCE    150.0f
#define SIGHT_ARC         2.0f

// Chaves de teste: comece com 0 e 0. Se funcionar, ligue uma de cada vez.
#define USE_SIGHT         0
#define USE_GIVEUP        0
// ================================================================

typedef int   (*GetInt_t)();
typedef void* (*FindPlayerWanted_t)(int);
typedef void* (*FindPlayerPed_t)(int);
#if USE_GIVEUP
typedef void  (*FindPlayerCoors_t)(float* out, int id);
typedef void  (*SetWanted_t)(void* wanted, int level);
#endif
#if USE_SIGHT
typedef uint8_t (*CanSee_t)(void* ped, void* entity, float arc);
#endif
typedef void  (*U8_t)(uint8_t);
typedef void  (*S8_t)(int8_t);
typedef void  (*F_t)(float);
struct CRGBA { uint8_t r, g, b, a; };
typedef void  (*Col_t)(CRGBA*);
typedef void  (*BG_t)(uint8_t, uint8_t);
typedef void  (*Void_t)();
typedef void  (*Print_t)(float, float, uint16_t*);

static GetInt_t ScreenW, ScreenH;
static FindPlayerWanted_t FindPlayerWanted;
static FindPlayerPed_t FindPlayerPed;
#if USE_GIVEUP
static FindPlayerCoors_t FindPlayerCoors;
static SetWanted_t SetWantedLevel;
#endif
#if USE_SIGHT
static CanSee_t CanSeeEntity;
#endif
static U8_t SetFontStyle, SetProportional, SetJustify, SetOrientation;
static S8_t SetEdge;
static F_t  SetScale, SetWrapx;
static Col_t SetColor, SetDropColor;
static BG_t SetBackground;
static Void_t RenderFontBuffer;
static Print_t PrintString;
static int*      g_currArea = nullptr;
static uint8_t*  g_wantsHud = nullptr;
static uint32_t* g_timeMs   = nullptr;

static int      g_prevLevel   = 0;
static uint32_t g_lastSeenMs  = 0;
static float    g_lastSeenPos[3] = {0, 0, 0};

static void DrawStatus(const char* txt, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    uint16_t wide[48];
    int i = 0;
    for(; txt[i] && i < 47; ++i) wide[i] = (uint16_t)(uint8_t)txt[i];
    wide[i] = 0;

    float w = (float)ScreenW();
    float h = (float)ScreenH();

    SetFontStyle(1);
    SetProportional(1);
    SetBackground(0, 0);
    SetJustify(0);
    SetOrientation(1);
    SetWrapx(w);
    SetScale(TEXT_SCALE * (h / 448.0f));
    SetEdge(2);
    CRGBA drop = { 0, 0, 0, 255 };
    CRGBA col  = { r, g, b, a };
    SetDropColor(&drop);
    SetColor(&col);
    PrintString(POS_X * (w / 640.0f), POS_Y * (h / 448.0f), wide);
    RenderFontBuffer();
}

DECL_HOOKv(CHud_Draw)
{
    CHud_Draw();

    if(g_wantsHud && !*g_wantsHud) return;
    void* player = FindPlayerPed(-1);
    if(!player) return;
    uint8_t* wanted = (uint8_t*)FindPlayerWanted(-1);
    if(!wanted) return;

    int level = *(int*)(wanted + 0x2C);
    uint32_t now = *g_timeMs;

    if(level <= 0)
    {
        g_prevLevel = 0;
        DrawStatus("INCOGNITO", 255, 255, 255, 155);
        return;
    }

    float pos[3] = {0, 0, 0};
#if USE_GIVEUP
    FindPlayerCoors(pos, -1);
#endif

    if(g_prevLevel <= 0)
    {
        g_lastSeenMs = now;
        g_lastSeenPos[0] = pos[0]; g_lastSeenPos[1] = pos[1]; g_lastSeenPos[2] = pos[2];
    }
    g_prevLevel = level;

    int cops = 0;
    bool seen = false;
    for(int i = 0; i < 10; ++i)
    {
        void* cop = *(void**)(wanted + 0x1F4 + 4 * i);
        if(!cop || (uintptr_t)cop < 0x10000 || cop == player) continue;
        ++cops;
#if USE_SIGHT
        if(CanSeeEntity(cop, player, SIGHT_ARC)) seen = true;
#endif
    }

    if(seen)
    {
        g_lastSeenMs = now;
        g_lastSeenPos[0] = pos[0]; g_lastSeenPos[1] = pos[1]; g_lastSeenPos[2] = pos[2];
    }

#if USE_GIVEUP
    uint32_t unseenMs = now - g_lastSeenMs;
    if(!seen && level > 1 && unseenMs >= (uint32_t)GIVEUP_SECONDS * 1000)
    {
        float dx = pos[0] - g_lastSeenPos[0];
        float dy = pos[1] - g_lastSeenPos[1];
        if(sqrtf(dx * dx + dy * dy) > FAR_DISTANCE)
        {
            SetWantedLevel(wanted, level - 1);
            g_lastSeenMs = now;
        }
    }
#endif

    char buf[48];
    if(g_currArea && *g_currArea != 0)
    {
        DrawStatus("INSIDE", 220, 20, 60, 255);
    }
    else if(seen)
    {
        DrawStatus("HOSTILE", 255, 60, 60, 255);
    }
    else
    {
        unsigned secs = (now - g_lastSeenMs) / 1000;
        if(cops > 0) snprintf(buf, sizeof(buf), "SEARCHING %us", secs);
        else         snprintf(buf, sizeof(buf), "EVADING %us", secs);
        if(cops > 0) DrawStatus(buf, 255, 165, 0, 255);
        else         DrawStatus(buf, 120, 200, 255, 255);
    }
}

extern "C" void OnModLoad()
{
    void* h = aml->GetLibHandle("libGTASA.so");
    if(!h) return;

    ScreenW          = (GetInt_t)aml->GetSym(h, "_Z17OS_ScreenGetWidthv");
    ScreenH          = (GetInt_t)aml->GetSym(h, "_Z18OS_ScreenGetHeightv");
    FindPlayerWanted = (FindPlayerWanted_t)aml->GetSym(h, "_Z16FindPlayerWantedi");
    FindPlayerPed    = (FindPlayerPed_t)aml->GetSym(h, "_Z13FindPlayerPedi");
#if USE_GIVEUP
    FindPlayerCoors  = (FindPlayerCoors_t)aml->GetSym(h, "_Z15FindPlayerCoorsi");
    SetWantedLevel   = (SetWanted_t)aml->GetSym(h, "_ZN7CWanted14SetWantedLevelEi");
    if(!FindPlayerCoors || !SetWantedLevel) return;
#endif
#if USE_SIGHT
    CanSeeEntity     = (CanSee_t)aml->GetSym(h, "_ZN4CPed12CanSeeEntityEP7CEntityf");
    if(!CanSeeEntity) return;
#endif
    SetFontStyle     = (U8_t)aml->GetSym(h, "_ZN5CFont12SetFontStyleEh");
    SetProportional  = (U8_t)aml->GetSym(h, "_ZN5CFont15SetProportionalEh");
    SetJustify       = (U8_t)aml->GetSym(h, "_ZN5CFont10SetJustifyEh");
    SetOrientation   = (U8_t)aml->GetSym(h, "_ZN5CFont14SetOrientationEh");
    SetEdge          = (S8_t)aml->GetSym(h, "_ZN5CFont7SetEdgeEa");
    SetScale         = (F_t)aml->GetSym(h, "_ZN5CFont8SetScaleEf");
    SetWrapx         = (F_t)aml->GetSym(h, "_ZN5CFont8SetWrapxEf");
    SetColor         = (Col_t)aml->GetSym(h, "_ZN5CFont8SetColorE5CRGBA");
    SetDropColor     = (Col_t)aml->GetSym(h, "_ZN5CFont12SetDropColorE5CRGBA");
    SetBackground    = (BG_t)aml->GetSym(h, "_ZN5CFont13SetBackgroundEhh");
    RenderFontBuffer = (Void_t)aml->GetSym(h, "_ZN5CFont16RenderFontBufferEv");
    PrintString      = (Print_t)aml->GetSym(h, "_ZN5CFont11PrintStringEffPt");
    g_currArea       = (int*)aml->GetSym(h, "_ZN5CGame8currAreaE");
    g_wantsHud       = (uint8_t*)aml->GetSym(h, "_ZN4CHud19m_Wants_To_Draw_HudE");
    g_timeMs         = (uint32_t*)aml->GetSym(h, "_ZN6CTimer22m_snTimeInMillisecondsE");

    if(!ScreenW || !ScreenH || !FindPlayerWanted || !FindPlayerPed ||
       !g_timeMs || !SetFontStyle || !SetProportional ||
       !SetJustify || !SetOrientation || !SetEdge || !SetScale || !SetWrapx || !SetColor ||
       !SetDropColor || !SetBackground || !RenderFontBuffer || !PrintString) return;

    HOOKSYM(CHud_Draw, h, "_ZN4CHud4DrawEv");
}
