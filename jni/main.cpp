#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <stdint.h>

MYMODCFG(local.copstatus, CopStatus, 1.1, user)

// ===================== AJUSTES (edite aqui) =====================
#define POS_X       50.0f
#define POS_Y      322.0f
#define TEXT_SCALE   0.6f
// ================================================================

typedef int   (*GetInt_t)();
typedef void* (*FindPlayerWanted_t)(int);
typedef void* (*FindPlayerPed_t)(int);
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
static U8_t SetFontStyle, SetProportional, SetJustify, SetOrientation;
static S8_t SetEdge;
static F_t  SetScale, SetWrapx;
static Col_t SetColor, SetDropColor;
static BG_t SetBackground;
static Void_t RenderFontBuffer;
static Print_t PrintString;
static int*     g_currArea  = nullptr;
static uint8_t* g_wantsHud  = nullptr;

static void DrawStatus(const char* txt, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    uint16_t wide[32];
    int i = 0;
    for(; txt[i] && i < 31; ++i) wide[i] = (uint16_t)(uint8_t)txt[i];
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
    if(!FindPlayerPed(-1)) return;
    void* wanted = FindPlayerWanted(-1);
    if(!wanted) return;

    int level = *(int*)((uintptr_t)wanted + 0x2C);
    if(level > 0)
    {
        if(g_currArea && *g_currArea != 0) DrawStatus("INSIDE", 220, 20, 60, 255);
        else                               DrawStatus("WANTED", 255, 255, 0, 255);
    }
    else
    {
        DrawStatus("INCOGNITO", 255, 255, 255, 155);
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

    if(!ScreenW || !ScreenH || !FindPlayerWanted || !FindPlayerPed || !SetFontStyle || !SetProportional ||
       !SetJustify || !SetOrientation || !SetEdge || !SetScale || !SetWrapx || !SetColor ||
       !SetDropColor || !SetBackground || !RenderFontBuffer || !PrintString) return;

    HOOKSYM(CHud_Draw, h, "_ZN4CHud4DrawEv");
}
