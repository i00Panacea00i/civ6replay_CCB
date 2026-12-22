#include "Viewer.h"
#include "Asset.h"
#include <assert.h>
#include <algorithm>
#include <filesystem>
#include <string>
#include <iostream>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include "resource.h"
#include "cereal/archives/binary.hpp"
#include "gif.h"
#include "zip_file.h"
#include "stdio.h"
#include "Crc.h"
#include "CityNamesZh.h"
#include "Bundle.h"
#include <fstream>
#include <tlhelp32.h>

#define HEX_WIDTH 186.f
#define HEX_HEIGHT 215.f

// panel chrome shared by the utility plates (navigation, minimap). The full
// palette lives further down with the other game UI helpers
namespace gameUI
{
	void PlateFrame(const ImVec2& a, const ImVec2& b);
	void Banner(const char* title, float x0, float x1, float y, float h);
}

// game UI faces, loaded once at startup : the classical serif for the headings
// and the two sizes of the hand written face for the values. They are defined
// here so the map overlays can paint labels with them too
static ImFont* g_fontHead = nullptr;
static ImFont* g_fontBody = nullptr;
static ImFont* g_fontSmall = nullptr;
// 城市名单独一份中文图集：栅格化得比任何缩放下的字号都大，再用
// AddText(font, size) 缩到当前字号，放大时不糊。字面取楷体，与题头同一支笔
static ImFont* g_fontCity = nullptr;
static const float kCityNameZoomSize = 24.f;   // 缩放 1 时的字号
static const float kCityNameMinSize = 14.f;    // 缩到最小也留得住字形
static const float kCityNameRaster = 48.f;     // 图集栅格尺寸 = 缩放 2 时的字号

// 这张图集里是否有这个名字的每一个字。字体只收了译名用到的字形，玩家手改的
// 名字、模组城市可能落在范围外，那就退回 UI 字体，宁可略小也不要出现方块
static bool CityFontCovers(ImFont* font, const char* text)
{
	if (!font || !text)
		return false;
	const char* p = text;
	while (*p)
	{
		unsigned int c = 0;
		p += ImTextCharFromUtf8(&c, p, NULL);
		if (!font->FindGlyphNoFallback((ImWchar)c))
			return false;
	}
	return true;
}

static ImFont* CityNameFont(const char* text)
{
	if (g_fontCity && CityFontCovers(g_fontCity, text))
		return g_fontCity;
	return ImGui::GetFont();
}

// 字号跟着缩放走，与横幅一起放大，上限压在图集栅格上，永远是缩小采样
static float CityNameSize(float zoom, ImFont* font)
{
	float size = kCityNameZoomSize * zoom;
	const float cap = (font == g_fontCity) ? kCityNameRaster : 18.f;
	return max(kCityNameMinSize, min(size, cap));
}

imgui_addons::ImGuiFileBrowser Viewer::file_dialog = imgui_addons::ImGuiFileBrowser();
imgui_addons::ImGuiFileBrowser Viewer::file_dialog_civ = imgui_addons::ImGuiFileBrowser();

//-------------------------
// cinema looks : a look is a stack of cheap draw list effects painted over the
// map, in the order the eye reads them : colour grade first, then the optical
// artefacts of the lens (vignette, leak), then the marks of the film stock
// (grain, dust, flicker) and finally the frame of the camera that shot it
struct CinemaLook
{
    const char* name;
    ImVec4 gradeTop;        // colour wash over the top half of the frame
    ImVec4 gradeBottom;     // and over the bottom half : together they grade
    float vignette;         // corner falloff strength
    float grain;            // film grain density
    float scanline;         // crt / vhs line pattern
    float letterbox;        // bar height as a fraction of the screen height
    float leak;             // corner light leak
    float dust;             // dirt specks and scratches
    float flicker;          // projector brightness pulse
    float contrast;         // flat black wash that crushes the midtones
    int hud;                // 0 none, 1 frame marks, 2 camcorder readout
    int leakCorner;         // 0 top left, 1 top right, 2 bottom left, 3 bottom right
    ImU32 accent;           // ink of the hud marks, and of the antique frame
    // the furniture of the older pictures : only the classical looks use these
    int frame;              // 0 none, 1 gilt rule, 2 illuminated frame with corner blocks
    float mottle;           // foxing and stains on the paper
    float weave;            // linen weave of a canvas or a tapestry
};

// ordered from the plain map to the heaviest stock. Every look stays readable :
// the grade is kept light and the artefacts sit at the edges of the frame, so
// the replay can still be followed while it is being watched like a film
static const CinemaLook kCinemaLooks[] =
{
    { "原色",        ImVec4(0.f, 0.f, 0.f, 0.f),          ImVec4(0.f, 0.f, 0.f, 0.f),
      0.00f, 0.00f, 0.00f, 0.000f, 0.00f, 0.00f, 0.00f, 0.00f, 0, 0, IM_COL32(226, 190, 130, 255) },
    { "暖色电影",    ImVec4(1.00f, 0.62f, 0.28f, 0.10f),  ImVec4(0.88f, 0.46f, 0.18f, 0.10f),
      0.50f, 0.10f, 0.00f, 0.055f, 0.25f, 0.00f, 0.06f, 0.05f, 0, 0, IM_COL32(226, 190, 130, 255) },
    { "冷色夜色",    ImVec4(0.30f, 0.55f, 1.00f, 0.10f),  ImVec4(0.10f, 0.26f, 0.60f, 0.14f),
      0.55f, 0.08f, 0.00f, 0.055f, 0.00f, 0.00f, 0.05f, 0.10f, 0, 1, IM_COL32(170, 200, 240, 255) },
    { "黑白胶片",    ImVec4(0.58f, 0.58f, 0.58f, 0.20f),  ImVec4(0.48f, 0.48f, 0.48f, 0.22f),
      0.60f, 0.55f, 0.00f, 0.075f, 0.00f, 0.55f, 0.30f, 0.12f, 0, 0, IM_COL32(226, 226, 222, 255) },
    { "复古颗粒",    ImVec4(0.85f, 0.68f, 0.36f, 0.15f),  ImVec4(0.70f, 0.50f, 0.26f, 0.18f),
      0.65f, 0.75f, 0.00f, 0.050f, 0.15f, 0.60f, 0.45f, 0.12f, 1, 0, IM_COL32(232, 204, 150, 255) },
    { "深蓝夜戏",    ImVec4(0.08f, 0.18f, 0.42f, 0.16f),  ImVec4(0.03f, 0.09f, 0.26f, 0.20f),
      0.70f, 0.10f, 0.00f, 0.060f, 0.00f, 0.00f, 0.05f, 0.14f, 0, 2, IM_COL32(130, 170, 230, 255) },
    { "青橙大片",    ImVec4(1.00f, 0.62f, 0.30f, 0.11f),  ImVec4(0.08f, 0.44f, 0.55f, 0.15f),
      0.50f, 0.10f, 0.00f, 0.085f, 0.20f, 0.00f, 0.05f, 0.08f, 0, 0, IM_COL32(240, 196, 140, 255) },
    { "黄金时刻",    ImVec4(1.00f, 0.72f, 0.32f, 0.14f),  ImVec4(0.95f, 0.44f, 0.14f, 0.16f),
      0.45f, 0.10f, 0.00f, 0.060f, 0.75f, 0.00f, 0.05f, 0.06f, 0, 0, IM_COL32(250, 214, 150, 255) },
    { "沼泽绿",      ImVec4(0.30f, 0.42f, 0.22f, 0.16f),  ImVec4(0.20f, 0.31f, 0.14f, 0.20f),
      0.68f, 0.45f, 0.00f, 0.100f, 0.00f, 0.45f, 0.10f, 0.14f, 0, 0, IM_COL32(190, 206, 150, 255) },
    { "老电影 8mm",  ImVec4(0.55f, 0.42f, 0.24f, 0.22f),  ImVec4(0.42f, 0.31f, 0.17f, 0.26f),
      0.80f, 1.00f, 0.00f, 0.100f, 0.30f, 0.85f, 0.55f, 0.18f, 1, 1, IM_COL32(236, 216, 168, 255) },
    { "霓虹赛博",    ImVec4(0.85f, 0.15f, 0.55f, 0.12f),  ImVec4(0.10f, 0.65f, 0.85f, 0.12f),
      0.40f, 0.18f, 0.45f, 0.000f, 0.35f, 0.00f, 0.06f, 0.10f, 1, 3, IM_COL32(120, 230, 255, 255) },
    { "监控录像",    ImVec4(0.25f, 0.55f, 0.45f, 0.14f),  ImVec4(0.14f, 0.39f, 0.34f, 0.16f),
      0.45f, 0.80f, 1.00f, 0.000f, 0.00f, 0.00f, 0.10f, 0.12f, 2, 0, IM_COL32(150, 235, 190, 255) },
    { "冷峻纪实",    ImVec4(0.55f, 0.55f, 0.55f, 0.16f),  ImVec4(0.44f, 0.44f, 0.44f, 0.18f),
      0.75f, 0.30f, 0.00f, 0.120f, 0.00f, 0.00f, 0.05f, 0.12f, 0, 0, IM_COL32(226, 226, 222, 255) },
    { "黄昏霞光",    ImVec4(0.55f, 0.30f, 0.55f, 0.14f),  ImVec4(1.00f, 0.55f, 0.25f, 0.16f),
      0.48f, 0.10f, 0.00f, 0.060f, 0.65f, 0.00f, 0.05f, 0.06f, 0, 3, IM_COL32(248, 200, 170, 255) },

    //-------------------------
    // the older pictures : antique, medieval and renaissance plates. They trade
    // the artefacts of a lens for the furniture of a page - the paper, the weave
    // of the canvas and the gilt rule of the frame - so the map reads like an
    // atlas leaf or a fresco instead of a film still
    { "羊皮纸",      ImVec4(0.90f, 0.78f, 0.52f, 0.13f),  ImVec4(0.76f, 0.62f, 0.36f, 0.17f),
      0.62f, 0.28f, 0.00f, 0.000f, 0.30f, 0.55f, 0.10f, 0.10f, 0, 0, IM_COL32(214, 176, 110, 255), 1, 0.85f, 0.25f },
    { "泥金抄本",    ImVec4(0.10f, 0.20f, 0.52f, 0.13f),  ImVec4(0.52f, 0.18f, 0.14f, 0.12f),
      0.60f, 0.20f, 0.00f, 0.045f, 0.45f, 0.25f, 0.10f, 0.12f, 0, 0, IM_COL32(232, 196, 110, 255), 2, 0.30f, 0.00f },
    { "庞贝壁画",    ImVec4(0.60f, 0.20f, 0.14f, 0.16f),  ImVec4(0.90f, 0.76f, 0.54f, 0.13f),
      0.55f, 0.22f, 0.00f, 0.040f, 0.00f, 0.20f, 0.05f, 0.10f, 0, 0, IM_COL32(212, 168, 120, 255), 1, 0.50f, 0.20f },
    { "文艺复兴",    ImVec4(0.95f, 0.76f, 0.42f, 0.12f),  ImVec4(0.12f, 0.20f, 0.26f, 0.16f),
      0.58f, 0.12f, 0.00f, 0.070f, 0.55f, 0.10f, 0.05f, 0.10f, 0, 0, IM_COL32(230, 200, 140, 255), 1, 0.15f, 0.00f },
    { "巴洛克明暗",  ImVec4(0.12f, 0.10f, 0.07f, 0.10f),  ImVec4(0.05f, 0.04f, 0.03f, 0.26f),
      0.90f, 0.16f, 0.00f, 0.100f, 0.55f, 0.05f, 0.04f, 0.28f, 0, 1, IM_COL32(210, 186, 140, 255), 0, 0.00f, 0.00f },
    { "哥特",        ImVec4(0.20f, 0.26f, 0.32f, 0.14f),  ImVec4(0.08f, 0.10f, 0.14f, 0.22f),
      0.82f, 0.18f, 0.00f, 0.100f, 0.00f, 0.00f, 0.05f, 0.20f, 0, 0, IM_COL32(190, 200, 214, 255), 1, 0.00f, 0.45f },
    { "拜占庭金",    ImVec4(0.92f, 0.72f, 0.30f, 0.13f),  ImVec4(0.22f, 0.12f, 0.36f, 0.18f),
      0.62f, 0.14f, 0.00f, 0.030f, 0.35f, 0.10f, 0.05f, 0.12f, 0, 0, IM_COL32(240, 206, 120, 255), 2, 0.25f, 0.00f },
    { "青铜时代",    ImVec4(0.42f, 0.46f, 0.30f, 0.15f),  ImVec4(0.26f, 0.30f, 0.20f, 0.20f),
      0.72f, 0.38f, 0.00f, 0.060f, 0.00f, 0.35f, 0.08f, 0.14f, 0, 0, IM_COL32(196, 182, 140, 255), 1, 0.45f, 0.50f },
    { "水墨古卷",    ImVec4(0.86f, 0.86f, 0.84f, 0.20f),  ImVec4(0.78f, 0.78f, 0.76f, 0.24f),
      0.55f, 0.20f, 0.00f, 0.000f, 0.00f, 0.30f, 0.00f, 0.14f, 0, 0, IM_COL32(84, 82, 78, 255), 1, 0.35f, 0.15f },
};
static const int kCinemaLookCount = IM_ARRAYSIZE(kCinemaLooks);

Viewer::Viewer(HINSTANCE hInstance, unsigned int Width, unsigned int Height) : dSimulator(*this) {
    scroll = ImVec2(0, 0);
    zoom = 0.5f;
    loaded = false;
    iCurrentState = 0;
    iSelectedTile = -1;
    iCityCardTile = -1;
    bDrawMinimap = true;
    bDrawResume = true;
    minimapSize = 2;
    bDrawEconomicStats = false;
    bDrawMilitaryStats = false;
    bDrawTech = false;
    bDrawCityState = false;
    bDrawCivic = false;
    bDrawReligions = false;
    bDrawGreatPeople = false;
    iVisibilityFromPlayer = -1;
    fogOfWarMinimap = false;
    filter = 0;
    bAutomatic = false;
    timeBeforeNext = 2.0f;
    bLimitResumeToVisibility = false;
    bWorldMap = false;
    bCapitalPlates = false;
    navPanelRect = ImVec4(0.f, 0.f, 0.f, 0.f);
    minimapPanelRect = ImVec4(0.f, 0.f, 0.f, 0.f);
    screenSize = ImVec2(1280.f, 720.f);
    bCinemaMode = false;
    bCinemaYieldBoard = false;
    iCinemaFilter = 0;
    cinemaZoom = 1.f;
    cinemaCursorScale = 1.f;
    cinemaHintTimer = 0.f;
    cinemaGrace = 0.f;
    cinemaFlash = 0.f;
    pWindow = NULL;
    savedWinX = savedWinY = savedWinW = savedWinH = 0;
    bDualVision = false;
    bDualVisionFilter = true;
    iDualTeamA = 0;
    iDualTeamB = 1;
    // cool blue for the first team, warm orange for the second, violet where
    // the two lines of sight cover the same tile
    dualVisionColorA = ImVec4(0.22f, 0.55f, 1.00f, 0.38f);
    dualVisionColorB = ImVec4(1.00f, 0.44f, 0.18f, 0.38f);
    dualVisionColorOverlap = ImVec4(0.62f, 0.32f, 0.95f, 0.50f);
    bDrawPolicies = false;
    bDrawHuts = false;
    bDrawHutTiles = false;
    // pure blue cell, translucent enough to read the terrain under it
    hutTileColor = ImVec4(0.16f, 0.52f, 1.00f, 0.55f);
    bDrawHardTech = false;
    bDrawDistrict = false;
    bDrawMapStats = false;
    bDrawGoldUsage = false;
    bDrawGameProgression = false;
    const char* user = getenv("USERPROFILE");
    char path[1024];
    sprintf(path, "%s%s", user, "/Documents/My Games/Sid Meier's Civilization VI/Saves/Multi/");
    file_dialog.initCurrentPath(path);
    hsicon = NULL;
    searchFocus = false;
    bShowYieldOnTile = false;
    bReliefMode = true;
    reliefStrength = 0.6f;
    bAtmosphere = true;
    viewTilt = 0.55f;
    m_yScale = 1.f;
    m_hScale = 1.f;
    bUnitAnim = true;
    bTileAnim = true;
    cropAnimScale = 1.f;
    bEnvLight = true;
    mapBrightness = 1.0f;
    bTerritoryFill = true;
    // the game lets the terrain show and draws borders as thin inked lines, so
    // the wash stays light and the hex seams stay hair thin
    territoryFillDepth = 0.42f;
    seamBlend = 1.f;
    seamLineAlpha = 0.18f;
    seamLineWidth = 1.3f;
    bSeamFlat = true;
    bSeamHills = true;
    bSeamMountains = true;
    bSeamCoast = true;
    bSeamOcean = true;
    borderOpacity = 1.f;
    borderWidth = 20.f;
    yieldIconScale = 1.f;
    yieldOpacity = 1.f;
    districtBlockScale = 1.f;
    unitFlagPickBase = 1.f;
    unitFlagCupBase = 0.71f;
    unitFlagScale = 1.35f;
    unitFlagMilitaryScale = 1.f;
    unitFlagSupportScale = 1.f;
    unitHealthArcGap = 3.f;
    unitHealthArcLen = 0.62f;
    unitStarScale = 1.f;
    unitFlagTradeScale = 1.35f;
    roadWidthScale = 0.7f;
    roadTone = 1.f;
    bUnownedUnitFilter = false;
    unownedUnitFilterDepth = 0.35f;
    bUnownedTileFilter = false;
    unownedTileFilterDepth = 0.25f;
    bUnitArrows = true;
    arrowThickness = 0.6f;
    // startup preset : read after every default above is set, so the file only
    // has to carry what the user actually changed
    bPresetActive = false;
    presetNotice[0] = 0;
    presetNoticeTimer = 0.f;
    bPresetActive = LoadPreset();

    Start(hInstance, Width, Height);

}

void getFilesList(std::string filePath, std::string extension, std::queue<std::string>& returnFileName)
{
    WIN32_FIND_DATA fileInfo;
    HANDLE hFind;
    std::string  fullPath = filePath + "*" + extension;
    hFind = FindFirstFile(fullPath.c_str(), &fileInfo);
    if (hFind != INVALID_HANDLE_VALUE) {
        returnFileName.push(filePath + fileInfo.cFileName);
        while (FindNextFile(hFind, &fileInfo) != 0) {
            returnFileName.push(filePath + fileInfo.cFileName);
        }
    }
}


static void* IniDefaultBBGPath_ReadOpen(ImGuiContext*, ImGuiSettingsHandler* handler, const char* name)
{
    return (void*)&((SaveLoader*)handler->UserData)->defaultBBGPath;
}

static void IniDefaultBBGPath_ReadLine(ImGuiContext* ctx, ImGuiSettingsHandler* handler, void* entry, const char* line)
{
    ImGuiContext& g = *ctx;
    ImGuiWindowSettings* settings = (ImGuiWindowSettings*)entry;
    SaveLoader& loader = *((SaveLoader*)handler->UserData);
    loader.bbgPath = line;
}

static void IniDefaultBBGPath_WriteAll(ImGuiContext* ctx, ImGuiSettingsHandler* handler, ImGuiTextBuffer* buf)
{
    buf->appendf("[%s][%s]\n", handler->TypeName, handler->TypeName);
    buf->appendf("%s", ((SaveLoader*)handler->UserData)->bbgPath.string().c_str()); // not \n because it is last
}


static void* IniDefaultCivPath_ReadOpen(ImGuiContext*, ImGuiSettingsHandler* handler, const char* name)
{
    return (void*)&((SaveLoader*)handler->UserData)->defaultCivPath;
}

static void IniDefaultCivPath_ReadLine(ImGuiContext* ctx, ImGuiSettingsHandler* handler, void* entry, const char* line)
{
    ImGuiContext& g = *ctx;
    ImGuiWindowSettings* settings = (ImGuiWindowSettings*)entry;
    SaveLoader& loader = *((SaveLoader*)handler->UserData);
    loader.civPath = line;
}

static void IniDefaultCivPath_WriteAll(ImGuiContext* ctx, ImGuiSettingsHandler* handler, ImGuiTextBuffer* buf)
{
    buf->appendf("[%s][%s]\n", handler->TypeName, handler->TypeName);
    buf->appendf("%s\n", ((SaveLoader*)handler->UserData)->civPath.string().c_str()); // not \n because it is last
}


static void* IniDefaultPath_ReadOpen(ImGuiContext*, ImGuiSettingsHandler* handler, const char* name)
{
    return (void*)&((imgui_addons::ImGuiFileBrowser*)handler->UserData)->current_path;
}

static void IniDefaultPath_ReadLine(ImGuiContext* ctx, ImGuiSettingsHandler* handler, void* entry, const char* line)
{
    ImGuiContext& g = *ctx;
    ImGuiWindowSettings* settings = (ImGuiWindowSettings*)entry;
    ((imgui_addons::ImGuiFileBrowser*)handler->UserData)->initCurrentPath(line);
}

static void IniDefaultPath_WriteAll(ImGuiContext* ctx, ImGuiSettingsHandler* handler, ImGuiTextBuffer* buf)
{
    buf->appendf("[%s][%s]\n", handler->TypeName, handler->TypeName);
    buf->appendf("%s\n", ((imgui_addons::ImGuiFileBrowser*)handler->UserData)->current_path.c_str());
}

void Viewer::initIniHandler()
{
    ImGuiContext& g = *GImGui;
    {
        ImGuiSettingsHandler ini_handler;
        ini_handler.TypeName = "DefaultOpenPath";
        ini_handler.TypeHash = ImHashStr("DefaultOpenPath");
        ini_handler.ReadOpenFn = IniDefaultPath_ReadOpen;
        ini_handler.ReadLineFn = IniDefaultPath_ReadLine;
        ini_handler.WriteAllFn = IniDefaultPath_WriteAll;
        ini_handler.UserData = &Viewer::file_dialog;
        g.SettingsHandlers.push_back(ini_handler);
    }
    {
        ImGuiSettingsHandler ini_handler;
        ini_handler.TypeName = "DefaultCivPath";
        ini_handler.TypeHash = ImHashStr("DefaultCivPath");
        ini_handler.ReadOpenFn = IniDefaultCivPath_ReadOpen;
        ini_handler.ReadLineFn = IniDefaultCivPath_ReadLine;
        ini_handler.WriteAllFn = IniDefaultCivPath_WriteAll;
        ini_handler.UserData = &loader;
        g.SettingsHandlers.push_back(ini_handler);
    }
    {
        ImGuiSettingsHandler ini_handler;
        ini_handler.TypeName = "DefaultBBGPath";
        ini_handler.TypeHash = ImHashStr("DefaultBBGPath");
        ini_handler.ReadOpenFn = IniDefaultBBGPath_ReadOpen;
        ini_handler.ReadLineFn = IniDefaultBBGPath_ReadLine;
        ini_handler.WriteAllFn = IniDefaultBBGPath_WriteAll;
        ini_handler.UserData = &loader;
        g.SettingsHandlers.push_back(ini_handler);
    }

}

void Viewer::DrawTooltipImage(unsigned int type, float zoom)
{
    DrawImage(type, 0.f, 0.f, zoom, ImVec4(0.f, 0.f, 1.f, 1.f));
    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::Text("%s", loader.assets[type].name);
        ImGui::EndTooltip();
    }
}

void setPixel(uint8_t* image, int xx, int yy, int width, ImVec4 color)
{
    uint8_t red = (uint8_t)roundf(255.0f * color.x);
    uint8_t grn = (uint8_t)roundf(255.0f * color.y);
    uint8_t blu = (uint8_t)roundf(255.0f * color.z);
    uint8_t alpha = (uint8_t)roundf(255.0f * color.w);

    uint8_t* pixel = &image[(yy * width + xx) * 4];
    pixel[0] = red;
    pixel[1] = grn;
    pixel[2] = blu;
    pixel[3] = alpha;

}
void drawHexagon(uint8_t* image, int size, int width, int xPixelHex, int yPixelHex, ImVec4 color)
{
    for (int k = 0; k < size; k++)
    {
        int pixelCount = k * 2 + 1;
        int y = yPixelHex + k;
        int xOffset = size - k;
        for (int l = 0; l < pixelCount; l++)
        {
            int x = xPixelHex + xOffset + l;
            setPixel(image, x, y, width, color);
        }
    }
    for (int k = 0; k < size; k++)
    {
        int pixelCount = size * 2 + 1;
        int y = yPixelHex + k + size;
        for (int l = 0; l < pixelCount; l++)
        {
            int x = xPixelHex + l;
            setPixel(image, x, y, width, color);
        }
    }
    for (int k = 0; k < size; k++)
    {
        int pixelCount = k * 2 + 1;
        int y = yPixelHex + (size - k - 1) + 2 * size;
        int xOffset = size - k;
        for (int l = 0; l < pixelCount; l++)
        {
            int x = xPixelHex + xOffset + l;
            setPixel(image, x, y, width, color);
        }
    }

}
void CreateGif(const char* gifPath, const SaveLoader& loader, int size, int speed)
{

    const CivVIGame& game = loader.Games.begin()->second;
    const CivVIState& state0 = *loader.States.begin();

    // Create a gif
    int height = state0.tiles.size() / state0.width;
    int pixelWidth = state0.width * ((size * 2) + 2) + size + 1;
    int pixelheight = (height + 1) * 2 * size;

    uint8_t* image = new uint8_t[pixelWidth * pixelheight * 4];
    memset(image, 0, pixelWidth * pixelheight * 4);

    GifWriter writer = {};
    GifBegin(&writer, gifPath, pixelWidth, pixelheight, 2, 8, true);

    int bottompixel = height * 2 * size - size;

    for (int frame = 0; frame < loader.States.size(); ++frame)
    {
        const CivVIState& state = loader.States[frame];
        for (int i = 0; i < state.width; i++)
        {
            for (int j = 0; j < height; j++)
            {
                const Tile& tile = state.tiles[i + j * state.width];

                ImColor color;
                if (tile.iPlayer < 64)
                {
                    if (tile.pCity)
                    {
                        color = state.pGame->playersInfo[tile.iPlayer].secondaryColor;
                        color.Value.w = 1.0f;
                    }
                    else
                    {
                        color = state.pGame->playersInfo[tile.iPlayer].primaryColor;
                        color.Value.w = 1.0f;
                    }

                }
                else if (tile.terrain == 0x47c909dd) //sea
                {
                    color = ImColor(18.f / 256.f, 18.f / 256.f, 34.f / 256.f, 1.0f);
                }
                else if (tile.terrain == 0x4a707a11) //coast and lake
                {
                    color = ImColor(20.f / 256.f, 35.f / 256.f, 50.f / 256.f, 1.0f);
                }
                else if (tile.terrain == 0x29b146f4 || tile.terrain == 0xe5031280 || tile.terrain == 0x67ea840f) //snow
                {
                    color = ImColor(80.f / 256.f, 90.f / 256.f, 90.f / 256.f, 1.0f);
                }
                else if (tile.terrain == 0xdf49ddbd || tile.terrain == 0xeb62b0f6 || tile.terrain == 0x48f29eab) //tundra
                {
                    color = ImColor(66.f / 256.f, 65.f / 256.f, 52.f / 256.f, 1.0f);
                }
                else if (tile.terrain == 0x5490bef9 || tile.terrain == 0xb94134b3 || tile.terrain == 0xe5a80a2c) //desert
                {
                    color = ImColor(100.f / 256.f, 80.f / 256.f, 45.f / 256.f, 1.0f);
                }
                else if (tile.terrain == 0x5f83b433 || tile.terrain == 0x6e9d0c70 || tile.terrain == 0x83e7c630) //grass
                {
                    color = ImColor(40.f / 256.f, 50.f / 256.f, 20.f / 256.f, 1.0f);
                }
                else //plain
                {
                    color = ImColor(60.f / 256.f, 65.f / 256.f, 30.f / 256.f, 1.0f);
                }

                int xPixelHex = i * ((size * 2) + 2);
                int yPixelHex = bottompixel - j * 2 * size;
                if (j % 2)
                {
                    xPixelHex += size + 1;
                }

                drawHexagon(image, size, pixelWidth, xPixelHex, yPixelHex, color.Value);

                if (tile.units.size())
                {
                    int iUnitPlayer = tile.units[0]->player->iPlayer;
                    int xMiddleHex = xPixelHex + size - 2;
                    int yMiddleHex = yPixelHex + size;

                    ImColor pColor = state.pGame->playersInfo[iUnitPlayer].primaryColor;
                    ImColor sColor = state.pGame->playersInfo[iUnitPlayer].secondaryColor;

                    setPixel(image, xMiddleHex, yMiddleHex, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 1, yMiddleHex, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 2, yMiddleHex, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 3, yMiddleHex, pixelWidth, pColor);
                    setPixel(image, xMiddleHex, yMiddleHex + 1, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 3, yMiddleHex + 1, pixelWidth, pColor);
                    setPixel(image, xMiddleHex, yMiddleHex + 2, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 3, yMiddleHex + 2, pixelWidth, pColor);
                    setPixel(image, xMiddleHex, yMiddleHex + 3, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 1, yMiddleHex + 3, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 2, yMiddleHex + 3, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 3, yMiddleHex + 3, pixelWidth, pColor);

                    setPixel(image, xMiddleHex + 1, yMiddleHex - 1, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 2, yMiddleHex - 1, pixelWidth, pColor);
                    setPixel(image, xMiddleHex - 1, yMiddleHex + 1, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 4, yMiddleHex + 1, pixelWidth, pColor);
                    setPixel(image, xMiddleHex - 1, yMiddleHex + 2, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 4, yMiddleHex + 2, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 1, yMiddleHex + 4, pixelWidth, pColor);
                    setPixel(image, xMiddleHex + 2, yMiddleHex + 4, pixelWidth, pColor);

                    setPixel(image, xMiddleHex + 1, yMiddleHex + 1, pixelWidth, sColor);
                    setPixel(image, xMiddleHex + 2, yMiddleHex + 1, pixelWidth, sColor);
                    setPixel(image, xMiddleHex + 1, yMiddleHex + 2, pixelWidth, sColor);
                    setPixel(image, xMiddleHex + 2, yMiddleHex + 2, pixelWidth, sColor);

                }
            }
        }
        // Write the frame to the gif
        //printf("Writing frame %d...\n", frame);
        GifWriteFrame(&writer, image, pixelWidth, pixelheight, speed);
    }

    delete[] image;

    // Write EOF
    GifEnd(&writer);
}

// Now inside any function
void Viewer::showMainMenu()
{
    bool open = false, openDirectory = false;
    bool saveCivReplay = false, openCivReplay = false;
    bool saveGif = false;
    if (ImGui::BeginMainMenuBar())
    {
        if (ImGui::BeginMenu("菜单"))
        {
            if (ImGui::MenuItem("打开文件", NULL))
                open = true;
            if (ImGui::MenuItem("打开文件夹", NULL))
                openDirectory = true;


            if (ImGui::MenuItem("保存回放", NULL))
                saveCivReplay = true;
            if (ImGui::MenuItem("打开回放", NULL))
                openCivReplay = true;

            if (ImGui::MenuItem("保存 GIF", NULL))
                saveGif= true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("选项"))
        {
            ImGui::Checkbox("小地图", &bDrawMinimap);
            ImGui::SliderInt("小地图尺寸", &minimapSize, 1, 10);
            ImGui::Checkbox("小地图显示战争迷雾", &fogOfWarMinimap);
            ImGui::Checkbox("总览面板", &bDrawResume);
            ImGui::Checkbox("总览仅显示所选玩家", &bLimitResumeToVisibility);
            ImGui::Checkbox("在地块上显示产出 (Y)（测试版）", &bShowYieldOnTile);
            if (bShowYieldOnTile)
            {
                ImGui::SliderFloat("产出图标大小", &yieldIconScale, 0.4f, 2.5f, "%.2f");
                ImGui::SliderFloat("产出透明度", &yieldOpacity, 0.1f, 1.f, "%.2f");
            }
            ImGui::Separator();
            // world map mode : the whole board fitted inside one screen with a
            // data plate beside every capital
            if (ImGui::Checkbox("世界地图模式", &bWorldMap))
            {
                // the mode drives zoom and camera every frame, leaving it hands
                // the camera back at a zoom the wheel can still work with
                if (!bWorldMap)
                    zoom = max(zoom, 0.1f);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("将整个世界适配到屏幕，并标注每个首都");
            // the same capital plates on the normal camera, so a civ can be
            // labelled without giving up free pan and zoom
            ImGui::Checkbox("首都铭牌", &bCapitalPlates);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("在普通地图上标注每个首都，无需切换到世界地图模式");
            if (ImGui::MenuItem("影院模式"))
                EnterCinemaMode();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("全屏地图：方向键切换回合，滚轮缩放，ESC 退出");
            ImGui::Checkbox("产出总览", &bCinemaYieldBoard);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("在屏幕顶部显示所有玩家的科技、文化、食物、生产力、金币与信仰（影院模式下按 Y 切换）");
            ImGui::SliderFloat("影院指针大小", &cinemaCursorScale, 0.5f, 2.5f, "%.2f");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("影院模式下替换鼠标指针的罗马箭头大小（放映中按 [ 和 ] 调整）");
            // the look can be picked here too, so the show starts on the right
            // one instead of being flicked through with F
            if (ImGui::BeginMenu("影院滤镜"))
            {
                for (int k = 0; k < kCinemaLookCount; k++)
                    if (ImGui::MenuItem(kCinemaLooks[k].name, NULL, (iCinemaFilter % kCinemaLookCount) == k))
                        iCinemaFilter = k;
                ImGui::EndMenu();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("影院模式下覆盖在地图上的胶片滤镜（放映中按 F 切换）");
            // dual team vision : the map answers to the line of sight of two
            // teams at once, each one tinted with its own filter and the tiles
            // both of them watch with a third one
            if (ImGui::Checkbox("双队伍视野", &bDualVision) && bDualVision)
                iVisibilityFromPlayer = -1;    // the dual view owns the fog
            if (bDualVision)
            {
                CivVIState* pState = loader.loadedStateCount > 0 ? &loader.States[iCurrentState] : NULL;
                const int nbTeams = pState ? (int)pState->teams.size() : 0;
                // a team is labelled with the first player it holds, so the
                // combo reads like the roster of the game rather than a number
                auto teamLabel = [&](int iTeam, char* buf, size_t size)
                {
                    const std::vector<int>* members = NULL;
                    if (pState && iTeam >= 0 && iTeam < (int)pState->pGame->playersByTeams.size())
                        members = &pState->pGame->playersByTeams[iTeam];
                    if (members && !members->empty())
                        sprintf_s(buf, size, "队伍 %d (%s)", iTeam + 1,
                            pState->pGame->playersInfo[members->at(0)].pseudo);
                    else
                        sprintf_s(buf, size, "队伍 %d", iTeam + 1);
                };
                if (nbTeams > 0)
                {
                    if (iDualTeamA >= nbTeams)
                        iDualTeamA = 0;
                    if (iDualTeamB >= nbTeams)
                        iDualTeamB = nbTeams > 1 ? 1 : 0;
                    char labelA[320];
                    char labelB[320];
                    teamLabel(iDualTeamA, labelA, sizeof(labelA));
                    teamLabel(iDualTeamB, labelB, sizeof(labelB));
                    ImGui::SetNextItemWidth(240.f);
                    if (ImGui::BeginCombo("查看队伍 A", labelA))
                    {
                        for (int i = 0; i < nbTeams; i++)
                        {
                            char item[320];
                            teamLabel(i, item, sizeof(item));
                            if (ImGui::Selectable(item, i == iDualTeamA))
                                iDualTeamA = i;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SetNextItemWidth(240.f);
                    if (ImGui::BeginCombo("查看队伍 B", labelB))
                    {
                        for (int i = 0; i < nbTeams; i++)
                        {
                            char item[320];
                            teamLabel(i, item, sizeof(item));
                            if (ImGui::Selectable(item, i == iDualTeamB))
                                iDualTeamB = i;
                        }
                        ImGui::EndCombo();
                    }
                }
                else
                {
                    ImGui::TextDisabled("加载存档后可选择队伍");
                }
                // the alpha of each colour is the filter opacity
                ImGui::SetNextItemWidth(240.f);
                ImGui::ColorEdit4("队伍 A 滤镜", &dualVisionColorA.x);
                ImGui::SetNextItemWidth(240.f);
                ImGui::ColorEdit4("队伍 B 滤镜", &dualVisionColorB.x);
                ImGui::SetNextItemWidth(240.f);
                ImGui::ColorEdit4("重叠区域滤镜", &dualVisionColorOverlap.x);
                // the fog of the dual view can be kept without the colours :
                // the map then only answers to the union of the two lines of
                // sight and stays in its own palette
                ImGui::Checkbox("颜色滤镜", &bDualVisionFilter);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("关闭 = 仅显示共享视野，不在地图上着色");
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("面板"))
        {
            ImGui::Checkbox("科技 (T)", &bDrawTech);
            ImGui::Checkbox("市政 (C)", &bDrawCivic);
            ImGui::Checkbox("城邦 (S)", &bDrawCityState);
            ImGui::Checkbox("宗教 (R)", &bDrawReligions);
            ImGui::Checkbox("伟人 (G)", &bDrawGreatPeople);
            ImGui::Checkbox("政策 (P)", &bDrawPolicies);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("地图滤镜"))
        {
            if (ImGui::MenuItem("宗教", "1", filter == FILTER_RELIGION))
                filter = filter == FILTER_RELIGION ? FILTER_NONE : FILTER_RELIGION;
            if (ImGui::MenuItem("大陆", "2", filter == FILTER_CONTINENT))
                filter = filter == FILTER_CONTINENT ? FILTER_NONE : FILTER_CONTINENT;
            if(ImGui::MenuItem("魅力", "3", filter == FILTER_APPEAL))
                filter = filter == FILTER_APPEAL ? FILTER_NONE : FILTER_APPEAL;
            ImGui::Separator();
            // independent of the three filters above : this one is a toggle and
            // it is not limited to the tiles anyone can see
            ImGui::Checkbox("部落村庄地块 (H)", &bDrawHutTiles);
            ImGui::SetNextItemWidth(240.f);
            ImGui::ColorEdit4("村庄地块颜色", &hutTileColor.x);
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("统计"))
        {
            /*ImGui::Checkbox("经济", &bDrawEconomicStats);
            ImGui::Checkbox("军事", &bDrawMilitaryStats);*/
            ImGui::Checkbox("部落村庄", &bDrawHuts);
            ImGui::Checkbox("硬科技", &bDrawHardTech);
            ImGui::Checkbox("区域", &bDrawDistrict);
            ImGui::Checkbox("地图统计", &bDrawMapStats);
#if 0
            ImGui::Checkbox("金币使用", &bDrawGoldUsage);
#endif
            ImGui::Checkbox("游戏进程", &bDrawGameProgression);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("模拟器"))
        {
            if (ImGui::Checkbox("区域相邻加成", &dSimulator.enabled))
            {
                if (dSimulator.enabled)
                    dSimulator.Enable();
                else
                    dSimulator.Disable();
            }
            ImGui::EndMenu();
        }

        ImGui::EndMainMenuBar();
    }

    if (open) {
        ImGui::OpenPopup("打开文件");
    }
    if (openDirectory)
    {
        ImGui::OpenPopup("打开文件夹");
    }


    if (saveCivReplay)
    {
        ImGui::OpenPopup("保存回放");
    }
    if (openCivReplay)
    {
        ImGui::OpenPopup("加载回放");
    }

    if (saveGif)
    {
        ImGui::OpenPopup("保存 GIF");
    }

    try
    {
        bool isOpen = false;
        if (file_dialog.showFileDialog("打开文件", imgui_addons::ImGuiFileBrowser::DialogMode::OPEN, isOpen, ImVec2(700, 310), ".Civ6Save"))
        {
            //LogA("Open file %s ...\n", file_dialog.selected_path.c_str());
            loader.mtx.lock();
            loader.paths.push(file_dialog.selected_path);
            loader.mtx.unlock();
        }
        if (isOpen)
            searchFocus = true;
        if (file_dialog.showFileDialog("打开文件夹", imgui_addons::ImGuiFileBrowser::DialogMode::SELECT, isOpen, ImVec2(700, 310), ".Civ6Save"))
        {
            //LogA("Open directory %s ...\n", file_dialog.selected_path.c_str());
            loader.mtx.lock();
            std::string path = file_dialog.selected_path;
            getFilesList(path, ".Civ6Save", loader.paths);
            loader.mtx.unlock();
        }
        if (isOpen)
            searchFocus = true;
        if (file_dialog.showFileDialog("保存回放", imgui_addons::ImGuiFileBrowser::DialogMode::SAVE, isOpen, ImVec2(700, 310), ".Civ6Replay"))
        {
            std::string saveFile = file_dialog.selected_path;
            std::string zipFile = file_dialog.selected_path;
            if (saveFile.find(".Civ6Replay") == std::string::npos)
            {
                saveFile += ".Civ6ReplayTemp";
                zipFile += ".Civ6Replay";
            }
            else
            {
                saveFile += "Temp";
            }

            std::ofstream output(saveFile, std::ios::binary);
            cereal::BinaryOutputArchive oarchive(output); // Create an output archive
            oarchive(loader); // Write the data to the archive
            output.close();

            {
                miniz_cpp::zip_file zip;
                zip.write(saveFile, "save.Civ6ReplayTemp");
                zip.save(zipFile);
            }
            std::remove(saveFile.c_str());
        }
        if (isOpen)
            searchFocus = true;
        if (file_dialog.showFileDialog("加载回放", imgui_addons::ImGuiFileBrowser::DialogMode::OPEN, isOpen, ImVec2(700, 310), ".Civ6Replay"))
        {

            std::string saveFile = file_dialog.selected_path;
            std::string unzipPath = file_dialog.selected_path;

            while (1)
            {
                if (unzipPath.back() == '/' || unzipPath.back() == '\\')
                    break;
                unzipPath.pop_back();
            }

            miniz_cpp::zip_file file(saveFile);
            file.extractall(unzipPath);

            std::string unzipFile =  unzipPath + "save.Civ6ReplayTemp";

            std::ifstream input(unzipFile, std::ios::binary);
            cereal::BinaryInputArchive iarchive(input); // Create an input archive
            iarchive(loader); // Read the data from the archive
            input.close();

            std::remove(unzipFile.c_str());
        }
        if (isOpen)
            searchFocus = true;
        if (file_dialog.showFileDialog("保存 GIF", imgui_addons::ImGuiFileBrowser::DialogMode::SAVE, isOpen, ImVec2(700, 310), ".gif"))
        {
            std::string saveFile = file_dialog.selected_path;
            if (saveFile.find(".gif") == std::string::npos)
            {
                saveFile += ".gif";
            }
            CreateGif(saveFile.c_str(), loader, 5, 30);
        }
        if (isOpen)
            searchFocus = true;
    }
    catch (std::exception e)
    {
        //LogA("Error in File dialog %s ...\n", e.what());
    }
}

bool Viewer::LoadAssets()
{
    if (!loader.endLoadCivDb)
        return false;
    char selected_path[] = "./image";
    //--
    int count = 0;

    char path[512];

    //LogA("Load assets ...\n");

    std::vector<unsigned int>::iterator p;
    for (p = loader.assets.imageAssets.begin(); p != loader.assets.imageAssets.end(); p++)
    {
        Asset& a = loader.assets.assets[*p];
        if (!a.bImage)
            continue;
        sprintf(path, "%s\\%s\\%s.png", selected_path, a.folderName, a.imageName);
        if (a.LoadAsset(path))
            count++;

        if (count >= 256)
        {
            return false;
        }
    }
    //LogA("End Load assets %d\n", count);
    return true;

}

bool civIsRunning()
{
    PROCESSENTRY32 pe32 = { 0 };
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    pe32.dwSize = sizeof(PROCESSENTRY32);
    Process32First(hSnap, &pe32);     // Can throw away, never an actual app

    int iDone = 1;

    while (iDone)    // go until out of Processes
    {
        iDone = Process32Next(hSnap, &pe32);
        if (strcmp(pe32.szExeFile, "CivilizationVI.exe") == 0)    // Did we find our process?
        {
            return true;
        }
    }

    return false;
}

static void DrawCow(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
    float time, float phase, float graze, int variant);
static void DrawDeer(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
    float time, float phase, float graze, int variant);
static void DrawHorse(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
    float time, float phase, float graze, int variant);
static void DrawBeaver(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
    float time, float phase, float gnaw, int variant);
static void DrawBoar(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
    float time, float phase, float root, int variant);
static void DrawPenguin(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
    float time, float phase, float waddle, int variant);
static void DrawCinnabarDeposit(ImDrawList* dl, const Tile& t, float posX, float posY,
    float zoom, float ys, float time, const ImVec4& gangue, const ImVec4& cinnabar);

void Viewer::DrawGUI(){
    if (!loader.isValidCivPath())
    {
        ImGui::OpenPopup("Steam 或文明游戏路径");
        try
        {
            bool isOpen;
            if (file_dialog_civ.showFileDialog("Steam 或文明游戏路径", imgui_addons::ImGuiFileBrowser::DialogMode::SELECT, isOpen, ImVec2(700, 310), ".Civ6Save"))
            {
                //LogA("Steam or civilization path %s ...\n", file_dialog_civ.selected_path.c_str());
                loader.mtx.lock();
                loader.civPath = file_dialog_civ.selected_path;
                loader.mtx.unlock();
            }
        }
        catch (std::exception e)
        {
            //LogA("Error in File dialog %s ...\n", e.what());
        }
    }
    else if(!loader.isValidBBGPath())
    {
        ImGui::OpenPopup("BBG 路径");

        try
        {
            bool isOpen;
            if (file_dialog_civ.showFileDialog("BBG 路径", imgui_addons::ImGuiFileBrowser::DialogMode::SELECT, isOpen, ImVec2(700, 310), ".Civ6Save"))
            {
                //LogA("BBG path %s ...\n", file_dialog_civ.selected_path.c_str());
                loader.mtx.lock();
                loader.bbgPath = file_dialog_civ.selected_path;
                loader.mtx.unlock();
            }
        }
        catch (std::exception e)
        {
            //LogA("Error in File dialog %s ...\n", e.what());
        }
    }
    //LogA("Begin DrawGUI Valid path %s \n", loader.civPath.string().c_str());
    searchFocus = false;
    //--
    // cinema mode takes the whole screen : no menu bar and no dialog chrome, the
    // map is the only window and the look filter is painted over it
    if (bCinemaMode && loaded && loader.loadedStateCount)
    {
        HandleCinemaInput();
        if (!bCinemaMode)          // escape was pressed, back to the normal UI
            return;
        ImGui::SetNextWindowSize(WinSize);
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.f, 0.f));
        if (ImGui::Begin("地图###Map", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse))
        {
            if (loader.States[iCurrentState].error == "")
            {
                DrawMap();
                DrawCinemaOverlay();
                if (bCinemaYieldBoard)
                    DrawCinemaYieldBoard();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar();
        DrawCinemaCursor();
        return;
    }
    showMainMenu();
#ifdef _DEBUG
    //LogA("Draw Demo ...\n");
    ImGui::ShowDemoWindow();
#endif
    //--
    if (!loaded)
    {
        loaded = LoadAssets();
        return;
    }
    if (!loader.loadedStateCount)
        return;

    ImGui::SetNextWindowSize(WinSize);
    ImGui::SetNextWindowPos(ImVec2(0, 0));

    if (ImGui::Begin("地图###Map", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse))
    {
        CivVIState& State = loader.States[iCurrentState];

        uint64_t current = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()
            ).count();

        uint64_t timeFromSave = (unsigned int)(current - loader.States[iCurrentState].timestamp);
#ifndef _DEBUG
        /*if (loader.States[iCurrentState].pGame->multiPlayer && timeFromSave < 30 * 60)
        {
            ImGui::Begin("错误###Error");
            ImGui::Text("存档时间过近，请稍等片刻");
            ImGui::End();
        }
        else if (civIsRunning())
        {
            ImGui::Begin("错误###Error");
            ImGui::Text("请先关闭文明6再运行 CivReplay");
            ImGui::End();
        }
        else*/
#endif
        if (loader.States[iCurrentState].error == "")
        {
            if (loaded)
            {
                DrawMap();
            }
            DrawPackets();
            DrawInfo();
            CivVIState& State = loader.States[iCurrentState];
            if (State.players.size())
            {
                if (bDrawResume)
                    DrawResume();
                if (bDrawEconomicStats)
                    DrawEconomicStats();
                if (bDrawMilitaryStats)
                    DrawMilitaryStats();
                if (bDrawCivic)
                    DrawCivicPanel();
                if (bDrawReligions)
                    DrawReligions();
                if (bDrawGreatPeople)
                    DrawGreatPeople();
                if (bDrawPolicies)
                    DrawPolicies();
                if (bDrawTech)
                    DrawTechPanel();
                if (bDrawCityState)
                    DrawCityStatePanel();
                if (bDrawHuts)
                    DrawHuts();
                if (bDrawHardTech)
                    DrawHardTech();
                if (bDrawDistrict)
                    DrawDistrict();
                if (bDrawMapStats)
                    DrawMapStats();
                if (bDrawGoldUsage)
                    DrawGoldUsage();
                if (bDrawGameProgression)
                    DrawGameProgression();
                dSimulator.Draw();
            }
            //--
            if (!searchFocus)
            {
                if (ImGui::IsKeyPressed(ImGuiKey_1, 0))
                    filter = filter == FILTER_RELIGION ? FILTER_NONE : FILTER_RELIGION;
                if (ImGui::IsKeyPressed(ImGuiKey_2, 0))
                    filter = filter == FILTER_CONTINENT ? FILTER_NONE : FILTER_CONTINENT;
                else if (ImGui::IsKeyPressed(ImGuiKey_3, 0))
                    filter = filter == FILTER_APPEAL ? FILTER_NONE : FILTER_APPEAL;
                else if (ImGui::IsKeyPressed(ImGuiKey_T, 0))
                    bDrawTech = !bDrawTech;
                else if (ImGui::IsKeyPressed(ImGuiKey_C, 0))
                    bDrawCivic = !bDrawCivic;
                else if (ImGui::IsKeyPressed(ImGuiKey_S, 0))
                    bDrawCityState = !bDrawCityState;
                else if (ImGui::IsKeyPressed(ImGuiKey_R, 0))
                    bDrawReligions = !bDrawReligions;
                else if (ImGui::IsKeyPressed(ImGuiKey_P, 0))
                    bDrawPolicies = !bDrawPolicies;
                else if (ImGui::IsKeyPressed(ImGuiKey_G, 0))
                    bDrawGreatPeople = !bDrawGreatPeople;
                else if (ImGui::IsKeyPressed(ImGuiKey_Y, 0))
                    bShowYieldOnTile = !bShowYieldOnTile;
                else if (ImGui::IsKeyPressed(ImGuiKey_V, 0))
                    bReliefMode = !bReliefMode;
                else if (ImGui::IsKeyPressed(ImGuiKey_H, 0))
                    bDrawHutTiles = !bDrawHutTiles;
            }
            //--
        }
    }

    ImGui::End();

    // the navigation plate and the minimap are tools of the viewer rather than
    // part of the map surface, so they are brought up outside the map window :
    // they keep their own frame, their own padding and never inherit the map's
    // clip rect. The plate is drawn last so it always stays on top of the
    // minimap corner if the two are moved over each other
    if (bDrawMinimap)
        DrawMinimap();
    DrawNavigation();
}

void Viewer::getPos(const Tile& Tile, float zoom, OUT float& posX, OUT float& posY)
{
    CivVIState& State = loader.States[iCurrentState];
    int x = (Tile.iTile % State.width);
    int y = (Tile.iTile / State.width);
    int reversedY = State.tiles.size() / State.width - y;
    posX = x * HEX_WIDTH;
    posY = (reversedY / 2) * HEX_HEIGHT * 3.f / 2.f;
    if (reversedY % 2) {
        posX += HEX_WIDTH/2;
        posY += HEX_HEIGHT * 3.f / 4.f;
    }

    posX *= zoom;
    posY *= zoom;
}

void Viewer::DrawHexagon(const ImColor& color, float zoom, const ImVec2& scroll, const ImVec2& pos)
{
    float hexagonePos[12] = {
        0.f, -104.f,
        90.f, -52.f,
        90.f, 52.f,
        0.f, 104.f,
        -90.f, 52.f,
        -90.f, -52.f
    };
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 SelectedTilePos[6];
    for (int i = 0; i < 6; i++)
    {
        SelectedTilePos[i] = ImVec2(pos.x - scroll.x + (HEX_WIDTH / 2 + hexagonePos[i*2]) * zoom, pos.y - scroll.y + (HEX_HEIGHT / 2 + hexagonePos[i*2+1]) * zoom * m_yScale);
    }
    draw_list->AddConvexPolyFilled(SelectedTilePos, 6, color);
}

int getNeighbour(int iNeighbour, int iTile, const CivVIState& State);
static ImVec2 TileLatticeCenter(int iTile, const CivVIState& State);
static int SharedEdgeIndex(int iTile, int iNeighbour, const CivVIState& State);

// lattice space corners of one hex edge : identical for both tiles sharing it,
// which is what makes seam matching and the meander phase side independent
static void GetLatticeEdge(int iTile, int e, const CivVIState& State, ImVec2& a, ImVec2& b)
{
	static const float hvx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
	static const float hvy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
	ImVec2 c = TileLatticeCenter(iTile, State);
	a = ImVec2(c.x + hvx[e], c.y + hvy[e]);
	b = ImVec2(c.x + hvx[(e + 1) % 6], c.y + hvy[(e + 1) % 6]);
}

static bool SameLatticeEdge(const ImVec2& a1, const ImVec2& b1, const ImVec2& a2, const ImVec2& b2)
{
	bool fwd = fabsf(a1.x - a2.x) < 0.5f && fabsf(a1.y - a2.y) < 0.5f
		&& fabsf(b1.x - b2.x) < 0.5f && fabsf(b1.y - b2.y) < 0.5f;
	bool rev = fabsf(a1.x - b2.x) < 0.5f && fabsf(a1.y - b2.y) < 0.5f
		&& fabsf(b1.x - a2.x) < 0.5f && fabsf(b1.y - a2.y) < 0.5f;
	return fwd || rev;
}

// smooth scalar field in lattice space : both tiles sharing a corner read the
// same value there, so the meander of two neighbouring edges joins up instead of
// breaking apart
static float LatticePhase(const ImVec2& p)
{
	return (p.x * 0.017f + p.y * 0.028f) * 6.28318f;
}

// a river is a wavy ribbon, not a line drawn on the grid : every hex edge is
// sampled into a small sine wave along its normal. The envelope is sin^2 so both
// the offset and its slope vanish at the edge ends : the stream flows out of one
// edge straight into the next one, and it wanders a little over the border.
static void BuildRiverRibbon(const ImVec2* pts, const ImVec2* lat, int n, bool closed,
	float amp, std::vector<ImVec2>& out)
{
	out.clear();
	int segs = closed ? n : n - 1;
	// dense sampling with the meander baked in
	for (int i = 0; i < segs; i++)
	{
		const ImVec2 a = pts[i];
		const ImVec2 b = pts[(i + 1) % n];
		float dx = b.x - a.x, dy = b.y - a.y;
		float len = sqrtf(dx * dx + dy * dy);
		if (len < 0.01f)
			continue;
		float nx = -dy / len, ny = dx / len;
		float phA = LatticePhase(lat[i]);
		float phB = LatticePhase(lat[(i + 1) % n]);
		int steps = max(3, (int)(len / 2.5f));
		for (int k = 0; k <= steps; k++)
		{
			float u = (float)k / (float)steps;
			float env = sinf(3.14159f * u);
			env *= env;
			float off = amp * env * sinf(phA + (phB - phA) * u);
			out.push_back(ImVec2(a.x + dx * u + nx * off, a.y + dy * u + ny * off));
		}
	}

	// Chaikin subdivision : rounds off the 120 degree corners so the whole river
	// is one flowing line. Both ends stay put, so two runs of the same river
	// still meet exactly on the hex corner.
	static std::vector<ImVec2> tmp;
	for (int pass = 0; pass < 2 && out.size() >= 3; pass++)
	{
		tmp.clear();
		tmp.reserve(out.size() * 2);
		tmp.push_back(out.front());
		for (size_t i = 0; i + 1 < out.size(); i++)
		{
			const ImVec2& a = out[i];
			const ImVec2& b = out[i + 1];
			tmp.push_back(ImVec2(a.x * 0.75f + b.x * 0.25f, a.y * 0.75f + b.y * 0.25f));
			tmp.push_back(ImVec2(a.x * 0.25f + b.x * 0.75f, a.y * 0.25f + b.y * 0.75f));
		}
		tmp.push_back(out.back());
		out.swap(tmp);
	}
}

// surface detail laid on top of the ribbon : two soft specular streaks along
// the banks plus short crests that travel downstream, so the water reads as
// moving without any texture animation
static void AddRiverSurface(ImDrawList* dl, const std::vector<ImVec2>& rb, float time, float zoom)
{
	int N = (int)rb.size();
	if (N < 6)
		return;
	static std::vector<ImVec2> left, right;
	static std::vector<float> arc;
	left.resize(N);
	right.resize(N);
	arc.resize(N);
	float total = 0.f;
	float halfW = 3.4f * zoom;
	for (int i = 0; i < N; i++)
	{
		int i0 = max(i - 1, 0), i1 = min(i + 1, N - 1);
		ImVec2 d(rb[i1].x - rb[i0].x, rb[i1].y - rb[i0].y);
		float dl = sqrtf(d.x * d.x + d.y * d.y);
		if (dl < 0.001f)
		{
			d.x = 1.f;
			d.y = 0.f;
			dl = 1.f;
		}
		d.x /= dl;
		d.y /= dl;
		left[i] = ImVec2(rb[i].x - d.y * halfW, rb[i].y + d.x * halfW);
		right[i] = ImVec2(rb[i].x + d.y * halfW, rb[i].y - d.x * halfW);
		if (i > 0)
		{
			float ex = rb[i].x - rb[i - 1].x, ey = rb[i].y - rb[i - 1].y;
			total += sqrtf(ex * ex + ey * ey);
		}
		arc[i] = total;
	}

	// bank reflections : a bright rim on the sun side, a faint one opposite
	const ImU32 spec = ImGui::GetColorU32(ImVec4(190.f / 255.f, 232.f / 255.f, 246.f / 255.f, 0.22f));
	const ImU32 rim = ImGui::GetColorU32(ImVec4(150.f / 255.f, 205.f / 255.f, 235.f / 255.f, 0.11f));
	dl->AddPolyline(left.data(), N, spec, false, max(1.f, 1.4f * zoom));
	dl->AddPolyline(right.data(), N, rim, false, max(0.8f, 1.f * zoom));

	// crests : short transverse waves gliding downstream
	float period = max(18.f, 34.f * zoom);
	float halfLen = max(1.5f, 5.f * zoom);
	for (int i = 2; i + 2 < N; i++)
	{
		float ph = fmodf(arc[i] / period - time * 0.30f, 1.f);
		if (ph < 0.f)
			ph += 1.f;
		if (ph > 0.30f)
			continue;
		float a = 1.f - ph / 0.30f;
		ImVec2 nrm(left[i].x - right[i].x, left[i].y - right[i].y);
		float nl = sqrtf(nrm.x * nrm.x + nrm.y * nrm.y);
		if (nl < 0.01f)
			continue;
		nrm.x /= nl;
		nrm.y /= nl;
		float hl = halfLen * a;
		ImU32 col = ImGui::GetColorU32(ImVec4(200.f / 255.f, 238.f / 255.f, 252.f / 255.f, 0.26f * a));
		dl->AddLine(ImVec2(rb[i].x - nrm.x * hl, rb[i].y - nrm.y * hl),
			ImVec2(rb[i].x + nrm.x * hl, rb[i].y + nrm.y * hl), col, max(0.8f, 1.3f * zoom));
	}
}

static bool SameLatticePoint(const ImVec2& a, const ImVec2& b)
{
	return fabsf(a.x - b.x) < 0.5f && fabsf(a.y - b.y) < 0.5f;
}

// sea, ocean and lake : a river reaching one of these ends in a delta
static bool IsWaterTile(const Tile& t)
{
	static const unsigned int water[3] = {
		~Crc32("TERRAIN_COAST"), ~Crc32("TERRAIN_OCEAN"), ~Crc32("TERRAIN_LAKE") };
	if (t.terrain == 0xFFFFFFFF)
		return false;
	for (int i = 0; i < 3; i++)
		if (t.terrain == water[i])
			return true;
	return false;
}

// a corner of a hexagon is touch by exactly three tiles : the tile itself and
// the two neighbours across the edges that meet there
static bool TileTouchesCorner(int iTile, const ImVec2& vlat, const CivVIState& State)
{
	for (int e = 0; e < 6; e++)
	{
		ImVec2 a, b;
		GetLatticeEdge(iTile, e, State, a, b);
		if (SameLatticePoint(a, vlat) || SameLatticePoint(b, vlat))
			return true;
	}
	return false;
}

// how many distinct river segments leave this lattice corner : 1 means the river
// really ends here, 2 or more means it flows on into a neighbouring tile.
// every edge of the three tiles around the corner is taken into account, and a
// seam recorded by both of its tiles collapses into one segment
static int RiverDegreeAtVertex(int iTile, const ImVec2& vlat, const CivVIState& State)
{
	ImVec2 others[8];
	int n = 0;
	for (int i = -1; i < 6; i++)
	{
		int g = (i < 0) ? iTile : getNeighbour(i, iTile, State);
		if (g < 0 || g >= (int)State.tiles.size())
			continue;
		for (int e = 0; e < 6; e++)
		{
			if (!(State.tiles[g].river & (1 << e)))
				continue;
			ImVec2 a, b;
			GetLatticeEdge(g, e, State, a, b);
			ImVec2 other;
			if (SameLatticePoint(a, vlat))
				other = b;
			else if (SameLatticePoint(b, vlat))
				other = a;
			else
				continue;
			bool bSeen = false;
			for (int k = 0; k < n && !bSeen; k++)
				bSeen = SameLatticePoint(others[k], other);
			if (!bSeen && n < 8)
				others[n++] = other;
		}
	}
	return n;
}

// the lowest tile id among the ones that hold a river edge on the corner : only
// that tile paints the pond, so a seam recorded twice still yields one pond
static int RiverEndOwner(int iTile, const ImVec2& vlat, const CivVIState& State)
{
	int owner = iTile;
	for (int i = 0; i < 6; i++)
	{
		int g = getNeighbour(i, iTile, State);
		if (g < 0 || g >= (int)State.tiles.size() || g >= owner)
			continue;
		for (int e = 0; e < 6; e++)
		{
			if (!(State.tiles[g].river & (1 << e)))
				continue;
			ImVec2 a, b;
			GetLatticeEdge(g, e, State, a, b);
			if (SameLatticePoint(a, vlat) || SameLatticePoint(b, vlat))
			{
				owner = g;
				break;
			}
		}
	}
	return owner;
}

// does the corner open onto a sea or a lake ?
static bool CornerTouchesWater(int iTile, const ImVec2& vlat, const CivVIState& State)
{
	if (IsWaterTile(State.tiles[iTile]))
		return true;
	for (int i = 0; i < 6; i++)
	{
		int g = getNeighbour(i, iTile, State);
		if (g < 0 || g >= (int)State.tiles.size())
			continue;
		if (TileTouchesCorner(g, vlat, State) && IsWaterTile(State.tiles[g]))
			return true;
	}
	return false;
}

// where a river ends : a small pond if it dies out on land, a fan of silt and
// shallow water if it empties into a sea or a lake
static void AddRiverEnd(ImDrawList* dl, const ImVec2& c, const ImVec2& outDir,
	bool bDelta, float radius, float time, float seed)
{
	if (bDelta)
	{
		float base = atan2f(outDir.y, outDir.x);
		ImVec2 fan[9];
		fan[0] = c;
		for (int k = 0; k < 8; k++)
		{
			float a = base - 0.95f + 1.9f * (float)k / 7.f;
			float r = radius * (0.80f + 0.20f * sinf(k * 2.1f + seed * 6.283f + time * 0.4f));
			fan[k + 1] = ImVec2(c.x + cosf(a) * r, c.y + sinf(a) * r);
		}
		// silt fan first, shallow water on top of it : both are star shaped rather
		// than convex, so they are filled as concave polygons
		dl->AddConcavePolyFilled(fan, 9, ImGui::GetColorU32(ImVec4(0.58f, 0.54f, 0.36f, 0.50f)));
		ImVec2 inner[9];
		inner[0] = c;
		for (int k = 0; k < 8; k++)
		{
			float a = base - 0.72f + 1.44f * (float)k / 7.f;
			float r = radius * 0.70f * (0.85f + 0.15f * sinf(k * 1.7f + seed * 6.283f));
			inner[k + 1] = ImVec2(c.x + cosf(a) * r, c.y + sinf(a) * r);
		}
		dl->AddConcavePolyFilled(inner, 9, ImGui::GetColorU32(ImVec4(0.18f, 0.44f, 0.55f, 0.55f)));
		// split channels spread into the receiving water
		for (int k = 0; k < 3; k++)
		{
			float a = base - 0.45f + 0.45f * (float)k;
			ImVec2 e(c.x + cosf(a) * radius, c.y + sinf(a) * radius);
			dl->AddLine(c, e, ImGui::GetColorU32(ImVec4(0.30f, 0.55f, 0.65f, 0.45f)),
				max(1.f, radius * 0.12f));
		}
		return;
	}

	// pond : soft silt ring, dark water body, small specular centre
	ImVec2 shore[10], water[10];
	for (int k = 0; k < 10; k++)
	{
		float a = 6.28318f * (float)k / 10.f;
		float wob = 1.f + 0.10f * sinf(a * 3.f + seed * 6.283f);
		float wobW = 1.f + 0.08f * sinf(a * 4.f - seed * 6.283f + time * 0.8f);
		shore[k] = ImVec2(c.x + cosf(a) * radius * 1.35f * wob, c.y + sinf(a) * radius * 1.05f * wob);
		water[k] = ImVec2(c.x + cosf(a) * radius * wobW, c.y + sinf(a) * radius * 0.80f * wobW);
	}
	dl->AddConvexPolyFilled(shore, 10, ImGui::GetColorU32(ImVec4(0.66f, 0.62f, 0.44f, 0.32f)));
	dl->AddConvexPolyFilled(water, 10, ImGui::GetColorU32(ImVec4(0.16f, 0.38f, 0.52f, 0.90f)));
	dl->AddCircleFilled(ImVec2(c.x - radius * 0.18f, c.y - radius * 0.22f), max(1.f, radius * 0.28f),
		ImGui::GetColorU32(ImVec4(0.55f, 0.76f, 0.86f, 0.30f)), 12);
}

void Viewer::DrawRiver(const Tile& t, float posX, float posY)
{
    if (t.river == 0)
        return;

    CivVIState& State = loader.States[iCurrentState];
    // hexagon vertices in tile local coordinates : edge i runs from v[i] to v[i+1]
    static const float vx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
    static const float vy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    // the road pass disables anti aliasing and never restores it, make sure we
    // draw with it so the joints come out smooth
    draw_list->Flags |= ImDrawListFlags_AntiAliasedLines;
    float time = (float)ImGui::GetTime();

    // world space endpoints of every river edge
    ImVec2 p[6][2];
    for (int i = 0; i < 6; i++)
    {
        p[i][0] = ImVec2(posX + (HEX_WIDTH / 2 + vx[i]) * zoom, posY + (HEX_HEIGHT / 2 + vy[i]) * zoom * m_yScale);
        p[i][1] = ImVec2(posX + (HEX_WIDTH / 2 + vx[(i + 1) % 6]) * zoom, posY + (HEX_HEIGHT / 2 + vy[(i + 1) % 6]) * zoom * m_yScale);
    }

    // lattice corners of every edge : both tiles compute the same numbers, so
    // the seam matching and the meander do not depend on which tile draws
    ImVec2 latEdge[6][2];
    for (int e = 0; e < 6; e++)
        GetLatticeEdge(t.iTile, e, State, latEdge[e][0], latEdge[e][1]);

    // a seam recorded by both tiles is painted once, by the lower tile id.
    // matching the physical edge on the lattice instead of the edge index keeps
    // the two tiles in agreement, even across the horizontal wrap
    bool bEdge[6];
    for (int e = 0; e < 6; e++)
        bEdge[e] = (t.river & (1 << e)) != 0;
    for (int n = 0; n < 6; n++)
    {
        int nb = getNeighbour(n, t.iTile, State);
        if (nb < 0 || nb > t.iTile)
            continue;
        const Tile& nt = State.tiles[nb];
        if (nt.river == 0)
            continue;
        for (int e2 = 0; e2 < 6; e2++)
        {
            if (!(nt.river & (1 << e2)))
                continue;
            ImVec2 a2, b2;
            GetLatticeEdge(nb, e2, State, a2, b2);
            for (int e = 0; e < 6; e++)
            {
                if (!bEdge[e])
                    continue;
                if (SameLatticeEdge(latEdge[e][0], latEdge[e][1], a2, b2))
                    bEdge[e] = false;
            }
        }
    }
    //-------------------------
    // the two ends of a river : a small pond where the stream dies out on land,
    // a fan of silt and shallow water where it empties into a sea or a lake.
    // the pass runs before the early out below, because the tile that owns a
    // corner is not necessarily the one that paints its edges
    if (zoom >= 0.30f)
    {
        const ImVec2 center(posX + HEX_WIDTH / 2 * zoom, posY + HEX_HEIGHT / 2 * zoom * m_yScale);
        for (int k = 0; k < 6; k++)
        {
            const ImVec2 vlat = latEdge[k][0];
            if (RiverEndOwner(t.iTile, vlat, State) != t.iTile)
                continue;
            if (RiverDegreeAtVertex(t.iTile, vlat, State) != 1)
                continue;            // the stream flows on : no end here
            // outward direction of the corner : the pond and the fan spill out
            // of the hexagon the same way the river does
            const ImVec2 c = p[k][0];
            ImVec2 outDir(c.x - center.x, c.y - center.y);
            float len = sqrtf(outDir.x * outDir.x + outDir.y * outDir.y);
            if (len < 0.01f)
            {
                outDir = ImVec2(0.f, 1.f);
                len = 1.f;
            }
            outDir.x /= len;
            outDir.y /= len;
            const bool bDelta = CornerTouchesWater(t.iTile, vlat, State);
            const float radius = (bDelta ? 11.f : 8.f) * zoom;
            // stable per corner : the pond does not flicker from frame to frame
            const float seed = (float)((t.iTile * 37 + k * 11) % 89) / 89.f;
            AddRiverEnd(draw_list, c, outDir, bDelta, radius, time, seed);
        }
    }

    int nEdge = 0;
    for (int e = 0; e < 6; e++)
        if (bEdge[e])
            nEdge++;
    if (nEdge == 0)
        return;                      // the neighbour already painted every edge

    // no dark rim any more : the ribbon itself is the river
    const ImU32 blue = ImGui::GetColorU32(ImVec4(30.f / 256.f, 90.f / 256.f, 130.f / 256.f, 0.86f));
    // sideways wander in screen pixels, a touch wider than the half width so
    // the stream visibly spills onto the neighbouring cells
    float amp = 5.f * zoom;
    float width = 14.f * zoom;
    bool bVisible = IsVisible(t.iTile) == V_TOTAL;

    std::vector<ImVec2> run;         // polyline of one run of edges
    std::vector<ImVec2> runLat;      // its lattice twin
    std::vector<ImVec2> ribbon;      // the wavy replacement

    // bright glints travel along the ribbon, in the current line of sight only
    auto drawGlints = [&](const std::vector<ImVec2>& rb, int seed) {
        if (!bVisible || rb.size() < 8)
            return;
        int N = (int)rb.size();
        for (int k = 0; k < 2; k++)
        {
            float u = fmodf(time * 0.22f + k * 0.5f + (float)((seed + k) % 11) * 0.09f, 1.f);
            int idx = (int)(u * (float)(N - 1));
            int i0 = max(idx - 1, 0);
            int i1 = min(idx + 1, N - 1);
            ImVec2 c = rb[idx];
            ImVec2 d(rb[i1].x - rb[i0].x, rb[i1].y - rb[i0].y);
            float dl = sqrtf(d.x * d.x + d.y * d.y);
            if (dl < 0.01f)
                continue;
            d.x /= dl;
            d.y /= dl;
            float half = 9.f * zoom;
            float pulse = 0.55f + 0.45f * sinf(time * 2.5f + u * 6.283f + k * 2.1f);
            ImU32 col = ImGui::GetColorU32(ImVec4(150.f / 255.f, 210.f / 255.f, 240.f / 255.f, 0.30f * max(pulse, 0.f)));
            draw_list->AddLine(ImVec2(c.x - d.x * half, c.y - d.y * half), ImVec2(c.x + d.x * half, c.y + d.y * half), col, 5.f * zoom);
        }
    };

    if (nEdge == 6)
    {
        ImVec2 pts[6], lat[6];
        for (int i = 0; i < 6; i++)
        {
            pts[i] = p[i][0];
            lat[i] = latEdge[i][0];
        }
        BuildRiverRibbon(pts, lat, 6, true, amp, ribbon);
        if (ribbon.size() >= 2)
        {
            draw_list->AddPolyline(ribbon.data(), (int)ribbon.size(), blue, false, width);
            if (bVisible && zoom >= 0.4f)
                AddRiverSurface(draw_list, ribbon, time, zoom);
        }
        drawGlints(ribbon, 0);
    }
    else
    {
        for (int start = 0; start < 6; start++)
        {
            // beginning of a run : this edge is set, the previous one is not
            if (!bEdge[start] || bEdge[(start + 5) % 6])
                continue;
            run.clear();
            runLat.clear();
            run.push_back(p[start][0]);
            runLat.push_back(latEdge[start][0]);
            int e = start;
            do
            {
                run.push_back(p[e][1]);
                runLat.push_back(latEdge[e][1]);
                e = (e + 1) % 6;
            } while (bEdge[e] && e != start);
            BuildRiverRibbon(run.data(), runLat.data(), (int)run.size(), false, amp, ribbon);
            if (ribbon.size() >= 2)
            {
                draw_list->AddPolyline(ribbon.data(), (int)ribbon.size(), blue, false, width);
                if (bVisible && zoom >= 0.4f)
                    AddRiverSurface(draw_list, ribbon, time, zoom);
            }
            drawGlints(ribbon, start);
        }
    }

}

void Viewer::DrawBorders(const Tile& t, float posX, float posY)
{
    CivVIState& State = loader.States[iCurrentState];
    // hexagon vertices in tile local coordinates : edge i runs from v[i] to v[i+1]
    static const float vx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
    static const float vy[6] = { 107.f, 52.f, -52.f, -107.f, -52.f, 52.f };
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->Flags |= ImDrawListFlags_AntiAliasedLines;

    // world space endpoints of every set border edge
    ImVec2 p[6][2];
    bool bAny = false;
    for (int i = 0; i < 6; i++)
    {
        if (!(t.iLine & (1 << i)))
            continue;
        bAny = true;
        p[i][0] = ImVec2(posX + (HEX_WIDTH / 2 + vx[i]) * zoom, posY + (HEX_HEIGHT / 2 + vy[i]) * zoom * m_yScale);
        p[i][1] = ImVec2(posX + (HEX_WIDTH / 2 + vx[(i + 1) % 6]) * zoom, posY + (HEX_HEIGHT / 2 + vy[(i + 1) % 6]) * zoom * m_yScale);
    }
    if (!bAny)
        return;

    // one band in the civilization colour, the way the game draws a national
    // frontier : a soft colour band with an ink edging on both sides. Stacking
    // a second band in the secondary colour inside the first, as the viewer
    // used to, read as two parallel borders rather than one frontier
    const ImVec4 primC = State.pGame->playersInfo[t.iPlayer].primaryColor;
    const ImVec4 primSoft(primC.x * 0.74f + 0.26f * 0.96f, primC.y * 0.74f + 0.26f * 0.91f,
        primC.z * 0.74f + 0.26f * 0.83f, borderOpacity);
    const ImU32 band = ImGui::GetColorU32(primSoft);
    const ImU32 edging = ImGui::GetColorU32(ImVec4(0.12f, 0.10f, 0.07f, 0.42f * borderOpacity));
    const float wBand = max(1.f, borderWidth * zoom);
    const float wEdge = wBand + max(1.f, 2.2f * zoom);
    // consecutive border edges are stroked as ONE anti aliased polyline :
    // smooth joints around the hexagon corners instead of abrupt segments
    auto strokeBorder = [&](const ImVec2* pts, int n, bool bClosed)
    {
        const ImDrawFlags flags = bClosed ? ImDrawFlags_Closed : 0;
        draw_list->AddPolyline(pts, n, edging, flags, wEdge);
        draw_list->AddPolyline(pts, n, band, flags, wBand);
    };

    if ((t.iLine & 0x3F) == 0x3F)
    {
        // full ring around the tile
        ImVec2 pts[6];
        for (int i = 0; i < 6; i++)
            pts[i] = p[i][0];
        strokeBorder(pts, 6, true);
    }
    else
    {
        for (int start = 0; start < 6; start++)
        {
            // beginning of a run : this edge is set, the previous one is not
            if (!(t.iLine & (1 << start)) || (t.iLine & (1 << ((start + 5) % 6))))
                continue;
            ImVec2 pts[7];
            int n = 0;
            pts[n++] = p[start][0];
            int e = start;
            do
            {
                pts[n++] = p[e][1];
                e = (e + 1) % 6;
            } while ((t.iLine & (1 << e)) && e != start);
            strokeBorder(pts, n, false);
        }
    }
}

int getNeighbour(int iNeighbour, int iTile, const CivVIState& State);

//-------------------------
// terrain classes used by the seam stitching : neighbouring tiles of the same
// class are stitched into one mass, water and unknown land never are
enum TerrainClass
{
	TERRAIN_CLASS_FLAT = 0,   // grassland, plains, desert, tundra, snow ...
	TERRAIN_CLASS_HILLS,
	TERRAIN_CLASS_MOUNTAINS,
	TERRAIN_CLASS_COAST,      // shallow water
	TERRAIN_CLASS_OCEAN,      // deep water
	TERRAIN_CLASS_OTHER       // lakes and unknown land : never stitched
};

static int GetTerrainClass(const Tile& t)
{
	static const unsigned int hills[5] = {
		~Crc32("TERRAIN_GRASS_HILLS"), ~Crc32("TERRAIN_PLAINS_HILLS"), ~Crc32("TERRAIN_DESERT_HILLS"),
		~Crc32("TERRAIN_TUNDRA_HILLS"), ~Crc32("TERRAIN_SNOW_HILLS") };
	static const unsigned int mountains[5] = {
		~Crc32("TERRAIN_GRASS_MOUNTAIN"), ~Crc32("TERRAIN_PLAINS_MOUNTAIN"), ~Crc32("TERRAIN_DESERT_MOUNTAIN"),
		~Crc32("TERRAIN_TUNDRA_MOUNTAIN"), ~Crc32("TERRAIN_SNOW_MOUNTAIN") };
	if (t.terrain == 0xFFFFFFFF)
		return TERRAIN_CLASS_OTHER;
	if (t.terrain == ~Crc32("TERRAIN_COAST"))
		return TERRAIN_CLASS_COAST;
	if (t.terrain == ~Crc32("TERRAIN_OCEAN"))
		return TERRAIN_CLASS_OCEAN;
	if (t.terrain == ~Crc32("TERRAIN_LAKE"))
		return TERRAIN_CLASS_OTHER;
	for (int i = 0; i < 5; i++)
		if (t.terrain == hills[i])
			return TERRAIN_CLASS_HILLS;
	for (int i = 0; i < 5; i++)
		if (t.terrain == mountains[i])
			return TERRAIN_CLASS_MOUNTAINS;
	return TERRAIN_CLASS_FLAT;
}

// ideal grid centre of a tile : no zoom, tilt, elevation or screen wrap, so the
// direction toward a neighbour stays stable
static ImVec2 TileLatticeCenter(int iTile, const CivVIState& State)
{
	int x = iTile % State.width;
	int y = iTile / State.width;
	int reversedY = (int)(State.tiles.size() / State.width) - y;
	float ox = x * HEX_WIDTH;
	float oy = (reversedY / 2) * HEX_HEIGHT * 1.5f;
	if (reversedY % 2)
	{
		ox += HEX_WIDTH * 0.5f;
		oy += HEX_HEIGHT * 0.75f;
	}
	return ImVec2(ox + HEX_WIDTH * 0.5f, oy + HEX_HEIGHT * 0.5f);
}

// index of the hex edge shared by two side by side tiles, -1 when they are not
// really neighbours
static int SharedEdgeIndex(int iTile, int iNeighbour, const CivVIState& State)
{
	static const float hvx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
	static const float hvy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
	ImVec2 a = TileLatticeCenter(iTile, State);
	ImVec2 b = TileLatticeCenter(iNeighbour, State);
	ImVec2 dir(b.x - a.x, b.y - a.y);
	float mapWidth = State.width * HEX_WIDTH;
	if (dir.x > mapWidth * 0.5f)
		dir.x -= mapWidth;                 // nearest copy across the wrap
	if (dir.x < -mapWidth * 0.5f)
		dir.x += mapWidth;
	float len = sqrtf(dir.x * dir.x + dir.y * dir.y);
	if (len < 1.f)
		return -1;
	dir.x /= len;
	dir.y /= len;

	int best = -1;
	float bestDot = 0.5f;
	for (int e = 0; e < 6; e++)
	{
		// midpoint of the edge, seen from the tile centre
		ImVec2 m((hvx[e] + hvx[(e + 1) % 6]) * 0.5f, (hvy[e] + hvy[(e + 1) % 6]) * 0.5f);
		float ml = sqrtf(m.x * m.x + m.y * m.y);
		float dot = (m.x * dir.x + m.y * dir.y) / ml;
		if (dot > bestDot)
		{
			bestDot = dot;
			best = e;
		}
	}
	return best;
}

// one half of a seam bridge : the material of one tile is stretched over the
// atlas rim, so the dark hexagon border disappears and the two tiles read as a
// single mass. The sampling starts one band inside the texture, which is why the
// rim never leaks back in.
struct SeamQuad
{
	ImTextureID tex;
	ImVec2 p[4];
	ImVec2 uv[4];
	ImU32 col;
};

static bool MakeSeamQuad(ImTextureID tex, const ImVec2& tilePos, const ImVec2& A, const ImVec2& B,
	const ImVec2& center, float depth, float zoom, float yScale, ImVec4 tint, SeamQuad& out)
{
	ImVec2 mid((A.x + B.x) * 0.5f, (A.y + B.y) * 0.5f);
	ImVec2 n(center.x - mid.x, center.y - mid.y);
	float len = sqrtf(n.x * n.x + n.y * n.y);
	if (len < 0.001f)
		return false;
	n.x /= len;
	n.y /= len;

	// band from the edge inward, its texture taken one band further inside
	ImVec2 A1(A.x + n.x * depth, A.y + n.y * depth);
	ImVec2 B1(B.x + n.x * depth, B.y + n.y * depth);
	ImVec2 A2(A.x + n.x * depth * 2.f, A.y + n.y * depth * 2.f);
	ImVec2 B2(B.x + n.x * depth * 2.f, B.y + n.y * depth * 2.f);

	float w = HEX_WIDTH * zoom;
	float h = HEX_HEIGHT * zoom * yScale;
	auto uv = [&](const ImVec2& p) {
		return ImVec2((p.x - tilePos.x) / w, (p.y - tilePos.y) / h);
	};
	out.tex = tex;
	out.p[0] = A;
	out.p[1] = B;
	out.p[2] = B1;
	out.p[3] = A1;
	out.uv[0] = uv(A2);
	out.uv[1] = uv(B2);
	out.uv[2] = uv(B1);
	out.uv[3] = uv(A1);
	out.col = ImGui::GetColorU32(tint);
	// the horizontal wrap can place the neighbour copy a whole map away : the
	// seam then does not sit on that tile's edge and the stretch would smear
	for (int i = 0; i < 2; i++)
		if (out.uv[i].x < -0.2f || out.uv[i].x > 1.2f || out.uv[i].y < -0.2f || out.uv[i].y > 1.2f)
			return false;
	return true;
}

// neighbouring tiles of the same terrain class (flat land, hills, mountains)
// read as one mass : the black rim baked into the terrain atlas is covered along
// every seam, each side stretching its own material over it, and a faint ink
// line keeps the cells readable. Rivers, the map edge and a change of class keep
// their rim untouched.
void Viewer::DrawTerrainSeams(const ImVec2* tilePos, const std::vector<ImVec4>& tint)
{
	if (seamBlend <= 0.002f && seamLineAlpha <= 0.002f)
		return;                            // both halves of the effect are off
	if (!bSeamFlat && !bSeamHills && !bSeamMountains && !bSeamCoast && !bSeamOcean)
		return;
	CivVIState& State = loader.States[iCurrentState];
	int tileCount = (int)State.tiles.size();
	if (tileCount <= 0 || (int)tint.size() < tileCount)
		return;
	ImDrawList* dl = ImGui::GetWindowDrawList();

	static const float vx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
	static const float vy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
	float w = HEX_WIDTH * zoom;
	float h = HEX_HEIGHT * zoom * m_yScale;
	float depth = max(4.f, 5.f * zoom);

	static std::vector<SeamQuad> quads;    // kept between frames, capacity reused
	std::vector<ImVec2> inkSegs;
	quads.clear();

	for (int iTile = 0; iTile < tileCount; iTile++)
	{
		const Tile& t = State.tiles[iTile];
		int cls = GetTerrainClass(t);
		if (cls == TERRAIN_CLASS_OTHER)
			continue;
		if (cls == TERRAIN_CLASS_FLAT && !bSeamFlat)
			continue;
		if (cls == TERRAIN_CLASS_HILLS && !bSeamHills)
			continue;
		if (cls == TERRAIN_CLASS_MOUNTAINS && !bSeamMountains)
			continue;
		if (cls == TERRAIN_CLASS_COAST && !bSeamCoast)
			continue;
		if (cls == TERRAIN_CLASS_OCEAN && !bSeamOcean)
			continue;
		if (IsVisible(t.iTile) == V_NONE)
			continue;
		ImVec2 center(tilePos[iTile].x + w * 0.5f, tilePos[iTile].y + h * 0.5f);
		ImVec2 hex[6];
		for (int k = 0; k < 6; k++)
			hex[k] = ImVec2(center.x + vx[k] * zoom, center.y + vy[k] * zoom * m_yScale);

		for (int n = 0; n < 6; n++)
		{
			int nb = getNeighbour(n, t.iTile, State);
			if (nb < 0 || nb < iTile)
				continue;                  // the pair is handled by the lower id
			const Tile& nt = State.tiles[nb];
			if (GetTerrainClass(nt) != cls || IsVisible(nt.iTile) == V_NONE)
				continue;                  // another class : keep the rim
			int e = SharedEdgeIndex(iTile, nb, State);
			if (e < 0)
				continue;
			if (t.river & (1 << e))
				continue;                  // a river keeps the two masses apart

			ImVec2 A = hex[e], B = hex[(e + 1) % 6];
			ImVec4 c1 = tint[iTile];
			ImVec4 c2 = tint[nb];
			c1.w = seamBlend;
			c2.w = seamBlend;

			if (seamBlend > 0.002f)
			{
				std::map<unsigned int, Asset>::iterator it1 = loader.assets.assets.find(t.terrain);
				if (it1 != loader.assets.assets.end() && it1->second.loaded)
				{
					SeamQuad q;
					if (MakeSeamQuad((ImTextureID)(uintptr_t)it1->second.TextureID, tilePos[iTile],
						A, B, center, depth, zoom, m_yScale, c1, q))
						quads.push_back(q);
				}

				std::map<unsigned int, Asset>::iterator it2 = loader.assets.assets.find(nt.terrain);
				if (it2 != loader.assets.assets.end() && it2->second.loaded)
				{
					ImVec2 nCenter(tilePos[nb].x + w * 0.5f, tilePos[nb].y + h * 0.5f);
					SeamQuad q;
					if (MakeSeamQuad((ImTextureID)(uintptr_t)it2->second.TextureID, tilePos[nb],
						A, B, nCenter, depth, zoom, m_yScale, c2, q))
						quads.push_back(q);
				}
			}

			// the tile still keeps a boundary : a faint ink line on top of the
			// bridged seam, its opacity and thickness driving how strongly the
			// cells read apart
			if (seamLineAlpha > 0.002f && seamLineWidth > 0.01f)
			{
				inkSegs.push_back(A);
				inkSegs.push_back(B);
			}
		}
	}

	// a whole continent can produce thousands of these : sorting by texture lets
	// ImGui merge them into a handful of draw commands instead of one per seam
	std::sort(quads.begin(), quads.end(), [](const SeamQuad& l, const SeamQuad& r) {
		return (uintptr_t)l.tex < (uintptr_t)r.tex;
	});
	for (size_t i = 0; i < quads.size(); i++)
		dl->AddImageQuad(quads[i].tex, quads[i].p[0], quads[i].p[1], quads[i].p[2], quads[i].p[3],
			quads[i].uv[0], quads[i].uv[1], quads[i].uv[2], quads[i].uv[3], quads[i].col);

	// every ink line after every texture, so the texture switches cost once
	ImU32 ink = ImGui::GetColorU32(ImVec4(0.05f, 0.045f, 0.035f, seamLineAlpha));
	float inkW = max(0.5f, seamLineWidth * zoom);
	for (size_t i = 0; i + 1 < inkSegs.size(); i += 2)
		dl->AddLine(inkSegs[i], inkSegs[i + 1], ink, inkW);
}

//-------------
// military sandbox style territory wash : every owned tile gets a pale patch of
// its owner's colour. The civ colour only keeps a fraction of its saturation
// (the rest is warm parchment) so a continent reads as dyed sandbox blocks
// instead of a saturated overlay, and the depth slider drives the alpha.
void Viewer::DrawTerritoryFill(const Tile& t, float posX, float posY)
{
    CivVIState& State = loader.States[iCurrentState];
    if (t.iPlayer >= State.players.size())
        return;                                     // unowned / out of range

    const ImVec4& prim = State.pGame->playersInfo[t.iPlayer].primaryColor;
    const ImVec4& sec = State.pGame->playersInfo[t.iPlayer].secondaryColor;
    // a near white / grey / black primary would wash out to nothing : such
    // civs (white on blue, black on gold ...) read their identity from the
    // secondary colour, so use that one for the patch
    auto chroma = [](const ImVec4& c) {
        float hi = c.x > c.y ? (c.x > c.z ? c.x : c.z) : (c.y > c.z ? c.y : c.z);
        float lo = c.x < c.y ? (c.x < c.z ? c.x : c.z) : (c.y < c.z ? c.y : c.z);
        return hi - lo;
    };
    const ImVec4& base = (chroma(prim) < 0.14f && chroma(sec) > chroma(prim)) ? sec : prim;

    // wash recipe : paper is the sandbox base, ink the share of civ colour
    const ImVec4 paper(0.95f, 0.93f, 0.86f, 1.f);
    const float ink = 0.55f;
    ImVec4 col(base.x * ink + paper.x * (1.f - ink),
               base.y * ink + paper.y * (1.f - ink),
               base.z * ink + paper.z * (1.f - ink),
               0.60f * territoryFillDepth);

    // same hexagon as the borders so the wash sits exactly under their stroke
    static const float hvx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
    static const float hvy[6] = { 107.f, 52.f, -52.f, -107.f, -52.f, 52.f };
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImVec2 center(posX + HEX_WIDTH / 2.f * zoom, posY + HEX_HEIGHT / 2.f * zoom * m_yScale);
    ImVec2 pts[6];
    for (int i = 0; i < 6; i++)
        pts[i] = ImVec2(center.x + hvx[i] * zoom, center.y + hvy[i] * zoom * m_yScale);

    // first a grey tan mute pass : the terrain art keeps its shapes but loses
    // its saturation, so the colour of the owner is the only vivid hue left
    // (this is also what separates a green civ from plain green grassland)
    draw_list->AddConvexPolyFilled(pts, 6,
        ImGui::GetColorU32(ImVec4(0.62f, 0.60f, 0.54f, 0.30f * territoryFillDepth)));
    draw_list->AddConvexPolyFilled(pts, 6, ImGui::GetColorU32(col));
}

bool Viewer::DrawImage(unsigned int type, float posX, float posY, float zoom, ImVec4 defaultColor, ImVec4 tintColor /*= ImVec4(1, 1, 1, 1)*/, bool bGrey)
{
    std::map<unsigned int, Asset>::iterator iter = loader.assets.assets.find(type);
    if (bGrey && iter != loader.assets.assets.end())
    {
        char folder[512];
        sprintf(folder, "%s//GREY", iter->second.folderName);
        type = Assets::GetCrc(folder, iter->second.imageName);
        iter = loader.assets.assets.find(type);
    }
    if (iter != loader.assets.assets.end() && iter->second.loaded)
    {
        loader.assets[type].Draw(zoom, tintColor);
        return true;
    }
    else
    {
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRectFilled(ImVec2(posX+ 50.f * zoom, posY+ 60.f * zoom), ImVec2(posX+ 130.f * zoom, posY+ 140.f * zoom), ImGui::GetColorU32(defaultColor));

        return false;
    }

}

ImVec4 HSVtoRGB(float H, float S, float V) {
    ImVec4 value;
    if (H > 360 || H < 0 || S>100 || S < 0 || V>100 || V < 0) {
        return value;
    }
    float s = S / 100;
    float v = V / 100;
    float C = s * v;
    float X = C * (1 - abs(fmod(H / 60.0, 2) - 1));
    float m = v - C;
    float r, g, b;
    if (H >= 0 && H < 60) {
        r = C, g = X, b = 0;
    }
    else if (H >= 60 && H < 120) {
        r = X, g = C, b = 0;
    }
    else if (H >= 120 && H < 180) {
        r = 0, g = C, b = X;
    }
    else if (H >= 180 && H < 240) {
        r = 0, g = X, b = C;
    }
    else if (H >= 240 && H < 300) {
        r = X, g = 0, b = C;
    }
    else {
        r = C, g = 0, b = X;
    }
    value.x = (r + m);
    value.y = (g + m);
    value.z = (b + m);
    value.w = 1.0f;
    return value;
}

bool Viewer::TeamSees(int iTeam, int iTile) const
{
    if (iTeam < 0 || iTile < 0)
        return false;
    const CivVIState& State = loader.States[iCurrentState];
    if (iTeam >= (int)State.teams.size())
        return false;
    const Team& team = State.teams[iTeam];
    if (iTile >= (int)team.inSightCount.size())
        return false;
    return team.inSightCount[iTile] != 0;
}

bool Viewer::TeamExplored(int iTeam, int iTile) const
{
    if (iTeam < 0 || iTile < 0)
        return false;
    const CivVIState& State = loader.States[iCurrentState];
    if (iTeam >= (int)State.teams.size())
        return false;
    const Team& team = State.teams[iTeam];
    if (iTile >= (int)team.visible.size())
        return false;
    return team.visible[iTile] != 0;
}

// paints the dual vision filters : one hex per tile covered by at least one of
// the two selected teams, tinted with that team's colour, or with the overlap
// colour when both teams watch the tile at the same time
void Viewer::DrawDualVisionFog(const ImVec2* tilePos)
{
    // the filter toggle drops the colour wash but keeps the shared fog : the
    // visibility itself comes from IsVisible, which still merges both teams
    if (!bDualVision || !bDualVisionFilter)
        return;
    CivVIState& State = loader.States[iCurrentState];
    const int tileCount = (int)State.tiles.size();
    for (int iTile = 0; iTile < tileCount; iTile++)
    {
        const bool bA = TeamSees(iDualTeamA, iTile);
        const bool bB = TeamSees(iDualTeamB, iTile);
        if (!bA && !bB)
            continue;
        const ImVec4& color = (bA && bB) ? dualVisionColorOverlap
            : (bA ? dualVisionColorA : dualVisionColorB);
        if (color.w <= 0.004f)
            continue;                  // fully transparent filter, skip the fill
        DrawHexagon(ImColor(color), zoom, ImVec2(), tilePos[iTile]);
    }
}

// every tribal village still standing on the map, painted as a coloured cell.
// The fog is deliberately ignored here : a village sitting in terra incognita is
// exactly the one worth scouting, so the overlay drops the IsVisible test the
// other tile layers use
void Viewer::DrawHutTiles(const ImVec2* tilePos)
{
    if (!bDrawHutTiles)
        return;
    CivVIState& State = loader.States[iCurrentState];
    // a village is an improvement on the plot, so the tile data carries it even
    // where no player has any line of sight
    static const unsigned int hutImpr = ~Crc32("IMPROVEMENT_GOODY_HUT");
    const int tileCount = (int)State.tiles.size();
    for (int iTile = 0; iTile < tileCount; iTile++)
    {
        const Tile& t = State.tiles[iTile];
        if (t.improvment != hutImpr)
            continue;
        DrawHexagon(ImColor(hutTileColor), zoom, ImVec2(), tilePos[iTile]);
    }
}

// Chinese names of the civilizations : a save only carries the LOC_ keys of the
// database, so the plates name the civilization themselves instead of asking
// the player to read a key
static const char* CivNameInChinese(const char* key)
{
    static const struct { const char* key; const char* zh; } table[] =
    {
        { "AMERICA", "美国" },          { "ARABIA", "阿拉伯" },
        { "AUSTRALIA", "澳大利亚" },    { "AZTEC", "阿兹特克" },
        { "BABYLON", "巴比伦" },        { "BRAZIL", "巴西" },
        { "BYZANTIUM", "拜占庭" },      { "CANADA", "加拿大" },
        { "CHINA", "中国" },            { "CREE", "克里" },
        { "EGYPT", "埃及" },            { "ENGLAND", "英格兰" },
        { "ETHIOPIA", "埃塞俄比亚" },   { "FRANCE", "法国" },
        { "GALLIC", "高卢" },           { "GAUL", "高卢" },
        { "GEORGIA", "格鲁吉亚" },      { "GERMANY", "德国" },
        { "GRAN_COLOMBIA", "大哥伦比亚" }, { "GREECE", "希腊" },
        { "HUNGARY", "匈牙利" },        { "INCA", "印加" },
        { "INDIA", "印度" },            { "INDONESIA", "印度尼西亚" },
        { "JAPAN", "日本" },            { "KHMER", "高棉" },
        { "KONGO", "刚果" },            { "KOREA", "韩国" },
        { "MACEDON", "马其顿" },        { "MALI", "马里" },
        { "MAORI", "毛利" },            { "MAPUCHE", "马普切" },
        { "MAYA", "玛雅" },             { "MONGOLIA", "蒙古" },
        { "NETHERLANDS", "荷兰" },      { "NORWAY", "挪威" },
        { "NUBIA", "努比亚" },          { "OTTOMAN", "奥斯曼" },
        { "OTTOMANS", "奥斯曼" },       { "PERSIA", "波斯" },
        { "PHOENICIA", "腓尼基" },      { "POLAND", "波兰" },
        { "PORTUGAL", "葡萄牙" },       { "ROME", "罗马" },
        { "RUSSIA", "俄罗斯" },         { "SCOTLAND", "苏格兰" },
        { "SCYTHIA", "斯基泰" },        { "SPAIN", "西班牙" },
        { "SUMERIA", "苏美尔" },        { "SWEDEN", "瑞典" },
        { "VIETNAM", "越南" },          { "ZULU", "祖鲁" },
        { "BARBARIAN", "蛮族" },        { "FREE_CITIES", "自由城市" },
    };
    for (int i = 0; i < (int)(sizeof(table) / sizeof(table[0])); i++)
    {
        if (!strcmp(key, table[i].key))
            return table[i].zh;
    }
    return NULL;
}

// the save carries either a localised name or the raw LOC_ key of a
// civilization, so the plates strip the key down to a readable name, in Chinese
// when the civilization is known and in plain English otherwise
static void CivDisplayName(const PlayerInfo& info, char* out, size_t size)
{
    const char* src = info.locCivName[0] ? info.locCivName : info.civStr;
    const char* begin = NULL;
    if (!strncmp(src, "LOC_CIVILIZATION_", 17))
        begin = src + 17;
    else if (!strncmp(src, "CIVILIZATION_", 13))
        begin = src + 13;
    if (begin)
    {
        size_t len = strlen(begin);
        static const char* suffix = "_NAME";
        const size_t suffixLen = strlen(suffix);
        if (len > suffixLen && !strcmp(begin + len - suffixLen, suffix))
            len -= suffixLen;
        char key[128];
        if (len > sizeof(key) - 1)
            len = sizeof(key) - 1;
        memcpy(key, begin, len);
        key[len] = 0;

        const char* zh = CivNameInChinese(key);
        if (zh)
        {
            strncpy_s(out, size, zh, size - 1);
            return;
        }
        strncpy_s(out, size, key, size - 1);
        Assets::prettifyName(out);
        return;
    }
    // already a human readable name, possibly a Chinese one
    strncpy_s(out, size, src, size - 1);
}

// world map mode : a small data plate beside the capital of every civilization,
// so the overview tells who sits where and what they hold. The plates are laid
// out in screen space at a fixed size, which keeps them readable at the tiny
// zoom the whole world needs
void Viewer::DrawWorldMapCards(const ImVec2* tilePos)
{
    // the plates used to be a world map mode exclusive, they can now be turned
    // on for the normal camera as well
    if (!bWorldMap && !bCapitalPlates)
        return;
    CivVIState& State = loader.States[iCurrentState];
    if (!State.width || State.tiles.empty() || !State.pGame)
        return;
    const CivVIGame& Game = *State.pGame;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 wpos = ImGui::GetWindowPos();
    // same as the fit : the plates stay inside the window the player sees
    ImVec2 wsize = ImGui::GetWindowSize();
    wsize.x = min(wsize.x, screenSize.x);
    wsize.y = min(wsize.y, screenSize.y);

    struct Card
    {
        ImVec2 anchor;      // capital centre, screen space
        ImVec2 pos;         // plate top left
        ImVec2 size;
        int iPlayer;
        const City* capital;
    };

    std::vector<Card> cards;
    // the portrait sits on the upper left corner, so the text block starts to
    // its right, and under the four data rows a shorter band carries the per
    // turn science and culture of the civilization
    const float cardW = 296.f;
    const float cardH = 148.f;
    const float textLeft = 72.f;
    for (int iPlayer = 0; iPlayer < (int)State.players.size() && iPlayer < 64; iPlayer++)
    {
        const Player& p = State.players[iPlayer];
        const PlayerInfo& info = Game.playersInfo[iPlayer];
        if (info.typeCiv != FULL_CIV || p.cities.empty())
            continue;
        // the first city a civilization founded is its capital
        const City* capital = NULL;
        for (int i = 0; i < (int)p.cities.size(); i++)
        {
            const City& c = p.cities[i];
            if (!capital || c.id < capital->id)
                capital = &c;
        }
        if (!capital)
            continue;
        const int iTile = capital->x + capital->y * State.width;
        if (iTile < 0 || iTile >= (int)State.tiles.size())
            continue;
        Card card;
        card.iPlayer = iPlayer;
        card.capital = capital;
        card.anchor = ImVec2(tilePos[iTile].x + HEX_WIDTH * 0.5f * zoom,
            tilePos[iTile].y + HEX_HEIGHT * 0.5f * zoom * m_yScale);
        card.size = ImVec2(cardW, cardH);
        // on the free camera a capital can sit far outside the window, and the
        // layout below would pull its plate onto the border with the rest. Keep
        // only the capitals that are on (or just off) screen
        if (!bWorldMap)
        {
            const float slack = 140.f;
            if (card.anchor.x < wpos.x - slack || card.anchor.x > wpos.x + wsize.x + slack
                || card.anchor.y < wpos.y - slack || card.anchor.y > wpos.y + wsize.y + slack)
                continue;
        }
        cards.push_back(card);
    }
    if (cards.empty())
        return;

    std::sort(cards.begin(), cards.end(),
        [](const Card& a, const Card& b) { return a.anchor.y < b.anchor.y; });

    // obstacles : the navigation plate and the minimap sit above the map, a
    // civilization plate hiding under one of them would be unreadable
    ImVec4 obstacles[2];
    int nbObstacles = 0;
    if (navPanelRect.z > navPanelRect.x)
        obstacles[nbObstacles++] = navPanelRect;
    if (bDrawMinimap && minimapPanelRect.z > minimapPanelRect.x)
        obstacles[nbObstacles++] = minimapPanelRect;
    auto HitsObstacle = [&](float x, float y, const ImVec2& size)
    {
        for (int k = 0; k < nbObstacles; k++)
        {
            const ImVec4& r = obstacles[k];
            if (x < r.z && x + size.x > r.x && y < r.w && y + size.y > r.y)
                return true;
        }
        return false;
    };

    // layout : a free spot around the capital, then slid vertically until the
    // plates stop covering each other. A plate the player dragged by hand keeps
    // where it was dropped instead
    const float gap = 34.f;
    const float margin = 8.f;
    std::vector<Card> placed;
    for (int i = 0; i < (int)cards.size(); i++)
    {
        Card c = cards[i];
        const float top = wpos.y + 40.f;
        const float bottom = wpos.y + wsize.y - c.size.y - margin;
        const float leftLimit = wpos.x + margin;
        const float rightLimit = wpos.x + wsize.x - c.size.x - margin;

        std::map<int, ImVec2>::const_iterator offIt = worldCardOffset.find(c.iPlayer);
        if (offIt != worldCardOffset.end())
        {
            c.pos = ImVec2(min(max(c.anchor.x + offIt->second.x, leftLimit), rightLimit),
                min(max(c.anchor.y + offIt->second.y, top), bottom));
            placed.push_back(c);
            continue;
        }

        // the four sides of the capital, the first one that covers nothing wins
        const ImVec2 candidates[4] =
        {
            ImVec2(c.anchor.x + gap, c.anchor.y - c.size.y * 0.5f),
            ImVec2(c.anchor.x - gap - c.size.x, c.anchor.y - c.size.y * 0.5f),
            ImVec2(c.anchor.x - c.size.x * 0.5f, c.anchor.y - gap - c.size.y),
            ImVec2(c.anchor.x - c.size.x * 0.5f, c.anchor.y + gap),
        };
        auto IsFree = [&](float x, float y)
        {
            for (int k = 0; k < (int)placed.size(); k++)
            {
                const Card& o = placed[k];
                if (x < o.pos.x + o.size.x && x + c.size.x > o.pos.x
                    && y < o.pos.y + o.size.y && y + c.size.y > o.pos.y)
                    return false;
            }
            for (int k = 0; k < nbObstacles; k++)
            {
                const ImVec4& r = obstacles[k];
                if (x < r.z && x + c.size.x > r.x && y < r.w && y + c.size.y > r.y)
                    return false;
            }
            return true;
        };

        bool bPlaced = false;
        for (int k = 0; k < 4 && !bPlaced; k++)
        {
            const float x = min(max(candidates[k].x, leftLimit), rightLimit);
            const float y = min(max(candidates[k].y, top), bottom);
            if (IsFree(x, y))
            {
                c.pos = ImVec2(x, y);
                bPlaced = true;
            }
        }
        if (!bPlaced)
        {
            // crowded corner : slide the preferred side down until open ground
            float x = min(max(candidates[0].x, leftLimit), rightLimit);
            float y = min(max(candidates[0].y, top), bottom);
            for (int guard = 0; guard < 64; guard++)
            {
                bool bMoved = false;
                for (int k = 0; k < (int)placed.size(); k++)
                {
                    const Card& o = placed[k];
                    if (x < o.pos.x + o.size.x && x + c.size.x > o.pos.x
                        && y < o.pos.y + o.size.y && y + c.size.y > o.pos.y)
                    {
                        const float down = o.pos.y + o.size.y + 5.f;
                        y = down <= bottom ? down : max(o.pos.y - c.size.y - 5.f, top);
                        bMoved = true;
                    }
                }
                for (int k = 0; k < nbObstacles; k++)
                {
                    const ImVec4& r = obstacles[k];
                    if (x < r.z && x + c.size.x > r.x && y < r.w && y + c.size.y > r.y)
                    {
                        const float above = r.y - c.size.y - 6.f;
                        y = above >= top ? above : r.w + 6.f;
                        bMoved = true;
                    }
                }
                if (!bMoved)
                    break;
            }
            c.pos = ImVec2(x, y);
        }
        placed.push_back(c);
    }

    // clip : a long name never spills out of its plate
    auto drawText = [&](ImFont* font, float size, const ImVec2& at, ImU32 col, const char* text, const ImVec4& clip)
    {
        if (font)
            dl->AddText(font, size, at, col, text, NULL, 0.f, &clip);
        else
            dl->AddText(at, col, text);
    };

    for (int i = 0; i < (int)placed.size(); i++)
    {
        const Card& c = placed[i];
        const Player& p = State.players[c.iPlayer];
        const PlayerInfo& info = Game.playersInfo[c.iPlayer];
        const ImVec4 accent = info.primaryColor;
        const ImU32 accentU32 = ImGui::GetColorU32(ImVec4(accent.x, accent.y, accent.z, 1.f));
        const ImVec2 a(c.pos.x, c.pos.y);
        const ImVec2 b(c.pos.x + c.size.x, c.pos.y + c.size.y);

        // the plate doubles as a drag handle : hold the left button anywhere on
        // it to move it, right click hands the spot back to the automatic layout
        const float dTop = wpos.y + 40.f;
        const float dBottom = wpos.y + wsize.y - c.size.y - margin;
        const float dLeft = wpos.x + margin;
        const float dRight = wpos.x + wsize.x - c.size.x - margin;
        ImGui::PushID(c.iPlayer);
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton("##worldcard", c.size);
        const bool bCardHovered = ImGui::IsItemHovered();
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            const ImVec2 d = ImGui::GetIO().MouseDelta;
            ImVec2& off = worldCardOffset[c.iPlayer];
            off.x = min(max(off.x + d.x, dLeft - c.anchor.x), dRight - c.anchor.x);
            off.y = min(max(off.y + d.y, dTop - c.anchor.y), dBottom - c.anchor.y);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (bCardHovered)
        {
            if (!ImGui::IsItemActive())
                ImGui::SetTooltip("拖动以移动铭牌，右键单击可重置位置");
            // the press belongs to the plate, not to the tile underneath
            iSelectedTile = -1;
            iTempSelectedTile = -1;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                worldCardOffset.erase(c.iPlayer);
        }
        ImGui::PopID();

        // leader line from the capital to the plate, so the plate is tied to
        // the right dot on a crowded map
        const ImVec2 edge(c.pos.x < c.anchor.x ? b.x : a.x, c.pos.y + c.size.y * 0.5f);
        dl->AddLine(c.anchor, edge, ImGui::GetColorU32(ImVec4(0.96f, 0.90f, 0.72f, 0.55f)), 1.2f);
        dl->AddCircleFilled(c.anchor, 3.f, accentU32, 10);

        // shadow, plate, colour ribbon and gilt frame
        dl->AddRectFilled(ImVec2(a.x + 2.f, a.y + 3.f), ImVec2(b.x + 2.f, b.y + 3.f), IM_COL32(0, 0, 0, 90), 6.f);
        dl->AddRectFilled(a, b, IM_COL32(20, 16, 12, 232), 6.f);
        dl->AddRectFilled(ImVec2(a.x, a.y), ImVec2(b.x, a.y + 27.f),
            ImGui::GetColorU32(ImVec4(accent.x * 0.55f, accent.y * 0.55f, accent.z * 0.55f, 1.f)),
            6.f, ImDrawFlags_RoundCornersTop);
        dl->AddRect(ImVec2(a.x + 0.5f, a.y + 0.5f), ImVec2(b.x - 0.5f, b.y - 0.5f),
            ImGui::GetColorU32(ImVec4(0.86f, 0.72f, 0.42f, 0.95f)), 6.f, 0, 1.6f);

        // leader portrait : round cut-out on the upper left corner, ringed with
        // the civilization colour and a thin gilt outline
        const float pr = 24.f;
        const float pcx = a.x + 38.f;
        const float pcy = a.y + 38.f;
        dl->AddCircleFilled(ImVec2(pcx + 1.5f, pcy + 2.f), pr + 1.f, IM_COL32(0, 0, 0, 80), 32);
        dl->AddCircleFilled(ImVec2(pcx, pcy), pr, ImGui::GetColorU32(ImVec4(0.93f, 0.89f, 0.78f, 1.f)), 32);
        std::map<unsigned int, Asset>::iterator leaderAsset = loader.assets.assets.find(info.leader);
        if (leaderAsset != loader.assets.assets.end() && leaderAsset->second.loaded)
        {
            dl->AddImageRounded((ImTextureID)(uintptr_t)leaderAsset->second.TextureID,
                ImVec2(pcx - pr, pcy - pr), ImVec2(pcx + pr, pcy + pr),
                ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), IM_COL32(255, 255, 255, 255), pr,
                ImDrawFlags_RoundCornersAll);
        }
        dl->AddCircle(ImVec2(pcx, pcy), pr, accentU32, 32, 2.6f);
        dl->AddCircle(ImVec2(pcx, pcy), pr + 2.4f,
            ImGui::GetColorU32(ImVec4(0.86f, 0.72f, 0.42f, 0.95f)), 32, 1.4f);

        // civilization name : the localised one when the save carries it, the
        // LOC_ key decoded otherwise, and shrunk to the plate when long
        char title[256];
        CivDisplayName(info, title, sizeof(title));
        const float textLimit = c.size.x - textLeft - 12.f;
        // the serif heading only merged the handful of Chinese glyphs the panel
        // titles need, the handwritten face carries the whole block : a Chinese
        // civilization name is drawn with that one so no glyph turns into '?'
        bool bWideTitle = false;
        for (const char* q = title; *q; q++)
        {
            if ((unsigned char)*q >= 0x80)
            {
                bWideTitle = true;
                break;
            }
        }
        ImFont* titleFont = (bWideTitle && g_fontBody) ? g_fontBody : g_fontHead;
        float titleSize = bWideTitle ? 17.f : 18.f;
        if (titleFont)
        {
            const float wide = titleFont->CalcTextSizeA(titleSize, FLT_MAX, 0.f, title).x;
            if (wide > textLimit)
                titleSize = max(12.f, titleSize * textLimit / wide);
        }
        const ImVec4 clip(a.x + textLeft - 4.f, a.y + 2.f, b.x - 6.f, b.y - 2.f);
        drawText(titleFont, titleSize, ImVec2(a.x + textLeft, a.y + 4.f),
            IM_COL32(255, 248, 226, 255), title, clip);

        // how many nodes of each tree the civilization has actually unlocked :
        // the map holds every node with a flag, so the size is not the count
        int nTech = 0, nCivic = 0;
        for (std::map<unsigned int, bool>::const_iterator it = p.techDogmeInfo[0].found.begin();
            it != p.techDogmeInfo[0].found.end(); ++it)
        {
            if (it->second)
                nTech++;
        }
        for (std::map<unsigned int, bool>::const_iterator it = p.techDogmeInfo[1].found.begin();
            it != p.techDogmeInfo[1].found.end(); ++it)
        {
            if (it->second)
                nCivic++;
        }

        char lines[4][192];
        sprintf_s(lines[0], "%s%s%s", c.capital->pretty_name, info.pseudo[0] ? " · " : "",
            info.pseudo[0] ? info.pseudo : "");
        sprintf_s(lines[1], "城市 %d · 人口 %u", (int)p.cities.size(), p.totalPop);
        // the counts carry 项 so they cannot be read as the per turn yields
        // shown in the band below
        sprintf_s(lines[2], "科技 %d 项 · 市政 %d 项 · 单位 %d", nTech, nCivic, (int)p.units.size());
        sprintf_s(lines[3], "金币 %d · 信仰 %d · 军力 %u", p.gold, p.faith, p.militaryStrength);

        // one size for the four rows, chosen so the widest row still fits
        float bodySize = 14.5f;
        if (g_fontBody)
        {
            float widest = 0.f;
            for (int k = 0; k < 4; k++)
                widest = max(widest, g_fontBody->CalcTextSizeA(bodySize, FLT_MAX, 0.f, lines[k]).x);
            if (widest > textLimit)
                bodySize = max(11.f, bodySize * textLimit / widest);
        }

        const float lx = a.x + textLeft;
        float ly = a.y + 38.f;
        const float lineH = 19.f;
        const ImU32 valueCol = IM_COL32(240, 232, 210, 255);
        for (int k = 0; k < 4; k++)
        {
            drawText(g_fontBody, bodySize, ImVec2(lx, ly), valueCol, lines[k], clip);
            ly += lineH;
        }

        //-------------------------
        // per turn science and culture : the two yields a civilization is
        // usually judged by, gathered in a gilt band along the bottom so the
        // rolling totals above keep their own rows. The icons are the ones the
        // game itself uses, and each number carries the colour of its yield
        const unsigned int kScienceYield = 0x3a81f8abu;
        const unsigned int kCultureYield = 0xeb3f55e8u;
        float yieldPerTurn[2] = { 0.f, 0.f };
        const unsigned int yieldKeys[2] = { kScienceYield, kCultureYield };
        for (int k = 0; k < 2; k++)
        {
            std::map<unsigned int, float>::const_iterator it = p.yields.find(yieldKeys[k]);
            if (it != p.yields.end())
                yieldPerTurn[k] = it->second;
        }

        const float bandTop = b.y - 32.f;
        dl->AddLine(ImVec2(a.x + 10.f, bandTop), ImVec2(b.x - 10.f, bandTop),
            ImGui::GetColorU32(ImVec4(0.86f, 0.72f, 0.42f, 0.30f)), 1.f);

        const float bitFont = 15.f;
        const float iconSize = 17.f;
        const float iconGap = 5.f;
        const float bitGap = 22.f;
        char bitText[2][32];
        sprintf_s(bitText[0], "+%.1f", yieldPerTurn[0]);
        sprintf_s(bitText[1], "+%.1f", yieldPerTurn[1]);
        const ImU32 bitCol[2] =
        {
            ImGui::GetColorU32(ImVec4(0.62f, 0.83f, 0.99f, 1.f)),   // science
            ImGui::GetColorU32(ImVec4(0.90f, 0.68f, 0.96f, 1.f))    // culture
        };
        // an icon and a number per yield, the pair laid out around the middle
        // of the text block
        float bitW[2];
        float bitTextW[2];
        float bitTotalW = 0.f;
        for (int k = 0; k < 2; k++)
        {
            std::map<unsigned int, Asset>::iterator icon = loader.assets.assets.find(yieldKeys[k]);
            const bool bIcon = icon != loader.assets.assets.end() && icon->second.loaded;
            bitTextW[k] = g_fontBody
                ? g_fontBody->CalcTextSizeA(bitFont, FLT_MAX, 0.f, bitText[k]).x
                : (float)strlen(bitText[k]) * bitFont * 0.55f;
            bitW[k] = (bIcon ? iconSize + iconGap : 0.f) + bitTextW[k];
            bitTotalW += bitW[k] + (k ? bitGap : 0.f);
        }
        const float bitH = g_fontBody ? g_fontBody->CalcTextSizeA(bitFont, FLT_MAX, 0.f, "0").y : bitFont;
        const float bitY = bandTop + 9.f + (iconSize - bitH) * 0.5f;
        float bitX = a.x + textLeft + max(0.f, (c.size.x - textLeft - 12.f - bitTotalW) * 0.5f);
        for (int k = 0; k < 2; k++)
        {
            std::map<unsigned int, Asset>::iterator icon = loader.assets.assets.find(yieldKeys[k]);
            if (icon != loader.assets.assets.end() && icon->second.loaded)
            {
                dl->AddImage((ImTextureID)(uintptr_t)icon->second.TextureID,
                    ImVec2(bitX, bandTop + 9.f), ImVec2(bitX + iconSize, bandTop + 9.f + iconSize));
                bitX += iconSize + iconGap;
            }
            drawText(g_fontBody, bitFont, ImVec2(bitX, bitY), bitCol[k], bitText[k], clip);
            bitX += bitTextW[k] + bitGap;
        }
    }
}

// cinema mode : full screen map without any panel, a handful of keys drive the
// cut so a replay can be watched like a film
void Viewer::EnterCinemaMode()
{
    if (bCinemaMode || !pWindow || !loader.loadedStateCount)
        return;
    bCinemaMode = true;
    cinemaZoom = 1.f;
    cinemaHintTimer = 5.f;
    // the window switch can feed a stray escape into the input queue, so the
    // key is ignored for a moment after the show starts
    cinemaGrace = 0.7f;
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : NULL;
    if (mode)
    {
        glfwGetWindowPos(pWindow, &savedWinX, &savedWinY);
        glfwGetWindowSize(pWindow, &savedWinW, &savedWinH);
        glfwSetWindowMonitor(pWindow, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
    }
    else
    {
        glfwMaximizeWindow(pWindow);   // no mode to switch to, widen the window
    }
}

void Viewer::LeaveCinemaMode()
{
    if (!bCinemaMode)
        return;
    bCinemaMode = false;
    if (pWindow)
    {
        // the window goes back exactly where it was before the show
        const int w = savedWinW > 0 ? savedWinW : 1280;
        const int h = savedWinH > 0 ? savedWinH : 720;
        glfwSetWindowMonitor(pWindow, NULL, savedWinX, savedWinY, w, h, GLFW_DONT_CARE);
    }
}

void Viewer::HandleCinemaInput()
{
    if (cinemaGrace > 0.f)
        cinemaGrace = max(0.f, cinemaGrace - ImGui::GetIO().DeltaTime);
    if (cinemaGrace <= 0.f && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        LeaveCinemaMode();
        return;
    }
    // the arrow keys walk the replay one turn at a time
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true) && iCurrentState > 0)
        iCurrentState--;
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true) && iCurrentState + 1 < loader.loadedStateCount)
        iCurrentState++;
    // F walks the looks forward and shift+F back, while the number row jumps
    // straight to one of them : the first nine looks are one key away
    int iLook = iCinemaFilter % kCinemaLookCount;
    int iNext = iLook;
    if (ImGui::IsKeyPressed(ImGuiKey_F, false))
        iNext = (iLook + (ImGui::GetIO().KeyShift ? kCinemaLookCount - 1 : 1)) % kCinemaLookCount;
    for (int k = 0; k < 9 && k < kCinemaLookCount; k++)
        if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_1 + k), false))
            iNext = k;
    if (iNext != iLook)
    {
        iCinemaFilter = iNext;
        cinemaHintTimer = 3.f;
        cinemaFlash = 1.f;             // brief flash that covers the cut
    }
    if (cinemaFlash > 0.f)
        cinemaFlash = max(0.f, cinemaFlash - ImGui::GetIO().DeltaTime * 2.4f);

    if (ImGui::IsKeyPressed(ImGuiKey_Space, false))
        cinemaZoom = 1.f;              // snap back to the fitted framing

    // Y switches the all player yield board on and off
    if (ImGui::IsKeyPressed(ImGuiKey_Y, false))
    {
        bCinemaYieldBoard = !bCinemaYieldBoard;
        cinemaHintTimer = 3.f;
    }

    // [ and ] resize the roman pointer : the show has no panel to hold a slider
    const bool bSmaller = ImGui::IsKeyPressed(ImGuiKey_LeftBracket, true);
    const bool bBigger = ImGui::IsKeyPressed(ImGuiKey_RightBracket, true);
    if (bSmaller || bBigger)
    {
        const float step = ImGui::GetIO().KeyShift ? 0.25f : 0.1f;
        cinemaCursorScale = min(2.5f, max(0.5f, cinemaCursorScale + (bBigger ? step : -step)));
        cinemaHintTimer = 3.f;
    }

    // the free camera already follows the wheel, only the fitted board needs a
    // multiplier because its zoom is recomputed every frame
    const float wheel = ImGui::GetIO().MouseWheel;
    if (wheel != 0.f && bWorldMap)
        cinemaZoom = min(max(cinemaZoom * (1.f + wheel * 0.12f), 0.5f), 4.f);
    if (cinemaHintTimer > 0.f)
        cinemaHintTimer = max(0.f, cinemaHintTimer - ImGui::GetIO().DeltaTime);
}

void Viewer::DrawCinemaOverlay()
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    const float t = (float)ImGui::GetTime();
    const CinemaLook& look = kCinemaLooks[iCinemaFilter % kCinemaLookCount];
    const ImU32 clear = IM_COL32(0, 0, 0, 0);

    //-------------------------
    // the layers are painted in the order the eye reads a graded frame : colour
    // first, then what the lens does to it, then what the film stock adds, and
    // finally the marks of the camera that shot it
    //-------------------------
    // 1. colour grade : one wash on the top half and another on the bottom, so a
    // look can split warm above and cool below like a graded print
    if (look.gradeTop.w > 0.f || look.gradeBottom.w > 0.f)
    {
        const ImU32 top = ImGui::GetColorU32(look.gradeTop);
        const ImU32 bottom = ImGui::GetColorU32(look.gradeBottom);
        dl->AddRectFilledMultiColor(p0, p1, top, top, bottom, bottom);
    }
    // flat black wash : crushes the midtones and reads as contrast, the trick
    // every cheap film look uses before the vignette goes on
    if (look.contrast > 0.f)
        dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, (int)(look.contrast * 130.f)));

    //-------------------------
    // 2. light leak : a warm bloom in one corner of the gate, breathing slowly
    // so the footage never looks like a frozen still
    if (look.leak > 0.f)
    {
        const float pulse = 0.72f + 0.28f * sinf(t * 0.63f + (float)look.leakCorner);
        const float a = look.leak * pulse;
        const ImU32 hot = IM_COL32(255, 198, 124, (int)(24.f + 58.f * a));
        const ImU32 soft = IM_COL32(255, 158, 86, (int)(10.f + 26.f * a));
        const bool bRight = (look.leakCorner & 1) != 0;
        const bool bBottom = (look.leakCorner & 2) != 0;
        // two nested quads : a hot core in the corner and a wide haze around it
        auto leakQuad = [&](float w, float h, ImU32 col)
        {
            const ImVec2 a0(bRight ? p1.x - w : p0.x, bBottom ? p1.y - h : p0.y);
            const ImVec2 a1(a0.x + w, a0.y + h);
            dl->AddRectFilledMultiColor(a0, a1,
                (!bRight && !bBottom) ? col : clear,     // upper left
                (bRight && !bBottom) ? col : clear,      // upper right
                (bRight && bBottom) ? col : clear,       // lower right
                (!bRight && bBottom) ? col : clear);     // lower left
        };
        leakQuad(size.x * 0.85f, size.y * 0.80f, soft);
        leakQuad(size.x * 0.45f, size.y * 0.42f, hot);
    }

    //-------------------------
    // 3. vignette : the falloff of the lens, four gradients that overlap in the
    // corners so the darkening wraps the frame instead of drawing four wedges
    if (look.vignette > 0.f)
    {
        const ImU32 edge = IM_COL32(0, 0, 0, (int)(look.vignette * 190.f));
        const float bx = size.x * 0.30f;
        const float by = size.y * 0.26f;
        dl->AddRectFilledMultiColor(p0, ImVec2(p0.x + bx, p1.y), edge, clear, clear, edge);
        dl->AddRectFilledMultiColor(ImVec2(p1.x - bx, p0.y), p1, clear, edge, edge, clear);
        dl->AddRectFilledMultiColor(p0, ImVec2(p1.x, p0.y + by), edge, edge, clear, clear);
        dl->AddRectFilledMultiColor(ImVec2(p0.x, p1.y - by), p1, clear, clear, edge, edge);
    }

    //-------------------------
    // 4. letterbox : the bars of a wide print, with a hairline of accent light
    // on the inner edge so they read as a frame and not as a bug
    float barH = 0.f;
    if (look.letterbox > 0.f)
    {
        barH = size.y * look.letterbox;
        dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + barH), IM_COL32(0, 0, 0, 255));
        dl->AddRectFilled(ImVec2(p0.x, p1.y - barH), p1, IM_COL32(0, 0, 0, 255));
        const ImU32 hair = (look.accent & 0x00FFFFFFu) | (46u << 24);
        dl->AddLine(ImVec2(p0.x, p0.y + barH), ImVec2(p1.x, p0.y + barH), hair, 1.f);
        dl->AddLine(ImVec2(p0.x, p1.y - barH), ImVec2(p1.x, p1.y - barH), hair, 1.f);
    }

    //-------------------------
    // 4b. the furniture of the older pictures : the paper the plate is printed
    // on, the weave of the canvas behind it and the gilt rule it is set in
    if (look.mottle > 0.f)
    {
        // foxing and stains : soft blobs placed from a fixed seed, so they lie
        // still on the paper instead of boiling frame after frame
        unsigned int h = 0x6D2B79F5u ^ (unsigned int)(look.mottle * 4096.f);
        const int n = (int)(6.f + 22.f * look.mottle);
        for (int i = 0; i < n; i++)
        {
            h = h * 1664525u + 1013904223u;
            const float x = p0.x + (float)((h >> 8) & 0xFFFFu) / 65535.f * size.x;
            h = h * 1664525u + 1013904223u;
            const float y = p0.y + barH + (float)((h >> 8) & 0xFFFFu) / 65535.f * (size.y - barH * 2.f);
            h = h * 1664525u + 1013904223u;
            const float r = 8.f + (float)((h >> 12) & 0xFFu) * 0.26f;
            h = h * 1664525u + 1013904223u;
            const int a = 5 + (int)((h >> 16) & 0x1Fu);
            dl->AddCircleFilled(ImVec2(x, y), r, IM_COL32(98, 70, 36, a), 18);
        }
    }
    if (look.weave > 0.f)
    {
        // linen : two sets of fine threads plus a coarser diagonal, which is
        // what makes a canvas or a tapestry read as cloth instead of a gradient
        const ImU32 thread = IM_COL32(0, 0, 0, (int)(15.f * look.weave));
        for (float x = p0.x; x < p1.x; x += 4.f)
            dl->AddLine(ImVec2(x, p0.y + barH), ImVec2(x, p1.y - barH), thread, 1.f);
        for (float y = p0.y + barH; y < p1.y - barH; y += 4.f)
            dl->AddLine(ImVec2(p0.x, y), ImVec2(p1.x, y), thread, 1.f);
        for (float d = -size.y; d < size.x; d += 9.f)
        {
            const float sx = p0.x + max(0.f, d);
            const float sy = p0.y + max(0.f, -d);
            const float len = min(size.x - max(0.f, d), size.y - max(0.f, -d));
            if (len > 0.f)
                dl->AddLine(ImVec2(sx, sy), ImVec2(sx + len, sy + len), thread, 1.f);
        }
    }
    if (look.frame > 0)
    {
        // an inked rule, then the gilt one, then - on the illuminated plates - a
        // second hairline and a block at each corner, the way a manuscript page
        // is ruled before anything is written on it
        const ImU32 ink = IM_COL32(24, 16, 10, 160);
        const ImU32 gilt = (look.accent & 0x00FFFFFFu) | (175u << 24);
        const float m = max(10.f, size.y * 0.022f) + barH;
        dl->AddRect(ImVec2(p0.x + m, p0.y + m), ImVec2(p1.x - m, p1.y - m), ink, 0.f, 0, 1.5f);
        const float g = m + 5.f;
        dl->AddRect(ImVec2(p0.x + g, p0.y + g), ImVec2(p1.x - g, p1.y - g), gilt, 0.f, 0, 2.f);
        if (look.frame >= 2)
        {
            const float g2 = g + 8.f;
            dl->AddRect(ImVec2(p0.x + g2, p0.y + g2), ImVec2(p1.x - g2, p1.y - g2),
                (look.accent & 0x00FFFFFFu) | (95u << 24), 0.f, 0, 1.f);
            const float cb = min(size.y * 0.05f, 46.f);
            for (int c = 0; c < 4; c++)
            {
                const float cx = (c & 1) ? p1.x - g - cb : p0.x + g;
                const float cy = (c & 2) ? p1.y - g - cb : p0.y + g;
                const ImVec2 c0(cx, cy);
                const ImVec2 c1(cx + cb, cy + cb);
                dl->AddRectFilled(c0, c1, (look.accent & 0x00FFFFFFu) | (34u << 24));
                dl->AddRect(c0, c1, gilt, 0.f, 0, 1.2f);
                const ImVec2 mid(cx + cb * 0.5f, cy + cb * 0.5f);
                const float rr = cb * 0.22f;
                dl->AddQuadFilled(ImVec2(mid.x, mid.y - rr), ImVec2(mid.x + rr, mid.y),
                    ImVec2(mid.x, mid.y + rr), ImVec2(mid.x - rr, mid.y), gilt);
            }
        }
    }

    //-------------------------
    // 5. scanlines : the shadow mask of a tube, plus the bright refresh band
    // crawling down it once per cycle
    if (look.scanline > 0.f)
    {
        const ImU32 line = IM_COL32(0, 0, 0, (int)(30.f * look.scanline));
        for (float y = p0.y + barH; y < p1.y - barH; y += 3.f)
            dl->AddRectFilled(ImVec2(p0.x, y), ImVec2(p1.x, y + 1.f), line);
        const float bh = size.y * 0.16f;
        const float by = p0.y + fmodf(t * 46.f, size.y + bh * 2.f) - bh;
        const ImU32 mid = IM_COL32(198, 255, 240, (int)(15.f * look.scanline));
        dl->AddRectFilledMultiColor(ImVec2(p0.x, by), ImVec2(p1.x, by + bh * 0.5f), clear, clear, mid, mid);
        dl->AddRectFilledMultiColor(ImVec2(p0.x, by + bh * 0.5f), ImVec2(p1.x, by + bh), mid, mid, clear, clear);
    }

    //-------------------------
    // 6. grain : specks reseeded every frame, half catching the light and half
    // sitting in the shadow, which is what stops it looking like falling snow
    if (look.grain > 0.f)
    {
        unsigned int seed = 0x9E3779B9u ^ (unsigned int)(t * 1000.f);
        const int count = (int)(size.x * size.y / 2600.f * look.grain);
        for (int i = 0; i < count; i++)
        {
            seed = seed * 1664525u + 1013904223u;
            const float x = p0.x + (float)((seed >> 9) & 0x7FFF) / 32767.f * size.x;
            seed = seed * 1664525u + 1013904223u;
            const float y = p0.y + (float)((seed >> 9) & 0x7FFF) / 32767.f * size.y;
            const bool bLit = (seed & 0x100u) != 0;
            dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 1.6f, y + 1.6f),
                bLit ? IM_COL32(255, 250, 236, 18) : IM_COL32(20, 16, 12, 22));
        }
    }

    //-------------------------
    // 7. dirt and scratches : the pattern holds for a twelfth of a second, the
    // way a projector shows the same frame several times in a row
    if (look.dust > 0.f)
    {
        unsigned int h = (unsigned int)(t * 12.f) * 2654435761u;
        const int n = 1 + (int)(look.dust * 6.f);
        for (int i = 0; i < n; i++)
        {
            h = h * 1664525u + 1013904223u;
            const float x = p0.x + (float)((h >> 8) & 0xFFFF) / 65535.f * size.x;
            h = h * 1664525u + 1013904223u;
            const float y = p0.y + (float)((h >> 8) & 0xFFFF) / 65535.f * size.y;
            if ((h & 0xFu) == 0)
            {
                // a hair scratch, near vertical and thin
                const float len = 24.f + (float)((h >> 12) & 0xFFu) * 0.6f;
                dl->AddLine(ImVec2(x, y), ImVec2(x + 0.8f, y + len),
                    IM_COL32(255, 250, 232, (int)(26.f * look.dust)), 1.f);
            }
            else
            {
                const float r = 0.7f + (float)((h >> 20) & 3u) * 0.4f;
                dl->AddCircleFilled(ImVec2(x, y), r, IM_COL32(26, 22, 16, (int)(60.f * look.dust)), 6);
            }
        }
    }

    //-------------------------
    // 8. flicker : the brightness of the lamp behind the gate, never quite
    // steady on an old projector
    if (look.flicker > 0.f)
    {
        const float n = 0.5f + 0.5f * (sinf(t * 13.1f) * 0.5f + sinf(t * 29.7f + 1.7f) * 0.3f
            + sinf(t * 7.3f + 0.4f) * 0.2f);
        dl->AddRectFilled(p0, p1, IM_COL32(255, 244, 214, (int)(look.flicker * 20.f * n)));
    }

    //-------------------------
    // 9. hud : framing brackets on the looks that behave like a camera, and the
    // full camcorder readout on the found footage one
    if (look.hud > 0)
    {
        const ImU32 ink = (look.accent & 0x00FFFFFFu) | (150u << 24);
        const float m = 18.f;
        const float len = min(46.f, size.y * 0.07f);
        const float top = p0.y + max(m, barH + m * 0.6f);
        const float bot = p1.y - max(m, barH + m * 0.6f);
        dl->AddLine(ImVec2(p0.x + m, top), ImVec2(p0.x + m + len, top), ink, 1.5f);
        dl->AddLine(ImVec2(p0.x + m, top), ImVec2(p0.x + m, top + len), ink, 1.5f);
        dl->AddLine(ImVec2(p1.x - m, top), ImVec2(p1.x - m - len, top), ink, 1.5f);
        dl->AddLine(ImVec2(p1.x - m, top), ImVec2(p1.x - m, top + len), ink, 1.5f);
        dl->AddLine(ImVec2(p0.x + m, bot), ImVec2(p0.x + m + len, bot), ink, 1.5f);
        dl->AddLine(ImVec2(p0.x + m, bot), ImVec2(p0.x + m, bot - len), ink, 1.5f);
        dl->AddLine(ImVec2(p1.x - m, bot), ImVec2(p1.x - m - len, bot), ink, 1.5f);
        dl->AddLine(ImVec2(p1.x - m, bot), ImVec2(p1.x - m, bot - len), ink, 1.5f);
    }
    if (look.hud == 2)
    {
        // camcorder readout : the blinking record dot above and the tape
        // counter below, which is what sells the found footage look
        const ImU32 green = (look.accent & 0x00FFFFFFu) | (215u << 24);
        ImFont* font = g_fontSmall ? g_fontSmall : ImGui::GetFont();
        if (font)
        {
            const float fs = 15.f;
            const float yTop = p0.y + max(30.f, barH + 24.f);
            const float yBot = p1.y - max(34.f, barH + 26.f);
            const int secs = (int)t;
            if ((secs & 1) == 0)
                dl->AddCircleFilled(ImVec2(p0.x + 34.f, yTop + 8.f), 5.f, IM_COL32(226, 58, 48, 230), 10);
            dl->AddText(font, fs, ImVec2(p0.x + 46.f, yTop), green, "REC");
            char tape[64];
            sprintf_s(tape, "%02d:%02d:%02d:%02d", (3600 + secs) / 3600 % 24, secs / 60 % 60, secs % 60,
                (int)((t - (float)secs) * 25.f));
            dl->AddText(font, fs, ImVec2(p0.x + 34.f, yBot), green, tape);
            dl->AddText(font, fs, ImVec2(p1.x - 92.f, yBot), green, "SP");
        }
        // tracking noise crawling along the bottom of the tape
        for (int k = 0; k < 12; k++)
        {
            const float nx = p0.x + fmodf(t * 60.f + (float)k * 137.f, size.x);
            dl->AddLine(ImVec2(nx, p1.y - barH - 6.f), ImVec2(nx + 18.f + (float)(k % 3) * 9.f, p1.y - barH - 6.f),
                IM_COL32(210, 255, 230, 40), 1.f);
        }
    }

    //-------------------------
    // 10. the flash that covers a cut between two looks
    if (cinemaFlash > 0.f)
        dl->AddRectFilled(p0, p1, IM_COL32(255, 250, 236, (int)(cinemaFlash * 44.f)));

    //-------------------------
    // control hint, fading out a few seconds after the mode or the look changed
    if (cinemaHintTimer > 0.f)
    {
        char hint[320];
        sprintf_s(hint, "← → 切换回合    滚轮 缩放    空格 复位    Y 产出总览 %s    F/1-9 滤镜 %d/%d：%s    [ ] 指针 %.2f    ESC 退出",
            bCinemaYieldBoard ? "开" : "关",
            iCinemaFilter % kCinemaLookCount + 1, kCinemaLookCount, look.name, cinemaCursorScale);
        const float fs = 17.f;
        const ImVec2 ts = g_fontBody ? g_fontBody->CalcTextSizeA(fs, FLT_MAX, 0.f, hint) : ImGui::CalcTextSize(hint);
        const float a = min(1.f, cinemaHintTimer);
        const ImVec2 tc(p0.x + (size.x - ts.x) * 0.5f, p1.y - 66.f - barH);
        const ImVec2 bg0(tc.x - 18.f, tc.y - 10.f);
        const ImVec2 bg1(tc.x + ts.x + 18.f, tc.y + ts.y + 10.f);
        dl->AddRectFilled(bg0, bg1, IM_COL32(12, 10, 8, (int)(175.f * a)), 8.f);
        dl->AddRect(bg0, bg1, (look.accent & 0x00FFFFFFu) | ((ImU32)(115.f * a) << 24), 8.f);
        if (g_fontBody)
            dl->AddText(g_fontBody, fs, tc, IM_COL32(244, 236, 214, (int)(240.f * a)), hint);
        else
            dl->AddText(tc, IM_COL32(244, 236, 214, (int)(240.f * a)), hint);
    }
}

// the yield board of the show : every major civilization gets a row across the
// top of the frame, one column per yield, and the column leaders of the turn are
// picked out so the audience can read who is ahead without opening a panel
void Viewer::DrawCinemaYieldBoard()
{
    CivVIState& State = loader.States[iCurrentState];
    if (!State.pGame)
        return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();

    // the same yield ids the rest of the viewer reads out of the player map :
    // science, culture, food, production, gold and faith
    static const unsigned int kYieldId[6] = { 0x3a81f8abu, 0xeb3f55e8u, 0x24f057ecu,
        0xbb19ce0au, 0xb761634au, 0x7f0f8e76u };
    static const char* kYieldLabel[6] = { "科技", "文化", "粮食", "生产力", "回合金", "信仰" };
    static const ImU32 kYieldTint[6] = { IM_COL32(110, 160, 255, 255), IM_COL32(214, 140, 255, 255),
        IM_COL32(128, 205, 110, 255), IM_COL32(240, 150, 75, 255), IM_COL32(240, 208, 90, 255),
        IM_COL32(235, 225, 255, 255) };

    // one row per major civilization, kept in the order the game lists them so a
    // row does not jump when the lead of a column changes hands
    struct YieldRow { int iPlayer; float value[6]; };
    std::vector<YieldRow> rows;
    for (int i = 0; i < (int)State.players.size(); i++)
    {
        const Player& p = State.players[i];
        if (p.iPlayer < 0 || p.iPlayer >= 64)
            continue;
        const PlayerInfo& info = State.pGame->playersInfo[p.iPlayer];
        // full civilizations only, and only the ones still holding a city : a
        // wiped out civ would just add a row of zeroes to the board
        if (info.typeCiv != FULL_CIV || p.cities.empty())
            continue;
        YieldRow r;
        r.iPlayer = p.iPlayer;
        for (int k = 0; k < 6; k++)
        {
            std::map<unsigned int, float>::const_iterator it = p.yields.find(kYieldId[k]);
            r.value[k] = it != p.yields.end() ? it->second : 0.f;
        }
        r.value[4] -= p.maintenance;   // gold on the bar is net of unit upkeep
        rows.push_back(r);
    }
    if (rows.empty())
        return;

    // teams : the roster is split into a left and a right half, and every team
    // gets its own frame in a single colour, so two members of one alliance read
    // as one block instead of two unrelated columns
    struct TeamGroup { int key; int iTeam; std::vector<int> members; };
    std::vector<TeamGroup> groups;
    for (int i = 0; i < (int)rows.size(); i++)
    {
        const unsigned int team = State.pGame->playersInfo[rows[i].iPlayer].team;
        // a team is 0 based in the save, -1 marks a slot that was never put on one
        const bool bTeam = team != 0xFFFFFFFFu;
        // a slot without a team stands on its own, keyed past every real team
        const int key = bTeam ? (int)team : 1000 + i;
        int g = 0;
        while (g < (int)groups.size() && groups[g].key != key)
            g++;
        if (g == (int)groups.size())
        {
            TeamGroup ng;
            ng.key = key;
            ng.iTeam = bTeam ? (int)team : -1;
            groups.push_back(ng);
        }
        groups[g].members.push_back(i);
    }
    std::sort(groups.begin(), groups.end(), [](const TeamGroup& l, const TeamGroup& r)
    {
        return l.key < r.key;
    });

    // split : the lower team numbers take the left half, the rest the right one.
    // At least one group stays on each side, and the left half stops growing once
    // it is at least as wide as the right one.
    const int nCols = (int)rows.size();
    int leftCols = 0;
    int leftGroups = 0;
    for (int g = 0; g < (int)groups.size(); g++)
    {
        if (g > 0 && g + 1 == (int)groups.size())
            break;
        if (leftCols >= (nCols + 1) / 2)
            break;
        leftCols += (int)groups[g].members.size();
        leftGroups++;
    }

    // first column of every group, and the group each column belongs to
    std::vector<int> gFirst(groups.size(), 0);
    std::vector<int> colGroup(rows.size(), 0);
    std::vector<char> bGroupStart(rows.size(), 0);
    {
        int cur = 0;
        for (int g = 0; g < (int)groups.size(); g++)
        {
            if (g == leftGroups)
                cur = leftCols;
            gFirst[g] = cur;
            bGroupStart[cur] = 1;
            for (int k = 0; k < (int)groups[g].members.size(); k++)
                colGroup[cur + k] = g;
            cur += (int)groups[g].members.size();
        }
    }

    // the columns are reordered so the whole left block comes first : a team
    // never jumps sides when the lead of a column changes hands
    {
        std::vector<YieldRow> ordered;
        ordered.reserve(rows.size());
        for (int g = 0; g < (int)groups.size(); g++)
            for (int k = 0; k < (int)groups[g].members.size(); k++)
                ordered.push_back(rows[groups[g].members[k]]);
        rows.swap(ordered);
    }

    // column leaders : ties are all lit, and a column of zeroes lights nobody
    float best[6];
    for (int k = 0; k < 6; k++)
    {
        best[k] = rows[0].value[k];
        for (int i = 1; i < (int)rows.size(); i++)
            best[k] = max(best[k], rows[i].value[k]);
    }

    ImFont* font = g_fontBody;
    auto textW = [&](float fs, const char* s)
    {
        return font ? font->CalcTextSizeA(fs, FLT_MAX, 0.f, s).x : ImGui::CalcTextSize(s).x;
    };
    auto drawText = [&](float fs, const ImVec2& pos, ImU32 col, const char* s)
    {
        if (font)
            dl->AddText(font, fs, pos, col, s);
        else
            dl->AddText(pos, col, s);
    };

    // one colour per team, keyed off the team number so the same alliance keeps
    // its colour from turn to turn even when the roster changes
    static const ImU32 kTeamColor[8] = { IM_COL32(226, 72, 60, 255), IM_COL32(74, 138, 235, 255),
        IM_COL32(240, 182, 78, 255), IM_COL32(96, 196, 112, 255), IM_COL32(172, 124, 236, 255),
        IM_COL32(76, 200, 200, 255), IM_COL32(236, 116, 178, 255), IM_COL32(158, 168, 186, 255) };
    auto teamColor = [&](int g)
    {
        return kTeamColor[groups[g].key % 8];
    };
    // colours are lifted towards white so labels and names read on the dark plate
    // without losing their hue
    auto lift = [](ImU32 c, float k)
    {
        const int r = (int)((c & 0xFFu) * (1.f - k) + 255.f * k);
        const int gr = (int)(((c >> 8) & 0xFFu) * (1.f - k) + 255.f * k);
        const int b = (int)(((c >> 16) & 0xFFu) * (1.f - k) + 255.f * k);
        return IM_COL32(min(r, 255), min(gr, 255), min(b, 255), 255);
    };
    auto teamTint = [&](int g)
    {
        return lift(teamColor(g), 0.55f);
    };

    // the card is only as wide as the roster needs and sits centered against the
    // top edge : the portraits run along the x axis, the yields down the y axis
    const float marginX = 18.f;
    const float labelW = 104.f;
    // frames and the split need their own gutters, so the sides read as two
    // halves instead of a flat list of columns
    const float teamGap = 12.f;
    const float splitGap = 26.f;
    const bool bSplit = leftGroups < (int)groups.size();
    float gapsW = 0.f;
    for (int g = 1; g < (int)groups.size(); g++)
        gapsW += (bSplit && g == leftGroups) ? splitGap : teamGap;

    const float maxW = size.x - 24.f;
    float colW = 92.f;
    float panelW = marginX * 2.f + labelW + gapsW + colW * rows.size();
    if (panelW > maxW)
    {
        colW = max(46.f, (maxW - marginX * 2.f - labelW - gapsW) / (float)rows.size());
        panelW = marginX * 2.f + labelW + gapsW + colW * rows.size();
    }
    panelW = min(panelW, maxW);

    // column offset : the columns of a team sit flush, the teams are pulled
    // apart by their gutter, and the two halves by the wider split gap
    std::vector<float> colOff(rows.size(), 0.f);
    {
        float x = 0.f;
        for (int g = 0; g < (int)groups.size(); g++)
        {
            if (g == leftGroups)
                x += splitGap;
            else if (g > 0)
                x += teamGap;
            for (int k = 0; k < (int)groups[g].members.size(); k++)
            {
                colOff[gFirst[g] + k] = x;
                x += colW;
            }
        }
    }

    const float titleH = 30.f;
    const float tagH = groups.size() > 1 ? 17.f : 0.f;
    const float portrait = min(38.f, max(22.f, colW - 34.f));
    const float headH = portrait + 28.f;
    const float rowH = 30.f;
    const float padBottom = 10.f;
    const float panelH = titleH + tagH + headH + rowH * 6.f + padBottom;
    const float x0 = p0.x + (size.x - panelW) * 0.5f;
    const float y0 = p0.y;
    const ImVec2 a0(x0, y0);
    const ImVec2 a1(x0 + panelW, y0 + panelH);
    const float labelX = x0 + marginX;

    // floating card : soft drop shadow, dark plate and a gilt hairline
    dl->AddRectFilled(ImVec2(a0.x + 2.f, a0.y + 4.f), ImVec2(a1.x + 2.f, a1.y + 5.f),
        IM_COL32(0, 0, 0, 85), 12.f);
    dl->AddRectFilled(a0, a1, IM_COL32(10, 12, 16, 216), 12.f);
    dl->AddRect(a0, a1, IM_COL32(255, 228, 170, 80), 12.f, 0, 1.f);

    // title, centered on the card
    {
        float fs = 16.f;
        char title[96];
        sprintf_s(title, "全玩家产出 · 第 %d 回合", State.turn);
        float tw = textW(fs, title);
        if (tw > panelW - 20.f)
        {
            fs = max(11.f, fs * (panelW - 20.f) / tw);
            tw = textW(fs, title);
        }
        drawText(fs, ImVec2(x0 + (panelW - tw) * 0.5f, y0 + 7.f), IM_COL32(255, 240, 208, 245), title);
        dl->AddLine(ImVec2(a0.x + marginX, y0 + titleH - 3.f),
            ImVec2(a1.x - marginX, y0 + titleH - 3.f), IM_COL32(255, 240, 210, 36), 1.f);
    }

    // team frames : one rounded box per team in the team colour, so the members
    // of an alliance share a frame and the two halves read as opposing sides
    const float tableBottom = a1.y - padBottom;
    const float frameTop = y0 + titleH + tagH - 2.f;
    const float frameBot = tableBottom + 2.f;
    for (int g = 0; g < (int)groups.size(); g++)
    {
        const int first = gFirst[g];
        const int last = first + (int)groups[g].members.size() - 1;
        const float fx0 = labelX + labelW + colOff[first] - 5.f;
        const float fx1 = labelX + labelW + colOff[last] + colW + 5.f;
        const ImU32 tc = teamColor(g);
        dl->AddRectFilled(ImVec2(fx0, frameTop), ImVec2(fx1, frameBot),
            (tc & 0x00FFFFFFu) | (20u << 24), 9.f);
        dl->AddRect(ImVec2(fx0, frameTop), ImVec2(fx1, frameBot),
            (tc & 0x00FFFFFFu) | (185u << 24), 9.f, 0, 1.5f);

        // the tag sits in the strip above the frame, so the palette can be read
        // as "team 1 / team 2" without opening a panel
        if (tagH > 0.f)
        {
            char tag[32];
            if (groups[g].iTeam >= 0)
                sprintf_s(tag, "队伍 %d", groups[g].iTeam);
            else
                sprintf_s(tag, "独立");
            float fs = 12.f;
            float tw = textW(fs, tag);
            if (tw > fx1 - fx0 - 4.f)
            {
                fs = max(9.f, fs * (fx1 - fx0 - 4.f) / tw);
                tw = textW(fs, tag);
            }
            drawText(fs, ImVec2((fx0 + fx1 - tw) * 0.5f, y0 + titleH + 1.f), teamTint(g), tag);
        }
    }

    // the cut between the two halves of the roster
    if (bSplit)
    {
        const float xDiv = labelX + labelW + colOff[leftCols] - splitGap * 0.5f;
        dl->AddLine(ImVec2(xDiv, frameTop), ImVec2(xDiv, frameBot),
            IM_COL32(255, 240, 210, 46), 1.f);
    }

    // header : one leader portrait per player, ringed with its civ colour
    const float headY = y0 + titleH + tagH;
    char name[128];
    for (int i = 0; i < (int)rows.size(); i++)
    {
        const YieldRow& r = rows[i];
        const PlayerInfo& info = State.pGame->playersInfo[r.iPlayer];
        const float cx = labelX + labelW + colOff[i] + colW * 0.5f;
        const float pr = portrait * 0.5f;
        const float pcy = headY + 3.f + pr;

        ImVec4 ringColor = info.primaryColor;
        ringColor.w = 1.f;
        const ImU32 ring = ImGui::GetColorU32(ringColor);
        dl->AddCircleFilled(ImVec2(cx + 1.f, pcy + 1.5f), pr + 2.f, IM_COL32(0, 0, 0, 90), 28);
        dl->AddCircleFilled(ImVec2(cx, pcy), pr + 1.5f, ring, 28);
        dl->AddCircleFilled(ImVec2(cx, pcy), pr, IM_COL32(234, 229, 217, 255), 28);
        std::map<unsigned int, Asset>::iterator li = loader.assets.assets.find(info.leader);
        if (li != loader.assets.assets.end() && li->second.loaded && li->second.TextureID)
            dl->AddImageRounded((ImTextureID)(uintptr_t)li->second.TextureID,
                ImVec2(cx - pr, pcy - pr), ImVec2(cx + pr, pcy + pr),
                ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), IM_COL32(255, 255, 255, 255), pr);

        // the board names players by their nickname : the frame colour already
        // tells the audience which team a column belongs to
        if (info.pseudo[0])
            sprintf_s(name, "%s", info.pseudo);
        else
            CivDisplayName(info, name, sizeof(name));
        float nfs = 12.5f;
        float nw = textW(nfs, name);
        if (nw > colW - 6.f)
        {
            nfs = max(9.5f, nfs * (colW - 6.f) / nw);
            nw = textW(nfs, name);
        }
        drawText(nfs, ImVec2(cx - nw * 0.5f, pcy + pr + 2.f), teamTint(colGroup[i]), name);

        // column rules : one between the labels and the roster, one inside a
        // team (a team boundary is already the frame itself)
        if (i == 0)
            dl->AddLine(ImVec2(labelX + labelW, headY + 4.f), ImVec2(labelX + labelW, tableBottom),
                IM_COL32(255, 255, 255, 12), 1.f);
        else if (!bGroupStart[i])
            dl->AddLine(ImVec2(labelX + labelW + colOff[i], headY + 4.f),
                ImVec2(labelX + labelW + colOff[i], tableBottom), IM_COL32(255, 255, 255, 12), 1.f);
    }

    // yield rows : icon and label on the left, one value per player
    const float tableTop = headY + headH;
    dl->AddLine(ImVec2(a0.x + marginX, tableTop - 3.f), ImVec2(a1.x - marginX, tableTop - 3.f),
        IM_COL32(255, 240, 210, 40), 1.f);
    for (int k = 0; k < 6; k++)
    {
        const float y = tableTop + rowH * k;
        const ImU32 rowTint = kYieldTint[k];
        // the row band carries the yield colour, so science reads blue, culture
        // purple and food green before a single number is read
        dl->AddRectFilled(ImVec2(a0.x + 8.f, y), ImVec2(a1.x - 8.f, y + rowH),
            (rowTint & 0x00FFFFFFu) | ((ImU32)((k & 1) ? 30u : 16u) << 24), 6.f);

        const float icon = 16.f;
        const float iy = y + (rowH - icon) * 0.5f;
        std::map<unsigned int, Asset>::iterator ai = loader.assets.assets.find(kYieldId[k]);
        if (ai != loader.assets.assets.end() && ai->second.loaded && ai->second.TextureID)
            dl->AddImage((ImTextureID)(uintptr_t)ai->second.TextureID, ImVec2(labelX, iy),
                ImVec2(labelX + icon, iy + icon), ImVec2(0, 0), ImVec2(1, 1),
                (rowTint & 0x00FFFFFFu) | (238u << 24));
        else
            dl->AddCircleFilled(ImVec2(labelX + icon * 0.5f, iy + icon * 0.5f), 5.f, rowTint);
        drawText(14.5f, ImVec2(labelX + icon + 7.f, y + (rowH - 14.5f) * 0.5f - 1.f),
            lift(rowTint, 0.45f), kYieldLabel[k]);

        for (int i = 0; i < (int)rows.size(); i++)
        {
            const YieldRow& r = rows[i];
            const float cx = labelX + labelW + colOff[i];
            char value[32];
            sprintf_s(value, "%.1f", r.value[k]);
            const float fs = 15.f;
            const float tw = textW(fs, value);
            const ImVec2 tp(cx + (colW - tw) * 0.5f, y + (rowH - fs) * 0.5f - 1.f);

            const bool bLeader = best[k] != 0.f && r.value[k] >= best[k] - 0.05f;
            if (bLeader)
            {
                const ImVec2 h0(cx + 3.f, y + 4.f);
                const ImVec2 h1(cx + colW - 3.f, y + rowH - 4.f);
                dl->AddRectFilled(h0, h1, IM_COL32(255, 206, 110, 36), 6.f);
                dl->AddRect(h0, h1, IM_COL32(255, 220, 145, 115), 6.f, 0, 1.f);
            }
            drawText(fs, tp, bLeader ? IM_COL32(255, 242, 196, 255) : IM_COL32(224, 220, 210, 235), value);
        }

        dl->AddLine(ImVec2(a0.x + marginX, y + rowH - 1.f), ImVec2(a1.x - marginX, y + rowH - 1.f),
            IM_COL32(255, 255, 255, 12), 1.f);
    }
}

// cinema mode replaces the os pointer with the roman arrow : the texture is
// already cropped to the pointer, its tip is one pixel in from the left top
// corner, which is where the click has to land
void Viewer::DrawCinemaCursor()
{
    ImGuiIO& io = ImGui::GetIO();
    if (!ImGui::IsMousePosValid(&io.MousePos))
        return;
    std::map<unsigned int, Asset>::iterator it = loader.assets.assets.find(loader.assets.cursorIcon);
    if (it == loader.assets.assets.end() || !it->second.loaded || !it->second.TextureID)
        return;
    // the os pointer goes away for as long as the show runs, imgui brings its
    // arrow back by itself once cinema mode is left
    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    // the size is a live knob : [ and ] in the show, a slider in the option menu
    const float s = max(0.5f, min(2.5f, cinemaCursorScale));
    const float w = it->second.x * s;
    const float h = it->second.y * s;
    const ImVec2& m = io.MousePos;
    ImGui::GetForegroundDrawList()->AddImage((ImTextureID)(uintptr_t)it->second.TextureID,
        ImVec2(m.x - s, m.y), ImVec2(m.x - s + w, m.y + h),
        ImVec2(0.f, 0.f), ImVec2(1.f, 1.f));
}

VISIBILITY Viewer::IsVisible(int iTile)
{
    CivVIState& State = loader.States[iCurrentState];
    if (bDualVision)
    {
        // the dual view owns the fog : a tile is fully visible as soon as one
        // of the two teams sees it, and only explored while one of them has
        // been there before
        if (TeamSees(iDualTeamA, iTile) || TeamSees(iDualTeamB, iTile))
            return V_TOTAL;
        if (TeamExplored(iDualTeamA, iTile) || TeamExplored(iDualTeamB, iTile))
            return V_PARTIAL;
        return V_NONE;
    }
    if (iVisibilityFromPlayer == -1)
        return V_TOTAL;
    int iVisibilityFromTeam = iVisibilityFromPlayer ? State.pGame->playersInfo[iVisibilityFromPlayer].team : 0;
    if (State.players[iVisibilityFromPlayer].inSightCount[iTile])
        return V_TOTAL;
    if (State.teams[iVisibilityFromTeam].inSightCount[iTile])
        return V_TOTAL;
    if (State.players[iVisibilityFromPlayer].visible[iTile])
        return V_PARTIAL;
    if (State.teams[iVisibilityFromTeam].visible[iTile])
        return V_PARTIAL;
    return V_NONE;
}

int getNeighbour(int iNeighbour, int iTile, const CivVIState& State)
{

    int x = iTile % State.width;
    int y = iTile / State.width;

    int newX = x;
    int newY = y;

    if (iNeighbour == 0)
        newX--;
    if (iNeighbour == 1)
    {
        newY++;
        newX--;
    }
    if (iNeighbour == 2)
        newY++;
    if (iNeighbour == 3)
        newX++;
    if (iNeighbour == 4)
        newY--;
    if (iNeighbour == 5)
    {
        newY--;
        newX--;
    }

    if (newY != y && y % 2 != 0)
        newX++;

    if (newY < 0 || newY >= State.tiles.size() / State.width)
        return -1;

    if (newX < 0)
        newX += State.width;
    if (newX >= State.width)
        newX -= State.width;

    return newX + newY * State.width;

}


//-------------------------
// 2.5D relief helpers (fake 3D map like in game)
static float GetTileElevation(const Tile& t)
{
	static const unsigned int hills[5] = {
		~Crc32("TERRAIN_GRASS_HILLS"), ~Crc32("TERRAIN_PLAINS_HILLS"), ~Crc32("TERRAIN_DESERT_HILLS"),
		~Crc32("TERRAIN_TUNDRA_HILLS"), ~Crc32("TERRAIN_SNOW_HILLS") };
	static const unsigned int mountains[5] = {
		~Crc32("TERRAIN_GRASS_MOUNTAIN"), ~Crc32("TERRAIN_PLAINS_MOUNTAIN"), ~Crc32("TERRAIN_DESERT_MOUNTAIN"),
		~Crc32("TERRAIN_TUNDRA_MOUNTAIN"), ~Crc32("TERRAIN_SNOW_MOUNTAIN") };
	for (int i = 0; i < 5; i++)
	{
		if (t.terrain == mountains[i])
			return 130.f;
		if (t.terrain == hills[i])
			return 55.f;
	}
	return 0.f;
}

static bool IsWaterTerrain(const Tile& t)
{
	static const unsigned int water[3] = { ~Crc32("TERRAIN_COAST"), ~Crc32("TERRAIN_OCEAN"), ~Crc32("TERRAIN_LAKE") };
	return t.terrain == water[0] || t.terrain == water[1] || t.terrain == water[2];
}

//-------------------------
// a feature can ship a sprite specialised for the terrain it grows on, e.g.
// forest on grass hills instead of the flat forest. The variant is the feature
// name with the terrain name appended (FOREST + GRASS_HILLS) and is registered
// by Assets::InitTerrainVariants(), it only exists when the png is present.
// returns 0 when the feature has no art of its own for this terrain
static unsigned int GetTerrainFeatureAsset(const Tile& t, Assets& assets)
{
	static std::map<std::pair<unsigned int, unsigned int>, unsigned int> cache;

	if (t.feature == 0xFFFFFFFF || t.terrain == 0xFFFFFFFF)
		return 0;

	std::pair<unsigned int, unsigned int> key(t.feature, t.terrain);
	std::map<std::pair<unsigned int, unsigned int>, unsigned int>::iterator c = cache.find(key);
	if (c != cache.end())
		return c->second;

	unsigned int result = 0;
	std::map<unsigned int, Asset>::iterator feat = assets.assets.find(t.feature);
	std::map<unsigned int, Asset>::iterator terr = assets.assets.find(t.terrain);
	if (feat != assets.assets.end() && terr != assets.assets.end())
	{
		char variant[512];
		sprintf(variant, "%s_%s", feat->second.imageName, terr->second.imageName);
		unsigned int crc = Assets::GetCrc(feat->second.folderName, variant);
		std::map<unsigned int, Asset>::iterator it = assets.assets.find(crc);
		if (it != assets.assets.end() && it->second.loaded)
			result = crc;
	}
	cache[key] = result;
	return result;
}

// vertical extrusion below a raised hex tile. instead of flat colors, the
// terrain texture itself is stretched along the wall (the tile material
// "flows down" the slope), shaded in three vertical bands with a lit rim on
// the top edge and a soft contact shadow where the wall meets the ground
void Viewer::DrawTileWalls(const Tile& t, float elevation, float posX, float posY, float shade, bool bFog)
{
	if (elevation <= 0.f)
		return;
	ImDrawList* draw_list = ImGui::GetWindowDrawList();
	float wallH = elevation * zoom * reliefStrength * m_hScale;

	// hex bottom "V" edge (texture pixel space 186x215), compressed by the
	// tilt : A = left bottom vertex, B = bottom middle, C = right bottom vertex
	const float vA = 161.f / 215.f; // V coord of A / C in the texture
	ImVec2 A = ImVec2(posX,                 posY + 161.f * zoom * m_yScale);
	ImVec2 B = ImVec2(posX + 93.f * zoom,   posY + 215.f * zoom * m_yScale);
	ImVec2 C = ImVec2(posX + 186.f * zoom,  posY + 161.f * zoom * m_yScale);

	// three vertical bands : bright top, mid, dark bottom
	float h1 = wallH * 0.40f;
	float h2 = wallH * 0.80f;
	ImVec2 A1(A.x, A.y + h1), B1(B.x, B.y + h1), C1(C.x, C.y + h1);
	ImVec2 A2(A.x, A.y + h2), B2(B.x, B.y + h2), C2(C.x, C.y + h2);
	ImVec2 A3(A.x, A.y + wallH), B3(B.x, B.y + wallH), C3(C.x, C.y + wallH);

	if (bFog)
	{
		// unexplored tile : plain grey brown prism bands, no texture, no
		// lighting details - the whole silhouette reads as a solid fog block
		ImU32 fTop = ImGui::GetColorU32(ImVec4(0.44f * shade, 0.40f * shade, 0.34f * shade, 1.f));
		ImU32 fMid = ImGui::GetColorU32(ImVec4(0.38f * shade, 0.34f * shade, 0.29f * shade, 1.f));
		ImU32 fBot = ImGui::GetColorU32(ImVec4(0.32f * shade, 0.29f * shade, 0.24f * shade, 1.f));
		draw_list->AddQuadFilled(A, B, B1, A1, fTop);
		draw_list->AddQuadFilled(B, C, C1, B1, fTop);
		draw_list->AddQuadFilled(A1, B1, B2, A2, fMid);
		draw_list->AddQuadFilled(B1, C1, C2, B2, fMid);
		draw_list->AddQuadFilled(A2, B2, B3, A3, fBot);
		draw_list->AddQuadFilled(B2, C2, C3, B3, fBot);
		return;
	}

	// sun comes from the upper left : both walls stay in warm earth tones,
	// the sunlit left wall is golden while the right wall only deepens into
	// a warm shadow brown - the value range is kept narrow so the relief
	// reads soft and painterly instead of high contrast
	ImU32 colTopL = ImGui::GetColorU32(ImVec4(1.00f * shade, 0.97f * shade, 0.90f * shade, 1.f));
	ImU32 colMidL = ImGui::GetColorU32(ImVec4(0.88f * shade, 0.83f * shade, 0.72f * shade, 1.f));
	ImU32 colBotL = ImGui::GetColorU32(ImVec4(0.72f * shade, 0.66f * shade, 0.55f * shade, 1.f));
	ImU32 colTopR = ImGui::GetColorU32(ImVec4(0.86f * shade, 0.80f * shade, 0.71f * shade, 1.f));
	ImU32 colMidR = ImGui::GetColorU32(ImVec4(0.72f * shade, 0.65f * shade, 0.56f * shade, 1.f));
	ImU32 colBotR = ImGui::GetColorU32(ImVec4(0.58f * shade, 0.52f * shade, 0.44f * shade, 1.f));

	std::map<unsigned int, Asset>::iterator iter = loader.assets.assets.find(t.terrain);
	ImTextureID tex = nullptr;
	if (iter != loader.assets.assets.end() && iter->second.loaded)
		tex = (ImTextureID)(uintptr_t)iter->second.TextureID;

	if (tex)
	{
		// sample the bottom V strip of the terrain texture and stretch it
		// vertically down each band -> the wall color matches the tile
		const ImVec2 uvA(0.f, vA), uvB(0.5f, 1.f), uvC(1.f, vA);
		draw_list->AddImageQuad(tex, A, B, B1, A1, uvA, uvB, uvB, uvA, colTopL);
		draw_list->AddImageQuad(tex, B, C, C1, B1, uvB, uvC, uvC, uvB, colTopR);
		draw_list->AddImageQuad(tex, A1, B1, B2, A2, uvA, uvB, uvB, uvA, colMidL);
		draw_list->AddImageQuad(tex, B1, C1, C2, B2, uvB, uvC, uvC, uvB, colMidR);
		draw_list->AddImageQuad(tex, A2, B2, B3, A3, uvA, uvB, uvB, uvA, colBotL);
		draw_list->AddImageQuad(tex, B2, C2, C3, B3, uvB, uvC, uvC, uvB, colBotR);
	}
	else
	{
		ImVec2 quad[4];
		quad[0] = A;  quad[1] = B;  quad[2] = B1; quad[3] = A1; draw_list->AddConvexPolyFilled(quad, 4, colTopL);
		quad[0] = B;  quad[1] = C;  quad[2] = C1; quad[3] = B1; draw_list->AddConvexPolyFilled(quad, 4, colTopR);
		quad[0] = A1; quad[1] = B1; quad[2] = B2; quad[3] = A2; draw_list->AddConvexPolyFilled(quad, 4, colMidL);
		quad[0] = B1; quad[1] = C1; quad[2] = C2; quad[3] = B2; draw_list->AddConvexPolyFilled(quad, 4, colMidR);
		quad[0] = A2; quad[1] = B2; quad[2] = B3; quad[3] = A3; draw_list->AddConvexPolyFilled(quad, 4, colBotL);
		quad[0] = B2; quad[1] = C2; quad[2] = C3; quad[3] = B3; draw_list->AddConvexPolyFilled(quad, 4, colBotR);
	}

	// lit rim on the top edge (the crest catches a warm glint)
	ImVec2 crest[3] = { A, B, C };
	draw_list->AddPolyline(crest, 3, ImGui::GetColorU32(ImVec4(1.f, 0.95f, 0.80f, 0.15f * shade)), 0, 2.f * zoom);

	// soft contact shadow fading into the ground below the wall
	float sh = 9.f * zoom;
	ImU32 shadowCol = ImGui::GetColorU32(ImVec4(0.07f, 0.05f, 0.03f, 0.22f * shade));
	ImVec2 SA(A3.x, A3.y + sh), SB(B3.x, B3.y + sh), SC(C3.x, C3.y + sh);
	draw_list->AddQuadFilled(A3, B3, SB, SA, shadowCol);
	draw_list->AddQuadFilled(B3, C3, SC, SB, shadowCol);
}

// draws a texture as a quad compressed vertically by the tilt factor :
// the ground appears shorter than wide, as seen from an angled camera
bool Viewer::DrawImageTilted(unsigned int type, float posX, float posY, float zoom, ImVec4 defaultColor, ImVec4 tintColor, bool bGrey)
{
	std::map<unsigned int, Asset>::iterator iter = loader.assets.assets.find(type);
	if (bGrey && iter != loader.assets.assets.end())
	{
		char folder[512];
		sprintf(folder, "%s//GREY", iter->second.folderName);
		type = Assets::GetCrc(folder, iter->second.imageName);
		iter = loader.assets.assets.find(type);
	}
	ImDrawList* draw_list = ImGui::GetWindowDrawList();
	if (iter != loader.assets.assets.end() && iter->second.loaded)
	{
		const Asset& a = iter->second;
		float w = a.x * zoom;
		float h = a.y * zoom * m_yScale;
		draw_list->AddImageQuad((ImTextureID)(uintptr_t)a.TextureID,
			ImVec2(posX, posY), ImVec2(posX + w, posY),
			ImVec2(posX + w, posY + h), ImVec2(posX, posY + h),
			ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1),
			ImGui::GetColorU32(tintColor));
		// register an item so tile hover / click selection keeps working
		ImGui::SetCursorPos(ImVec2(posX, posY));
		ImGui::Dummy(ImVec2(w, h));
		return true;
	}
	draw_list->AddQuadFilled(ImVec2(posX, posY), ImVec2(posX + 186.f * zoom, posY),
		ImVec2(posX + 186.f * zoom, posY + 215.f * zoom * m_yScale), ImVec2(posX, posY + 215.f * zoom * m_yScale),
		ImGui::GetColorU32(defaultColor));
	return false;
}

//-------------------------
// districts as built blocks : the save records which district stands on a tile
// but never which buildings it holds, so every district type is given the small
// set of building art that district carries in the game. The block sits on a
// paved plot with contact shadows; the badge art underneath stays as fallback
// and as the far zoom LOD, the same swap the game itself makes
static const Asset* FindBuildingArt(const char* name)
{
	unsigned int crc = Assets::GetCrc("BUILDING", name);
	std::map<unsigned int, Asset>::iterator it = loader.assets.assets.find(crc);
	if (it == loader.assets.assets.end() || !it->second.loaded)
		return NULL;
	return &it->second;
}

static const Asset* FindBuildingArtById(unsigned int crc)
{
	std::map<unsigned int, Asset>::iterator it = loader.assets.assets.find(crc);
	if (it == loader.assets.assets.end() || !it->second.loaded || !it->second.bImage)
		return NULL;
	return &it->second;
}

//-------------------------
// the save never says which buildings stand on a district tile, but it does
// list every building a city owns, and the game database knows which district
// each of those buildings needs. Matching the two lets a district draw exactly
// the buildings it holds (so a campus shows library, university and research
// lab as they get built instead of one fixed sample), and lets the city center
// show its palace, monument, granary and so on. DistrictReplaces folds a unique
// district onto the base district it replaces, so a Suguba still picks up the
// Commercial Hub buildings. Both tables are read once, lazily, when the first
// district is drawn : the database is open by then.
struct BuildingDistrictInfo
{
	unsigned int district;
	int cost;
};

static int storeBuildingDistrict(void* data, int argc, char** argv, char** colNames)
{
	std::map<unsigned int, BuildingDistrictInfo>& table = *(std::map<unsigned int, BuildingDistrictInfo>*)data;
	unsigned int type = 0, district = 0;
	int cost = 0, wonder = 0;
	for (int i = 0; i < argc; i++)
	{
		if (!argv[i])
			continue;
		if (!strcmp(colNames[i], "BuildingType"))
			type = ~Crc32(argv[i]);
		else if (!strcmp(colNames[i], "PrereqDistrict"))
			district = ~Crc32(argv[i]);
		else if (!strcmp(colNames[i], "Cost"))
			cost = atoi(argv[i]);
		else if (!strcmp(colNames[i], "IsWonder"))
			wonder = atoi(argv[i]);
	}
	// wonders stand on their own tile, they are never part of a district block
	if (!type || !district || wonder)
		return 0;
	BuildingDistrictInfo& info = table[type];
	info.district = district;
	info.cost = cost;
	return 0;
}

static std::map<unsigned int, BuildingDistrictInfo>& BuildingDistrictTable()
{
	static std::map<unsigned int, BuildingDistrictInfo> table;
	static bool bLoaded = false;
	static int attempt = 0;
	// a database without the table would throw on every query, so the read is
	// retried a few frames and then given up on (the family art takes over)
	if (!bLoaded && attempt < 4)
	{
		attempt++;
		loader.assets.database.GetTable("Buildings", storeBuildingDistrict, &table);
		bLoaded = !table.empty();
	}
	return table;
}

static int storeDistrictReplaces(void* data, int argc, char** argv, char** colNames)
{
	std::map<unsigned int, unsigned int>& table = *(std::map<unsigned int, unsigned int>*)data;
	unsigned int unique = 0, base = 0;
	for (int i = 0; i < argc; i++)
	{
		if (!argv[i])
			continue;
		if (!strcmp(colNames[i], "CivUniqueDistrictType"))
			unique = ~Crc32(argv[i]);
		else if (!strcmp(colNames[i], "ReplacesDistrictType"))
			base = ~Crc32(argv[i]);
	}
	if (unique && base)
		table[unique] = base;
	return 0;
}

// a unique district is drawn with the buildings of the district it replaces
static unsigned int BaseDistrictType(unsigned int type)
{
	static std::map<unsigned int, unsigned int> replaces;
	static bool bLoaded = false;
	static int attempt = 0;
	if (!bLoaded && attempt < 4)
	{
		attempt++;
		loader.assets.database.GetTable("DistrictReplaces", storeDistrictReplaces, &replaces);
		bLoaded = !replaces.empty();
	}
	for (int guard = 0; guard < 4; guard++)
	{
		std::map<unsigned int, unsigned int>::iterator it = replaces.find(type);
		if (it == replaces.end())
			break;
		type = it->second;
	}
	return type;
}

// one building per district, the most advanced one : the save lists every
// building the city owns and the database says which district each of them
// needs, so a campus with library, university and research lab resolves to the
// research lab, an industrial zone with workshop, factory and coal plant to the
// coal plant. The city center is the one exception : its buildings are parallel
// branches rather than tiers, so it keeps the palace as its landmark and only
// steps down to the monument / granary when the palace is not built. A district
// that holds no building at all (aqueduct, canal, neighbourhood, or one that is
// still empty) gets no building art, so the caller keeps the plain district
// badge : an aqueduct must never end up wearing the water mill of the city
// center, which is what a name based family table used to do.
static const Asset* PickDistrictBuilding(unsigned int type, const char* typeName, const City* pCity)
{
	const bool bCityCenter = typeName[0] && strstr(typeName, "CITY CENTER") != NULL;
	const std::map<unsigned int, BuildingDistrictInfo>& buildings = BuildingDistrictTable();
	if (pCity && !pCity->built.empty() && !buildings.empty())
	{
		const unsigned int base = BaseDistrictType(type);
		const Asset* best = NULL;
		int bestCost = -1;
		for (std::map<unsigned int, unsigned int>::const_iterator it = pCity->built.begin();
			it != pCity->built.end(); it++)
		{
			if (it->second == 0xffff)      // queued, not standing on the map yet
				continue;
			std::map<unsigned int, BuildingDistrictInfo>::const_iterator bi = buildings.find(it->first);
			if (bi == buildings.end())
				continue;
			if (BaseDistrictType(bi->second.district) != base)
				continue;
			const Asset* a = FindBuildingArtById(it->first);
			if (!a)
				continue;
			if (bi->second.cost > bestCost)
			{
				bestCost = bi->second.cost;
				best = a;
			}
		}
		if (bCityCenter)
		{
			// palace, then the civic buildings the game always puts beside it
			static const char* landmark[3] = { "Palace", "Monument", "Granary" };
			for (int k = 0; k < 3; k++)
			{
				const Asset* a = FindBuildingArt(landmark[k]);
				if (!a)
					continue;
				for (std::map<unsigned int, unsigned int>::const_iterator it = pCity->built.begin();
					it != pCity->built.end(); it++)
					if (FindBuildingArtById(it->first) == a)
						return a;
			}
		}
		if (best)
			return best;
	}
	// nothing built here : no building art, the caller keeps the district badge
	return NULL;
}

// returns false when no building art at all could be resolved, so the caller
// falls back to the badge prism
static bool DrawDistrictBlock(unsigned int type, const City* pCity, float posX, float posY, float zoom, ImVec4 tintColor, bool bGrey, float yS,
	float sizeMul, const ImVec4& territoryTint)
{
	// the readable type name ("City Center", "Royal Navy Dockyard") tells the
	// city center apart from the other districts
	char typeName[128] = "";
	std::map<unsigned int, Asset>::iterator di = loader.assets.assets.find(type);
	if (di != loader.assets.assets.end())
	{
		strncpy_s(typeName, di->second.name, sizeof(typeName) - 1);
		for (char* c = typeName; *c; c++)
			*c = (char)toupper((unsigned char)*c);
	}

	const bool bCityCenter = typeName[0] && strstr(typeName, "CITY CENTER") != NULL;
	const Asset* art = PickDistrictBuilding(type, typeName, pCity);
	if (!art)
		return false;

	ImDrawList* draw_list = ImGui::GetWindowDrawList();
	const ImVec2 center(posX + 93.f * zoom, posY + 112.f * zoom * yS);

	auto groundShadow = [&](float cx, float cy, float rx, float ry, float a)
	{
		ImVec2 pts[16];
		for (int k = 0; k < 16; k++)
		{
			float an = (float)k / 16.f * 6.2831853f;
			pts[k] = ImVec2(cx + cosf(an) * rx, cy + sinf(an) * ry);
		}
		draw_list->AddConvexPolyFilled(pts, 16, ImGui::GetColorU32(ImVec4(0.07f, 0.05f, 0.03f, a)));
	};

	// the block stands straight on the tile : no platform, no hexagon under it,
	// only the soft cast shadow so the mass still sits on the ground instead of
	// hovering over the grass
	groundShadow(center.x + 34.f * zoom, center.y + 40.f * zoom * yS, 62.f * zoom, 17.f * zoom * yS, 0.14f);

	// the single building fills the district the way it does in game : its
	// footprint is almost the whole cell, so it replaces the old badge instead
	// of sitting small in the middle of it. The asset measured its opaque bounds
	// at load, so the drawing crops the transparent frame away and the model
	// grows until it touches the cell edge, with its base on the floor
	const float srcL = art->bArtBox ? art->artLeft : 0.f;
	const float srcT = art->bArtBox ? art->artTop : 0.f;
	const float srcR = art->bArtBox ? art->artRight : art->x;
	const float srcB = art->bArtBox ? art->artBottom : art->y;
	const float artW = max(srcR - srcL, 1.f);
	const float artH = max(srcB - srcT, 1.f);
	const float boxW = (bCityCenter ? 1.04f : 0.96f) * 186.f * zoom * sizeMul;
	const float boxH = (bCityCenter ? 176.f : 168.f) * zoom * yS * sizeMul;
	const float sc = min(boxW / artW, boxH / artH);
	const float imgW = artW * sc;
	const float imgH = artH * sc;
	const float cx = center.x + 1.f * zoom;
	const float yBot = center.y + 64.f * zoom * yS;
	const float yTop = yBot - imgH;
	const ImVec2 uv0(srcL / max(art->x, 1.f), srcT / max(art->y, 1.f));
	const ImVec2 uv1(srcR / max(art->x, 1.f), srcB / max(art->y, 1.f));
	const ImVec2 p0(cx - imgW * 0.5f, yTop);
	const ImVec2 p1(cx + imgW * 0.5f, yBot);
	ImTextureID tex = (ImTextureID)(uintptr_t)art->TextureID;

	// contact shadow : a soft dark pool at the foot, so the mass sits on the
	// platform instead of hovering over it
	groundShadow(cx + 4.f * zoom, yBot - 3.f * zoom * yS, imgW * 0.42f, 9.f * zoom * yS, 0.28f);

	// cast shadow : the sprite itself drawn again in near black and pushed away
	// from the sun (sun on the upper left, shadow to the lower right). The alpha
	// channel of the art turns that copy into a real silhouette, the way the
	// game throws the model onto the ground, instead of a grey rectangle. Two
	// offsets layer into a softer edge far from the foot
	const ImVec2 shFar(13.f * zoom, 9.f * zoom * yS);
	const ImVec2 shNear(7.f * zoom, 5.f * zoom * yS);
	draw_list->AddImage(tex, ImVec2(p0.x + shFar.x, p0.y + shFar.y), ImVec2(p1.x + shFar.x, p1.y + shFar.y),
		uv0, uv1, ImGui::GetColorU32(ImVec4(0.09f, 0.07f, 0.05f, bGrey ? 0.10f : 0.18f)));
	draw_list->AddImage(tex, ImVec2(p0.x + shNear.x, p0.y + shNear.y), ImVec2(p1.x + shNear.x, p1.y + shNear.y),
		uv0, uv1, ImGui::GetColorU32(ImVec4(0.09f, 0.07f, 0.05f, bGrey ? 0.16f : 0.26f)));

	// the block : the sprite itself, warm under the sun, greyed under the fog,
	// and dyed with the territory wash of the tile it stands on
	ImVec4 col = tintColor;
	if (bGrey)
		col = ImVec4(col.x * 0.72f, col.y * 0.70f, col.z * 0.66f, col.w);
	col = ImVec4(col.x * territoryTint.x, col.y * territoryTint.y,
		col.z * territoryTint.z, col.w * territoryTint.w);
	draw_list->AddImage(tex, p0, p1, uv0, uv1, ImGui::GetColorU32(col));

	// sunlit rim : one more copy nudged toward the light, so the upper left edge
	// of every silhouette catches a pale, warm highlight. Low alpha, so it reads
	// as sunlight on the stone rather than a second, brighter building
	const ImVec2 hiOff(-1.6f * zoom, -1.8f * zoom * yS);
	draw_list->AddImage(tex, ImVec2(p0.x + hiOff.x, p0.y + hiOff.y), ImVec2(p1.x + hiOff.x, p1.y + hiOff.y),
		uv0, uv1, ImGui::GetColorU32(ImVec4(1.f, 0.96f, 0.86f, bGrey ? 0.05f : 0.13f)));
	return true;
}

// a district rendered as a slightly extruded, shrunken hexagonal prism :
//  - the footprint is smaller than the tile so the terrain below shows
//  - a small z extrusion with per face lighting (sun from the left) and
//    gradient shaded side walls gives it a 3D presence
//  - the prism sweeps a soft cast shadow across its own tile, toward the
//    right, consistent with the terrain lighting
void Viewer::DrawDistrictPrism(unsigned int type, const City* pCity, float posX, float posY, float zoom, ImVec4 tintColor, bool bGrey,
	float sizeMul, const ImVec4& territoryTint)
{
	// the district is always drawn as the buildings it holds : the badge prism
	// is only the fallback for a district without any building art, so the
	// blocks stay on the map at every zoom instead of popping in at close range
	if (DrawDistrictBlock(type, pCity, posX, posY, zoom, tintColor, bGrey,
		bReliefMode ? m_yScale : 1.f, sizeMul, territoryTint))
		return;

	ImDrawList* draw_list = ImGui::GetWindowDrawList();

	// the badge takes the territory dye too, so a district with and without
	// buildings reads the same inside the coloured territory
	tintColor = ImVec4(tintColor.x * territoryTint.x, tintColor.y * territoryTint.y,
		tintColor.z * territoryTint.z, tintColor.w);

	// the game fills a district tile with buildings, not with the district
	// icon : the artwork here is the game's hex badge, so it is kept small and
	// sat low in the cell, reading as a marker on the ground instead of a
	// second, louder hexagon on top of the tile
	const float s = 0.52f;  // district footprint vs full tile
	const float z = 7.f;    // extrusion height, local units
	static const float hvx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
	static const float hvy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
	const float yS = bReliefMode ? m_yScale : 1.f; // relief squashes the plane
	ImVec2 center(posX + 93.f * zoom, posY + 112.f * zoom * yS);
	ImVec2 hx[6];   // shrunken district hexagon (prism top face)
	ImVec2 th[6];   // full tile hexagon (shadow receiver)
	for (int i = 0; i < 6; i++)
	{
		hx[i] = ImVec2(center.x + hvx[i] * s * zoom, center.y + hvy[i] * s * zoom * yS);
		th[i] = ImVec2(center.x + hvx[i] * zoom, center.y + hvy[i] * zoom * yS);
	}

	const ImVec2 wuv = ImGui::GetFontTexUvWhitePixel();
	ImTextureID fontTex = ImGui::GetIO().Fonts->TexID;
	// gradient quad through the low level vertex API : a-b top edge, c-d bottom
	auto gradientQuad = [&](const ImVec2& a, const ImVec2& b, const ImVec2& c, const ImVec2& d, ImU32 ca, ImU32 cb, ImU32 cc, ImU32 cd)
	{
		draw_list->PrimReserve(6, 6);
		draw_list->PrimVtx(a, wuv, ca);
		draw_list->PrimVtx(b, wuv, cb);
		draw_list->PrimVtx(c, wuv, cc);
		draw_list->PrimVtx(a, wuv, ca);
		draw_list->PrimVtx(c, wuv, cc);
		draw_list->PrimVtx(d, wuv, cd);
	};
	// clip a convex polygon against the cross >= 0 side of edge a->b
	auto clipHalfPlane = [](ImVec2* poly, int& nPoly, const ImVec2& a, const ImVec2& b)
	{
		ImVec2 tmp[16];
		int n = 0;
		for (int i = 0; i < nPoly; i++)
		{
			ImVec2 p = poly[i], q = poly[(i + 1) % nPoly];
			float cp = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
			float cq = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x);
			if (cp >= 0.f)
				tmp[n++] = p;
			if ((cp >= 0.f) != (cq >= 0.f))
			{
				float u = cp / (cp - cq);
				tmp[n++] = ImVec2(p.x + (q.x - p.x) * u, p.y + (q.y - p.y) * u);
			}
		}
		for (int i = 0; i < n; i++)
			poly[i] = tmp[i];
		nPoly = n;
	};

	// district asset size (fallback to the standard tile art size)
	float artW = 186.f, artH = 215.f;
	std::map<unsigned int, Asset>::const_iterator ai = loader.assets.assets.find(type);
	if (ai != loader.assets.assets.end())
	{
		artW = ai->second.x;
		artH = ai->second.y;
	}

	if (bEnvLight)
	{
		// cast shadow : the prism silhouette (right side edges) swept right
		// over the tile, sun ~35 deg above the horizon on the left
		float L = (z / 0.7f) * zoom;
		ImVec2 poly[16];
		int nPoly = 6;
		for (int i = 0; i < 6; i++)
			poly[i] = th[i];
		for (int e = 1; e <= 3 && nPoly > 0; e++)
		{
			ImVec2 a(hx[e].x + L, hx[e].y);
			ImVec2 b(hx[e + 1].x + L, hx[e + 1].y);
			clipHalfPlane(poly, nPoly, a, b);
		}
		if (nPoly >= 3)
		{
			float aMax = bGrey ? 0.12f : 0.20f;
			ImU32 cols[16];
			for (int i = 0; i < nPoly; i++)
			{
				float y = ImClamp(poly[i].y, hx[0].y, hx[3].y);
				float silX = -FLT_MAX;
				for (int e = 1; e <= 3; e++)
				{
					const ImVec2& a = hx[e];
					const ImVec2& b = hx[e + 1];
					if ((y >= a.y && y <= b.y) || (y >= b.y && y <= a.y))
					{
						float x = a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y);
						if (x > silX)
							silX = x;
					}
				}
				if (silX == -FLT_MAX)
					silX = hx[1].x;
				float u = ImClamp((poly[i].x - silX) / L, 0.f, 1.f);
				cols[i] = ImGui::GetColorU32(ImVec4(0.26f, 0.17f, 0.11f, aMax * powf(1.f - u, 1.15f)));
			}
			draw_list->PushTextureID(fontTex);
			draw_list->PrimReserve(3 * (nPoly - 2), 3 * (nPoly - 2));
			for (int i = 1; i + 1 < nPoly; i++)
			{
				draw_list->PrimVtx(poly[0], wuv, cols[0]);
				draw_list->PrimVtx(poly[i], wuv, cols[i]);
				draw_list->PrimVtx(poly[i + 1], wuv, cols[i + 1]);
			}
			draw_list->PopTextureID();
		}
	}

	// side walls on the downward silhouette (right, lower right, lower left);
	// sun comes from the left, so brightness rises toward the sun facing wall
	// and every wall darkens toward the ground; all walls keep warm sandstone
	// tones in the spirit of the hand painted district art
	const float wallR[3] = { 0.55f, 0.68f, 0.80f }; // right / lower right / lower left
	const float wallG[3] = { 0.49f, 0.61f, 0.71f };
	const float wallB[3] = { 0.42f, 0.51f, 0.58f };
	ImVec2 wallOffset(0.f, z * zoom);
	draw_list->PushTextureID(fontTex);
	for (int e = 1; e <= 3; e++)
	{
		int w = e - 1;
		ImVec2 a = hx[e], b = hx[e + 1];
		// the tint also carries the fog of war greying for out of sight tiles
		ImU32 cTop = ImGui::GetColorU32(ImVec4(wallR[w] * tintColor.x, wallG[w] * tintColor.y, wallB[w] * tintColor.z, 1.f));
		ImU32 cBot = ImGui::GetColorU32(ImVec4(wallR[w] * 0.6f * tintColor.x, wallG[w] * 0.6f * tintColor.y, wallB[w] * 0.6f * tintColor.z, 1.f));
		gradientQuad(a, b, ImVec2(b.x + wallOffset.x, b.y + wallOffset.y),
			ImVec2(a.x + wallOffset.x, a.y + wallOffset.y), cTop, cTop, cBot, cBot);
	}
	draw_list->PopTextureID();

	// top face : the district sprite scaled down onto the prism top
	float px = center.x - artW * 0.5f * s * zoom;
	float py = center.y - artH * 0.5f * s * zoom * yS;
	if (bReliefMode)
		DrawImageTilted(type, px, py, zoom * s, ImVec4(0.f, 1.f, 0.f, 1.f), tintColor, bGrey);
	else
	{
		ImGui::SetCursorPos(ImVec2(px, py));
		DrawImage(type, px, py, zoom * s, ImVec4(0.f, 1.f, 0.f, 1.f), tintColor, bGrey);
	}
}

// tilt aware ground shadow ellipse, shared by units, districts, features
void Viewer::DrawGroundShadow(ImVec2 c, float rx, float ry, float alpha)
{
	const int SEG = 16;
	ImVec2 pts[SEG];
	ImDrawList* draw_list = ImGui::GetWindowDrawList();
	for (int k = 0; k < SEG; k++)
	{
		float a = k / (float)SEG * 6.2831853f;
		pts[k] = ImVec2(c.x + cosf(a) * rx, c.y + sinf(a) * ry);
	}
	draw_list->AddConvexPolyFilled(pts, SEG, ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, alpha)));
}

// water surface animation, laid on the terrain texture of a water tile :
//  1. sky reflection : a pale sheen in the upper half that slides with the swell
//  2. swell : travelling crest lines, each a lit ridge over a darker trough, so
//     the flat texture reads as a moving volume instead of a rolling tint
//  3. sun glitter : hashed specular flashes with a cross glare, each on its own
//     phase so the sea twinkles instead of pulsing in unison
//  4. whitecaps : now and then a short crest turns over and throws foam and spray
//  5. shore : where a land tile borders this one, a foam line laps along the
//     shared edge
// every shape is built inside the hexagon, so no clip rect is needed and
// neighbouring tiles never overlap
void Viewer::DrawWaterSurface(const Tile& t, float posX, float posY, float time)
{
	static const unsigned int oceanTerrain = ~Crc32("TERRAIN_OCEAN");
	const bool bDeep = (t.terrain == oceanTerrain);
	const bool bFine = zoom > 0.5f;
	ImDrawList* dl = ImGui::GetWindowDrawList();
	CivVIState& State = loader.States[iCurrentState];

	const float hw = 93.f * zoom;
	const float hh = 107.f * zoom * m_yScale;

	// the tile loop walks the whole map, so skip the tiles the window does not
	// show : nothing below would be visible and the cost is per water tile
	ImVec2 wsize = ImGui::GetWindowSize();
	if (posX + hw * 2.f < 0.f || posX > wsize.x || posY + hh * 2.f < 0.f || posY > wsize.y)
		return;

	const ImVec2 c(posX + hw, posY + hh);

	// hexagon half width at a normalised height, -1 = top point, +1 = bottom
	auto halfW = [](float dy)
	{
		float a = fabsf(dy);
		if (a <= 0.486f)
			return 1.f;
		return max(0.f, (1.f - a) / 0.514f);
	};

	unsigned int hg = t.iTile * 2654435761u;
	hg = (hg ^ (hg >> 13)) * 1274126177u;
	const float phase = ((hg >> 8) & 0xFF) / 255.f;
	const float phaseA = phase * 6.2831853f;

	// 1. sky reflection : the sky sits in the upper part of the surface, so a
	// pale sheen is laid over it. It is stacked as thin bands of decreasing
	// alpha, which fakes a gradient inside the hexagon without a hard edge, and
	// the top of the stack slides so the reflection breathes with the swell
	{
		const int NS = 6;
		float top = -0.92f + 0.04f * sinf(time * 0.35f + phaseA);
		for (int s = 0; s < NS; s++)
		{
			float y0 = top * (1.f - (float)s / (float)NS);
			float y1 = top * (1.f - (float)(s + 1) / (float)NS);
			float w0 = halfW(y0) * 0.97f;
			float w1 = halfW(y1) * 0.99f;
			ImVec2 band[4] = {
				ImVec2(c.x - w0 * hw, c.y + y0 * hh),
				ImVec2(c.x + w0 * hw, c.y + y0 * hh),
				ImVec2(c.x + w1 * hw, c.y + y1 * hh),
				ImVec2(c.x - w1 * hw, c.y + y1 * hh) };
			float a = 0.022f * (1.f - (float)s / (float)NS);
			dl->AddConvexPolyFilled(band, 4, ImGui::GetColorU32(ImVec4(0.80f, 0.93f, 1.f, a)));
		}
	}

	// 1b. travelling glint : a wide soft streak of reflected sun sliding
	// diagonally across the tile. It survives at small zoom, where the crest
	// lines are too thin to resolve, and reads as a rolling swell
	{
		float u = fmodf(time * 0.06f + phase, 1.f);
		float fade = sinf(u * 3.14159f); // fades in and out at the cell edges
		if (fade > 0.02f)
		{
			float gx = c.x + (-0.40f + 0.80f * u) * hw;
			float gy = c.y + (0.26f - 0.48f * u) * hh;
			for (int k = 0; k < 3; k++)
			{
				dl->AddEllipseFilled(
					ImVec2(gx + (float)(k - 1) * 9.f * zoom, gy - (float)(k - 1) * 6.f * zoom * m_yScale),
					ImVec2((20.f - 3.6f * (float)k) * zoom, (6.2f - 1.1f * (float)k) * zoom * m_yScale),
					ImGui::GetColorU32(ImVec4(1.f, 0.99f, 0.93f, 0.11f * fade * (1.f - 0.22f * (float)k))),
					0.4f, 14);
			}
		}
	}

	// 2. swell : a lit crest with a darker trough right below it, so the surface
	// reads as a moving volume rather than a tint. The profile is a sine plus a
	// small second harmonic, which sharpens the peaks the way a real wave does,
	// and it is sampled finely enough that the stroke stays a curve
	const int nCrest = bDeep ? 3 : 2;
	const int CSEG = 15;
	for (int k = 0; k < nCrest; k++)
	{
		float y0 = -0.30f + 0.28f * (float)k + 0.08f * sinf(time * 0.8f + phaseA + (float)k * 1.9f);
		float amp = (bDeep ? 0.070f : 0.050f) * (1.f + 0.25f * (float)k);
		float frq = 2.4f + 0.8f * (float)k;
		float drift = time * (0.85f + 0.25f * (float)k) + phaseA + (float)k * 2.3f;
		// a slight per tile tilt keeps the swells from reading as parallel
		// stripes laid over the sea
		float tilt = (((hg >> (16 + k * 3)) & 0xFF) / 255.f - 0.5f) * 0.12f;
		ImVec2 crest[CSEG], trough[CSEG];
		for (int s = 0; s < CSEG; s++)
		{
			float xn = -0.94f + 1.88f * (float)s / (float)(CSEG - 1);
			float th = frq * xn - drift;
			float yn = y0 + tilt * xn + amp * (sinf(th) + 0.28f * sinf(th * 2.f + 0.6f));
			// the flat sides of the hexagon span |y| <= 0.486, so keeping the
			// curve inside that band lets it run edge to edge without the
			// inward clamp that used to bend the ends into hooks
			yn = max(-0.46f, min(0.46f, yn));
			crest[s] = ImVec2(c.x + xn * hw, c.y + yn * hh);
			trough[s] = ImVec2(crest[s].x, crest[s].y + (2.6f + 1.6f * (float)k) * zoom * m_yScale);
		}
		// the wave face between the crest and its trough, filled as thin quads :
		// it gives the stroke a body, so the line reads as a slope of water
		// rather than a scratch on the texture
		if (bFine)
		{
			for (int s = 0; s < CSEG - 1; s++)
			{
				ImVec2 face[4] = { crest[s], crest[s + 1], trough[s + 1], trough[s] };
				dl->AddConvexPolyFilled(face, 4, ImGui::GetColorU32(ImVec4(0.74f, 0.89f, 1.f, 0.075f)));
			}
		}
		dl->AddPolyline(trough, CSEG, ImGui::GetColorU32(ImVec4(0.02f, 0.12f, 0.16f, 0.16f)), 0, max(1.f, 3.6f * zoom));
		dl->AddPolyline(crest, CSEG, ImGui::GetColorU32(ImVec4(0.84f, 0.96f, 1.f, 0.26f)), 0, max(0.7f, 2.f * zoom));
	}

	// 3. sun glitter
	const int nGlint = bFine ? 5 : 2;
	for (int k = 0; k < nGlint; k++)
	{
		unsigned int g = hg * (329u + 67u * (unsigned int)k);
		g = (g ^ (g >> 15)) * 668265263u;
		float gx = ((float)(g & 0xFF) / 255.f - 0.5f) * 1.5f;
		float gy = ((float)((g >> 8) & 0xFF) / 255.f - 0.5f) * 1.35f;
		float gph = (float)((g >> 16) & 0xFF) / 255.f * 6.2831853f;
		float tw = sinf(time * (1.6f + 0.35f * (float)k) + gph);
		tw = max(tw, 0.f);
		tw = tw * tw * tw * tw; // a short flash, not a slow cosine
		if (tw < 0.03f)
			continue;
		float lim = halfW(gy) * 0.90f;
		gx = max(-lim, min(lim, gx));
		ImVec2 p(c.x + gx * hw, c.y + gy * hh);
		float rad = (1.2f + 2.2f * tw) * zoom;
		dl->AddCircleFilled(p, max(0.5f, rad),
			ImGui::GetColorU32(ImVec4(1.f, 0.99f, 0.93f, 0.45f * tw)), 6);
		if (bFine)
		{
			ImU32 glare = ImGui::GetColorU32(ImVec4(1.f, 0.98f, 0.90f, 0.30f * tw));
			dl->AddLine(ImVec2(p.x - rad * 2.6f, p.y), ImVec2(p.x + rad * 2.6f, p.y), glare, max(0.5f, 0.8f * zoom));
			dl->AddLine(ImVec2(p.x, p.y - rad * 1.7f), ImVec2(p.x, p.y + rad * 1.7f), glare, max(0.5f, 0.7f * zoom));
		}
	}

	// 4. whitecap : the crest turns over, so it is painted as a short white line
	// that lifts in the middle and drops at its leading end, over a dark shadow
	// that separates it from the ordinary crests, with a little spray thrown
	// ahead of the curl
	float wc = sinf(time * (bDeep ? 0.62f : 0.45f) + phaseA * 1.7f);
	if (wc > 0.45f)
	{
		float env = (wc - 0.45f) / 0.55f;
		env = env * env * (3.f - 2.f * env); // smooth in and out
		float cx = -0.55f + 1.10f * (float)((hg >> 4) & 0xFF) / 255.f;
		float cy = -0.26f + 0.58f * (float)((hg >> 12) & 0xFF) / 255.f;
		float dir = ((hg >> 20) & 1u) ? 1.f : -1.f;
		float span = 0.24f + 0.08f * env;
		const int WSEG = 5;
		ImVec2 foam[WSEG], under[WSEG];
		for (int s = 0; s < WSEG; s++)
		{
			float u = -1.f + 2.f * (float)s / (float)(WSEG - 1);
			float fx = cx + u * span * dir;
			float fy = cy - 0.045f * (1.f - u * u) + 0.055f * max(u, 0.f) * max(u, 0.f);
			float lim = halfW(fy) * 0.94f;
			fx = max(-lim, min(lim, fx));
			foam[s] = ImVec2(c.x + fx * hw, c.y + fy * hh);
			under[s] = ImVec2(foam[s].x, foam[s].y + 1.8f * zoom * m_yScale);
		}
		dl->AddPolyline(under, WSEG, ImGui::GetColorU32(ImVec4(0.02f, 0.12f, 0.16f, 0.24f * env)), 0,
			max(0.8f, (2.f + 1.2f * env) * zoom));
		dl->AddPolyline(foam, WSEG, ImGui::GetColorU32(ImVec4(0.97f, 1.f, 1.f, 0.52f * env)), 0,
			max(0.7f, (1.2f + 1.1f * env) * zoom));
		// the foam breaks into droplets past the leading end
		if (bFine)
		{
			for (int d = 0; d < 3; d++)
			{
				ImVec2 dp(foam[WSEG - 1].x + dir * (1.5f + 2.2f * (float)d) * zoom,
					foam[WSEG - 1].y - (1.2f + 1.5f * env + 1.1f * (float)d) * zoom * m_yScale);
				dl->AddCircleFilled(dp, max(0.4f, (0.5f + 0.4f * env) * zoom),
					ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.55f * env)), 5);
			}
		}
	}

	// 5. shore foam along the edges shared with land
	static const float evx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
	static const float evy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
	static const int eA[6] = { 5, 0, 1, 2, 3, 4 };
	static const int eB[6] = { 4, 5, 0, 1, 2, 3 };
	for (int e = 0; e < 6; e++)
	{
		int nb = getNeighbour(e, t.iTile, State);
		if (nb < 0 || IsWaterTerrain(State.tiles[nb]))
			continue;
		ImVec2 a(c.x + evx[eA[e]] * zoom, c.y + evy[eA[e]] * zoom * m_yScale);
		ImVec2 b(c.x + evx[eB[e]] * zoom, c.y + evy[eB[e]] * zoom * m_yScale);
		ImVec2 d(b.x - a.x, b.y - a.y);
		float len = sqrtf(d.x * d.x + d.y * d.y);
		if (len < 1.f)
			continue;
		d.x /= len;
		d.y /= len;
		ImVec2 n(-d.y, d.x); // edge normal, flipped to point at the tile centre
		if ((c.x - a.x) * n.x + (c.y - a.y) * n.y < 0.f)
		{
			n.x = -n.x;
			n.y = -n.y;
		}
		float lap = 2.2f + 1.8f * sinf(time * 1.15f + phaseA + (float)e * 0.9f);
		const int FSEG = 4;
		ImVec2 f[FSEG];
		for (int s = 0; s < FSEG; s++)
		{
			float u = 0.08f + 0.84f * (float)s / (float)(FSEG - 1);
			float off = (lap + 1.2f * sinf(u * 5.f + time * 2.2f + phaseA)) * zoom;
			f[s] = ImVec2(a.x + d.x * len * u + n.x * off, a.y + d.y * len * u + n.y * off);
		}
		dl->AddPolyline(f, FSEG, ImGui::GetColorU32(ImVec4(0.95f, 0.99f, 1.f, 0.20f)), 0, max(0.6f, 1.5f * zoom));
		if (bFine)
		{
			// bubbles popping along the same edge
			for (int s = 0; s < 2; s++)
			{
				float u = 0.25f + 0.5f * (float)s + 0.12f * sinf(time * 0.9f + phaseA + (float)s * 2.1f);
				float off = (lap + 4.2f) * zoom;
				ImVec2 bp(a.x + d.x * len * u + n.x * off, a.y + d.y * len * u + n.y * off);
				dl->AddCircleFilled(bp, max(0.4f, 0.9f * zoom),
					ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.18f)), 5);
			}
		}
	}
}

// environment lighting pass, drawn right after the terrain of a tile :
//  - water : a soft animated sun glint drifting over the surface
//  - hex prism shadows : every tile is a hexagonal prism whose height
//    follows the terrain (flat < hills < mountains); the sun shines
//    horizontally from the LEFT, so each raised tile drops a soft shadow
//    onto its right hand neighbours of equal or lower height. The shadow
//    enters through the edge shared with the caster and is clipped to the
//    receiving hexagon, so it always follows the hex geometry
void Viewer::DrawTileLighting(const Tile& t, float elevation, float posX, float posY)
{
	if (!bEnvLight)
		return;
	// fog of war : unexplored tiles show nothing at all, explored tiles
	// without sight keep the static prism shadows but drop every animated
	// light effect
	VISIBILITY visi = IsVisible(t.iTile);
	if (visi == V_NONE)
		return;
	ImDrawList* draw_list = ImGui::GetWindowDrawList();
	CivVIState& State = loader.States[iCurrentState];

	if (IsWaterTerrain(t))
	{
		// surface animation, only while the tile is actually in sight : swell,
		// reflection, glitter, whitecaps and the lapping shore line
		if (visi == V_TOTAL)
			DrawWaterSurface(t, posX, posY, (float)ImGui::GetTime());
		// no early return : water tiles also receive shadows from the coast
	}
	else if (bReliefMode && elevation > 100.f && visi == V_TOTAL)
	{
		// mountain crests catch a soft golden rim along the top edge
		ImVec2 crest[3] = {
			ImVec2(posX + 30.f * zoom, posY + 26.f * zoom * m_yScale),
			ImVec2(posX + 93.f * zoom, posY + 8.f * zoom * m_yScale),
			ImVec2(posX + 156.f * zoom, posY + 26.f * zoom * m_yScale) };
		draw_list->AddPolyline(crest, 3, ImGui::GetColorU32(ImVec4(1.f, 0.94f, 0.78f, 0.22f)), 0, 2.5f * zoom);
	}

	//-----
	// hex prism shadows : the three neighbours on the LEFT (same row left,
	// upper left, lower left) cast onto this tile when they are raised and
	// not lower than it
	static const float hvx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
	static const float hvy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
	ImVec2 hex[6];
	ImVec2 center(posX + 93.f * zoom, posY + 107.f * zoom * m_yScale);
	for (int i = 0; i < 6; i++)
		hex[i] = ImVec2(center.x + hvx[i] * zoom, center.y + hvy[i] * zoom * m_yScale);

	// caster neighbour index -> centre offset from this tile's centre
	static const int casterN[3] = { 0, 1, 5 }; // left, upper left, lower left
	static const float casterOX[3] = { -186.f, -93.f, -93.f };
	static const float casterOY[3] = { 0.f, -160.5f, 160.5f };

	// clip a convex polygon against the cross >= 0 side of edge a->b
	auto clipHalfPlane = [](ImVec2* poly, int& nPoly, const ImVec2& a, const ImVec2& b)
	{
		ImVec2 tmp[16];
		int n = 0;
		for (int i = 0; i < nPoly; i++)
		{
			ImVec2 p = poly[i], q = poly[(i + 1) % nPoly];
			float cp = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
			float cq = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x);
			if (cp >= 0.f)
				tmp[n++] = p;
			if ((cp >= 0.f) != (cq >= 0.f))
			{
				float u = cp / (cp - cq);
				tmp[n++] = ImVec2(p.x + (q.x - p.x) * u, p.y + (q.y - p.y) * u);
			}
		}
		for (int i = 0; i < n; i++)
			poly[i] = tmp[i];
		nPoly = n;
	};

	float elevSelf = GetTileElevation(t);
	ImTextureID fontTex = ImGui::GetIO().Fonts->TexID;
	const ImVec2 wuv = ImGui::GetFontTexUvWhitePixel();
	bool bFontTexPushed = false;
	for (int c = 0; c < 3; c++)
	{
		int n = getNeighbour(casterN[c], t.iTile, State);
		if (n < 0)
			continue;
		float elevCaster = GetTileElevation(State.tiles[n]);
		if (elevCaster <= 0.f || elevCaster < elevSelf)
			continue; // only raised prisms of equal or greater height cast

		// the sun stands ~35 degrees above the horizon on the left, so the
		// shadow a prism sweeps over the lower ground is its height
		// difference over tan(35deg); equal height prisms still get a thin
		// band so relief steps stay readable
		float L = (14.f + (elevCaster - elevSelf) * 1.43f) * zoom;

		// caster hexagon in screen space
		ImVec2 cv[6];
		ImVec2 cc(center.x + casterOX[c] * zoom, center.y + casterOY[c] * zoom * m_yScale);
		for (int i = 0; i < 6; i++)
			cv[i] = ImVec2(cc.x + hvx[i] * zoom, cc.y + hvy[i] * zoom * m_yScale);

		// shadow footprint : the receiver hexagon clipped by the caster's
		// right silhouette (edges 0-1, 1-2, 2-3) translated right by L.
		// Sweeping the whole prism (not just the shared edge) lets the
		// shadow reach down into the bottom corner of the receiver, where
		// it joins the shadow on the lower right neighbour
		ImVec2 poly[16];
		int nPoly = 6;
		for (int i = 0; i < 6; i++)
			poly[i] = hex[i];
		for (int e = 0; e < 3 && nPoly > 0; e++)
		{
			ImVec2 a(cv[e].x + L, cv[e].y);
			ImVec2 b(cv[e + 1].x + L, cv[e + 1].y);
			clipHalfPlane(poly, nPoly, a, b);
		}
		if (nPoly < 3)
			continue;

		// per vertex alpha from the horizontal distance to the caster's
		// silhouette : full strength at the prism wall (umbra), feathering
		// out to nothing at the far end (penumbra); the tone is a warm earth
		// shadow, matching the hand painted look of the terrain art
		float aMax = 0.15f + 0.19f * (elevCaster / 130.f);
		ImU32 cols[16];
		for (int i = 0; i < nPoly; i++)
		{
			float y = ImClamp(poly[i].y, cv[0].y, cv[3].y);
			float silX = -FLT_MAX;
			for (int e = 0; e < 3; e++)
			{
				const ImVec2& a = cv[e];
				const ImVec2& b = cv[e + 1];
				if ((y >= a.y && y <= b.y) || (y >= b.y && y <= a.y))
				{
					float x = a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y);
					if (x > silX)
						silX = x;
				}
			}
			if (silX == -FLT_MAX)
				silX = cv[1].x;
			float u = ImClamp((poly[i].x - silX) / L, 0.f, 1.f);
			cols[i] = ImGui::GetColorU32(ImVec4(0.26f, 0.17f, 0.11f, aMax * powf(1.f - u, 1.15f)));
		}

		// fan triangulate with per vertex colours : one continuous gouraud
		// gradient, no strips and no seams between strips
		if (!bFontTexPushed)
		{
			draw_list->PushTextureID(fontTex);
			bFontTexPushed = true;
		}
		draw_list->PrimReserve(3 * (nPoly - 2), 3 * (nPoly - 2));
		for (int i = 1; i + 1 < nPoly; i++)
		{
			draw_list->PrimVtx(poly[0], wuv, cols[0]);
			draw_list->PrimVtx(poly[i], wuv, cols[i]);
			draw_list->PrimVtx(poly[i + 1], wuv, cols[i + 1]);
		}
	}
	if (bFontTexPushed)
		draw_list->PopTextureID();
}

//-------------------------
// the resource badge of a tile, in its own pass : it has to sit above the
// ambient animations (herds, plants, bees), which are drawn after the
// decorations and would otherwise walk all over the icon
void Viewer::DrawTileResource(const Tile& t, float posX, float posY, ImVec4 tintColor)
{
	if (t.resource == 0xFFFFFFFF)
		return;
	if (bReliefMode)
	{
		DrawImageTilted(t.resource, posX + 60.f * zoom, posY + 110.f * zoom * m_yScale,
			zoom * 0.3f, ImVec4(0.f, 0.f, 1.f, 0.f), tintColor);
	}
	else
	{
		ImGui::SetCursorPos(ImVec2(posX + 60.f * zoom, posY + 110.f * zoom * m_yScale));
		DrawImage(t.resource, posX, posY, zoom * 0.3, ImVec4(0.f, 0.f, 1.f, 0.f), tintColor);
	}
}

// everything drawn on top of the terrain of a tile :
// feature, improvement, wonder, yields
void Viewer::DrawTileDecorations(const Tile& t, float posX, float posY, ImVec4 tintColor)
{
	CivVIState& State = loader.States[iCurrentState];
	//--
	if (t.feature != 0xFFFFFFFF)
	{
		// a sprite dedicated to this terrain (forest on grass hills, jungle on
		// plains ...) carries the relief in its own art and wins over the
		// generic sprite
		unsigned int featureAsset = GetTerrainFeatureAsset(t, loader.assets);
		unsigned int feature = featureAsset ? featureAsset : t.feature;
		// a mod can add a feature the viewer has no sprite for : drawing the
		// debug fallback would stamp a solid blue block over the whole tile, so
		// an unknown feature simply leaves the terrain bare
		std::map<unsigned int, Asset>::iterator fi = loader.assets.assets.find(feature);
		if (fi == loader.assets.assets.end() || !fi->second.loaded)
			fi = loader.assets.assets.end();
		if (fi != loader.assets.assets.end())
		{
			// in relief mode every tile sprite is compressed to the tilted hexagon
			// plane so it never bleeds onto the extruded side walls below
			if (bReliefMode)
			{
				// sun from the upper left : the feature casts a soft shadow onto
				// the tile, offset toward the lower right
				if (bEnvLight)
					DrawGroundShadow(ImVec2(posX + 104.f * zoom, posY + 128.f * zoom * m_yScale), 60.f * zoom, 19.f * zoom * m_yScale, 0.15f);
				DrawImageTilted(feature, posX, posY, zoom, ImVec4(0.f, 0.f, 1.f, 1.f), tintColor);
			}
			else
			{
				ImGui::SetCursorPos(ImVec2(posX + 0.1f, posY + 0.1f));
				DrawImage(feature, posX, posY, zoom, ImVec4(0.f, 0.f, 1.f, 1.f), tintColor);
			}
		}
	}
	//--
	if (t.improvment != 0xffffffff)
	{
		if ((t.pillage & 1) == 1)
			tintColor.w *= 0.5f;
		// improvements lie flat on the tilted hexagon plane
		if (bReliefMode)
		{
			DrawImageTilted(t.improvment, posX, posY, zoom * 1.0f, ImVec4(0.f, 0.f, 1.f, 0.f), tintColor);
		}
		else
		{
			ImGui::SetCursorPos(ImVec2(posX, posY));
			DrawImage(t.improvment, posX, posY, zoom*1.0, ImVec4(0.f, 0.f, 1.f, 0.f), tintColor);
		}
	}
	//--
	if (t.wonder != 0xffffffff)
	{
		if (t.iCity != 0xff && t.iPlayer < State.players.size())
		{
			std::map<unsigned int, unsigned int>& build = State.players[t.iPlayer].pCities[t.iCity]->built;
			std::map<unsigned int, unsigned int>::iterator it = build.find(t.wonder);
			if (it == build.end() || it->second == 0xffff)
			{
				tintColor.w *= 0.5f;
			}

		}

		// wonders lie flat on the tilted hexagon plane
		if (bReliefMode)
		{
			DrawImageTilted(t.wonder, posX, posY, zoom * 1.0f, ImVec4(0.f, 0.f, 1.f, 0.f), tintColor);
		}
		else
		{
			ImGui::SetCursorPos(ImVec2(posX, posY));
			DrawImage(t.wonder, posX, posY, zoom * 1.0, ImVec4(0.f, 0.f, 1.f, 0.f), tintColor);
		}
	}
	//--
}

// yield icons for the tile, drawn in a dedicated pass after every other
// tile layer (decorations, ambient animations, rivers, borders, districts)
// so they sit on the very top and are never covered by an animation
void Viewer::DrawTileYields(const Tile& t, float posX, float posY)
{
	if (bShowYieldOnTile)
	{
		// compact icon based yield display :
		//  - 1 icon per yield point, arranged as single / pair / triangle /
		//    square; five or more points become one enlarged icon + number
		//  - food cluster sits left of the tile center, production cluster
		//    right of it, every other yield is a centered row above
		//  - tiles whose yields the game replaces (city center, districts,
		//    wonders) are skipped : their real yields depend on adjacency and
		//    policies that cannot be recovered from the save
		if (!t.pDistrict && !t.pCity && t.wonder == 0xffffffff)
		{
			ImDrawList* draw_list = ImGui::GetWindowDrawList();
			const unsigned int YIELD_FOOD_ID = 0x24F057ECu;
			const unsigned int YIELD_PROD_ID = 0xBB19CE0Au;
			// the game keeps its yield tokens small against the tile : about a
			// tenth of the hex, so the hand painted ground stays the subject.
			// The token art is 20px, and the cluster pitch is slightly under
			// the token, which makes a stack of two or three read as one
			// compact token group instead of a row of separate badges
			const float iconScale = zoom * 1.05f * yieldIconScale;
			const float iconStep  = 17.f * zoom * yieldIconScale;    // cluster pitch
			const float numPad    = 6.f * zoom * yieldIconScale;
			const float padY      = 3.5f * zoom * yieldIconScale;
			const float centerX   = posX + 93.f * zoom;
			ImFont* font = ImGui::GetFont();
			const float fontSize = 21.f * zoom * yieldIconScale;
			const ImU32 numCol   = ImGui::GetColorU32(ImVec4(1.f, 0.96f, 0.75f, yieldOpacity));

			struct YieldRow { unsigned int type; unsigned int count; float w; char text[8]; };
			YieldRow rows[8];
			int nRows = 0;
			const YieldRow* foodRow = NULL;
			const YieldRow* prodRow = NULL;
			for (std::map<unsigned int, unsigned int>::const_iterator it = t.yields.begin(); it != t.yields.end() && nRows < 8; it++)
			{
				if (!it->second)
					continue;
				YieldRow& r = rows[nRows];
				r.type = it->first;
				r.count = it->second;
				if (r.count <= 4)
				{
					r.text[0] = 0;
					r.w = (float)r.count * iconStep;
				}
				else
				{
					sprintf(r.text, "%u", r.count);
					r.w = iconStep + numPad + font->CalcTextSizeA(fontSize, FLT_MAX, 0.f, r.text).x;
				}
				if (r.type == YIELD_FOOD_ID)
					foodRow = &r;
				else if (r.type == YIELD_PROD_ID)
					prodRow = &r;
				nRows++;
			}

			// icon cluster layout for one yield type :
			//  1 point : single icon
			//  2       : two icons side by side
			//  3       : equilateral triangle
			//  4       : 2x2 square
			//  5+      : one enlarged icon + number
			const float p = iconStep;            // cluster pitch (= icon size)
			const float tv = 0.87f * p;          // triangle row spacing
			const float bigScale = zoom * 1.35f * yieldIconScale;   // enlarged icon (5+)
			const float bigSize = 20.f * bigScale;
			auto clusterGeom = [&](const YieldRow& r, float& w, float& h, float& scale)
			{
				if (r.count >= 5)
				{
					float tw = font->CalcTextSizeA(fontSize, FLT_MAX, 0.f, r.text).x;
					scale = bigScale;
					w = bigSize + numPad + tw;
					h = max(bigSize, fontSize);
				}
				else
				{
					scale = iconScale;
					switch (r.count)
					{
					case 1: w = p; h = p; break;
					case 2: w = p; h = 2.f * p; break; // two icons stacked vertically
					case 3: w = 2.f * p; h = p + tv; break;
					default: w = 2.f * p; h = 2.f * p; break; // 4 : square
					}
				}
			};
			// draw the cluster centered on (cx, cy)
			auto drawStack = [&](const YieldRow& r, float cx, float cy)
			{
				float w, h, scale;
				clusterGeom(r, w, h, scale);
				float isz = 20.f * scale;
				if (r.count >= 5)
				{
					// enlarged icon + number
					float x0 = cx - w * 0.5f;
					ImGui::SetCursorPos(ImVec2(x0, cy - isz * 0.5f));
					DrawImage(r.type, 0.f, 0.f, scale, ImVec4(1.f, 1.f, 1.f, yieldOpacity), ImVec4(1.f, 1.f, 1.f, yieldOpacity));
					draw_list->AddText(font, fontSize, ImVec2(x0 + bigSize + numPad, cy - fontSize * 0.5f), numCol, r.text);
					return;
				}
				// icon offsets from the cluster center
				ImVec2 offs[4] = { ImVec2(0.f, 0.f), ImVec2(0.f, 0.f), ImVec2(0.f, 0.f), ImVec2(0.f, 0.f) };
				switch (r.count)
				{
				case 1:
					offs[0] = ImVec2(0.f, 0.f);
					break;
				case 2: // stacked vertically
					offs[0] = ImVec2(0.f, -p * 0.5f); offs[1] = ImVec2(0.f, p * 0.5f);
					break;
				case 3: // one on top, two below : equilateral triangle
					offs[0] = ImVec2(0.f, -tv * 0.5f);
					offs[1] = ImVec2(-p * 0.5f, tv * 0.5f); offs[2] = ImVec2(p * 0.5f, tv * 0.5f);
					break;
				default: // 4 : 2x2 square
					offs[0] = ImVec2(-p * 0.5f, -p * 0.5f); offs[1] = ImVec2(p * 0.5f, -p * 0.5f);
					offs[2] = ImVec2(-p * 0.5f, p * 0.5f);  offs[3] = ImVec2(p * 0.5f, p * 0.5f);
					break;
				}
				for (int k = 0; k < (int)r.count; k++)
				{
					ImGui::SetCursorPos(ImVec2(cx + offs[k].x - isz * 0.5f, cy + offs[k].y - isz * 0.5f));
					DrawImage(r.type, 0.f, 0.f, scale, ImVec4(1.f, 1.f, 1.f, yieldOpacity), ImVec4(1.f, 1.f, 1.f, yieldOpacity));
				}
			};

			// food + production grouped at the tile center : food cluster on
			// the left, production cluster on the right, both vertically centered
			float foodW = 0.f, foodH = 0.f, prodW = 0.f, prodH = 0.f, sc;
			if (foodRow)
				clusterGeom(*foodRow, foodW, foodH, sc);
			if (prodRow)
				clusterGeom(*prodRow, prodW, prodH, sc);
			const float groupCy = posY + 104.f * zoom * m_yScale;
			if (foodRow || prodRow)
			{
				const float colGap = 6.f * zoom;
				float groupW = foodW + ((foodRow && prodRow) ? colGap : 0.f) + prodW;
				float gx = centerX - groupW * 0.5f;
				if (foodRow)
					drawStack(*foodRow, gx + foodW * 0.5f, groupCy);
				if (prodRow)
					drawStack(*prodRow, gx + foodW + (foodRow ? colGap : 0.f) + prodW * 0.5f, groupCy);
			}

			// remaining yields : centered rows stacked upward above the
			// food/production group (or a vertically centered block when the
			// tile has no food/production)
			if (foodRow || prodRow)
			{
				float groupTop = groupCy - max(foodH, prodH) * 0.5f;
				float yRow = groupTop - padY * 2.f;
				for (int i = nRows - 1; i >= 0; i--) // later rows end up higher
				{
					const YieldRow& r = rows[i];
					if (&r == foodRow || &r == prodRow)
						continue;
					float w, h, s;
					clusterGeom(r, w, h, s);
					yRow -= h;
					drawStack(r, centerX, yRow + h * 0.5f);
					yRow -= padY * 2.f;
				}
			}
			else
			{
				float totalH = 0.f;
				for (int i = 0; i < nRows; i++)
				{
					float w, h, s;
					clusterGeom(rows[i], w, h, s);
					totalH += h + padY * 2.f;
				}
				totalH -= padY * 2.f;
				float yRow = groupCy - totalH * 0.5f;
				for (int i = 0; i < nRows; i++)
				{
					const YieldRow& r = rows[i];
					float w, h, s;
					clusterGeom(r, w, h, s);
					drawStack(r, centerX, yRow + h * 0.5f);
					yRow += h + padY * 2.f;
				}
			}
		}
	}
}


//-------------------------
// cattle, Civ6 style : chunky side view silhouette with a warm cartoon outline,
// holstein patches, a real head with ears / horns / muzzle, four legs, a
// swishing tail and a contact shadow. Everything is built from local space
// polygons, so the animal keeps a clean shape at any zoom instead of reading as
// a white blob with a dot in it
static int AnimalRoundRect(ImVec2* out, float x0, float y0, float x1, float y1, float r, int seg)
{
	int n = 0;
	auto arc = [&](float cx, float cy, float rad, float a0, float a1)
	{
		for (int i = 0; i <= seg; i++)
		{
			float a = a0 + (a1 - a0) * (float)i / (float)seg;
			out[n++] = ImVec2(cx + cosf(a) * rad, cy + sinf(a) * rad);
		}
	};
	// clockwise in screen space, starting on the top edge
	out[n++] = ImVec2(x1 - r, y0);
	arc(x1 - r, y0 + r, r, -1.5708f, 0.f);
	arc(x1 - r, y1 - r, r, 0.f, 1.5708f);
	arc(x0 + r, y1 - r, r, 1.5708f, 3.1416f);
	arc(x0 + r, y0 + r, r, 3.1416f, 4.7124f);
	return n;
}

static int AnimalEllipse(ImVec2* out, float cx, float cy, float rx, float ry, int seg)
{
	for (int i = 0; i < seg; i++)
	{
		float a = 6.28318f * (float)i / (float)seg;
		out[i] = ImVec2(cx + cosf(a) * rx, cy + sinf(a) * ry);
	}
	return seg;
}

// a tapered limb / horn / tail segment drawn as a filled quad instead of a thin
// line : a stroked line around a small animal reads as a strap or a rein, while
// a filled shape keeps the silhouette clean at every zoom level
static void TaperStroke(ImDrawList* dl, const ImVec2& a, const ImVec2& b, float wa, float wb, ImU32 col)
{
	float dx = b.x - a.x, dy = b.y - a.y;
	float len = sqrtf(dx * dx + dy * dy);
	if (len < 0.001f || wa <= 0.f || wb <= 0.f)
		return;
	float nx = -dy / len, ny = dx / len;
	ImVec2 pts[4] = {
		ImVec2(a.x + nx * wa, a.y + ny * wa),
		ImVec2(b.x + nx * wb, b.y + ny * wb),
		ImVec2(b.x - nx * wb, b.y - ny * wb),
		ImVec2(a.x - nx * wa, a.y - ny * wa) };
	dl->AddConvexPolyFilled(pts, 4, col);
}

static void DrawCow(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float graze, int variant)
{
	if (s <= 0.02f)
		return;

	// warm dark outline + soft palette : the Civ6 look is flat colour with a
	// thick ink edge, not a grey silhouette
	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.27f, 0.20f, 0.15f, 0.92f));
	const float ow = max(1.f, 1.9f * s);
	const bool bDetail = s > 0.45f;

	const ImVec4 coat = (variant == 1) ? ImVec4(0.76f, 0.55f, 0.35f, 1.f) : ImVec4(0.95f, 0.91f, 0.84f, 1.f);
	const ImVec4 patch = (variant == 1) ? ImVec4(0.42f, 0.27f, 0.16f, 1.f) : ImVec4(0.27f, 0.20f, 0.16f, 1.f);
	const ImU32 coatCol = ImGui::GetColorU32(coat);
	const ImU32 shadeCol = ImGui::GetColorU32(ImVec4(coat.x * 0.80f, coat.y * 0.78f, coat.z * 0.75f, 1.f));
	const ImU32 patchCol = ImGui::GetColorU32(patch);
	const ImU32 hoofCol = ImGui::GetColorU32(ImVec4(0.23f, 0.18f, 0.15f, 1.f));
	const ImU32 hornCol = ImGui::GetColorU32(ImVec4(0.98f, 0.94f, 0.80f, 1.f));
	const ImU32 muzzleCol = ImGui::GetColorU32(ImVec4(0.94f, 0.73f, 0.71f, 1.f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.11f, 0.08f, 0.07f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f));

	ImVec2 loc[48], scr[48];
	// local space : +x is the facing direction, +y goes to the hooves
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	// mirrored polygons must also be reversed, or the filler sees a flipped winding
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	// small on screen : everything below is drawn at one or two pixels, so the cow
	// collapses into a single flat ink shape. A clean silhouette always reads,
	// whereas hairlines and pale patches just smear into noise
	if (s < 0.55f)
	{
		// far away the cow stays the same animal in its own colours : coat, shadow
		// tone, one holstein patch and a shaded tail. Only the hairlines, the eyes
		// and the horns are dropped, so nothing smears at two pixels
		dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 22.5f * s * ys),
			ImVec2(20.f * s, 6.f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.16f)), 0.f, 12);
		for (int i = 0; i < 4; i++)
		{
			float lx = (i < 2) ? (-16.f + (float)i * 5.5f) : (3.f + (float)(i - 2) * 6.5f);
			float lift = 0.4f * sinf(time * 1.7f + phase + (float)i * 1.6f);
			int n = AnimalRoundRect(loc, lx - 2.4f, 0.f + lift, lx + 2.4f, 22.f + lift, 2.2f, 3);
			fillLocal(loc, n, (i < 2) ? shadeCol : coatCol);
		}
		int nb = AnimalRoundRect(loc, -22.f, -14.f, 15.f, 4.f, 9.f, 5);
		fillLocal(loc, nb, coatCol);
		int np = AnimalEllipse(loc, -9.f, -3.f, 8.8f, 6.4f, 11);
		fillLocal(loc, np, patchCol);
		float hx = 21.f, hy = 0.5f + graze * 11.f;
		TaperStroke(dl, P(9.f, -9.5f), P(hx - 4.f, hy - 3.f), 6.f * s, 4.4f * s, coatCol);
		int nh = AnimalRoundRect(loc, hx - 7.5f, hy - 7.5f, hx + 7.5f, hy + 7.5f, 6.5f, 4);
		fillLocal(loc, nh, coatCol);
		ImVec2 ear[4] = {
			ImVec2(hx - 6.f, hy - 2.5f), ImVec2(hx - 11.f, hy - 5.5f),
			ImVec2(hx - 5.f, hy + 0.5f), ImVec2(hx - 2.5f, hy - 1.f) };
		fillLocal(ear, 4, coatCol);
		TaperStroke(dl, P(-21.f, -8.f), P(-26.f, 1.f), 1.8f * s, 1.2f * s, shadeCol);
		return;
	}

	// ground contact : a broad soft shadow, slightly ahead of the body
	dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 22.5f * s * ys),
		ImVec2(24.f * s, 7.f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.22f)), 0.f, 14);

	// legs : the far pair sits in the shadow tone, the near pair in the coat.
	// Long enough to carry the barrel, thick enough to read at a glance
	for (int i = 0; i < 4; i++)
	{
		bool bFar = (i < 2);
		float lx = bFar ? (-16.f + (float)i * 5.5f) : (3.f + (float)(i - 2) * 6.5f);
		float lift = 0.4f * sinf(time * 1.7f + phase + (float)i * 1.6f);
		int n = AnimalRoundRect(loc, lx - 2.6f, 1.f + lift, lx + 2.6f, 20.5f, 2.4f, 3);
		fillLocal(loc, n, bFar ? shadeCol : coatCol);
		int m = AnimalRoundRect(loc, lx - 2.9f, 19.f + lift, lx + 2.9f, 23.f + lift, 1.9f, 3);
		fillLocal(loc, m, hoofCol);
	}

	// tail, swishing behind the rump, with the tuft sitting on the last segment
	float tailSw = sinf(time * 1.8f + phase) * 2.6f;
	TaperStroke(dl, P(-21.f, -8.f), P(-26.f, -2.f), 1.7f * s, 1.2f * s, shadeCol);
	TaperStroke(dl, P(-26.f, -2.f), P(-25.6f + tailSw, 4.5f), 1.2f * s, 1.f * s, shadeCol);
	int nt = AnimalEllipse(loc, -25.4f + tailSw, 6.f, 2.4f, 3.1f, 8);
	fillLocal(loc, nt, patchCol);

	// barrel body
	int nb = AnimalRoundRect(loc, -22.f, -14.f, 15.f, 4.f, 9.f, 5);
	fillLocal(loc, nb, coatCol);

	// holstein patches : four irregular blobs, always inside the barrel
	int np = AnimalEllipse(loc, -9.f + (float)(variant - 1) * 1.6f, -3.f, 8.8f, 6.4f, 11);
	fillLocal(loc, np, patchCol);
	np = AnimalEllipse(loc, 3.5f, -9.f, 6.2f, 4.4f, 10);
	fillLocal(loc, np, patchCol);
	np = AnimalEllipse(loc, 10.5f, 0.2f, 4.2f, 3.0f, 9);
	fillLocal(loc, np, patchCol);
	np = AnimalEllipse(loc, -15.5f, -10.f, 3.8f, 2.8f, 9);
	fillLocal(loc, np, patchCol);

	// belly in shade, then the ink outline and a warm rim on the back. Below a
	// certain size the hairline outline is dropped : it turns into wire around a
	// ten pixel animal
	int nsh = AnimalRoundRect(loc, -20.f, -1.f, 13.f, 3.5f, 4.f, 3);
	fillLocal(loc, nsh, ImGui::GetColorU32(ImVec4(coat.x * 0.86f, coat.y * 0.84f, coat.z * 0.82f, 0.75f)));
	if (bDetail)
	{
		strokeLocal(loc, nb, outline, ow);
		dl->AddLine(P(-14.f, -12.4f), P(6.f, -12.9f), ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.30f)), max(0.8f, 1.7f * s));
	}

	// neck : a filled slab from the shoulder down to the head, so the head hangs
	// in front of the chest instead of floating on top of the back. A stroked
	// neck line is exactly what read as a halter before
	float hx = 21.f, hy = 0.5f + graze * 11.f;
	TaperStroke(dl, P(9.f, -9.5f), P(hx - 4.5f, hy - 3.5f), 6.f * s, 4.4f * s, coatCol);

	// head block : a touch taller than wide, the way a cow head sits
	int nh = AnimalRoundRect(loc, hx - 7.5f, hy - 7.5f, hx + 7.5f, hy + 7.5f, 6.5f, 4);
	fillLocal(loc, nh, coatCol);
	// dark cap over the forehead, the way a holstein face is marked
	np = AnimalEllipse(loc, hx + 0.5f, hy - 5.f, 5.0f, 3.0f, 9);
	fillLocal(loc, np, patchCol);
	// no stroke around the head : its back edge lands on the neck and the dark
	// line reads as a halter or a rein strapped across the animal

	// ear sticking out back
	ImVec2 ear[4] = {
		ImVec2(hx - 6.f, hy - 2.5f), ImVec2(hx - 11.f, hy - 5.5f),
		ImVec2(hx - 5.f, hy + 0.5f), ImVec2(hx - 2.5f, hy - 1.f) };
	fillLocal(ear, 4, coatCol);
	// horns : filled tapers, and only once the animal is big enough on screen for
	// them to read as horns instead of as thin straps across the body
	if (bDetail)
	{
		for (int k = 0; k < 2; k++)
		{
			float side = k ? 1.f : -1.f;
			TaperStroke(dl, P(hx + side * 0.5f, hy - 7.f), P(hx + side * 2.6f, hy - 11.6f), 1.5f * s, 0.9f * s, hornCol);
			TaperStroke(dl, P(hx + side * 2.6f, hy - 11.6f), P(hx + side * 6.f, hy - 12.6f), 0.9f * s, 0.45f * s, hornCol);
		}
	}

	// muzzle low on the face, nose and eye on the near side
	int nm = AnimalEllipse(loc, hx + 5.8f, hy + 5.f, 4.6f, 3.4f, 10);
	fillLocal(loc, nm, muzzleCol);
	if (bDetail)
	{
		dl->AddCircleFilled(P(hx + 7.6f, hy + 5.2f), max(0.5f, 1.1f * s), eyeCol, 6);
		dl->AddCircleFilled(P(hx + 1.8f, hy - 2.2f), max(0.8f, 1.7f * s), eyeCol, 8);
		dl->AddCircleFilled(P(hx + 2.4f, hy - 2.8f), max(0.35f, 0.65f * s), glintCol, 6);
	}
}

//-------------------------
// deer, in the same cartoon language as the cattle : slim tan body with a white
// belly and rump, long thin legs, a raised neck, a small head and branching
// antlers, everything wrapped in the same warm ink outline
static void DrawDeer(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float graze, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.28f, 0.20f, 0.14f, 0.92f));
	const float ow = max(0.9f, 1.7f * s);
	const bool bDetail = s > 0.45f;
	// fine markings (spots, eye, antlers) only once the deer is comfortably big
	// on screen : below this they collapse into noise around the head and back
	const bool bFine = s > 0.8f;

	const ImVec4 coat = (variant == 1) ? ImVec4(0.72f, 0.52f, 0.31f, 1.f) : ImVec4(0.64f, 0.45f, 0.27f, 1.f);
	const ImU32 coatCol = ImGui::GetColorU32(coat);
	const ImU32 shadeCol = ImGui::GetColorU32(ImVec4(coat.x * 0.74f, coat.y * 0.72f, coat.z * 0.70f, 1.f));
	const ImU32 creamCol = ImGui::GetColorU32(ImVec4(0.95f, 0.91f, 0.81f, 1.f));
	const ImU32 antlerCol = ImGui::GetColorU32(ImVec4(0.88f, 0.81f, 0.64f, 1.f));
	const ImU32 antlerDim = ImGui::GetColorU32(ImVec4(0.76f, 0.68f, 0.51f, 1.f));
	const ImU32 hoofCol = ImGui::GetColorU32(ImVec4(0.22f, 0.17f, 0.13f, 1.f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.10f, 0.08f, 0.06f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f));
	const ImU32 noseCol = ImGui::GetColorU32(ImVec4(0.28f, 0.20f, 0.16f, 1.f));
	const ImU32 spotCol = ImGui::GetColorU32(ImVec4(1.f, 0.96f, 0.86f, 0.45f));

	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	// small on screen : the deer drops to one flat ink shape. The slim legs, the
	// pale undercoat and the thin antlers all turn into hairs and specks below
	// this size, so a clean silhouette is the only thing that stays readable
	if (s < 0.55f)
	{
		// far away the deer keeps its tan coat, its shaded far legs and the pale
		// tail tip, and only loses the hairlines, the markings and the eyes
		dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 22.5f * s * ys),
			ImVec2(16.f * s, 5.f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.15f)), 0.f, 10);
		const float legX[4] = { -13.f, -7.f, 3.f, 8.5f };
		for (int i = 0; i < 4; i++)
		{
			float lift = 0.5f * sinf(time * 1.9f + phase + (float)i * 1.7f);
			int n = AnimalRoundRect(loc, legX[i] - 1.4f, -1.f + lift, legX[i] + 1.4f, 21.5f + lift, 1.3f, 3);
			fillLocal(loc, n, (i < 2) ? shadeCol : coatCol);
		}
		int nb = AnimalRoundRect(loc, -19.f, -11.f, 10.f, 1.5f, 7.5f, 5);
		fillLocal(loc, nb, coatCol);
		float hx = 15.5f, hy = -20.f + graze * 15.f;
		TaperStroke(dl, P(5.f, -7.5f), P(hx - 1.5f, hy + 3.2f), 3.4f * s, 2.6f * s, coatCol);
		int nh = AnimalRoundRect(loc, hx - 4.6f, hy - 4.2f, hx + 4.6f, hy + 4.2f, 3.6f, 4);
		fillLocal(loc, nh, coatCol);
		// ears and two stub antlers : just enough to say "deer" and not "sheep"
		ImVec2 ear[4] = {
			ImVec2(hx - 1.6f, hy - 3.f), ImVec2(hx - 5.f, hy - 8.2f),
			ImVec2(hx + 0.6f, hy - 3.2f), ImVec2(hx - 2.f, hy - 0.8f) };
		fillLocal(ear, 4, coatCol);
		TaperStroke(dl, P(hx - 1.2f, hy - 3.8f), P(hx - 3.6f, hy - 10.4f), max(0.9f, 1.8f * s), max(0.7f, 1.1f * s), shadeCol);
		TaperStroke(dl, P(hx - 2.2f, hy - 8.4f), P(hx + 1.4f, hy - 11.4f), max(0.8f, 1.3f * s), max(0.6f, 0.9f * s), shadeCol);
		TaperStroke(dl, P(-17.f, -8.5f), P(-18.6f, -2.5f), 1.3f * s, 0.9f * s, coatCol);
		dl->AddCircleFilled(P(-18.8f, -2.8f), max(0.4f, 0.9f * s), creamCol, 6);
		return;
	}

	// contact shadow, tighter than the cattle one
	dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 22.5f * s * ys),
		ImVec2(19.f * s, 6.f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.20f)), 0.f, 12);

	// four slender legs with small dark hooves
	const float legX[4] = { -13.f, -7.f, 3.f, 8.5f };
	for (int i = 0; i < 4; i++)
	{
		bool bFar = (i < 2);
		float lift = 0.5f * sinf(time * 1.9f + phase + (float)i * 1.7f);
		int n = AnimalRoundRect(loc, legX[i] - 1.5f, -1.f + lift, legX[i] + 1.5f, 20.f, 1.4f, 3);
		fillLocal(loc, n, bFar ? shadeCol : coatCol);
		int m = AnimalRoundRect(loc, legX[i] - 1.7f, 19.f + lift, legX[i] + 1.7f, 22.f + lift, 1.1f, 3);
		fillLocal(loc, m, hoofCol);
	}

	// slim barrel. The underside is a tint of the coat, not cream : a light band
	// across a small deer reads as a stripe or as a strap tied around it, which
	// is exactly what a white belly and a white rump patch turned into on screen
	int nb = AnimalRoundRect(loc, -19.f, -11.f, 10.f, 1.5f, 7.5f, 5);
	fillLocal(loc, nb, coatCol);
	if (bDetail)
	{
		int nbl = AnimalRoundRect(loc, -15.f, -3.f, 6.f, 0.5f, 2.5f, 3);
		fillLocal(loc, nbl, ImGui::GetColorU32(ImVec4(min(1.f, coat.x * 1.22f), min(1.f, coat.y * 1.18f), min(1.f, coat.z * 1.12f), 1.f)));
		strokeLocal(loc, nb, outline, ow);
	}

	// short tail, no white patch at the rump any more : just the tail tip
	float tailFlick = sinf(time * 2.2f + phase) * 0.9f;
	TaperStroke(dl, P(-17.f, -8.5f), P(-19.2f, -12.f + tailFlick), 1.2f * s, 0.8f * s, coatCol);
	dl->AddCircleFilled(P(-19.4f, -12.6f + tailFlick), max(0.4f, 0.9f * s), creamCol, 6);
	// pale fawn spots along the back, held back until the deer is large
	if (bFine)
	{
		dl->AddCircleFilled(P(-9.f, -7.5f), max(0.4f, 0.9f * s), spotCol, 6);
		dl->AddCircleFilled(P(-3.5f, -8.f), max(0.4f, 0.9f * s), spotCol, 6);
		dl->AddCircleFilled(P(2.f, -7.2f), max(0.4f, 0.9f * s), spotCol, 6);
	}

	// neck : raised, and it folds down when the deer grazes. Filled, never a
	// stroked line, which used to read as a halter across a small animal
	float hx = 15.5f, hy = -20.f + graze * 15.f;
	TaperStroke(dl, P(5.f, -7.5f), P(hx - 1.5f, hy + 3.2f), 3.4f * s, 2.6f * s, coatCol);

	// head and muzzle
	int nh = AnimalRoundRect(loc, hx - 4.6f, hy - 4.2f, hx + 4.6f, hy + 4.2f, 3.6f, 4);
	fillLocal(loc, nh, coatCol);
	// no stroke around the head either : it is where the "rein" came from
	int nm = AnimalEllipse(loc, hx + 4.f, hy + 1.6f, 2.6f, 2.f, 9);
	fillLocal(loc, nm, creamCol);

	// ears : far one behind in shade, near one in front
	ImVec2 earF[4] = {
		ImVec2(hx - 2.f, hy - 3.f), ImVec2(hx + 1.4f, hy - 8.2f),
		ImVec2(hx + 3.f, hy - 3.4f), ImVec2(hx + 0.4f, hy - 1.4f) };
	fillLocal(earF, 4, shadeCol);
	ImVec2 earN[4] = {
		ImVec2(hx - 1.6f, hy - 3.f), ImVec2(hx - 5.f, hy - 8.6f),
		ImVec2(hx + 0.6f, hy - 3.2f), ImVec2(hx - 2.f, hy - 0.8f) };
	fillLocal(earN, 4, coatCol);

	// antlers : a solid beam with two tines. Only drawn once the deer is big on
	// screen, and always thick enough to read as antler mass : hair thin twigs
	// turned into a tangle of sticks that looked like straps over the animal
	if (bFine)
	{
		for (int k = 0; k < 2; k++)
		{
			float bx = (k == 0) ? -1.2f : 0.8f;
			float by = (k == 0) ? 0.f : 1.1f;
			ImU32 ac = (k == 0) ? antlerCol : antlerDim;
			TaperStroke(dl, P(hx + bx, hy - 3.8f + by), P(hx + bx - 2.2f, hy - 9.6f + by), 2.2f * s, 1.5f * s, ac);
			TaperStroke(dl, P(hx + bx - 2.2f, hy - 9.6f + by), P(hx + bx - 5.4f, hy - 13.4f + by), 1.5f * s, 0.7f * s, ac);
			TaperStroke(dl, P(hx + bx - 1.4f, hy - 7.6f + by), P(hx + bx + 2.6f, hy - 10.8f + by), 1.4f * s, 0.6f * s, ac);
			TaperStroke(dl, P(hx + bx - 3.6f, hy - 11.2f + by), P(hx + bx - 1.6f, hy - 15.4f + by), 1.2f * s, 0.5f * s, ac);
		}
	}

	// eye and nose last of all : at small sizes a single dark dot on a pale head
	// reads better as nothing than as a smudge
	if (bFine)
	{
		dl->AddCircleFilled(P(hx + 1.4f, hy - 1.2f), max(0.7f, 1.5f * s), eyeCol, 8);
		dl->AddCircleFilled(P(hx + 1.9f, hy - 1.8f), max(0.3f, 0.55f * s), glintCol, 6);
		dl->AddCircleFilled(P(hx + 6.2f, hy + 1.6f), max(0.4f, 0.9f * s), noseCol, 6);
	}
}

//-------------------------
// horses, in the same cartoon language as the cattle : tall side view on long
// legs, an arched neck with a mane crest, a long head with a soft muzzle, a
// swishing tail and a contact shadow. Three coats (bay / chestnut / grey) let a
// tile read as a herd instead of a row of copies
static void DrawHorse(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float graze, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.26f, 0.19f, 0.13f, 0.92f));
	const float ow = max(1.f, 1.8f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.8f;

	int v = variant % 3;
	ImVec4 coat, mane;
	if (v == 1) { coat = ImVec4(0.68f, 0.42f, 0.23f, 1.f); mane = ImVec4(0.34f, 0.19f, 0.10f, 1.f); }
	else if (v == 2) { coat = ImVec4(0.63f, 0.60f, 0.56f, 1.f); mane = ImVec4(0.36f, 0.34f, 0.32f, 1.f); }
	else { coat = ImVec4(0.52f, 0.34f, 0.19f, 1.f); mane = ImVec4(0.22f, 0.15f, 0.09f, 1.f); }

	const ImU32 coatCol = ImGui::GetColorU32(coat);
	const ImU32 shadeCol = ImGui::GetColorU32(ImVec4(coat.x * 0.74f, coat.y * 0.72f, coat.z * 0.70f, 1.f));
	const ImU32 maneCol = ImGui::GetColorU32(mane);
	const ImU32 hoofCol = ImGui::GetColorU32(ImVec4(0.22f, 0.18f, 0.15f, 1.f));
	const ImU32 sockCol = ImGui::GetColorU32(ImVec4(0.94f, 0.91f, 0.85f, 1.f));
	const ImU32 muzzleCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.20f, 1.f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.10f, 0.08f, 0.06f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f));

	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	// the head goes down to the grass and comes back up ; the caller cubes the
	// cycle, so the horse keeps its head high most of the time
	const float nod = graze * 24.f;
	const float swish = sinf(time * 1.6f + phase) * 3.1f;
	const float legX[4] = { -15.5f, -9.f, 6.f, 12.f };

	// small on screen : the slim legs and the markings collapse into speckles, so
	// only the flat silhouette, the mane crest and the tail are kept
	if (s < 0.55f)
	{
		dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 24.f * s * ys),
			ImVec2(19.f * s, 5.5f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.16f)), 0.f, 12);
		for (int i = 0; i < 4; i++)
		{
			float lift = 0.4f * sinf(time * 1.9f + phase + (float)i * 1.6f);
			int n = AnimalRoundRect(loc, legX[i] - 1.5f, -1.f + lift, legX[i] + 1.5f, 21.f + lift, 1.4f, 3);
			fillLocal(loc, n, (i < 2) ? shadeCol : coatCol);
		}
		TaperStroke(dl, P(-17.5f, -8.f), P(-22.f, 8.f), max(0.7f, 2.2f * s), max(0.5f, 1.1f * s), maneCol);
		int nb = AnimalRoundRect(loc, -19.f, -12.5f, 10.f, 1.5f, 7.5f, 5);
		fillLocal(loc, nb, coatCol);
		TaperStroke(dl, P(7.f, -10.f), P(13.5f, -21.5f + nod), max(0.9f, 5.2f * s), max(0.7f, 3.4f * s), coatCol);
		int nh = AnimalRoundRect(loc, 11.5f, -27.f + nod, 20.f, -18.5f + nod, 3.f, 4);
		fillLocal(loc, nh, coatCol);
		TaperStroke(dl, P(6.5f, -13.5f), P(13.5f, -23.5f + nod), max(0.7f, 2.6f * s), max(0.5f, 1.4f * s), maneCol);
		return;
	}

	// ground contact
	dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 24.f * s * ys),
		ImVec2(22.f * s, 6.4f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.22f)), 0.f, 14);

	// legs : the far pair in the shadow tone, the near pair in the coat, a white
	// sock on the near fore leg once the leg is thick enough to hold it
	for (int i = 0; i < 4; i++)
	{
		bool bFar = (i < 2);
		float lift = 0.4f * sinf(time * 1.9f + phase + (float)i * 1.6f);
		int n = AnimalRoundRect(loc, legX[i] - 1.7f, -1.f + lift, legX[i] + 1.7f, 20.5f + lift, 1.6f, 3);
		fillLocal(loc, n, bFar ? shadeCol : coatCol);
		if (bDetail && i == 3)
		{
			int sk = AnimalRoundRect(loc, legX[i] - 1.85f, 12.f + lift, legX[i] + 1.85f, 20.f + lift, 1.5f, 3);
			fillLocal(loc, sk, sockCol);
		}
		int m = AnimalRoundRect(loc, legX[i] - 2.f, 19.5f + lift, legX[i] + 2.f, 23.5f + lift, 1.3f, 3);
		fillLocal(loc, m, hoofCol);
	}

	// tail, rooted on the rump and swinging behind the hind legs
	TaperStroke(dl, P(-17.5f, -9.f), P(-22.5f, -0.5f), 2.6f * s, 2.f * s, coatCol);
	TaperStroke(dl, P(-22.5f, -0.5f), P(-21.5f + swish, 9.f), 2.f * s, 1.1f * s, maneCol);

	// barrel, with a haunch and a shoulder so it is not a plain capsule
	int nb = AnimalRoundRect(loc, -19.f, -12.5f, 10.f, 1.5f, 8.f, 5);
	fillLocal(loc, nb, coatCol);
	int nh1 = AnimalEllipse(loc, -8.5f, -5.5f, 7.2f, 7.6f, 12);
	fillLocal(loc, nh1, ImGui::GetColorU32(ImVec4(min(1.f, coat.x * 1.06f), min(1.f, coat.y * 1.06f), min(1.f, coat.z * 1.06f), 1.f)));
	int nh2 = AnimalEllipse(loc, 6.f, -6.f, 5.4f, 6.4f, 11);
	fillLocal(loc, nh2, ImGui::GetColorU32(ImVec4(coat.x * 0.94f, coat.y * 0.92f, coat.z * 0.90f, 1.f)));
	int nsh = AnimalRoundRect(loc, -17.f, -1.f, 9.f, 2.5f, 4.f, 3);
	fillLocal(loc, nsh, ImGui::GetColorU32(ImVec4(coat.x * 0.82f, coat.y * 0.80f, coat.z * 0.78f, 0.75f)));
	if (bDetail)
	{
		// the barrel polygon has been overwritten by the haunch, the shoulder and
		// the belly since it was filled, so it is rebuilt here before stroking :
		// stroking the stale buffer drew a stray line across the flank
		int nbo = AnimalRoundRect(loc, -19.f, -12.5f, 10.f, 1.5f, 8.f, 5);
		strokeLocal(loc, nbo, outline, ow);
		dl->AddLine(P(-13.f, -11.f), P(5.f, -11.6f), ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.28f)), max(0.8f, 1.6f * s));
	}

	// neck : a filled slab rising out of the chest, in front of the barrel, so
	// the head hangs ahead of the shoulder instead of on top of the back
	TaperStroke(dl, P(7.f, -10.f), P(13.5f, -21.5f + nod), 7.4f * s, 5.f * s, coatCol);

	// head, then the jaw running forward and down into the muzzle
	float hx = 16.5f, hy = -23.5f + nod;
	int nhd = AnimalRoundRect(loc, hx - 5.2f, hy - 4.6f, hx + 5.2f, hy + 4.6f, 3.8f, 4);
	fillLocal(loc, nhd, coatCol);
	TaperStroke(dl, P(hx + 2.f, hy + 1.4f), P(hx + 9.5f, hy + 5.f), 3.6f * s, 2.2f * s, coatCol);
	int nm = AnimalEllipse(loc, hx + 9.8f, hy + 5.2f, 2.5f, 2.1f, 10);
	fillLocal(loc, nm, muzzleCol);

	// ears : two small wedges, the far one in shade
	ImVec2 earF[4] = {
		ImVec2(hx - 2.f, hy - 4.f), ImVec2(hx - 0.6f, hy - 9.f),
		ImVec2(hx + 1.6f, hy - 4.2f), ImVec2(hx + 0.4f, hy - 3.f) };
	fillLocal(earF, 4, shadeCol);
	ImVec2 earN[4] = {
		ImVec2(hx - 4.4f, hy - 4.f), ImVec2(hx - 5.6f, hy - 9.2f),
		ImVec2(hx - 3.2f, hy - 4.6f), ImVec2(hx - 2.4f, hy - 3.2f) };
	fillLocal(earN, 4, coatCol);

	// mane : a crest running along the top edge of the neck, a few tufts and a
	// forelock. It has to stay outside the barrel : a crest laid over the back
	// reads as a saddle strap, not as hair
	TaperStroke(dl, P(6.5f, -13.5f), P(13.5f, -23.5f + nod), 3.2f * s, 2.f * s, maneCol);
	if (bDetail)
	{
		for (int k = 0; k < 3; k++)
		{
			float u = (float)k / 2.f;
			float bx = 6.5f + 7.f * u;
			float by = -13.5f - 10.f * u + nod * u;
			TaperStroke(dl, P(bx, by), P(bx - 3.6f, by - 3.6f), 1.5f * s, 0.4f * s, maneCol);
		}
		TaperStroke(dl, P(hx - 4.6f, hy - 4.4f), P(hx + 0.5f, hy - 7.4f), 2.f * s, 0.6f * s, maneCol);
	}

	// eye and nostril last : at two pixels a single dark dot reads better as
	// nothing than as a smudge
	if (bDetail)
	{
		dl->AddCircleFilled(P(hx + 1.4f, hy - 0.6f), max(0.8f, 1.5f * s), eyeCol, 8);
		dl->AddCircleFilled(P(hx + 10.8f, hy + 5.f), max(0.4f, 0.9f * s), eyeCol, 6);
		if (bFine)
			dl->AddCircleFilled(P(hx + 1.9f, hy - 1.2f), max(0.3f, 0.6f * s), glintCol, 6);
	}
}

//-------------------------
// beavers on a furs tile : same chunky side view as the cattle, with the flat
// paddle tail, the round ears and the chisel teeth that make a beaver a beaver.
// Each animal works its own small log and throws wood chips while it chews
static void DrawBeaver(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float gnaw, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.24f, 0.17f, 0.12f, 0.92f));
	const float ow = max(0.9f, 1.7f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.8f;

	ImVec4 coat = (variant == 1) ? ImVec4(0.50f, 0.35f, 0.24f, 1.f) : ImVec4(0.42f, 0.29f, 0.19f, 1.f);
	const ImU32 coatCol = ImGui::GetColorU32(coat);
	const ImU32 shadeCol = ImGui::GetColorU32(ImVec4(coat.x * 0.74f, coat.y * 0.72f, coat.z * 0.70f, 1.f));
	const ImU32 bellyCol = ImGui::GetColorU32(ImVec4(0.64f, 0.51f, 0.36f, 1.f));
	const ImU32 tailCol = ImGui::GetColorU32(ImVec4(0.30f, 0.21f, 0.15f, 1.f));
	const ImU32 tailLine = ImGui::GetColorU32(ImVec4(0.20f, 0.14f, 0.10f, 0.75f));
	const ImU32 woodCol = ImGui::GetColorU32(ImVec4(0.56f, 0.41f, 0.25f, 1.f));
	const ImU32 woodEnd = ImGui::GetColorU32(ImVec4(0.79f, 0.66f, 0.44f, 1.f));
	const ImU32 toothCol = ImGui::GetColorU32(ImVec4(0.99f, 0.96f, 0.88f, 1.f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.10f, 0.08f, 0.06f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f));

	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	// chewing comes in nibbles : the head nods fast while the teeth work, then
	// the animal holds still with its head up between bursts
	const float nib = sinf(time * 9.f + phase) * gnaw;
	const float nod = gnaw * 1.6f + nib * 0.8f;

	// small on screen : paddle tail, hunched body and head, nothing else
	if (s < 0.55f)
	{
		dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 13.f * s * ys),
			ImVec2(16.f * s, 5.f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.15f)), 0.f, 10);
		int nt = AnimalEllipse(loc, -14.f, 8.f, 8.f, 2.8f, 10);
		fillLocal(loc, nt, tailCol);
		int nb = AnimalEllipse(loc, -2.f, 2.f, 9.f, 7.5f, 11);
		fillLocal(loc, nb, coatCol);
		int nh = AnimalEllipse(loc, 10.f, -3.f + nod, 5.4f, 5.f, 10);
		fillLocal(loc, nh, coatCol);
		return;
	}

	// contact shadow
	dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 13.f * s * ys),
		ImVec2(18.f * s, 5.2f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.20f)), 0.f, 12);

	// flat paddle tail laid on the ground behind the rump, overlapping the body
	// so it is clearly attached and not a separate shape beside the animal
	dl->AddEllipseFilled(P(-13.5f, 7.6f), ImVec2(8.4f * s, 2.7f * s), tailCol, -0.20f * dir, 12);
	if (bDetail)
	{
		for (int k = 0; k < 3; k++)
			dl->AddLine(P(-18.f + 3.6f * (float)k, 5.4f + 0.9f * (float)k),
				P(-19.f + 3.6f * (float)k, 9.6f + 0.4f * (float)k), tailLine, max(0.4f, 0.8f * s));
	}

	// hind feet planted on the ground, the far one in shade
	int nf1 = AnimalEllipse(loc, -5.f, 12.f, 5.f, 2.2f, 10);
	fillLocal(loc, nf1, shadeCol);
	int nf2 = AnimalEllipse(loc, 1.f, 12.4f, 4.6f, 2.f, 10);
	fillLocal(loc, nf2, coatCol);

	// hunched body and the pale belly under the chin
	int nb = AnimalEllipse(loc, -2.f, 2.f, 9.f, 7.6f, 14);
	fillLocal(loc, nb, coatCol);
	int nbe = AnimalEllipse(loc, 1.f, 4.f, 5.2f, 4.6f, 12);
	fillLocal(loc, nbe, bellyCol);
	if (bDetail)
	{
		// rebuilt before stroking : the body buffer was overwritten by the belly
		int nbo = AnimalEllipse(loc, -2.f, 2.f, 9.f, 7.6f, 14);
		strokeLocal(loc, nbo, outline, ow);
	}

	// the branch it is working on, thin so it reads as a branch, not a trough
	int nl = AnimalRoundRect(loc, 11.8f, 2.4f, 31.f, 8.4f, 2.2f, 3);
	fillLocal(loc, nl, woodCol);
	int ne = AnimalEllipse(loc, 30.f, 5.4f, 2.2f, 2.6f, 9);
	fillLocal(loc, ne, woodEnd);
	if (bDetail)
	{
		ImVec2 notch[3] = { ImVec2(12.f, 2.6f), ImVec2(16.f, 5.4f), ImVec2(12.f, 8.2f) };
		fillLocal(notch, 3, woodEnd);
		dl->AddLine(P(22.f, 3.6f), P(29.f, 3.6f), ImGui::GetColorU32(ImVec4(0.38f, 0.27f, 0.16f, 0.8f)), max(0.4f, 1.1f * s));
	}

	// head sitting on the shoulder, nodding with every bite
	float hx = 10.5f, hy = -3.f + nod;
	TaperStroke(dl, P(1.f, -3.f), P(hx - 2.5f, hy + 1.5f), 5.6f * s, 4.2f * s, coatCol);
	int nhd = AnimalRoundRect(loc, hx - 4.6f, hy - 5.2f, hx + 4.6f, hy + 4.2f, 4.2f, 4);
	fillLocal(loc, nhd, coatCol);
	// round ear on top of the head
	int near1 = AnimalEllipse(loc, hx - 2.2f, hy - 5.4f, 2.3f, 1.9f, 9);
	fillLocal(loc, near1, coatCol);
	if (bDetail)
	{
		int nei = AnimalEllipse(loc, hx - 2.2f, hy - 5.4f, 1.f, 0.8f, 8);
		fillLocal(loc, nei, shadeCol);
	}
	// nose on the front of the muzzle
	int nn = AnimalEllipse(loc, hx + 3.6f, hy + 0.6f, 2.2f, 1.9f, 10);
	fillLocal(loc, nn, shadeCol);
	// front paw resting on top of the branch
	int npw = AnimalEllipse(loc, hx + 2.4f, 3.2f, 2.4f, 1.9f, 9);
	fillLocal(loc, npw, coatCol);
	// chisel teeth biting into the chewed notch
	if (bDetail)
	{
		int t1 = AnimalRoundRect(loc, hx + 1.6f, hy + 3.4f, hx + 2.5f, hy + 6.6f, 0.4f, 1);
		fillLocal(loc, t1, toothCol);
		int t2 = AnimalRoundRect(loc, hx + 2.8f, hy + 3.4f, hx + 3.7f, hy + 6.6f, 0.4f, 1);
		fillLocal(loc, t2, toothCol);
	}
	dl->AddCircleFilled(P(hx + 1.4f, hy - 2.4f), max(0.6f, 1.3f * s), eyeCol, 8);
	if (bFine)
		dl->AddCircleFilled(P(hx + 1.8f, hy - 2.9f), max(0.3f, 0.5f * s), glintCol, 6);

	// wood chips thrown out of the notch while it chews
	for (int k = 0; k < 3; k++)
	{
		float u = fmodf(time * 1.1f + (float)k * 0.33f + phase * 0.17f, 1.f);
		float cx = pos.x + dir * (14.f + 9.f * u) * s;
		float cy = pos.y + (1.f - 11.f * u + 15.f * u * u) * s;
		dl->AddCircleFilled(ImVec2(cx, cy), max(0.4f, 1.1f * s * (1.f - 0.5f * u)),
			ImGui::GetColorU32(ImVec4(0.84f, 0.74f, 0.55f, 0.85f * (1.f - u))), 5);
	}
}

//-------------------------
// wild boar on a truffle tile : the animal that actually finds truffles, built
// with the cattle recipe (ink outline, flat coat, contact shadow) but with the
// low wedge head, the bristly back and the tusks of a boar. It ploughs its snout
// into the soil in bursts and kicks dirt out behind
static void DrawBoar(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float root, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.22f, 0.15f, 0.11f, 0.92f));
	const float ow = max(1.f, 1.8f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.8f;

	ImVec4 coat = (variant == 1) ? ImVec4(0.58f, 0.41f, 0.32f, 1.f) : ImVec4(0.42f, 0.31f, 0.23f, 1.f);
	const ImU32 coatCol = ImGui::GetColorU32(coat);
	const ImU32 shadeCol = ImGui::GetColorU32(ImVec4(coat.x * 0.72f, coat.y * 0.70f, coat.z * 0.68f, 1.f));
	const ImU32 backCol = ImGui::GetColorU32(ImVec4(0.24f, 0.17f, 0.13f, 1.f));
	const ImU32 snoutCol = ImGui::GetColorU32(ImVec4(0.62f, 0.45f, 0.41f, 1.f));
	const ImU32 tuskCol = ImGui::GetColorU32(ImVec4(0.97f, 0.94f, 0.84f, 1.f));
	const ImU32 hoofCol = ImGui::GetColorU32(ImVec4(0.20f, 0.15f, 0.12f, 1.f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.09f, 0.07f, 0.05f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f));

	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	// the snout goes into the ground on each dig, then the head lifts to chew :
	// the dip is large because rooting is the whole point of the animal here
	const float nod = root * 12.f;
	const float legX[4] = { -14.f, -7.5f, 2.5f, 8.f };

	// small on screen : one flat boar shape, head included
	if (s < 0.55f)
	{
		dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 17.f * s * ys),
			ImVec2(18.f * s, 5.5f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.16f)), 0.f, 12);
		for (int i = 0; i < 4; i++)
		{
			float lift = 0.4f * sinf(time * 1.8f + phase + (float)i * 1.5f);
			int n = AnimalRoundRect(loc, legX[i] - 2.f, 0.f + lift, legX[i] + 2.f, 16.f + lift, 1.8f, 3);
			fillLocal(loc, n, (i < 2) ? shadeCol : coatCol);
		}
		int nb = AnimalRoundRect(loc, -18.f, -12.f, 8.f, 2.f, 8.f, 5);
		fillLocal(loc, nb, coatCol);
		TaperStroke(dl, P(6.f, -9.f), P(13.f, -7.f + nod), max(1.f, 6.4f * s), max(0.8f, 4.6f * s), coatCol);
		int nh = AnimalRoundRect(loc, 11.f, -11.5f + nod, 19.f, -2.f + nod, 4.f, 4);
		fillLocal(loc, nh, coatCol);
		TaperStroke(dl, P(17.f, -4.5f + nod), P(23.5f, 1.f + nod), max(0.7f, 3.2f * s), max(0.5f, 2.2f * s), coatCol);
		return;
	}

	// ground contact
	dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 17.f * s * ys),
		ImVec2(19.5f * s, 6.f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.22f)), 0.f, 14);

	// short, heavy legs : everything about a boar is closer to the ground than a
	// cow, so the legs stay short and the hooves small
	for (int i = 0; i < 4; i++)
	{
		bool bFar = (i < 2);
		float lift = 0.4f * sinf(time * 1.8f + phase + (float)i * 1.5f);
		int n = AnimalRoundRect(loc, legX[i] - 2.4f, 0.f + lift, legX[i] + 2.4f, 15.f + lift, 2.2f, 3);
		fillLocal(loc, n, bFar ? shadeCol : coatCol);
		int m = AnimalRoundRect(loc, legX[i] - 2.6f, 14.5f + lift, legX[i] + 2.6f, 17.5f + lift, 1.4f, 3);
		fillLocal(loc, m, hoofCol);
	}

	// short curled tail behind the rump
	TaperStroke(dl, P(-18.f, -8.f), P(-22.5f, -5.5f), 1.8f * s, 1.2f * s, coatCol);
	int ncur = AnimalEllipse(loc, -23.2f, -4.6f, 1.5f, 1.5f, 8);
	fillLocal(loc, ncur, coatCol);

	// barrel, heavy haunch and the bristly ridge along the back
	int nb = AnimalRoundRect(loc, -18.f, -12.f, 8.f, 2.f, 8.f, 5);
	fillLocal(loc, nb, coatCol);
	int nh = AnimalEllipse(loc, -8.f, -5.f, 7.f, 7.4f, 12);
	fillLocal(loc, nh, coatCol);
	if (bDetail)
	{
		for (int k = 0; k < 5; k++)
		{
			float x0 = -16.f + 5.2f * (float)k;
			ImVec2 spike[3] = { ImVec2(x0, -10.5f), ImVec2(x0 + 1.9f, -14.6f - 0.7f * (float)(k % 2)), ImVec2(x0 + 3.8f, -10.2f) };
			fillLocal(spike, 3, backCol);
		}
	}
	int nsh = AnimalRoundRect(loc, -16.f, -1.f, 7.f, 2.5f, 4.f, 3);
	fillLocal(loc, nsh, ImGui::GetColorU32(ImVec4(coat.x * 0.80f, coat.y * 0.78f, coat.z * 0.76f, 0.75f)));
	if (bDetail)
		strokeLocal(loc, nb, outline, ow);

	// low wedge head, dropped into the soil while rooting
	TaperStroke(dl, P(3.f, -9.f), P(12.f, -6.5f + nod), 8.f * s, 6.4f * s, coatCol);
	float hx = 14.f, hy = -6.5f + nod;
	int nhd = AnimalRoundRect(loc, hx - 4.5f, hy - 4.8f, hx + 4.2f, hy + 4.4f, 4.f, 4);
	fillLocal(loc, nhd, coatCol);
	// pointed ear standing up off the skull
	ImVec2 ear[3] = { ImVec2(hx - 4.f, hy - 3.4f), ImVec2(hx - 2.2f, hy - 8.6f), ImVec2(hx + 0.6f, hy - 3.6f) };
	fillLocal(ear, 3, coatCol);
	// snout : a wedge running forward and down, tipped with the rooting disc
	TaperStroke(dl, P(hx + 2.5f, hy + 1.5f), P(hx + 9.f, hy + 6.5f), 4.6f * s, 3.2f * s, coatCol);
	int ns = AnimalEllipse(loc, hx + 9.6f, hy + 6.8f, 2.9f, 2.4f, 10);
	fillLocal(loc, ns, snoutCol);
	if (bFine)
	{
		dl->AddCircleFilled(P(hx + 9.2f, hy + 6.2f), max(0.35f, 0.7f * s), eyeCol, 6);
		dl->AddCircleFilled(P(hx + 10.2f, hy + 6.2f), max(0.35f, 0.7f * s), eyeCol, 6);
	}
	// tusks, curving up out of the lower jaw
	if (bDetail)
	{
		TaperStroke(dl, P(hx + 6.6f, hy + 6.4f), P(hx + 10.6f, hy + 2.8f), 1.5f * s, 0.5f * s, tuskCol);
	}

	// eye, high on the head, with the glint only at the largest sizes
	dl->AddCircleFilled(P(hx + 1.2f, hy - 1.2f), max(0.7f, 1.4f * s), eyeCol, 8);
	if (bFine)
		dl->AddCircleFilled(P(hx + 1.7f, hy - 1.8f), max(0.3f, 0.55f * s), glintCol, 6);

	// dirt kicked out from under the snout while it digs
	for (int k = 0; k < 3; k++)
	{
		float u = fmodf(time * 1.3f + (float)k * 0.33f + phase * 0.21f, 1.f);
		float cx = pos.x + dir * (hx + 6.f - 10.f * u) * s;
		float cy = pos.y + (hy + 7.f - 10.f * u + 14.f * u * u) * s;
		dl->AddCircleFilled(ImVec2(cx, cy), max(0.4f, 1.3f * s * (1.f - 0.5f * u)),
			ImGui::GetColorU32(ImVec4(0.42f, 0.31f, 0.20f, 0.8f * root * (1.f - u))), 5);
	}
}

//-------------------------
// penguins on a penguins tile : the upright egg silhouette, black back and white
// belly, orange bill and feet, inked like the cattle. They do not walk far, they
// rock from foot to foot and flap, which is how a penguin actually moves
static void DrawPenguin(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float waddle, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.09f, 0.09f, 0.12f, 0.90f));
	const float ow = max(0.6f, 1.3f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.8f;

	ImVec4 back = (variant == 1) ? ImVec4(0.44f, 0.46f, 0.50f, 1.f) : ImVec4(0.18f, 0.19f, 0.23f, 1.f);
	const ImU32 backCol = ImGui::GetColorU32(back);
	const ImU32 backShade = ImGui::GetColorU32(ImVec4(back.x * 0.72f, back.y * 0.72f, back.z * 0.76f, 1.f));
	const ImU32 bellyCol = ImGui::GetColorU32(ImVec4(0.96f, 0.95f, 0.91f, 1.f));
	const ImU32 bellyShade = ImGui::GetColorU32(ImVec4(0.85f, 0.85f, 0.84f, 1.f));
	const ImU32 beakCol = ImGui::GetColorU32(ImVec4(0.95f, 0.62f, 0.16f, 1.f));
	const ImU32 footCol = ImGui::GetColorU32(ImVec4(0.90f, 0.56f, 0.16f, 1.f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.08f, 0.07f, 0.06f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.9f));

	// the waddle leans the whole bird : the offset is added in screen space, so it
	// does not flip with the facing direction
	const float lean = waddle * 1.7f;
	const ImVec2 base(pos.x + lean * s, pos.y);
	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(base.x + dir * x * s, base.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	const float flap = sinf(time * 4.2f + phase) * 1.6f;
	const float step = waddle * 1.3f;

	// small on screen : black egg, white front and the bill, nothing else
	if (s < 0.55f)
	{
		dl->AddEllipseFilled(ImVec2(pos.x, pos.y + 6.5f * s * ys),
			ImVec2(8.f * s, 3.f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.15f)), 0.f, 10);
		int nb = AnimalEllipse(loc, 0.f, -6.f, 7.f, 11.f, 12);
		fillLocal(loc, nb, backCol);
		int nbe = AnimalEllipse(loc, 1.8f, -6.f, 4.6f, 8.6f, 11);
		fillLocal(loc, nbe, bellyCol);
		ImVec2 beak[3] = { ImVec2(4.f, -8.f), ImVec2(4.f, -5.f), ImVec2(9.f, -6.5f) };
		fillLocal(beak, 3, beakCol);
		return;
	}

	// contact shadow
	dl->AddEllipseFilled(ImVec2(base.x, base.y + 6.5f * s * ys),
		ImVec2(9.f * s, 3.4f * s * ys), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.20f)), 0.f, 12);

	// webbed feet, shifting under the waddle, right under the body egg
	for (int k = 0; k < 2; k++)
	{
		float fx = (k == 0) ? (-1.4f + step) : (2.2f - step);
		int nf = AnimalEllipse(loc, fx, 5.4f + 0.3f * (float)k, 3.2f, 1.7f, 9);
		fillLocal(loc, nf, footCol);
	}

	// stubby tail at the back, then the body egg and the head
	ImVec2 tail[3] = { ImVec2(-5.6f, -1.f), ImVec2(-9.6f, 4.6f), ImVec2(-4.6f, 6.f) };
	fillLocal(tail, 3, backCol);
	int nb = AnimalEllipse(loc, 0.f, -7.f, 7.4f, 11.4f, 14);
	fillLocal(loc, nb, backCol);
	int nhd = AnimalEllipse(loc, 0.2f, -19.2f, 6.0f, 6.2f, 12);
	fillLocal(loc, nhd, backCol);
	// white front : chest and belly, kept inset so the black back stays a rim
	int nbe = AnimalEllipse(loc, 1.9f, -6.6f, 5.2f, 8.8f, 12);
	fillLocal(loc, nbe, bellyCol);
	int nbs = AnimalEllipse(loc, 1.4f, 0.6f, 4.2f, 2.4f, 10);
	fillLocal(loc, nbs, bellyShade);
	// white cheek patch, then the orange bill
	int nch = AnimalEllipse(loc, 2.4f, -19.1f, 3.5f, 3.7f, 11);
	fillLocal(loc, nch, bellyCol);
	ImVec2 beak[3] = { ImVec2(4.2f, -20.8f), ImVec2(4.2f, -17.4f), ImVec2(9.8f, -19.f) };
	fillLocal(beak, 3, beakCol);
	if (bDetail)
	{
		// rebuilt before stroking : the body buffer was overwritten by the belly,
		// the head and the cheek patch
		int nbo = AnimalEllipse(loc, 0.f, -7.f, 7.4f, 11.4f, 14);
		strokeLocal(loc, nbo, outline, ow);
	}

	// flipper, beating against the flank
	TaperStroke(dl, P(3.4f, -13.6f), P(6.2f + flap, -3.6f), 2.6f * s, 1.3f * s, backShade);

	// eye on the white cheek, glint only when the bird is big on screen
	dl->AddCircleFilled(P(2.6f, -21.2f), max(0.6f, 1.2f * s), eyeCol, 8);
	if (bFine)
		dl->AddCircleFilled(P(3.0f, -21.7f), max(0.3f, 0.5f * s), glintCol, 6);
}

//-------------------------
// sea fish on a fish tile : a small school, drawn side on like the cattle so the
// silhouette still reads at two pixels. Fusiform body, forked tail, dorsal and
// pectoral fins, a gill arc and a round eye, flat colour inside the same warm
// ink edge. The tail beats first and the body follows a beat later : that
// travelling wave is how a real fish swims, and it is what makes the shoal look
// alive instead of sliding across the water
static void DrawFish(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float swim, int variant)
{
	if (s <= 0.02f)
		return;

	// flat cartoon fish : one solid coat, one thin ink line, a long streamlined
	// body. Nothing is shaded and no scales are drawn, because a school has to
	// read as a stripe of colour on the map rather than as a picture of a fish
	ImVec4 coat;
	if (variant == 1)
		coat = ImVec4(0.42f, 0.66f, 0.55f, 1.f);       // green
	else if (variant == 2)
		coat = ImVec4(0.94f, 0.56f, 0.30f, 1.f);       // orange
	else
		coat = ImVec4(0.40f, 0.62f, 0.80f, 1.f);       // blue

	const ImU32 bodyCol = ImGui::GetColorU32(coat);
	const ImU32 ink = ImGui::GetColorU32(ImVec4(coat.x * 0.40f, coat.y * 0.42f, coat.z * 0.48f, 0.92f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.12f, 0.13f, 0.15f, 0.96f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f));
	const float ow = max(0.5f, 0.9f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.80f;

	ImVec2 scr[32];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	const float amp = 0.35f + 0.65f * swim;
	const float beat = sinf(time * 3.0f + phase);
	const float bob = sinf(time * 1.2f + phase) * 1.1f;
	// the swim wave travels head to tail and the peduncle swings the widest, so
	// the body moves as one long line instead of a rigid cut out
	auto W = [&](float x, float y)
	{
		const float k = 0.55f - x * 0.055f;
		return ImVec2(x, y + bob + sinf(time * 3.0f + phase - x * 0.17f) * 1.5f * amp * k);
	};
	auto PW = [&](float x, float y) { ImVec2 w = W(x, y); return P(w.x, w.y); };

	// water shadow : flat and cool, it only separates the fish from the tile
	dl->AddEllipseFilled(ImVec2(pos.x + dir * 1.f * s, pos.y + 6.2f * s * ys),
		ImVec2(12.f * s, 2.8f * s * ys), ImGui::GetColorU32(ImVec4(0.02f, 0.07f, 0.11f, 0.18f)), 0.f, 12);

	// a forked tail, a small dorsal and anal fin, one pectoral blade : the
	// fewest shapes that still say "fish"
	const float tailSw = beat * 3.4f * amp;
	ImVec2 tailU[3] = { W(-11.0f, -1.2f), W(-17.8f, -6.2f + tailSw), W(-14.6f, 0.f) };
	ImVec2 tailL[3] = { W(-11.0f, 1.2f), W(-17.8f, 6.2f + tailSw), W(-14.6f, 0.f) };
	ImVec2 dorsal[3] = { W(2.8f, -5.2f), W(-0.6f, -7.8f + tailSw * 0.2f), W(-3.8f, -4.8f) };
	ImVec2 anal[3] = { W(-2.4f, 4.6f), W(-5.4f, 6.8f), W(-7.6f, 4.2f) };
	ImVec2 pec[3] = { W(7.2f, 2.0f), W(3.8f, 3.6f), W(5.4f, 0.9f) };
	// body : a long lens, pointed snout, narrow peduncle
	ImVec2 body[9] = {
		W(14.2f, 0.f), W(10.0f, -3.9f), W(3.0f, -5.6f), W(-5.0f, -3.8f), W(-10.8f, -1.2f),
		W(-10.8f, 1.2f), W(-5.0f, 3.8f), W(3.0f, 5.6f), W(10.0f, 3.9f) };

	fillLocal(tailU, 3, bodyCol);
	fillLocal(tailL, 3, bodyCol);
	fillLocal(dorsal, 3, bodyCol);
	fillLocal(anal, 3, bodyCol);
	fillLocal(body, 9, bodyCol);
	fillLocal(pec, 3, bodyCol);

	if (bDetail)
	{
		strokeLocal(tailU, 3, ink, ow);
		strokeLocal(tailL, 3, ink, ow);
		strokeLocal(dorsal, 3, ink, ow);
		strokeLocal(anal, 3, ink, ow);
		strokeLocal(body, 9, ink, ow);
		strokeLocal(pec, 3, ink, ow);
		// mouth : the one extra line that turns the shape into a face
		dl->AddLine(PW(13.6f, 0.9f), PW(12.2f, 1.5f), ink, max(0.4f, 0.9f * s));
	}
	// eye, carried high and forward the way a cartoon fish wears it
	dl->AddCircleFilled(PW(10.4f, -1.8f), max(0.6f, 1.25f * s), eyeCol, 10);
	if (bFine)
		dl->AddCircleFilled(PW(10.7f, -2.25f), max(0.3f, 0.45f * s), glintCol, 6);
}

//-------------------------
// crab on a crab tile : seen from above, which is how a crab actually presents
// itself on a beach. Serrated carapace, eight jointed walking legs in a
// metachronal shuffle, two arms carried in front with pincers that open and
// shut, eyestalks and a cool shadow in the wet sand
static void DrawCrab(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float scuttle, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.24f, 0.14f, 0.10f, 0.90f));
	const float ow = max(0.5f, 1.2f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.80f;

	ImVec4 shellV, clawV, legV;
	if (variant == 1)
	{
		shellV = ImVec4(0.68f, 0.51f, 0.31f, 1.f);   // sand crab
		clawV = ImVec4(0.84f, 0.70f, 0.48f, 1.f);
		legV = ImVec4(0.58f, 0.43f, 0.25f, 1.f);
	}
	else
	{
		shellV = ImVec4(0.84f, 0.28f, 0.17f, 1.f);   // red rock crab
		clawV = ImVec4(0.95f, 0.45f, 0.24f, 1.f);
		legV = ImVec4(0.73f, 0.24f, 0.15f, 1.f);
	}
	const ImU32 shellCol = ImGui::GetColorU32(shellV);
	const ImU32 shellShade = ImGui::GetColorU32(ImVec4(shellV.x * 0.76f, shellV.y * 0.72f, shellV.z * 0.70f, 1.f));
	const ImU32 shellLight = ImGui::GetColorU32(ImVec4(shellV.x + (1.f - shellV.x) * 0.42f,
		shellV.y + (1.f - shellV.y) * 0.38f, shellV.z + (1.f - shellV.z) * 0.34f, 0.85f));
	const ImU32 clawCol = ImGui::GetColorU32(clawV);
	const ImU32 clawShade = ImGui::GetColorU32(ImVec4(clawV.x * 0.80f, clawV.y * 0.76f, clawV.z * 0.74f, 1.f));
	const ImU32 legCol = ImGui::GetColorU32(legV);
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.09f, 0.08f, 0.08f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.90f));

	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};

	// seen from above, so the animal lies flat : the shell is squashed by the
	// tile tilt but keeps its own proportions, like the turtle and the whale
	const float ky = 0.62f + 0.38f * ys;
	const float bob = sinf(time * 9.0f + phase) * 0.45f;

	// shadow in the sand
	dl->AddEllipseFilled(P(0.5f, 5.6f * ky), ImVec2(15.5f * s, 5.2f * s * ky),
		ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.17f)), 0.f, 14);

	if (s < 0.55f)
	{
		for (int side = 0; side < 2; side++)
		{
			float sy = side ? 1.f : -1.f;
			for (int i = 0; i < 3; i++)
			{
				float ax = -6.0f + (float)i * 5.0f;
				TaperStroke(dl, P(ax, sy * 6.0f * ky), P(ax + 2.0f, sy * 15.0f * ky), 1.7f * s, 1.1f * s, legCol);
			}
		}
		dl->AddEllipseFilled(P(0.f, bob), ImVec2(13.2f * s, 9.4f * s * ky), shellCol, 0.f, 14);
		dl->AddEllipseFilled(P(11.4f, -4.6f * ky), ImVec2(4.2f * s, 3.2f * s * ky), clawCol, 0.f, 10);
		dl->AddEllipseFilled(P(11.4f, 4.6f * ky), ImVec2(4.2f * s, 3.2f * s * ky), clawCol, 0.f, 10);
		return;
	}

	// eight walking legs, two joints each. The pairs move in sequence from back
	// to front instead of all at once, which is why a crab looks like it glides
	for (int side = 0; side < 2; side++)
	{
		float sy = side ? 1.f : -1.f;
		for (int i = 0; i < 4; i++)
		{
			float ax = -8.0f + (float)i * 4.6f;
			float wob = sinf(time * 9.5f + phase + (float)i * 1.15f + (float)side * 0.6f)
				* 1.5f * (0.35f + 0.65f * scuttle);
			ImVec2 hip = P(ax * 0.85f, sy * 6.6f * ky);
			ImVec2 knee = P(ax + 1.4f, sy * (12.4f + wob) * ky);
			ImVec2 toe = P(ax + 3.2f, sy * (18.2f + wob * 1.6f) * ky);
			// the far side sits in the shade so the legs stay separated
			ImU32 col = (side == 0) ? legCol : clawShade;
			TaperStroke(dl, hip, knee, 2.3f * s, 1.5f * s, col);
			TaperStroke(dl, knee, toe, 1.5f * s, 0.85f * s, col);
		}
	}

	// carapace : a wide oval, darker rim, serrated front edge and a sheen
	dl->AddEllipseFilled(P(-0.4f, 1.2f * ky + bob), ImVec2(14.4f * s, 10.2f * s * ky), shellShade, 0.f, 16);
	dl->AddEllipseFilled(P(0.f, bob), ImVec2(13.2f * s, 9.3f * s * ky), shellCol, 0.f, 16);
	dl->AddEllipseFilled(P(-3.6f, -2.6f * ky + bob), ImVec2(6.8f * s, 4.2f * s * ky), shellLight, -0.22f, 12);
	for (int i = 0; i < 3; i++)
	{
		float tx = 9.6f + (float)i * 1.6f;
		ImVec2 tooth[3] = { ImVec2(tx, (-3.4f + (float)i * 3.2f) * ky + bob),
			ImVec2(tx + 3.2f, (-2.4f + (float)i * 3.2f) * ky + bob),
			ImVec2(tx, (-1.2f + (float)i * 3.2f) * ky + bob) };
		fillLocal(tooth, 3, shellShade);
	}
	if (bDetail)
	{
		dl->AddEllipse(P(0.f, bob), ImVec2(13.2f * s, 9.3f * s * ky), outline, 0.f, 16, ow);
		// two carapace grooves, the mark that separates a crab from a beetle
		dl->AddLine(P(-2.0f, -7.4f * ky + bob), P(1.0f, 6.8f * ky + bob), shellShade, max(0.4f, 1.0f * s));
		dl->AddLine(P(3.6f, -6.4f * ky + bob), P(5.8f, 5.4f * ky + bob), shellShade, max(0.4f, 0.9f * s));
	}

	// claws : carried in front, one raised now and then, pincers opening on a
	// slow beat so they read as claws and not as mittens
	for (int side = 0; side < 2; side++)
	{
		float sy = side ? 1.f : -1.f;
		float raise = max(0.f, sinf(time * 1.6f + phase + (float)side * 1.3f)) * 1.7f;
		float snap = 0.30f + 1.10f * (0.5f + 0.5f * sinf(time * 3.2f + phase + (float)side * 0.9f));
		ImVec2 arm0 = P(9.4f, sy * 5.0f * ky);
		ImVec2 arm1 = P(15.0f, sy * (8.2f * ky) - raise);
		ImVec2 wrist = P(19.0f, sy * (7.4f * ky) - raise);
		TaperStroke(dl, arm0, arm1, 3.2f * s, 2.4f * s, clawCol);
		TaperStroke(dl, arm1, wrist, 2.4f * s, 2.0f * s, clawCol);
		// palm
		ImVec2 palm = P(21.2f, sy * (7.4f * ky) - raise);
		dl->AddEllipseFilled(palm, ImVec2(4.0f * s, 3.1f * s), clawCol,
			dir * sy * 0.25f, 12);
		// fixed and movable finger
		ImVec2 f0 = P(23.6f, sy * (6.2f * ky) - raise);
		ImVec2 f1 = P(26.4f + snap * 0.5f, sy * (4.6f * ky) - raise);
		ImVec2 g0 = P(23.6f, sy * (8.6f * ky) - raise);
		ImVec2 g1 = P(26.4f - snap * 0.4f, sy * (10.4f * ky) - raise - snap * 0.55f * s);
		TaperStroke(dl, f0, f1, 1.9f * s, 0.8f * s, clawShade);
		TaperStroke(dl, g0, g1, 1.9f * s, 0.8f * s, clawShade);
		if (bDetail)
			dl->AddEllipse(palm, ImVec2(4.0f * s, 3.1f * s), outline, dir * sy * 0.25f, 12, max(0.4f, 1.0f * s));
	}

	// eyestalks with a dark bead on top, and the glint only when there is room
	for (int side = 0; side < 2; side++)
	{
		float sy = side ? 1.f : -1.f;
		ImVec2 e0 = P(10.6f, sy * 2.6f * ky);
		ImVec2 e1 = P(13.8f, sy * 2.1f * ky - 0.7f);
		TaperStroke(dl, e0, e1, 1.5f * s, 1.2f * s, shellShade);
		dl->AddCircleFilled(e1, max(0.7f, 1.8f * s), eyeCol, 10);
		if (bFine)
			dl->AddCircleFilled(ImVec2(e1.x + 0.5f * s, e1.y - 0.5f * s), max(0.3f, 0.6f * s), glintCol, 6);
	}
}

//-------------------------
// whale on a whales tile : the back rolls out of the water, blows, and slides
// under again. Blunt rostrum, falcate dorsal fin, long pectoral flippers and
// flukes that come up last on the dive, with the pale mottling baleen whales
// actually carry and a ring of foam where the body breaks the surface
static void DrawWhale(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float breach, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.11f, 0.12f, 0.15f, 0.88f));
	const float ow = max(0.7f, 2.0f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.75f;

	const ImVec4 backV = (variant == 1) ? ImVec4(0.31f, 0.36f, 0.45f, 1.f) : ImVec4(0.21f, 0.26f, 0.34f, 1.f);
	const ImU32 backCol = ImGui::GetColorU32(backV);
	const ImU32 backShade = ImGui::GetColorU32(ImVec4(backV.x * 0.76f, backV.y * 0.79f, backV.z * 0.86f, 1.f));
	const ImU32 bellyCol = ImGui::GetColorU32(ImVec4(0.68f, 0.74f, 0.78f, 1.f));
	const ImU32 mottleCol = ImGui::GetColorU32(ImVec4(0.55f, 0.62f, 0.69f, 0.50f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.06f, 0.06f, 0.07f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f));

	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};
	auto strokeLocal = [&](const ImVec2* in, int n, ImU32 col, float w)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddPolyline(scr, n, col, ImDrawFlags_Closed, w);
	};

	// breach drives the whole shot : 0 = awash, 1 = back fully out and blowing
	const float lift = breach * 9.f;
	const float fluke = sinf(time * 0.75f + phase) * 6.f * (0.20f + 0.80f * breach);
	const float by = -lift;

	// water : shadow of the mass under the surface, then the foam ring
	dl->AddEllipseFilled(P(2.f, 7.0f * ys - lift * 0.25f), ImVec2(50.f * s, 13.f * s * ys),
		ImGui::GetColorU32(ImVec4(0.02f, 0.09f, 0.14f, 0.22f)), 0.f, 18);
	dl->AddEllipse(P(2.f, 6.4f * ys), ImVec2(49.f * s, 12.4f * s * ys),
		ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.26f)), 0.f, 18, max(0.6f, 1.5f * s));

	// flukes first, so the tail reads as coming out from under the body
	ImVec2 fl1[3] = { ImVec2(-35.0f, by - 1.2f), ImVec2(-53.0f, by - 12.4f + fluke), ImVec2(-42.0f, by - 0.4f) };
	ImVec2 fl2[3] = { ImVec2(-35.0f, by + 1.8f), ImVec2(-53.0f, by + 11.2f + fluke), ImVec2(-42.0f, by + 1.2f) };
	fillLocal(fl1, 3, backShade);
	fillLocal(fl2, 3, backShade);
	if (bDetail)
	{
		dl->AddLine(P(-36.0f, by - 0.8f), P(-51.0f, by - 11.0f + fluke), outline, max(0.5f, 1.3f * s));
		dl->AddLine(P(-36.0f, by + 1.4f), P(-51.0f, by + 10.0f + fluke), outline, max(0.5f, 1.3f * s));
	}

	// one convex silhouette : blunt rostrum, long arched back, narrow peduncle
	ImVec2 body[14] = {
		ImVec2(46.0f, by - 1.2f), ImVec2(42.0f, by - 9.0f), ImVec2(30.0f, by - 14.5f),
		ImVec2(14.0f, by - 17.0f), ImVec2(-2.0f, by - 15.8f), ImVec2(-16.0f, by - 11.8f),
		ImVec2(-28.0f, by - 6.6f), ImVec2(-37.0f, by - 2.0f), ImVec2(-37.0f, by + 1.8f),
		ImVec2(-26.0f, by + 5.4f), ImVec2(-12.0f, by + 8.6f), ImVec2(4.0f, by + 10.2f),
		ImVec2(24.0f, by + 9.4f), ImVec2(41.0f, by + 4.6f) };
	fillLocal(body, 14, backCol);

	// pale throat along the bottom edge, kept well inside the ink line
	ImVec2 throat[12];
	int nth = AnimalEllipse(throat, 8.0f, by + 5.6f, 24.0f, 2.6f, 12);
	fillLocal(throat, nth, bellyCol);

	// dorsal fin, small and hooked, set well back like a baleen whale's
	ImVec2 dorsal[3] = { ImVec2(-6.0f, by - 15.0f), ImVec2(-13.6f, by - 24.6f), ImVec2(-15.4f, by - 13.4f) };
	fillLocal(dorsal, 3, backCol);

	if (bDetail)
	{
		// mottling : irregular pale patches on the back
		for (int k = 0; k < 4; k++)
		{
			float mx = 30.f - (float)k * 12.f;
			int nm = AnimalEllipse(loc, mx, by - 9.0f + (float)(k % 2) * 2.6f, 3.4f, 1.7f, 9);
			fillLocal(loc, nm, mottleCol);
		}
		strokeLocal(body, 14, outline, ow);
		// sheen on the shoulder
		dl->AddLine(P(34.0f, by - 10.6f), P(12.0f, by - 14.4f),
			ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.20f)), max(0.6f, 1.6f * s));
	}

	// long pectoral flipper, sweeping back along the flank
	TaperStroke(dl, P(28.0f, by + 4.4f), P(13.0f, by + 19.0f), 5.0f * s, 1.8f * s, backShade);
	if (bFine)
		TaperStroke(dl, P(36.0f, by + 6.6f), P(30.0f, by + 14.0f), 2.6f * s, 1.1f * s, backShade);

	// mouth line : the long jaw that runs back under the eye
	if (bDetail)
	{
		dl->PathClear();
		dl->PathLineTo(P(46.0f, by + 1.0f));
		dl->PathBezierQuadraticCurveTo(P(36.0f, by + 6.2f), P(24.0f, by + 5.8f));
		dl->PathStroke(outline, 0, max(0.5f, 1.2f * s));
		dl->AddCircleFilled(P(37.4f, by + 2.4f), max(0.6f, 1.1f * s), eyeCol, 8);
		if (bFine)
			dl->AddCircleFilled(P(37.8f, by + 2.0f), max(0.3f, 0.45f * s), glintCol, 6);
	}

	// blowhole and spout : only near the top of the breach, and the mist thins
	// out as it climbs, the way it does over a surfacing whale
	if (bDetail)
	{
		ImVec2 bh = P(18.0f, by - 16.2f);
		dl->AddEllipseFilled(bh, ImVec2(2.8f * s, 1.2f * s), backShade, 0.f, 8);
		const float spray = (breach > 0.42f) ? ((breach - 0.42f) / 0.58f) : 0.f;
		if (spray > 0.03f)
		{
			for (int k = 0; k < 7; k++)
			{
				float t = (float)k / 6.f - 0.5f;                      // -0.5 .. 0.5 fan
				float h = (9.f + 17.f * (1.f - fabsf(t) * 1.5f)) * spray;
				dl->AddLine(P(18.0f + t * 1.4f, by - 16.6f),
					P(18.0f + t * 13.f, by - 16.6f - h),
					ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.55f * spray)), max(0.5f, 1.5f * s));
			}
			for (int k = 0; k < 4; k++)
			{
				float t = (float)k / 3.f - 0.5f;
				float h = (11.f + 9.f * (1.f - fabsf(t) * 1.5f)) * spray;
				dl->AddCircleFilled(P(18.0f + t * 12.f, by - 16.6f - h),
					max(0.5f, 1.7f * s * spray),
					ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.40f * spray)), 8);
			}
		}
	}

	// wake : two lines opening behind the flukes, and a ring when it slides under
	if (breach < 0.30f)
	{
		float a = 1.f - breach / 0.30f;
		dl->AddEllipse(P(-2.f, 8.0f * ys), ImVec2((52.f + 6.f * (1.f - a)) * s, 13.f * s * ys),
			ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.30f * a)), 0.f, 18, max(0.5f, 1.4f * s));
	}
	dl->AddLine(P(-30.0f, by + 6.4f), P(-50.0f, by + 15.0f),
		ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.22f)), max(0.5f, 1.3f * s));
	dl->AddLine(P(-30.0f, by + 8.2f), P(-50.0f, by + 19.0f),
		ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.16f)), max(0.4f, 1.1f * s));
}

//-------------------------
// sea turtle on a turtles tile : seen from above, which is the only angle that
// shows the scutes. Rounded carapace with its rim, radiating sutures, a blunt
// scaled head, and the four flippers rowing in a breaststroke, the front pair
// leading the hind pair by half a beat
static void DrawTurtle(ImDrawList* dl, const ImVec2& pos, float s, float ys, float dir,
	float time, float phase, float row, int variant)
{
	if (s <= 0.02f)
		return;

	const ImU32 outline = ImGui::GetColorU32(ImVec4(0.20f, 0.17f, 0.12f, 0.88f));
	const float ow = max(0.5f, 1.25f * s);
	const bool bDetail = s > 0.45f;
	const bool bFine = s > 0.80f;

	const ImVec4 shellV = (variant == 1) ? ImVec4(0.34f, 0.42f, 0.30f, 1.f) : ImVec4(0.42f, 0.50f, 0.28f, 1.f);
	const ImU32 shellCol = ImGui::GetColorU32(shellV);
	const ImU32 shellLight = ImGui::GetColorU32(ImVec4(shellV.x + 0.20f, shellV.y + 0.18f, shellV.z + 0.10f, 0.85f));
	const ImU32 rimCol = ImGui::GetColorU32(ImVec4(0.60f, 0.47f, 0.24f, 1.f));
	const ImU32 scuteCol = ImGui::GetColorU32(ImVec4(0.28f, 0.34f, 0.18f, 0.80f));
	const ImU32 skinCol = ImGui::GetColorU32(ImVec4(0.35f, 0.44f, 0.30f, 1.f));
	const ImU32 skinShade = ImGui::GetColorU32(ImVec4(0.27f, 0.35f, 0.24f, 1.f));
	const ImU32 eyeCol = ImGui::GetColorU32(ImVec4(0.07f, 0.07f, 0.06f, 1.f));
	const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.90f));

	ImVec2 loc[48], scr[48];
	auto P = [&](float x, float y) { return ImVec2(pos.x + dir * x * s, pos.y + y * s); };
	auto fillLocal = [&](const ImVec2* in, int n, ImU32 col)
	{
		for (int i = 0; i < n; i++)
		{
			int k = (dir > 0.f) ? i : (n - 1 - i);
			scr[i] = P(in[k].x, in[k].y);
		}
		dl->AddConvexPolyFilled(scr, n, col);
	};

	const float ky = 0.60f + 0.40f * ys;
	const float bob = sinf(time * 1.6f + phase) * 0.8f;
	const float yaw = sinf(time * 1.6f + phase + 0.8f) * 1.2f;

	// water shadow, cooler than a land animal's
	dl->AddEllipseFilled(P(0.5f, 7.2f * ky), ImVec2(20.f * s, 6.2f * s * ky),
		ImGui::GetColorU32(ImVec4(0.02f, 0.07f, 0.11f, 0.18f)), 0.f, 16);

	// breaststroke : front flippers sweep, hind pair trails half a beat behind
	const float aF = 0.30f + 0.85f * (0.5f + 0.5f * sinf(time * 2.0f + phase)) * (0.35f + 0.65f * row);
	const float aB = 0.30f + 0.85f * (0.5f + 0.5f * sinf(time * 2.0f + phase - 1.6f)) * (0.35f + 0.65f * row);

	if (s < 0.55f)
	{
		dl->AddEllipseFilled(P(0.f, bob), ImVec2(17.4f * s, 12.6f * s * ky), rimCol, 0.f, 16);
		dl->AddEllipseFilled(P(0.f, bob), ImVec2(15.2f * s, 10.8f * s * ky), shellCol, 0.f, 16);
		for (int side = 0; side < 2; side++)
		{
			float sy = side ? 1.f : -1.f;
			TaperStroke(dl, P(10.f, sy * 7.f * ky + bob), P(20.f, sy * 15.f * ky + bob), 3.4f * s, 1.6f * s, skinCol);
			TaperStroke(dl, P(-12.f, sy * 7.f * ky + bob), P(-18.f, sy * 12.f * ky + bob), 2.6f * s, 1.2f * s, skinCol);
		}
		dl->AddEllipseFilled(P(19.4f, bob * 0.5f), ImVec2(5.0f * s, 3.8f * s * ky), skinCol, 0.f, 10);
		return;
	}

	// hind flippers, tucked behind the shell
	for (int side = 0; side < 2; side++)
	{
		float sy = side ? 1.f : -1.f;
		ImVec2 h0 = P(-13.2f, sy * 7.0f * ky + bob);
		ImVec2 h1 = P(-13.2f - cosf(aB) * 7.6f, sy * (7.0f + sinf(aB) * 7.0f) * ky + bob);
		TaperStroke(dl, h0, h1, 3.0f * s, 1.3f * s, skinShade);
	}
	// front flippers, the big swept paddles
	for (int side = 0; side < 2; side++)
	{
		float sy = side ? 1.f : -1.f;
		ImVec2 f0 = P(11.0f, sy * 7.4f * ky + bob);
		ImVec2 f1 = P(11.0f + cosf(aF) * 14.0f, sy * (7.4f + sinf(aF) * 13.0f) * ky + bob);
		TaperStroke(dl, f0, f1, 4.6f * s, 2.0f * s, skinCol);
		dl->AddEllipseFilled(f1, ImVec2(3.4f * s, 2.0f * s), skinCol, dir * sy * 0.4f, 10);
	}

	// carapace : warm rim, then the shell, then the sheen
	dl->AddEllipseFilled(P(0.f, bob), ImVec2(17.6f * s, 12.8f * s * ky), rimCol, 0.f, 18);
	dl->AddEllipseFilled(P(0.f, bob), ImVec2(15.4f * s, 11.0f * s * ky), shellCol, 0.f, 18);
	dl->AddEllipseFilled(P(-4.2f, -3.2f * ky + bob), ImVec2(7.2f * s, 4.6f * s * ky), shellLight, -0.20f, 14);

	// scutes : one inner ring plus six radiating sutures is enough to read as a
	// turtle shell, and it stays legible down to a dozen pixels
	dl->AddEllipse(P(0.f, bob), ImVec2(9.8f * s, 6.8f * s * ky), scuteCol, 0.f, 14, max(0.4f, 1.0f * s));
	for (int k = 0; k < 6; k++)
	{
		float ang = 0.52f + (float)k * 1.047f;
		ImVec2 a0(cosf(ang) * 9.6f, -0.0f + sinf(ang) * 6.6f * ky + bob);
		ImVec2 a1(cosf(ang) * 15.0f, -0.0f + sinf(ang) * 10.6f * ky + bob);
		dl->AddLine(P(a0.x, a0.y), P(a1.x, a1.y), scuteCol, max(0.35f, 0.95f * s));
	}
	dl->AddLine(P(-14.6f, bob), P(-4.0f, bob), scuteCol, max(0.35f, 0.95f * s));
	if (bDetail)
		dl->AddEllipse(P(0.f, bob), ImVec2(15.4f * s, 11.0f * s * ky), outline, 0.f, 18, ow);

	// head : blunt, scaled, with the hooked beak and one eye on the near side
	ImVec2 hd = P(19.6f, yaw * 0.35f + bob * 0.5f);
	dl->AddEllipseFilled(hd, ImVec2(5.6f * s, 4.4f * s * ky), skinCol, 0.f, 12);
	ImVec2 beak[3] = { ImVec2(24.4f, -1.6f * ky), ImVec2(24.4f, 2.0f * ky), ImVec2(26.6f, 0.4f * ky) };
	fillLocal(beak, 3, skinShade);
	if (bDetail)
	{
		dl->AddEllipse(hd, ImVec2(5.6f * s, 4.4f * s * ky), outline, 0.f, 12, max(0.4f, 1.0f * s));
		dl->AddCircleFilled(P(21.4f, -1.4f * ky + yaw * 0.35f + bob * 0.5f),
			max(0.6f, 1.2f * s), eyeCol, 8);
		if (bFine)
			dl->AddCircleFilled(P(21.8f, -1.9f * ky + yaw * 0.35f + bob * 0.5f),
				max(0.3f, 0.45f * s), glintCol, 6);
	}
	// short tail stub
	ImVec2 tail[3] = { ImVec2(-16.4f, -1.4f * ky), ImVec2(-16.4f, 1.4f * ky), ImVec2(-20.2f, 0.f) };
	fillLocal(tail, 3, skinShade);
}

//-------------------------
// cinnabar, the ore mercury is smelted out of. Mercury never shows up as a lump
// of metal in the ground : the deposit is vermilion cinnabar crystals shot
// through pale gangue rock, with the odd bead of native quicksilver welling out
// of a crack. So instead of the generic ore lumps this gets a field of angular
// outcrops with their ore seams, plus the float ore scattered in the soil
// between them, spread evenly over the whole cell. Every face is flat colour
// with a thin ink edge, the way the rest of the resource art is drawn
static void DrawCinnabarDeposit(ImDrawList* dl, const Tile& t, float posX, float posY,
	float zoom, float ys, float time, const ImVec4& gangue, const ImVec4& cinnabar)
{
	const ImU32 rockLit = ImGui::GetColorU32(ImVec4(min(1.f, gangue.x * 1.10f + 0.05f),
		min(1.f, gangue.y * 1.10f + 0.05f), min(1.f, gangue.z * 1.08f + 0.05f), 1.f));
	const ImU32 rockMid = ImGui::GetColorU32(gangue);
	const ImU32 rockDark = ImGui::GetColorU32(ImVec4(gangue.x * 0.68f, gangue.y * 0.68f, gangue.z * 0.70f, 1.f));
	const ImU32 inkCol = ImGui::GetColorU32(ImVec4(0.22f, 0.17f, 0.14f, 0.40f));
	const ImU32 cinBright = ImGui::GetColorU32(ImVec4(min(1.f, cinnabar.x * 1.08f + 0.06f),
		min(1.f, cinnabar.y * 0.98f + 0.07f), min(1.f, cinnabar.z * 0.98f + 0.05f), 1.f));
	const ImU32 cinMid = ImGui::GetColorU32(cinnabar);
	const ImU32 cinDark = ImGui::GetColorU32(ImVec4(cinnabar.x * 0.56f, cinnabar.y * 0.52f, cinnabar.z * 0.52f, 1.f));
	const ImU32 hgMid = ImGui::GetColorU32(ImVec4(0.74f, 0.77f, 0.83f, 1.f));
	const ImU32 hgDark = ImGui::GetColorU32(ImVec4(0.42f, 0.45f, 0.52f, 1.f));
	const ImU32 hgGlint = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.90f));
	const ImU32 shadowCol = ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.15f));
	const bool bFine = zoom > 0.55f;

	// loose fragments of cinnabar lying in the soil between the outcrops : float
	// ore is what a lode leaves scattered around it, and it carries the red
	// evenly across the cell instead of only on the rocks
	static const float chX[8] = { 80.f, 106.f, 48.f, 136.f, 76.f, 112.f, 92.f, 58.f };
	static const float chY[8] = { 112.f, 110.f, 134.f, 132.f, 152.f, 150.f, 164.f, 160.f };
	for (int k = 0; k < 8; k++)
	{
		unsigned int h = t.iTile * 2246822519u + (unsigned int)k * 668265263u;
		h = (h ^ (h >> 13)) * 3266489917u;
		if (((h >> 24) & 3u) == 0)
			continue; // a few of them are missing on any given tile
		float jx = ((float)(h & 0xFF) / 255.f - 0.5f) * 10.f;
		float jy = ((float)((h >> 8) & 0xFF) / 255.f - 0.5f) * 8.f;
		float sz = (0.95f + 0.65f * (float)((h >> 16) & 0xFF) / 255.f) * zoom;
		float ca = (float)(h & 0xFF) / 255.f * 6.2831853f;
		ImVec2 p(posX + (chX[k] + jx) * zoom, posY + (chY[k] + jy) * zoom * ys);
		// a small angular chip, not a cone : broken ore has flat faces, and the
		// corner facing the light gets its own facet
		ImVec2 chip[4];
		for (int v = 0; v < 4; v++)
		{
			float va = ca + (float)v * 1.5707963f;
			float vr = sz * ((v % 2) ? 0.62f : 1.f);
			chip[v] = ImVec2(p.x + cosf(va) * vr, p.y + sinf(va) * vr * 0.68f);
		}
		dl->AddConvexPolyFilled(chip, 4, cinMid);
		ImVec2 lit[3] = {
			chip[0],
			ImVec2((chip[0].x + chip[1].x) * 0.5f, (chip[0].y + chip[1].y) * 0.5f),
			ImVec2((chip[0].x + chip[3].x) * 0.5f, (chip[0].y + chip[3].y) * 0.5f) };
		dl->AddTriangleFilled(lit[0], lit[1], lit[2], cinBright);
	}

	// seven outcrops of broken country rock on a staggered grid : no corner of
	// the hexagon is left bare and no two rocks pile up on the same spot
	static const float rkX[7] = { 62.f, 122.f, 38.f, 92.f, 146.f, 68.f, 118.f };
	static const float rkY[7] = { 100.f, 98.f, 124.f, 120.f, 126.f, 144.f, 142.f };
	for (int k = 0; k < 7; k++)
	{
		unsigned int h = t.iTile * 2654435761u + (unsigned int)k * 40503u;
		h = (h ^ (h >> 11)) * 2246822519u;
		float jx = ((float)(h & 0xFF) / 255.f - 0.5f) * 9.f;
		float jy = ((float)((h >> 8) & 0xFF) / 255.f - 0.5f) * 7.f;
		float rnd = (float)((h >> 16) & 0xFF) / 255.f;
		float rr = (6.8f + 2.4f * rnd) * zoom; // the stone has to carry the crystals
		float rot = rnd * 6.2831853f;
		ImVec2 c(posX + (rkX[k] + jx) * zoom, posY + (rkY[k] + jy) * zoom * ys);

		// contact shadow
		dl->AddEllipseFilled(ImVec2(c.x, c.y + rr * 0.62f),
			ImVec2(rr * 1.18f, max(0.4f, rr * 0.42f * ys)), shadowCol, 0.f, 8);

		// one lump in three flat tones : dark rim, mid body, lit top facet. Five
		// corners with a strong radius swing, because gangue breaks into angular
		// blocks and a smooth six sided blob reads as a river pebble
		ImVec2 rock[5], mid[5], cap[5];
		for (int v = 0; v < 5; v++)
		{
			float va = rot + (float)v * 1.2566371f;
			float vr = rr * (0.74f + 0.26f * sinf((float)v * 2.7f + rnd * 5.f));
			rock[v] = ImVec2(c.x + cosf(va) * vr, c.y + sinf(va) * vr * 0.76f);
			mid[v] = ImVec2(c.x + (rock[v].x - c.x) * 0.93f - rr * 0.05f,
				c.y + (rock[v].y - c.y) * 0.93f - rr * 0.09f);
			cap[v] = ImVec2(c.x + (rock[v].x - c.x) * 0.38f - rr * 0.10f,
				c.y + (rock[v].y - c.y) * 0.38f - rr * 0.22f);
		}
		dl->AddConvexPolyFilled(rock, 5, rockDark);
		dl->AddConvexPolyFilled(mid, 5, rockMid);
		dl->AddConvexPolyFilled(cap, 5, rockLit);

		// the ore vein : a thin fracture through the stone, with cinnabar staining
		// the rock around it. A wide band painted across the face reads as a strap
		// tied round the boulder, which is not what a lode looks like
		ImVec2 veinP[3] = {
			ImVec2(c.x - rr * 0.50f, c.y + rr * 0.20f),
			ImVec2(c.x - rr * 0.04f, c.y + rr * 0.02f),
			ImVec2(c.x + rr * 0.46f, c.y - rr * 0.16f) };
		dl->AddPolyline(veinP, 3, cinDark, 0, max(0.4f, 1.1f * zoom));
		if (bFine)
		{
			for (int st = 0; st < 3; st++)
			{
				float u = -0.62f + 0.62f * (float)st;
				ImVec2 sp(c.x + u * rr * 0.92f, c.y + (0.12f - u * 0.28f) * rr);
				dl->AddCircleFilled(sp, max(0.45f, rr * 0.26f),
					ImGui::GetColorU32(ImVec4(cinnabar.x, cinnabar.y, cinnabar.z, 0.55f)), 7);
			}
		}

		// cinnabar crystals : prisms with parallel sides and a pointed cap, each
		// one edged in dark red so neighbouring crystals stay separate shapes. The
		// middle one clears the top of the stone, which is what makes the habit
		// read before the colour does
		int ncr = bFine ? (2 + (k % 2)) : 1;
		for (int cr = 0; cr < ncr; cr++)
		{
			float uu = (ncr == 1) ? 0.02f : (((float)cr / (float)(ncr - 1)) - 0.5f) * 1.20f;
			float bx = c.x + uu * rr;
			float by = c.y + (0.14f - uu * 0.16f) * rr;
			float hgt = rr * (0.55f + 0.28f * (float)((h >> (cr * 3)) & 3u) / 3.f)
				* ((cr == ncr / 2) ? 1.30f : 1.f);
			float wid = rr * 0.19f;
			float tilt = uu * 0.14f + 0.05f * sinf(rnd * 7.f + (float)cr);
			float tx = bx + sinf(tilt) * hgt;
			ImVec2 bl(bx - wid, by);
			ImVec2 br(bx + wid, by);
			ImVec2 sl(bx - wid * 0.86f + sinf(tilt) * hgt * 0.60f, by - hgt * 0.62f);
			ImVec2 sr(bx + wid * 0.86f + sinf(tilt) * hgt * 0.60f, by - hgt * 0.62f);
			ImVec2 tip(tx, by - hgt);
			// prism body, then the right side turning away from the light
			dl->AddQuadFilled(bl, sl, sr, br, cinBright);
			dl->AddQuadFilled(br, sr, ImVec2(sr.x - wid * 0.70f, sr.y), ImVec2(br.x - wid * 0.70f, br.y), cinMid);
			// pointed cap : lit on the left, in shadow on the right
			dl->AddTriangleFilled(sl, tip, sr, cinBright);
			dl->AddTriangleFilled(sr, tip, ImVec2(sr.x - wid * 0.70f, sr.y), cinDark);
			// dark red rim, so two touching crystals never melt into one mass
			ImVec2 sil[5] = { bl, sl, tip, sr, br };
			dl->AddPolyline(sil, 5, cinDark, ImDrawFlags_Closed, max(0.4f, 0.7f * zoom));
		}

		// ink edge last, so the seam and the crystals sit inside the stone
		dl->AddPolyline(rock, 5, inkCol, ImDrawFlags_Closed, max(0.5f, 0.85f * zoom));

		// native quicksilver : a bead pooled in the hollow of the rock face
		if (bFine && (k == 3 || k == 6))
		{
			ImVec2 bc(c.x + rr * 0.44f, c.y + rr * 0.36f);
			float br = max(0.55f, rr * 0.24f);
			dl->AddCircleFilled(ImVec2(bc.x, bc.y + br * 0.22f), br * 1.08f, hgDark, 8);
			dl->AddCircleFilled(bc, br, hgMid, 8);
			dl->AddCircleFilled(ImVec2(bc.x - br * 0.34f, bc.y - br * 0.38f), max(0.3f, br * 0.34f), hgGlint, 5);
		}

		// one bead keeps welling out of the crack and running down the stone
		if (bFine && k == 3)
		{
			float u = fmodf(time * 0.30f + (float)t.iTile * 0.37f, 1.f);
			if (u < 0.86f)
			{
				ImVec2 mouth(c.x - rr * 0.34f, c.y - rr * 0.02f);
				float dr;
				ImVec2 dp;
				if (u < 0.68f)
				{
					float g = u / 0.68f;
					dr = (0.30f + 0.80f * g) * zoom;
					dp = ImVec2(mouth.x, mouth.y + dr * 0.7f);
				}
				else
				{
					float f2 = (u - 0.68f) / 0.18f;
					dr = 1.1f * zoom;
					dp = ImVec2(mouth.x, mouth.y + rr * 0.55f * f2 + dr);
				}
				dl->AddCircleFilled(dp, dr, hgMid, 7);
				dl->AddCircleFilled(ImVec2(dp.x - dr * 0.30f, dp.y - dr * 0.35f), max(0.28f, dr * 0.36f), hgGlint, 5);
			}
		}

		// adamantine lustre on the crystals : a slow four point glint, never the
		// hard white star the cut gems use
		if (bFine)
		{
			float tw = sinf(time * 2.2f + (float)t.iTile * 0.7f + (float)k * 1.9f);
			if (tw > 0.55f)
			{
				float sp = (0.7f + 1.7f * (tw - 0.55f) / 0.45f) * zoom;
				ImVec2 gp(c.x + rr * 0.12f, c.y - rr * 0.55f);
				dl->AddLine(ImVec2(gp.x - sp, gp.y), ImVec2(gp.x + sp, gp.y), hgGlint, max(0.35f, 0.85f * zoom));
				dl->AddLine(ImVec2(gp.x, gp.y - sp), ImVec2(gp.x, gp.y + sp), hgGlint, max(0.35f, 0.85f * zoom));
			}
		}
	}
}

// ambient micro animations on tiles :
//  - 1-3 eagles circling above mountain tiles
//  - 3-5 grazing cattle on cattle resource tiles (pastured or not)
//  - herds of horses / deer / sheep, beavers on furs, a boar digging truffles
//    and a penguin colony, all drawn with the same inked cartoon language
//  - cinnabar veins and quicksilver beads on mercury tiles
//  - rolling surf foam on coast tiles
// all effects are cheap draw list primitives and are skipped when zoomed far out
void Viewer::DrawTileAnimations(const Tile& t, float posX, float posY)
{
    if (!bTileAnim || zoom < 0.35f)
        return;

    static const unsigned int mountains[5] = {
        ~Crc32("TERRAIN_GRASS_MOUNTAIN"), ~Crc32("TERRAIN_PLAINS_MOUNTAIN"), ~Crc32("TERRAIN_DESERT_MOUNTAIN"),
        ~Crc32("TERRAIN_TUNDRA_MOUNTAIN"), ~Crc32("TERRAIN_SNOW_MOUNTAIN") };
    static const unsigned int cattleRes = ~Crc32("RESOURCE_CATTLE");
    static const unsigned int deerRes = ~Crc32("RESOURCE_DEER");
    static const unsigned int sheepRes = ~Crc32("RESOURCE_SHEEP");
    static const unsigned int horseRes = ~Crc32("RESOURCE_HORSES");
    static const unsigned int honeyRes = ~Crc32("RESOURCE_HONEY");
    static const unsigned int fishBoatsImpr = ~Crc32("IMPROVEMENT_FISHING_BOATS");
    static const unsigned int mineImpr = ~Crc32("IMPROVEMENT_MINE");
    static const unsigned int coastTerrain = ~Crc32("TERRAIN_COAST");

    // unified per-resource animation table : every improvable / luxury /
    // strategic resource gets an ambient animation kind + colors
    enum ResAnimKind {
        RA_NONE, RA_PLANT, RA_CROPS, RA_MINERAL, RA_SPARKLE, RA_CRAB, RA_FISH, RA_WHALE,
        RA_ELEPHANT, RA_BEAVER, RA_TURTLE, RA_BUBBLES, RA_OIL, RA_TRUFFLE, RA_PENGUIN,
        RA_ORE_IRON, RA_ORE_COPPER, RA_ORE_NITER, RA_ORE_URANIUM, RA_ORE_SALT,
        RA_ORE_DIAMOND, RA_ORE_OPAL, RA_ORE_COAL, RA_ORE_STONE, RA_ORE_JADE, RA_ORE_ALUMINUM,
        RA_ORE_SILVER, RA_ORE_MERCURY, RA_ORE_MARBLE, RA_ORE_GYPSUM, RA_ORE_AMBER,
    };
    enum PlantShape {
        PLANT_BUSH, PLANT_STALK, PLANT_VINE, PLANT_PALM, PLANT_WHEAT, PLANT_MAIZE, PLANT_RICE,
        PLANT_COTTON, PLANT_TEA, PLANT_CITRUS, PLANT_BANANA, PLANT_INCENSE,
        PLANT_OLIVE, PLANT_DYE, PLANT_SILK, PLANT_GRAPE,
        PLANT_PAPYRUS, PLANT_MAPLE, PLANT_POMEGRANATE,
        PLANT_SUGAR, PLANT_COCOA, PLANT_SPICES, PLANT_PLUM,
        PLANT_COFFEE, PLANT_TOBACCO,
    };
    struct ResAnimDef { unsigned int res; int kind; int shape; float r, g, b; float ar, ag, ab; };
    static const ResAnimDef resDefs[] = {
        // plantation plants : shape + colors per resource
        { ~Crc32("RESOURCE_TEA"),     RA_PLANT, PLANT_TEA,   0.20f, 0.43f, 0.17f, 0.62f, 0.80f, 0.36f },
        { ~Crc32("RESOURCE_CITRUS"),  RA_PLANT, PLANT_CITRUS, 0.20f, 0.42f, 0.16f, 0.96f, 0.60f, 0.12f },
        { ~Crc32("RESOURCE_COCOA"),   RA_PLANT, PLANT_COCOA, 0.18f, 0.38f, 0.16f, 0.86f, 0.62f, 0.18f },
        { ~Crc32("RESOURCE_COFFEE"),  RA_PLANT, PLANT_COFFEE, 0.17f, 0.38f, 0.15f, 0.86f, 0.16f, 0.12f },
        { ~Crc32("RESOURCE_OLIVES"),  RA_PLANT, PLANT_OLIVE, 0.30f, 0.42f, 0.26f, 0.62f, 0.66f, 0.36f },
        { ~Crc32("RESOURCE_DYES"),    RA_PLANT, PLANT_DYE,   0.20f, 0.34f, 0.16f, 0.62f, 0.20f, 0.62f },
        { ~Crc32("RESOURCE_INCENSE"), RA_PLANT, PLANT_INCENSE, 0.28f, 0.44f, 0.24f, 0.95f, 0.90f, 0.70f },
        { ~Crc32("RESOURCE_SILK"),    RA_PLANT, PLANT_SILK,  0.22f, 0.42f, 0.18f, 0.93f, 0.91f, 0.82f },
        { ~Crc32("RESOURCE_COTTON"),  RA_PLANT, PLANT_COTTON, 0.30f, 0.50f, 0.24f, 0.97f, 0.96f, 0.92f },
        { ~Crc32("RESOURCE_SUGAR"),   RA_PLANT, PLANT_SUGAR, 0.36f, 0.54f, 0.22f, 0.92f, 0.90f, 0.62f },
        { ~Crc32("RESOURCE_SPICES"),  RA_PLANT, PLANT_SPICES, 0.28f, 0.48f, 0.22f, 0.86f, 0.22f, 0.14f },
        { ~Crc32("RESOURCE_TOBACCO"), RA_PLANT, PLANT_TOBACCO, 0.30f, 0.48f, 0.20f, 0.94f, 0.76f, 0.80f },
        { ~Crc32("RESOURCE_WINE"),    RA_PLANT, PLANT_GRAPE, 0.20f, 0.40f, 0.16f, 0.58f, 0.22f, 0.58f },
        { ~Crc32("RESOURCE_BANANAS"), RA_PLANT, PLANT_BANANA, 0.28f, 0.50f, 0.21f, 0.97f, 0.86f, 0.30f },
        // modded plantation resources (resource type carries the mod prefix, the
        // png on disk is image/resource/<PREFIX>_<NAME>.png)
        { ~Crc32("RESOURCE_P0K_PAPYRUS"),        RA_PLANT, PLANT_PAPYRUS,      0.34f, 0.48f, 0.24f, 0.64f, 0.74f, 0.36f },
        { ~Crc32("RESOURCE_P0K_MAPLE"),          RA_PLANT, PLANT_MAPLE,        0.30f, 0.42f, 0.20f, 0.90f, 0.45f, 0.14f },
        { ~Crc32("RESOURCE_CVS_POMEGRANATES"),   RA_PLANT, PLANT_POMEGRANATE,  0.24f, 0.40f, 0.20f, 0.80f, 0.16f, 0.18f },
        { ~Crc32("RESOURCE_P0K_PLUMS"),          RA_PLANT, PLANT_PLUM,         0.24f, 0.42f, 0.20f, 0.58f, 0.18f, 0.40f },
        // crops : wheat / rice / maize fields
        { ~Crc32("RESOURCE_WHEAT"),   RA_CROPS, PLANT_WHEAT, 0.74f, 0.62f, 0.24f, 0.98f, 0.85f, 0.46f },
        { ~Crc32("RESOURCE_RICE"),    RA_CROPS, PLANT_RICE, 0.45f, 0.58f, 0.28f, 0.85f, 0.82f, 0.46f },
        { ~Crc32("RESOURCE_MAIZE"),   RA_CROPS, PLANT_MAIZE, 0.25f, 0.52f, 0.18f, 1.00f, 0.85f, 0.30f },
        // mineral clusters : rock color + glint accent color
        { ~Crc32("RESOURCE_STONE"),     RA_ORE_STONE, 0, 0.55f, 0.53f, 0.50f, 0.72f, 0.70f, 0.66f },
        { ~Crc32("RESOURCE_COPPER"),    RA_ORE_COPPER, 0, 0.55f, 0.34f, 0.20f, 0.86f, 0.52f, 0.26f },
        { ~Crc32("RESOURCE_IRON"),      RA_ORE_IRON,   0, 0.34f, 0.35f, 0.39f, 0.66f, 0.32f, 0.18f },
        { ~Crc32("RESOURCE_SILVER"),    RA_ORE_SILVER, 0, 0.30f, 0.31f, 0.33f, 0.96f, 0.97f, 1.00f },
        { ~Crc32("RESOURCE_ALUMINUM"),  RA_ORE_ALUMINUM, 0, 0.58f, 0.33f, 0.22f, 0.80f, 0.62f, 0.46f },
        { ~Crc32("RESOURCE_NITER"),     RA_ORE_NITER, 0, 0.86f, 0.84f, 0.72f, 1.00f, 0.99f, 0.92f },
        { ~Crc32("RESOURCE_GYPSUM"),    RA_ORE_GYPSUM, 0, 0.90f, 0.89f, 0.85f, 1.00f, 1.00f, 0.99f },
        { ~Crc32("RESOURCE_MARBLE"),    RA_ORE_MARBLE, 0, 0.88f, 0.86f, 0.82f, 0.62f, 0.60f, 0.62f },
        { ~Crc32("RESOURCE_JADE"),      RA_ORE_JADE, 0, 0.30f, 0.50f, 0.35f, 0.42f, 0.90f, 0.56f },
        { ~Crc32("RESOURCE_AMBER"),     RA_ORE_AMBER, 0, 0.72f, 0.45f, 0.12f, 1.00f, 0.78f, 0.30f },
        { ~Crc32("RESOURCE_COAL"),      RA_ORE_COAL, 0, 0.13f, 0.13f, 0.14f, 0.34f, 0.36f, 0.40f },
        { ~Crc32("RESOURCE_URANIUM"),   RA_ORE_URANIUM, 0, 0.16f, 0.22f, 0.14f, 0.55f, 1.00f, 0.42f },
        // mercury : pale gangue rock, and the vermilion of cinnabar as the ore
        // colour (painted by DrawCinnabarDeposit, not by the generic lump pass)
        { ~Crc32("RESOURCE_MERCURIES"), RA_ORE_MERCURY, 0, 0.72f, 0.69f, 0.64f, 0.86f, 0.20f, 0.13f },
        { ~Crc32("RESOURCE_SALT"),      RA_ORE_SALT, 0, 0.92f, 0.93f, 0.95f, 1.00f, 1.00f, 1.00f },
        // special anims
        { ~Crc32("RESOURCE_DIAMONDS"), RA_ORE_DIAMOND, 0, 0.42f, 0.46f, 0.54f, 0.92f, 0.97f, 1.00f },
        { ~Crc32("RESOURCE_P0K_OPAL"), RA_ORE_OPAL,    0, 0.80f, 0.78f, 0.82f, 0.98f, 0.96f, 1.00f },
        { ~Crc32("RESOURCE_TRUFFLES"), RA_TRUFFLE, 0, 0.35f, 0.26f, 0.18f, 0.60f, 0.50f, 0.35f },
        { ~Crc32("RESOURCE_FISH"),     RA_FISH,    0, 0.20f, 0.35f, 0.50f, 0.60f, 0.75f, 0.85f },
        { ~Crc32("RESOURCE_CRAB"),     RA_CRAB,    0, 0.80f, 0.25f, 0.15f, 0.95f, 0.45f, 0.30f },
        { ~Crc32("RESOURCE_WHALES"),   RA_WHALE,   0, 0.18f, 0.25f, 0.35f, 1.00f, 1.00f, 1.00f },
        { ~Crc32("RESOURCE_PEARLS"),   RA_BUBBLES, 0, 0.90f, 0.92f, 0.95f, 1.00f, 1.00f, 1.00f },
        { ~Crc32("RESOURCE_TURTLES"),  RA_TURTLE,  0, 0.30f, 0.55f, 0.35f, 0.55f, 0.75f, 0.55f },
        { ~Crc32("RESOURCE_IVORY"),    RA_ELEPHANT, 0, 0.55f, 0.53f, 0.50f, 0.97f, 0.96f, 0.90f },
        { ~Crc32("RESOURCE_FURS"),     RA_BEAVER,  0, 0.42f, 0.30f, 0.20f, 0.55f, 0.40f, 0.28f },
        { ~Crc32("RESOURCE_P0K_PENGUINS"), RA_PENGUIN, 0, 0.18f, 0.19f, 0.23f, 0.95f, 0.62f, 0.16f },
        { ~Crc32("RESOURCE_OIL"),      RA_OIL,     0, 0.08f, 0.07f, 0.07f, 0.45f, 0.55f, 0.70f },
    };
    const ResAnimDef* rad = NULL;
    if (t.resource != 0xFFFFFFFF)
    {
        for (int k = 0; k < (int)(sizeof(resDefs) / sizeof(resDefs[0])); k++)
        {
            if (t.resource == resDefs[k].res)
            {
                rad = &resDefs[k];
                break;
            }
        }
    }

    bool bMountain = t.terrain == mountains[0] || t.terrain == mountains[1] || t.terrain == mountains[2]
        || t.terrain == mountains[3] || t.terrain == mountains[4];
    bool bAnimal = t.resource == cattleRes || t.resource == deerRes || t.resource == sheepRes || t.resource == horseRes;
    if (!bMountain && !bAnimal && !rad && t.resource != honeyRes
        && t.terrain != coastTerrain && t.improvment != fishBoatsImpr && t.improvment != mineImpr)
        return;

    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    float time = (float)ImGui::GetTime();

    //-------------
    // eagles riding the thermal above a mountain peak
    if (bMountain)
    {
        int n = 1 + (int)(t.iTile % 3); // 1-3 eagles, stable per tile
        ImVec2 c(posX + 93.f * zoom, posY + 88.f * zoom * m_yScale);
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 0.73f + (float)i * 2.1f;
            float a = time * (0.55f + 0.13f * i) + phase;
            float r = (36.f + 16.f * i) * zoom;
            float x = c.x + cosf(a) * r;
            float y = c.y + sinf(a) * r * 0.36f - (16.f + 11.f * i) * zoom;
            // depth cue : the eagle is bigger and darker at the front of the orbit
            float depth = 0.7f + 0.3f * sinf(a);
            float s = 14.f * zoom * depth;          // 2x larger birds
            float flap = 0.35f + 0.35f * sinf(time * 6.5f + phase * 2.f);
            ImU32 col = ImGui::GetColorU32(ImVec4(0.16f, 0.13f, 0.11f, 0.85f * depth));
            draw_list->AddCircleFilled(ImVec2(x, y), max(0.5f, 3.f * zoom * depth), col, 6);
            draw_list->AddLine(ImVec2(x, y), ImVec2(x - s, y - s * flap), col, max(0.5f, 2.8f * zoom * depth));
            draw_list->AddLine(ImVec2(x, y), ImVec2(x + s, y - s * flap), col, max(0.5f, 2.8f * zoom * depth));
        }
    }

    //-------------
    // cattle grazing on a cattle resource tile : a real little animal now, with
    // an ink outline, stepping legs, ears, horns and holstein patches
    if (t.resource == cattleRes)
    {
        int n = 3 + (int)(t.iTile % 3); // 3-5 cows, stable per tile
        const float s = 0.72f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.31f + (float)i * 2.7f;
            // home spot spread over the hexagon, spaced for the big bodies
            float hx = posX + (46.f + 50.f * (i % 3) + 20.f * (i / 3)) * zoom;
            float hy = posY + (86.f + 40.f * (i / 3) + 18.f * (i % 2)) * zoom * m_yScale;
            // slow wander around the home spot
            float x = hx + cosf(time * 0.4f + phase) * 15.f * zoom;
            float y = hy + sinf(time * 0.55f + phase * 1.3f) * 8.f * zoom;
            // the head dips now and then : cubed so the animal keeps it up most of
            // the time and the dip reads as a deliberate grazing motion
            float cycle = 0.5f + 0.5f * sinf(time * 0.75f + phase * 2.f);
            float graze = cycle * cycle * cycle;
            // face where it is walking, not a fixed flip
            float dir = (sinf(time * 0.4f + phase) < 0.f) ? 1.f : -1.f;
            DrawCow(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, graze, (t.iTile + i) % 3);
        }
    }

    //-------------
    // deer on a deer resource tile : same cartoon language as the cattle, with
    // long thin legs, a white belly and rump, and branching antlers
    if (t.resource == deerRes)
    {
        int n = 2 + (int)(t.iTile % 4); // 2-5 deer, stable per tile
        const float s = 0.68f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.17f + (float)i * 2.3f;
            float hx = posX + (48.f + 48.f * (i % 3) + 18.f * (i / 3)) * zoom;
            float hy = posY + (92.f + 38.f * (i / 3) + 16.f * (i % 2)) * zoom * m_yScale;
            float x = hx + cosf(time * 0.45f + phase) * 15.f * zoom;
            float y = hy + sinf(time * 0.6f + phase * 1.4f) * 8.f * zoom;
            // deer keep their head up more often than cattle : the squared bias
            // holds the graze dip short and the slow cycle makes it feel wary
            float cycle = 0.5f + 0.5f * sinf(time * 0.55f + phase * 2.f);
            float graze = cycle * cycle;
            // face where it is walking
            float dir = (sinf(time * 0.45f + phase) < 0.f) ? 1.f : -1.f;
            DrawDeer(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, graze, (t.iTile + i) % 2);
        }
    }

    //-------------
    // sheep on a sheep resource tile : fluffy wool, dark head
    if (t.resource == sheepRes)
    {
        const float zA = 0.5f * zoom; // body geometry scale (half size)
        int n = 2 + (int)(t.iTile % 4); // 2-5 sheep, stable per tile
        const ImU32 woolCol = ImGui::GetColorU32(ImVec4(0.95f, 0.94f, 0.90f, 1.f));
        const ImU32 woolShade = ImGui::GetColorU32(ImVec4(0.85f, 0.84f, 0.82f, 1.f));
        const ImU32 headCol = ImGui::GetColorU32(ImVec4(0.28f, 0.26f, 0.24f, 1.f));
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.43f + (float)i * 2.5f;
            float hx = posX + (48.f + 48.f * (i % 3) + 18.f * (i / 3)) * zoom;
            float hy = posY + (96.f + 38.f * (i / 3) + 14.f * (i % 2)) * zoom * m_yScale;
            float x = hx + cosf(time * 0.35f + phase) * 14.f * zoom;
            float y = hy + sinf(time * 0.5f + phase * 1.2f) * 7.f * zoom;
            // grazing bob
            float graze = 0.5f + 0.5f * sinf(time * 0.9f + phase * 2.f);
            bool bFaceLeft = cosf(time * 0.35f + phase + 1.57f) < 0.f;
            float dir = bFaceLeft ? -1.f : 1.f;

            // small on screen : one wool blob with a dark head, nothing else
            if (zA < 0.30f)
            {
                draw_list->AddEllipseFilled(ImVec2(x, y + 14.f * zA * m_yScale), ImVec2(26.f * zA, 8.f * zA * m_yScale),
                    ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.15f)), 0.f, 10);
                draw_list->AddEllipseFilled(ImVec2(x, y), ImVec2(max(0.7f, 30.f * zA), max(0.6f, 22.f * zA)), woolCol, 0.f, 12);
                float headY = y - 3.f * zA + graze * 10.2f * zA;
                draw_list->AddCircleFilled(ImVec2(x + dir * 27.f * zA, headY), max(0.6f, 8.2f * zA), headCol, 8);
                continue;
            }

            // contact shadow
            draw_list->AddEllipseFilled(ImVec2(x, y + 16.5f * zA * m_yScale), ImVec2(30.f * zA, 10.2f * zA * m_yScale),
                ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.16f)), 0.f, 10);
            // fluffy wool body : overlapping puffs
            draw_list->AddCircleFilled(ImVec2(x - 15.f * zA, y), 13.8f * zA, woolCol, 12);
            draw_list->AddCircleFilled(ImVec2(x, y - 6.f * zA), 15.6f * zA, woolCol, 12);
            draw_list->AddCircleFilled(ImVec2(x + 15.f * zA, y), 13.8f * zA, woolCol, 12);
            draw_list->AddCircleFilled(ImVec2(x, y + 6.f * zA), 14.4f * zA, woolShade, 12);
            // dark head bobbing down to graze
            float headY = y - 3.f * zA + graze * 10.2f * zA;
            draw_list->AddCircleFilled(ImVec2(x + dir * 27.f * zA, headY), 7.8f * zA, headCol, 10);
            // little ear
            draw_list->AddCircleFilled(ImVec2(x + dir * 24.f * zA, headY - 7.2f * zA), 3.9f * zA, headCol, 8);
        }
    }

    //-------------
    // horses on a horses resource tile : a small herd grazing slowly, drawn in
    // the same cartoon language as the cattle (see DrawHorse), so the four
    // pasture resources read as one family
    if (t.resource == horseRes)
    {
        int n = 2 + (int)(t.iTile % 3); // 2-4 horses, stable per tile
        const float s = 0.74f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.31f + (float)i * 2.7f;
            float hx = posX + (44.f + 50.f * (i % 3) + 18.f * (i / 3)) * zoom;
            float hy = posY + (88.f + 38.f * (i / 3) + 16.f * (i % 2)) * zoom * m_yScale;
            // slow wander around the home spot, a little wider than the cattle
            float x = hx + cosf(time * 0.35f + phase) * 13.f * zoom;
            float y = hy + sinf(time * 0.5f + phase * 1.3f) * 7.f * zoom;
            // horses keep their head up more than cows : the cubed cycle makes
            // the graze dip short and the walk between dips long
            float cycle = 0.5f + 0.5f * sinf(time * 0.55f + phase * 2.f);
            float graze = cycle * cycle * cycle;
            float dir = (sinf(time * 0.35f + phase) < 0.f) ? 1.f : -1.f;
            DrawHorse(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, graze, (t.iTile + i) % 3);
        }
    }

    //-------------
    // a mine cart rolling along a rail loop that encircles the mountain of a
    // mine improvement; the loop geometry (radii, tilt, direction, speed) is
    // deterministically randomized per tile so every mine looks different
    if (t.improvment == mineImpr)
    {
        // per-tile pseudo random track parameters
        unsigned int h = t.iTile * 2654435761u;
        h = (h ^ (h >> 13)) * 1274126177u;
        float rnd[4];
        for (int k = 0; k < 4; k++)
        {
            h = (h ^ (h >> 15) ^ (h << 7)) * 2246822519u;
            rnd[k] = (float)((h >> 8) & 0xFFFF) / 65535.f;
        }
        // loop around the mountain art (tile center, slightly randomized)
        ImVec2 c(posX + (88.f + 12.f * rnd[0]) * zoom, posY + (96.f + 8.f * rnd[1]) * zoom * m_yScale);
        float rx = (44.f + 14.f * rnd[2]) * zoom;
        float ry = (16.f + 8.f * rnd[3]) * zoom * m_yScale;
        float rot = (rnd[0] - 0.5f) * 0.7f;         // track tilt
        float dir = (rnd[1] > 0.5f) ? 1.f : -1.f;   // walk direction
        float speed = 0.45f + 0.25f * rnd[2];
        const ImU32 railCol = ImGui::GetColorU32(ImVec4(0.30f, 0.27f, 0.24f, 0.9f));
        const ImU32 tieCol = ImGui::GetColorU32(ImVec4(0.42f, 0.36f, 0.28f, 0.7f));
        float cs = cosf(rot), sn = sinf(rot);

        // track : two concentric ellipse rails + sleepers between them
        draw_list->AddEllipse(c, ImVec2(rx, ry), railCol, rot, 24, max(0.5f, 1.1f * zoom));
        draw_list->AddEllipse(c, ImVec2(rx * 0.9f, ry * 0.9f), railCol, rot, 24, max(0.4f, 0.8f * zoom));
        for (int k = 0; k < 8; k++)
        {
            float a = k * 6.2831853f / 8.f + rnd[3] * 0.5f;
            float ca = cosf(a), sa = sinf(a);
            float xo = ca * rx, yo = sa * ry;
            float xi = xo * 0.9f, yi = yo * 0.9f;
            ImVec2 po(c.x + xo * cs - yo * sn, c.y + xo * sn + yo * cs);
            ImVec2 pi(c.x + xi * cs - yi * sn, c.y + xi * sn + yi * cs);
            draw_list->AddLine(pi, po, tieCol, max(0.4f, 1.f * zoom));
        }

        // mine cart position along the loop (between the two rails)
        float travel = dir * time * speed + rnd[2] * 6.283f;
        float ca = cosf(travel), sa = sinf(travel);
        float xo = ca * rx * 0.95f, yo = sa * ry * 0.95f;
        float x = c.x + xo * cs - yo * sn;
        float y = c.y + xo * sn + yo * cs;
        // tangent in world space : travel direction + track slope under the wheels
        float tx = -sinf(travel) * rx * 0.95f, ty = cosf(travel) * ry * 0.95f;
        float txw = tx * cs - ty * sn, tyw = tx * sn + ty * cs;
        float face = (dir * txw) >= 0.f ? 1.f : -1.f;
        float tiltA = atanf(tyw / (fabsf(txw) > 1e-3f ? txw : (txw >= 0.f ? 1e-3f : -1e-3f)));

        // contact shadow
        draw_list->AddEllipseFilled(ImVec2(x, y + 1.5f * zoom), ImVec2(6.f * zoom, 2.f * zoom),
            ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.25f)), 0.f, 8);

        // dust puffs trailing the rolling cart
        for (int k = 0; k < 3; k++)
        {
            float pu = fmodf(time * 1.6f + k / 3.f, 1.f);
            float px = x - face * (7.f + 12.f * pu) * zoom;
            float py = y - pu * 4.f * zoom;
            draw_list->AddCircleFilled(ImVec2(px, py), (1.5f + 2.5f * pu) * zoom,
                ImGui::GetColorU32(ImVec4(0.62f, 0.56f, 0.48f, 0.30f * (1.f - pu))), 8);
        }

        // cart : ore hopper on two wheels, tilted along the track
        const ImU32 cartCol  = ImGui::GetColorU32(ImVec4(0.35f, 0.33f, 0.31f, 1.f));
        const ImU32 oreCol   = ImGui::GetColorU32(ImVec4(0.45f, 0.30f, 0.18f, 1.f));
        const ImU32 wheelCol = ImGui::GetColorU32(ImVec4(0.22f, 0.20f, 0.18f, 1.f));
        const ImU32 spokeCol = ImGui::GetColorU32(ImVec4(0.55f, 0.53f, 0.50f, 1.f));
        float ct = cosf(tiltA), st = sinf(tiltA);
        // local cart space -> world (origin at the axle line on the track)
        auto cartPt = [&](float lx, float ly) {
            return ImVec2(x + lx * ct - ly * st, y + lx * st + ly * ct);
        };
        // wheels
        ImVec2 wL = cartPt(-face * 4.2f * zoom, -0.6f * zoom);
        ImVec2 wR = cartPt(face * 4.2f * zoom, -0.6f * zoom);
        draw_list->AddCircleFilled(wL, 2.1f * zoom, wheelCol, 10);
        draw_list->AddCircleFilled(wR, 2.1f * zoom, wheelCol, 10);
        // rotating spokes (wheel spin follows the travel speed)
        float spin = travel * 3.f;
        for (int w = 0; w < 2; w++)
        {
            ImVec2 wc = w ? wR : wL;
            draw_list->AddLine(ImVec2(wc.x - cosf(spin) * 1.6f * zoom, wc.y - sinf(spin) * 1.6f * zoom),
                ImVec2(wc.x + cosf(spin) * 1.6f * zoom, wc.y + sinf(spin) * 1.6f * zoom), spokeCol, max(0.4f, 0.8f * zoom));
        }
        // hopper body
        ImVec2 btl = cartPt(-face * 6.5f * zoom, -9.5f * zoom);
        ImVec2 btr = cartPt(face * 6.5f * zoom, -9.5f * zoom);
        ImVec2 bbr = cartPt(face * 6.5f * zoom, -1.6f * zoom);
        ImVec2 bbl = cartPt(-face * 6.5f * zoom, -1.6f * zoom);
        draw_list->AddQuadFilled(btl, btr, bbr, bbl, cartCol);
        // ore load
        ImVec2 otl = cartPt(-face * 4.5f * zoom, -7.8f * zoom);
        ImVec2 otr = cartPt(face * 4.5f * zoom, -7.8f * zoom);
        ImVec2 obr = cartPt(face * 4.5f * zoom, -3.2f * zoom);
        ImVec2 obl = cartPt(-face * 4.5f * zoom, -3.2f * zoom);
        draw_list->AddQuadFilled(otl, otr, obr, obl, oreCol);
    }

    //-------------
    // rows of resource plants on plantation resource tiles (tea, cotton, sugar, ...)
    // and swaying crop fields (wheat, rice, maize) - 3x size
    if (rad && (rad->kind == RA_PLANT || rad->kind == RA_CROPS))
    {
        bool bCrops = rad->kind == RA_CROPS;
        int n = bCrops ? (9 + (int)(t.iTile % 4)) : (6 + (int)(t.iTile % 5)); // stable per tile
        const ImU32 baseCol = ImGui::GetColorU32(ImVec4(rad->r, rad->g, rad->b, 1.f));
        const ImU32 accCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));

        // size knob : all plant geometry is expressed in zc, so the whole patch
        // grows or shrinks from the visuals panel while the spots inside the tile
        // stay where they are
        const float zc = zoom * cropAnimScale;

        // standard crop height : a wheat / rice / maize field is a patch of low
        // plants, not a stand of tall shrubs, so every crop silhouette is built
        // from this one height and only the shapes differ
        const float cropStdH = 8.f * zc;

        // tapered curve : a quadratic bezier drawn as short tapered quads, so a
        // stem or a leaf can actually bend. Colour lerps from base to tip
        auto taperCurve = [&](ImVec2 p0, ImVec2 p1, ImVec2 ctrl, float w0, float w1, ImU32 c0, ImU32 c1, int seg)
        {
            ImVec2 prev = p0;
            for (int sgi = 1; sgi <= seg; sgi++)
            {
                float tt = (float)sgi / (float)seg;
                float mt = 1.f - tt;
                ImVec2 pt(p0.x * mt * mt + ctrl.x * 2.f * mt * tt + p1.x * tt * tt,
                    p0.y * mt * mt + ctrl.y * 2.f * mt * tt + p1.y * tt * tt);
                float w = w0 + (w1 - w0) * tt;
                ImVec2 d(pt.x - prev.x, pt.y - prev.y);
                float len = sqrtf(d.x * d.x + d.y * d.y);
                if (len > 1e-3f)
                {
                    float nx = -d.y / len * w * 0.5f;
                    float ny = d.x / len * w * 0.5f;
                    draw_list->AddQuadFilled(ImVec2(prev.x + nx, prev.y + ny), ImVec2(pt.x + nx, pt.y + ny),
                        ImVec2(pt.x - nx, pt.y - ny), ImVec2(prev.x - nx, prev.y - ny), (tt < 0.5f) ? c0 : c1);
                }
                prev = pt;
            }
        };

        // pointed leaf : a lens shaped quad from a base point to a tip, so a
        // leaf has an actual point on it instead of being a plain ellipse. The
        // width sits at a third of the length, which is the ovate shape coffee
        // and tobacco both want
        auto leafShape = [&](ImVec2 base, ImVec2 tip, float halfW, ImU32 col)
        {
            ImVec2 d(tip.x - base.x, tip.y - base.y);
            float len = sqrtf(d.x * d.x + d.y * d.y);
            if (len < 1e-3f)
                return;
            float nx = -d.y / len * halfW;
            float ny = d.x / len * halfW;
            ImVec2 m1(base.x + d.x * 0.33f + nx, base.y + d.y * 0.33f + ny);
            ImVec2 m2(base.x + d.x * 0.33f - nx, base.y + d.y * 0.33f - ny);
            ImVec2 p[4] = { base, m1, tip, m2 };
            draw_list->AddConvexPolyFilled(p, 4, col);
        };

        for (int i = 0; i < n; i++)
        {
            // deterministic pseudo random spot + phase from a per-plant hash
            unsigned int h = t.iTile * 747796405u + (unsigned int)i * 2891336453u;
            h = (h ^ (h >> 13)) * 1274126177u;
            float rx = (float)(h & 0xFFFF) / 65535.f;
            float ry = (float)((h >> 16) & 0xFFFF) / 65535.f;
            float px = posX + (34.f + rx * 118.f) * zoom;
            float py = posY + (76.f + ry * 100.f) * zoom * m_yScale;
            float phase = rx * 6.2831853f;
            float sway = sinf(time * 1.3f + phase) * 4.8f * zc;

            switch (rad->shape)
            {
                case PLANT_BUSH:
                {
                    // two big foliage puffs + accent berries / blossoms
                    draw_list->AddCircleFilled(ImVec2(px, py - 9.f * zc), max(0.6f, 12.6f * zc), baseCol, 12);
                    draw_list->AddCircleFilled(ImVec2(px + sway, py - 19.5f * zc), max(0.6f, 9.6f * zc), baseCol, 12);
                    draw_list->AddCircleFilled(ImVec2(px + sway * 0.7f + 4.5f * zc, py - 21.f * zc), max(0.35f, 2.7f * zc), accCol, 8);
                    draw_list->AddCircleFilled(ImVec2(px - 4.5f * zc + sway * 0.5f, py - 12.f * zc), max(0.35f, 2.7f * zc), accCol, 8);
                    draw_list->AddCircleFilled(ImVec2(px + 1.5f * zc + sway, py - 27.f * zc), max(0.35f, 2.7f * zc), accCol, 8);
                    break;
                }
                case PLANT_OLIVE:
                {
                    // olive : a gnarled tree with a silver sage crown and small oval
                    // fruit. The dusty pale foliage is what separates it from the
                    // generic green bush at any zoom
                    float gust = sinf(time * 0.90f + phase * 1.1f);
                    bool bLush = zc > 0.72f;
                    const ImU32 barkCol = ImGui::GetColorU32(ImVec4(0.38f, 0.31f, 0.23f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.75f), min(1.f, rad->g * 1.35f), min(1.f, rad->b * 1.85f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.15f), min(1.f, rad->g * 0.95f), min(1.f, rad->b * 1.15f), 1.f));
                    const ImU32 fruitA = ImGui::GetColorU32(ImVec4(0.34f, 0.38f, 0.17f, 1.f));  // unripe green
                    const ImU32 fruitB = ImGui::GetColorU32(ImVec4(0.30f, 0.20f, 0.28f, 1.f));  // ripe, near black
                    const ImU32 glint = ImGui::GetColorU32(ImVec4(1.f, 1.f, 0.92f, 0.55f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.6f * zc),
                        ImVec2(max(0.6f, 6.6f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // short twisted trunk
                    ImVec2 otop(px + gust * 0.35f * zc, py - 7.4f * zc);
                    taperCurve(ImVec2(px, py), otop, ImVec2(px + 0.7f * zc, py - 3.6f * zc),
                        max(0.55f, 1.15f * zc), max(0.4f, 0.75f * zc), barkCol, barkCol, 3);
                    // crown : dark base puffs, pale sage on top
                    draw_list->AddCircleFilled(ImVec2(px - 4.2f * zc, py - 9.0f * zc), max(0.6f, 4.3f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.4f * zc, py - 8.6f * zc), max(0.6f, 4.0f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 2.4f * zc + gust * 0.5f * zc, py - 10.6f * zc), max(0.5f, 3.5f * zc), leafCol, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.8f * zc, py - 12.4f * zc), max(0.7f, 5.1f * zc), leafCol, 14);

                    // fruit : small ovals, half still green
                    const float ovX[5] = { -3.0f, 1.4f, 4.0f, -1.2f, 2.2f };
                    const float ovY[5] = { -7.4f, -6.2f, -9.4f, -10.6f, -8.6f };
                    for (int o = 0; o < 5; o++)
                    {
                        ImVec2 oc(px + ovX[o] * zc + gust * 0.6f * zc, py + ovY[o] * zc);
                        draw_list->AddEllipseFilled(oc, ImVec2(max(0.3f, 0.42f * zc), max(0.35f, 0.62f * zc)),
                            (o & 1) ? fruitB : fruitA, 0.18f, 6);
                        if (bLush)
                            draw_list->AddCircleFilled(ImVec2(oc.x - 0.12f * zc, oc.y - 0.22f * zc),
                                max(0.2f, 0.16f * zc), glint, 4);
                    }
                    break;
                }
                case PLANT_DYE:
                {
                    // dyes : madder-like bush, dark foliage, upright flower spikes and
                    // clusters of saturated dye berries. The vivid specks are the whole
                    // point of this plant, so they are never faded out
                    float gust = sinf(time * 1.00f + phase * 1.4f);
                    bool bLush = zc > 0.72f;
                    const ImU32 bushCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.25f), min(1.f, rad->g * 1.10f), min(1.f, rad->b * 1.05f), 1.f));
                    const ImU32 bushDim = ImGui::GetColorU32(ImVec4(rad->r * 0.70f, rad->g * 0.76f, rad->b * 0.66f, 1.f));
                    const ImU32 dyeCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 dyeHi = ImGui::GetColorU32(ImVec4(min(1.f, rad->ar * 1.35f + 0.12f), min(1.f, rad->ag * 1.30f + 0.12f), min(1.f, rad->ab * 1.25f + 0.12f), 1.f));
                    const ImU32 spikeCol = ImGui::GetColorU32(ImVec4(0.74f, 0.80f, 0.44f, 1.f)); // yellow-green flowers
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 7.0f * zc), max(0.4f, 1.9f * zc)), groundCol, 0.f, 10);
                    draw_list->AddCircleFilled(ImVec2(px - 3.8f * zc, py - 5.0f * zc), max(0.6f, 5.0f * zc), bushDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.0f * zc, py - 4.6f * zc), max(0.6f, 4.7f * zc), bushDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.6f * zc, py - 8.6f * zc), max(0.7f, 5.6f * zc), bushCol, 14);

                    // flower spikes standing above the foliage
                    for (int sp = 0; sp < 3; sp++)
                    {
                        float sx = px + ((float)sp - 1.f) * 3.0f * zc + gust * 0.45f * zc;
                        ImVec2 sb(sx, py - 8.8f * zc);
                        ImVec2 stp(sx + gust * 0.5f * zc, py - (13.6f + (float)(sp % 2)) * zc);
                        taperCurve(sb, stp, ImVec2(sx + gust * 0.2f * zc, py - 11.4f * zc),
                            max(0.3f, 0.30f * zc), max(0.28f, 0.20f * zc), spikeCol, spikeCol, 2);
                        if (bLush)
                        {
                            draw_list->AddCircleFilled(ImVec2(sx + gust * 0.3f * zc, py - 12.4f * zc), max(0.25f, 0.30f * zc), spikeCol, 6);
                            draw_list->AddCircleFilled(ImVec2(sx + gust * 0.45f * zc, py - 13.4f * zc), max(0.25f, 0.28f * zc), spikeCol, 6);
                        }
                    }

                    // dye berries : three little clusters of three
                    const float clX[3] = { -3.2f, 2.0f, 5.2f };
                    const float clY[3] = { -6.6f, -9.8f, -5.8f };
                    for (int c = 0; c < 3; c++)
                    {
                        ImVec2 cc(px + clX[c] * zc + gust * 0.7f * zc, py + clY[c] * zc);
                        draw_list->AddCircleFilled(ImVec2(cc.x - 0.42f * zc, cc.y + 0.18f * zc), max(0.3f, 0.40f * zc), dyeCol, 6);
                        draw_list->AddCircleFilled(ImVec2(cc.x + 0.40f * zc, cc.y + 0.10f * zc), max(0.3f, 0.38f * zc), dyeCol, 6);
                        draw_list->AddCircleFilled(ImVec2(cc.x, cc.y - 0.36f * zc), max(0.3f, 0.42f * zc), dyeHi, 6);
                    }
                    break;
                }
                case PLANT_SILK:
                {
                    // silk : a mulberry tree, broad leaves, dark blood-red fruit, the
                    // white cocoon hanging from a twig and a moth circling it. The
                    // cocoon and the moth are what say "silk"
                    float gust = sinf(time * 0.95f + phase * 1.6f);
                    bool bLush = zc > 0.72f;
                    const ImU32 barkCol = ImGui::GetColorU32(ImVec4(0.40f, 0.32f, 0.24f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.30f), min(1.f, rad->g * 1.12f), min(1.f, rad->b * 1.00f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 0.82f), min(1.f, rad->g * 0.90f), min(1.f, rad->b * 0.72f), 1.f));
                    const ImU32 berryCol = ImGui::GetColorU32(ImVec4(0.46f, 0.13f, 0.22f, 1.f));
                    const ImU32 cocoonCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 mothCol = ImGui::GetColorU32(ImVec4(0.97f, 0.96f, 0.92f, 0.90f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.4f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // trunk
                    ImVec2 stp(px + gust * 0.45f * zc, py - 9.0f * zc);
                    taperCurve(ImVec2(px, py), stp, ImVec2(px + gust * 0.2f * zc, py - 4.6f * zc),
                        max(0.55f, 1.20f * zc), max(0.4f, 0.70f * zc), barkCol, barkCol, 3);
                    // crown : big soft mulberry leaves
                    draw_list->AddCircleFilled(ImVec2(px - 4.0f * zc, py - 9.4f * zc), max(0.6f, 4.4f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.2f * zc, py - 9.0f * zc), max(0.6f, 4.2f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.7f * zc, py - 12.4f * zc), max(0.7f, 5.4f * zc), leafCol, 14);

                    // mulberries : three dark red berries under the leaves
                    const float mX[3] = { -2.6f, 1.6f, 4.4f };
                    const float mY[3] = { -8.2f, -6.8f, -8.8f };
                    for (int mb = 0; mb < 3; mb++)
                        draw_list->AddEllipseFilled(ImVec2(px + mX[mb] * zc + gust * 0.6f * zc, py + mY[mb] * zc),
                            ImVec2(max(0.3f, 0.38f * zc), max(0.32f, 0.50f * zc)), berryCol, 0.20f, 6);

                    // cocoon : hanging off a twig, tied with a thread
                    if (bLush)
                    {
                        ImVec2 ck(px + 2.8f * zc + gust * 0.6f * zc, py - 6.4f * zc);
                        draw_list->AddLine(ImVec2(ck.x - 0.1f * zc, ck.y - 2.6f * zc), ImVec2(ck.x, ck.y - 1.0f * zc),
                            barkCol, max(0.28f, 0.18f * zc));
                        draw_list->AddEllipseFilled(ImVec2(ck.x, ck.y), ImVec2(max(0.4f, 0.72f * zc), max(0.5f, 1.15f * zc)),
                            cocoonCol, 0.22f, 8);
                        draw_list->AddEllipseFilled(ImVec2(ck.x - 0.16f * zc, ck.y - 0.30f * zc),
                            ImVec2(max(0.2f, 0.24f * zc), max(0.3f, 0.40f * zc)),
                            ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.55f)), 0.22f, 6);
                    }

                    // a pale moth circling the crown, wings beating
                    if (bLush)
                    {
                        float ma = time * 1.5f + phase;
                        float mx = px + cosf(ma) * 8.5f * zc;
                        float my = py - (14.5f + sinf(ma * 2.0f) * 1.5f) * zc;
                        float fl = sinf(time * 9.5f + phase);
                        fl = (fl < 0.f) ? -fl : fl;
                        float ws = max(0.35f, (0.55f + 0.55f * fl) * zc);
                        draw_list->AddTriangleFilled(ImVec2(mx, my), ImVec2(mx - ws, my - ws * 0.75f), ImVec2(mx - ws * 0.35f, my + ws * 0.55f), mothCol);
                        draw_list->AddTriangleFilled(ImVec2(mx, my), ImVec2(mx + ws, my - ws * 0.75f), ImVec2(mx + ws * 0.35f, my + ws * 0.55f), mothCol);
                    }
                    break;
                }
                case PLANT_GRAPE:
                {
                    // grapes : a vine with broad foliage, two hanging bunches and a
                    // curling tendril. Each bunch is a triangle of berries, so it
                    // reads as a bunch instead of one purple dot
                    float gust = sinf(time * 1.05f + phase * 1.2f);
                    bool bLush = zc > 0.72f;
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.25f), min(1.f, rad->g * 1.12f), min(1.f, rad->b * 0.98f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.74f, rad->g * 0.82f, rad->b * 0.66f, 1.f));
                    const ImU32 grapeCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 grapeHi = ImGui::GetColorU32(ImVec4(min(1.f, rad->ar * 1.45f + 0.10f), min(1.f, rad->ag * 1.35f + 0.10f), min(1.f, rad->ab * 1.30f + 0.10f), 0.85f));
                    const ImU32 tendrilCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.35f), min(1.f, rad->g * 1.20f), min(1.f, rad->b * 0.90f), 0.90f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 7.0f * zc), max(0.4f, 1.9f * zc)), groundCol, 0.f, 10);
                    // foliage : two dim puffs and one bright top puff
                    draw_list->AddCircleFilled(ImVec2(px - 4.0f * zc, py - 6.4f * zc), max(0.6f, 5.0f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.2f * zc, py - 6.0f * zc), max(0.6f, 4.7f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.7f * zc, py - 9.8f * zc), max(0.7f, 5.6f * zc), leafCol, 14);

                    // tendril : a short curl off the right shoulder of the vine
                    {
                        ImVec2 tp(px + 5.0f * zc + gust * 0.6f * zc, py - 7.0f * zc);
                        ImVec2 curl[5];
                        for (int k = 0; k < 5; k++)
                        {
                            float ca = (float)k * 1.25f + time * 0.7f + phase;
                            float cr = max(0.35f, (0.95f - 0.15f * (float)k) * zc);
                            curl[k] = ImVec2(tp.x + cosf(ca) * cr, tp.y - 0.45f * (float)k * zc + sinf(ca) * cr * 0.55f);
                        }
                        draw_list->AddPolyline(curl, 5, tendrilCol, 0, max(0.3f, 0.22f * zc));
                    }

                    // two bunches : three rows of berries, narrowing downwards
                    for (int b = 0; b < 2; b++)
                    {
                        float bx = px + ((b == 0) ? -2.6f : 3.0f) * zc + gust * 0.55f * zc;
                        float by = py - (3.8f + 0.9f * (float)b) * zc;
                        draw_list->AddLine(ImVec2(bx, by - 1.8f * zc), ImVec2(bx, by - 0.2f * zc), tendrilCol, max(0.28f, 0.20f * zc));
                        for (int row = 0; row < 3; row++)
                        {
                            int cnt = 3 - row;
                            for (int c = 0; c < cnt; c++)
                            {
                                float gx = bx + ((float)c - (float)(cnt - 1) * 0.5f) * 0.86f * zc;
                                float gy = by + (float)row * 0.80f * zc;
                                draw_list->AddCircleFilled(ImVec2(gx, gy), max(0.34f, 0.44f * zc), grapeCol, 6);
                                if (bLush && row == 0)
                                    draw_list->AddCircleFilled(ImVec2(gx - 0.12f * zc, gy - 0.14f * zc),
                                        max(0.2f, 0.16f * zc), grapeHi, 4);
                            }
                        }
                    }
                    break;
                }
                case PLANT_PAPYRUS:
                {
                    // papyrus : a clump of tall triangular reed stalks, each topped by
                    // the fan shaped umbel that gives the plant away. Reeds stand far
                    // taller than a shrub, so they keep their own height scale
                    float gust = sinf(time * 1.25f + phase * 0.8f);
                    bool bLush = zc > 0.72f;
                    const ImU32 stemCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.10f), min(1.f, rad->g * 1.05f), min(1.f, rad->b * 0.90f), 1.f));
                    const ImU32 stemDim = ImGui::GetColorU32(ImVec4(rad->r * 0.76f, rad->g * 0.84f, rad->b * 0.62f, 1.f));
                    const ImU32 umbelCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.22f, 0.26f, 0.14f, 0.20f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.4f * zc),
                        ImVec2(max(0.6f, 6.0f * zc), max(0.4f, 1.6f * zc)), groundCol, 0.f, 10);

                    int nSt = bLush ? 4 : 3;
                    for (int s = 0; s < nSt; s++)
                    {
                        float dk = (float)s - (float)(nSt - 1) * 0.5f;
                        float adk = (dk < 0.f) ? -dk : dk;
                        float hh = (21.f + 5.f * (float)((i + s) % 3)) * zc;
                        ImVec2 rb(px + dk * 1.10f * zc, py);
                        float lean = gust * 1.7f * zc * (0.80f + 0.20f * adk) + dk * 0.55f * zc;
                        ImVec2 rtip(rb.x + lean, py - hh);
                        taperCurve(rb, rtip, ImVec2(rb.x + lean * 0.25f, py - hh * 0.62f),
                            max(0.4f, 0.52f * zc), max(0.3f, 0.26f * zc),
                            (s % 2) ? stemCol : stemDim, (s % 2) ? stemCol : stemDim, 3);

                        // umbel : rays fanning up and out, a seed dot on each tip
                        int rays = bLush ? 5 : 3;
                        for (int r = 0; r < rays; r++)
                        {
                            float ra = ((float)r / (float)(rays - 1) - 0.5f) * 2.4f;
                            float rlen = (2.3f + 0.5f * (float)((i + r) % 2)) * zc;
                            ImVec2 r0(rtip.x, rtip.y + 0.15f * zc);
                            ImVec2 r1(r0.x + sinf(ra) * rlen + lean * 0.25f, r0.y - cosf(ra) * rlen);
                            draw_list->AddLine(r0, r1, umbelCol, max(0.3f, 0.24f * zc));
                            if (bLush)
                                draw_list->AddCircleFilled(r1, max(0.22f, 0.18f * zc), umbelCol, 4);
                        }
                        draw_list->AddCircleFilled(rtip, max(0.3f, 0.28f * zc), umbelCol, 5);
                    }
                    break;
                }
                case PLANT_MAPLE:
                {
                    // maple : a stout trunk under a warm autumn crown, with the sap
                    // bucket hung on the bark and a drop falling from the spile.
                    // Without the bucket this would just be another tree
                    float gust = sinf(time * 0.90f + phase * 1.2f);
                    bool bLush = zc > 0.72f;
                    const ImU32 barkCol = ImGui::GetColorU32(ImVec4(0.40f, 0.31f, 0.24f, 1.f));
                    const ImU32 leafWarm = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 leafHot = ImGui::GetColorU32(ImVec4(min(1.f, rad->ar * 1.05f + 0.08f), min(1.f, rad->ag * 1.45f + 0.10f), min(1.f, rad->ab * 1.30f + 0.06f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->ar * 0.62f, rad->ag * 0.55f, rad->ab * 0.60f, 1.f));
                    const ImU32 bucketCol = ImGui::GetColorU32(ImVec4(0.64f, 0.52f, 0.36f, 1.f));
                    const ImU32 sapCol = ImGui::GetColorU32(ImVec4(0.98f, 0.80f, 0.36f, 0.95f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 7.0f * zc), max(0.4f, 1.9f * zc)), groundCol, 0.f, 10);
                    // trunk
                    ImVec2 mtop(px + gust * 0.35f * zc, py - 9.4f * zc);
                    taperCurve(ImVec2(px, py), mtop, ImVec2(px + gust * 0.15f * zc, py - 4.8f * zc),
                        max(0.6f, 1.40f * zc), max(0.45f, 0.85f * zc), barkCol, barkCol, 3);
                    // crown : rust underside, warm body, amber highlight on top
                    draw_list->AddCircleFilled(ImVec2(px - 4.2f * zc, py - 9.6f * zc), max(0.6f, 4.6f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.4f * zc, py - 9.2f * zc), max(0.6f, 4.3f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.7f * zc, py - 11.6f * zc), max(0.7f, 5.0f * zc), leafWarm, 14);
                    draw_list->AddCircleFilled(ImVec2(px + 1.8f * zc + gust * 0.4f * zc, py - 13.8f * zc), max(0.5f, 3.2f * zc), leafHot, 12);
                    // bucket : wooden pail swinging gently on the spile
                    if (bLush)
                    {
                        float swing = sinf(time * 1.7f + phase) * 0.16f * zc;
                        ImVec2 bp(px + 1.7f * zc + swing, py - 4.2f * zc);
                        draw_list->AddLine(ImVec2(px + 0.10f * zc, bp.y - 1.5f * zc), ImVec2(bp.x - 0.20f * zc, bp.y - 0.4f * zc),
                            barkCol, max(0.3f, 0.24f * zc));
                        ImVec2 bq[4] = {
                            ImVec2(bp.x - 0.85f * zc, bp.y - 0.5f * zc), ImVec2(bp.x + 0.85f * zc, bp.y - 0.5f * zc),
                            ImVec2(bp.x + 0.62f * zc, bp.y + 1.35f * zc), ImVec2(bp.x - 0.62f * zc, bp.y + 1.35f * zc) };
                        draw_list->AddQuadFilled(bq[0], bq[1], bq[2], bq[3], bucketCol);
                        // sap drop falling from the spile into the pail
                        float dr = fmodf(time * 0.55f + phase * 0.3f, 1.f);
                        if (dr < 0.75f)
                            draw_list->AddCircleFilled(
                                ImVec2(bp.x - 0.22f * zc + swing * 0.5f, bp.y - 0.30f * zc + dr * 1.5f * zc),
                                max(0.2f, 0.16f * zc), sapCol, 4);
                    }
                    break;
                }
                case PLANT_POMEGRANATE:
                {
                    // pomegranate : slender crown and three scarlet fruits, each wearing
                    // its pointed calyx. That little crown is what makes a round red
                    // fruit read as a pomegranate instead of an orange
                    float gust = sinf(time * 1.00f + phase * 1.5f);
                    bool bLush = zc > 0.72f;
                    const ImU32 barkCol = ImGui::GetColorU32(ImVec4(0.42f, 0.33f, 0.24f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.35f), min(1.f, rad->g * 1.15f), min(1.f, rad->b * 1.05f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.76f, rad->g * 0.84f, rad->b * 0.68f, 1.f));
                    const ImU32 fruitCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 fruitHi = ImGui::GetColorU32(ImVec4(min(1.f, rad->ar * 1.30f + 0.10f), min(1.f, rad->ag * 1.15f + 0.06f), min(1.f, rad->ab * 1.10f + 0.06f), 1.f));
                    const ImU32 calyxCol = ImGui::GetColorU32(ImVec4(rad->ar * 0.70f, rad->ag * 0.55f, rad->ab * 0.55f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.2f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // slim trunk
                    ImVec2 ptop(px + gust * 0.30f * zc, py - 8.6f * zc);
                    taperCurve(ImVec2(px, py), ptop, ImVec2(px + gust * 0.12f * zc, py - 4.4f * zc),
                        max(0.5f, 1.05f * zc), max(0.4f, 0.65f * zc), barkCol, barkCol, 3);
                    // foliage : narrow, so the fruit stays readable
                    draw_list->AddCircleFilled(ImVec2(px - 4.0f * zc, py - 9.0f * zc), max(0.6f, 4.4f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.2f * zc, py - 8.6f * zc), max(0.6f, 4.1f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.7f * zc, py - 11.6f * zc), max(0.7f, 4.8f * zc), leafCol, 14);

                    // three fruits with their calyx crowns
                    const float pfrX[3] = { -3.0f, 2.4f, 0.4f };
                    const float pfrY[3] = { -7.4f, -6.2f, -12.6f };
                    for (int pf = 0; pf < 3; pf++)
                    {
                        ImVec2 pc(px + pfrX[pf] * zc + gust * 0.7f * zc, py + pfrY[pf] * zc);
                        float pr = max(0.5f, (1.20f + 0.12f * (float)((i + pf) % 2)) * zc);
                        draw_list->AddCircleFilled(pc, pr, fruitCol, 8);
                        if (bLush)
                        {
                            // calyx : three little points on top of the fruit
                            for (int ky = 0; ky < 3; ky++)
                            {
                                float ka = ((float)ky - 1.f) * 0.55f;
                                draw_list->AddLine(ImVec2(pc.x + sinf(ka) * pr * 0.25f, pc.y - pr * 0.85f),
                                    ImVec2(pc.x + sinf(ka) * pr * 0.75f, pc.y - pr * 1.45f),
                                    calyxCol, max(0.28f, 0.22f * zc));
                            }
                            draw_list->AddCircleFilled(ImVec2(pc.x - pr * 0.34f, pc.y - pr * 0.30f), max(0.24f, pr * 0.30f), fruitHi, 6);
                        }
                    }
                    break;
                }
                case PLANT_SUGAR:
                {
                    // sugar cane : thick jointed stalks with long arching blades. The
                    // pale node bands are what makes a cane look like cane and not
                    // like a lily stem
                    float gust = sinf(time * 1.15f + phase * 0.9f);
                    bool bLush = zc > 0.72f;
                    const ImU32 stalkCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.08f), min(1.f, rad->g * 1.04f), min(1.f, rad->b * 0.88f), 1.f));
                    const ImU32 nodeCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 0.85f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.20f), min(1.f, rad->g * 1.12f), min(1.f, rad->b * 0.90f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.74f, rad->g * 0.84f, rad->b * 0.62f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.4f * zc), max(0.4f, 1.7f * zc)), groundCol, 0.f, 10);

                    int nCane = bLush ? 3 : 2;
                    for (int c = 0; c < nCane; c++)
                    {
                        float dk = (float)c - (float)(nCane - 1) * 0.5f;
                        float hh = (12.5f + 3.f * (float)((i + c) % 3)) * zc;
                        ImVec2 cb(px + dk * 1.55f * zc, py);
                        float lean = gust * 1.25f * zc + dk * 0.45f * zc;
                        ImVec2 ctip(cb.x + lean, py - hh);
                        taperCurve(cb, ctip, ImVec2(cb.x + lean * 0.30f, py - hh * 0.56f),
                            max(0.55f, 1.45f * zc), max(0.35f, 0.80f * zc), stalkCol, stalkCol, 3);

                        // node bands, the joints of the cane
                        if (bLush)
                        {
                            for (int nb = 1; nb <= 2; nb++)
                            {
                                float nf = 0.36f * (float)nb;
                                float ny = py - hh * nf;
                                float nx = cb.x + lean * 0.30f * nf;
                                draw_list->AddLine(ImVec2(nx - 0.80f * zc, ny), ImVec2(nx + 0.80f * zc, ny),
                                    nodeCol, max(0.3f, 0.34f * zc));
                            }
                        }

                        // long blades arching out of the crown
                        int nBlade = bLush ? 3 : 2;
                        for (int b = 0; b < nBlade; b++)
                        {
                            float side = (nBlade == 2) ? ((b == 0) ? -1.f : 1.f) : ((float)b - 1.f);
                            ImVec2 lb(ctip.x, ctip.y + 1.3f * zc);
                            ImVec2 ltip(lb.x + side * (3.4f + 0.7f * (float)((i + b) % 2)) * zc,
                                lb.y - 1.4f * zc + gust * 0.45f * zc * side);
                            ImVec2 lctrl(lb.x + side * 1.7f * zc, lb.y - 2.6f * zc);
                            taperCurve(lb, ltip, lctrl, max(0.4f, 1.05f * zc), max(0.28f, 0.28f * zc),
                                (side > 0.f) ? leafCol : leafDim, (side > 0.f) ? leafCol : leafDim, 3);
                        }
                    }
                    break;
                }
                case PLANT_COCOA:
                {
                    // cocoa : broad glossy leaves over a short trunk, with ridged pods
                    // growing straight out of the bark. Fruit on the trunk is what
                    // separates cacao from every other plantation bush
                    float gust = sinf(time * 0.95f + phase * 1.3f);
                    bool bLush = zc > 0.72f;
                    const ImU32 barkCol = ImGui::GetColorU32(ImVec4(0.36f, 0.28f, 0.22f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.30f), min(1.f, rad->g * 1.10f), min(1.f, rad->b * 1.05f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.74f, rad->g * 0.84f, rad->b * 0.66f, 1.f));
                    const ImU32 podCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 podRed = ImGui::GetColorU32(ImVec4(0.72f, 0.30f, 0.16f, 1.f));
                    const ImU32 ridgeCol = ImGui::GetColorU32(ImVec4(rad->ar * 0.62f, rad->ag * 0.55f, rad->ab * 0.45f, 0.85f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.6f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // trunk
                    ImVec2 ktop(px + gust * 0.30f * zc, py - 11.0f * zc);
                    taperCurve(ImVec2(px, py), ktop, ImVec2(px + gust * 0.12f * zc, py - 5.4f * zc),
                        max(0.55f, 1.30f * zc), max(0.4f, 0.80f * zc), barkCol, barkCol, 3);
                    // crown : broad leaves drawn as wide ellipses, not round puffs
                    draw_list->AddEllipseFilled(ImVec2(px - 4.4f * zc, py - 11.4f * zc),
                        ImVec2(max(0.6f, 4.8f * zc), max(0.4f, 2.4f * zc)), leafDim, -0.26f, 12);
                    draw_list->AddEllipseFilled(ImVec2(px + 4.6f * zc, py - 11.0f * zc),
                        ImVec2(max(0.6f, 4.6f * zc), max(0.4f, 2.3f * zc)), leafDim, 0.26f, 12);
                    draw_list->AddEllipseFilled(ImVec2(px + 1.4f * zc + gust * 0.5f * zc, py - 10.2f * zc),
                        ImVec2(max(0.6f, 4.2f * zc), max(0.4f, 2.1f * zc)), leafCol, -0.14f, 12);
                    draw_list->AddEllipseFilled(ImVec2(px + gust * 0.7f * zc, py - 13.4f * zc),
                        ImVec2(max(0.6f, 5.0f * zc), max(0.4f, 2.5f * zc)), leafCol, 0.06f, 12);

                    // pods : ridged ovals sprouting from the trunk, one riper than the rest
                    if (bLush)
                    {
                        const float pdX[3] = { -1.5f, 1.4f, -0.9f };
                        const float pdY[3] = { -5.2f, -7.0f, -8.8f };
                        for (int pd = 0; pd < 3; pd++)
                        {
                            ImVec2 pc(px + pdX[pd] * zc + gust * 0.35f * zc, py + pdY[pd] * zc);
                            float pw = max(0.4f, 0.92f * zc);
                            float ph = max(0.6f, 1.85f * zc);
                            ImU32 pcol = (pd == 1) ? podRed : podCol;
                            draw_list->AddLine(ImVec2(px + 0.2f * zc, pc.y - 0.4f * zc), ImVec2(pc.x - 0.1f * zc, pc.y),
                                barkCol, max(0.28f, 0.20f * zc));
                            draw_list->AddEllipseFilled(pc, ImVec2(pw, ph), pcol, 0.18f, 8);
                            // two ridges down the pod
                            draw_list->AddLine(ImVec2(pc.x - pw * 0.35f, pc.y - ph * 0.55f), ImVec2(pc.x - pw * 0.45f, pc.y + ph * 0.55f),
                                ridgeCol, max(0.28f, 0.18f * zc));
                            draw_list->AddLine(ImVec2(pc.x + pw * 0.35f, pc.y - ph * 0.55f), ImVec2(pc.x + pw * 0.45f, pc.y + ph * 0.55f),
                                ridgeCol, max(0.28f, 0.18f * zc));
                        }
                    }
                    break;
                }
                case PLANT_SPICES:
                {
                    // spices : a pepper bush with red chillies hanging out of it. A
                    // tapered red crescent with a green calyx on top is unmistakable
                    float gust = sinf(time * 1.05f + phase * 1.4f);
                    bool bLush = zc > 0.72f;
                    const ImU32 bushCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.15f), min(1.f, rad->g * 1.10f), min(1.f, rad->b * 0.95f), 1.f));
                    const ImU32 bushDim = ImGui::GetColorU32(ImVec4(rad->r * 0.72f, rad->g * 0.82f, rad->b * 0.66f, 1.f));
                    const ImU32 chiliCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 chiliHi = ImGui::GetColorU32(ImVec4(min(1.f, rad->ar * 1.25f + 0.10f), min(1.f, rad->ag * 1.20f + 0.06f), min(1.f, rad->ab * 1.15f + 0.04f), 1.f));
                    const ImU32 calyxCol = ImGui::GetColorU32(ImVec4(0.42f, 0.56f, 0.24f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.6f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // foliage : two dim puffs, one bright one on top
                    draw_list->AddCircleFilled(ImVec2(px - 3.8f * zc, py - 6.0f * zc), max(0.6f, 4.8f * zc), bushDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.0f * zc, py - 5.6f * zc), max(0.6f, 4.5f * zc), bushDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.7f * zc, py - 9.4f * zc), max(0.7f, 5.4f * zc), bushCol, 14);

                    // chillies : short red crescents hanging off the bush
                    const float chX[4] = { -3.4f, 0.6f, 3.6f, -1.2f };
                    const float chY[4] = { -6.2f, -8.2f, -5.8f, -9.6f };
                    int nCh = bLush ? 4 : 3;
                    for (int ch = 0; ch < nCh; ch++)
                    {
                        ImVec2 cs(px + chX[ch] * zc + gust * 0.45f * zc, py + chY[ch] * zc);
                        float cl = (2.3f + 0.5f * (float)((i + ch) % 2)) * zc;
                        ImVec2 ctip(cs.x + 0.55f * zc, cs.y + cl);
                        taperCurve(cs, ctip, ImVec2(cs.x + 0.95f * zc, cs.y + cl * 0.42f),
                            max(0.4f, 0.82f * zc), max(0.26f, 0.24f * zc), chiliCol, chiliCol, 3);
                        // green calyx where the chilli meets the stem
                        draw_list->AddCircleFilled(ImVec2(cs.x, cs.y - 0.10f * zc), max(0.3f, 0.34f * zc), calyxCol, 5);
                        if (bLush)
                            draw_list->AddLine(ImVec2(cs.x + 0.42f * zc, cs.y + cl * 0.30f), ImVec2(cs.x + 0.62f * zc, cs.y + cl * 0.80f),
                                chiliHi, max(0.26f, 0.16f * zc));
                    }
                    break;
                }
                case PLANT_PLUM:
                {
                    // plum : a small round tree with green leaves and purple fruit.
                    // Each fruit carries a deep crease down its side and a waxy bloom,
                    // which is what makes a plum a plum and not a cherry
                    float gust = sinf(time * 1.00f + phase * 1.35f);
                    bool bLush = zc > 0.72f;
                    const ImU32 barkCol = ImGui::GetColorU32(ImVec4(0.40f, 0.32f, 0.24f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.30f), min(1.f, rad->g * 1.12f), min(1.f, rad->b * 1.02f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.72f, rad->g * 0.82f, rad->b * 0.66f, 1.f));
                    const ImU32 fruitCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 creaseCol = ImGui::GetColorU32(ImVec4(rad->ar * 0.52f, rad->ag * 0.45f, rad->ab * 0.58f, 0.85f));
                    const ImU32 bloomCol = ImGui::GetColorU32(ImVec4(0.92f, 0.90f, 1.f, 0.22f));
                    const ImU32 shineCol = ImGui::GetColorU32(ImVec4(1.f, 0.95f, 1.f, 0.55f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.2f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // trunk
                    ImVec2 ltop(px + gust * 0.32f * zc, py - 8.8f * zc);
                    taperCurve(ImVec2(px, py), ltop, ImVec2(px + gust * 0.12f * zc, py - 4.6f * zc),
                        max(0.55f, 1.10f * zc), max(0.4f, 0.68f * zc), barkCol, barkCol, 3);
                    // crown : round and fairly compact, plums grow close to the wood
                    draw_list->AddCircleFilled(ImVec2(px - 4.0f * zc, py - 9.4f * zc), max(0.6f, 4.4f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.2f * zc, py - 9.0f * zc), max(0.6f, 4.1f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.7f * zc, py - 11.6f * zc), max(0.7f, 4.9f * zc), leafCol, 14);

                    // fruit : four plums, each with a crease and a dusting of bloom
                    const float plX[4] = { -3.2f, 0.8f, 3.4f, -0.6f };
                    const float plY[4] = { -7.0f, -9.4f, -6.6f, -12.0f };
                    for (int pl = 0; pl < 4; pl++)
                    {
                        ImVec2 pC(px + plX[pl] * zc + gust * 0.7f * zc, py + plY[pl] * zc);
                        float pr = max(0.5f, (1.12f + 0.10f * (float)((i + pl) % 2)) * zc);
                        draw_list->AddCircleFilled(pC, pr, fruitCol, 8);
                        // waxy bloom on the shoulder of the fruit
                        draw_list->AddCircleFilled(ImVec2(pC.x - pr * 0.30f, pC.y - pr * 0.34f), pr * 0.55f, bloomCol, 6);
                        if (bLush)
                        {
                            // crease : a shallow groove running down the front
                            ImVec2 gr[3] = {
                                ImVec2(pC.x + pr * 0.10f, pC.y - pr * 0.92f),
                                ImVec2(pC.x + pr * 0.22f, pC.y),
                                ImVec2(pC.x + pr * 0.06f, pC.y + pr * 0.92f) };
                            draw_list->AddPolyline(gr, 3, creaseCol, 0, max(0.26f, 0.16f * zc));
                            // short stem up into the crown
                            draw_list->AddLine(ImVec2(pC.x, pC.y - pr * 0.95f), ImVec2(pC.x - 0.18f * zc, pC.y - pr * 1.55f),
                                barkCol, max(0.26f, 0.16f * zc));
                            draw_list->AddCircleFilled(ImVec2(pC.x - pr * 0.32f, pC.y - pr * 0.36f),
                                max(0.24f, pr * 0.28f), shineCol, 6);
                        }
                    }
                    break;
                }
                case PLANT_TEA:
                {
                    // tea : a low pruned bush, pale two-leaves-and-a-bud sprigs on top
                    // and a couple of white camellia blossoms. The pale flush is what
                    // makes tea read as a tended crop instead of a green blob
                    float gust = sinf(time * 1.05f + phase);
                    bool bLush = zc > 0.72f;
                    const ImU32 bushCol = ImGui::GetColorU32(ImVec4(rad->r * 1.12f, rad->g * 1.08f, rad->b * 1.05f, 1.f));
                    const ImU32 bushDim = ImGui::GetColorU32(ImVec4(rad->r * 0.74f, rad->g * 0.80f, rad->b * 0.70f, 1.f));
                    const ImU32 tipCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 flowerCol = ImGui::GetColorU32(ImVec4(0.98f, 0.97f, 0.93f, 1.f));
                    const ImU32 pollenCol = ImGui::GetColorU32(ImVec4(0.98f, 0.82f, 0.34f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 7.2f * zc), max(0.4f, 1.9f * zc)), groundCol, 0.f, 10);
                    // crown : low and wide, the way a tea row is trimmed
                    draw_list->AddCircleFilled(ImVec2(px - 3.6f * zc, py - 4.4f * zc), max(0.6f, 5.2f * zc), bushDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 3.8f * zc, py - 4.0f * zc), max(0.6f, 4.9f * zc), bushDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.7f * zc, py - 8.2f * zc), max(0.7f, 6.0f * zc), bushCol, 14);

                    if (bLush)
                    {
                        // young flush : paired pale leaves with a bud between them
                        const float spX[3] = { -3.6f, 1.4f, 5.0f };
                        const float spY[3] = { -10.2f, -12.4f, -8.8f };
                        for (int s = 0; s < 3; s++)
                        {
                            float sx = px + spX[s] * zc + gust * 0.55f * zc;
                            float sy = py + spY[s] * zc;
                            draw_list->AddEllipseFilled(ImVec2(sx - 0.58f * zc, sy),
                                ImVec2(max(0.3f, 0.60f * zc), max(0.25f, 0.36f * zc)), tipCol, -0.5f, 6);
                            draw_list->AddEllipseFilled(ImVec2(sx + 0.58f * zc, sy - 0.10f * zc),
                                ImVec2(max(0.3f, 0.60f * zc), max(0.25f, 0.36f * zc)), tipCol, 0.5f, 6);
                            draw_list->AddCircleFilled(ImVec2(sx, sy - 0.52f * zc), max(0.3f, 0.30f * zc), tipCol, 6);
                        }
                        // white blossoms tucked into the crown
                        for (int fl = 0; fl < 2; fl++)
                        {
                            float fx = px + (-1.6f + 5.2f * (float)fl) * zc;
                            float fy = py - (9.4f - 1.4f * (float)fl) * zc;
                            draw_list->AddCircleFilled(ImVec2(fx, fy), max(0.4f, 0.82f * zc), flowerCol, 6);
                            draw_list->AddCircleFilled(ImVec2(fx, fy), max(0.25f, 0.32f * zc), pollenCol, 6);
                        }
                    }
                    break;
                }
                case PLANT_CITRUS:
                {
                    // citrus : a round crown of glossy leaves with the oranges sitting
                    // right in it. Fruit is drawn at every zoom, only the highlights
                    // wait : those orange dots ARE the resource at small scale
                    float gust = sinf(time * 0.95f + phase * 1.3f);
                    bool bLush = zc > 0.72f;
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(rad->r * 1.16f, rad->g * 1.12f, rad->b * 1.00f, 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.72f, rad->g * 0.80f, rad->b * 0.68f, 1.f));
                    const ImU32 fruitCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 fruitHi = ImGui::GetColorU32(ImVec4(1.f, 0.82f, 0.42f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.6f * zc),
                        ImVec2(max(0.7f, 8.0f * zc), max(0.4f, 2.1f * zc)), groundCol, 0.f, 10);
                    // crown : dark underside, brighter top, leaning in the wind
                    draw_list->AddCircleFilled(ImVec2(px, py - 4.8f * zc), max(0.7f, 6.2f * zc), leafDim, 14);
                    draw_list->AddCircleFilled(ImVec2(px - 4.4f * zc + gust * 0.5f * zc, py - 8.4f * zc), max(0.6f, 4.6f * zc), leafCol, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 4.6f * zc + gust * 0.7f * zc, py - 7.8f * zc), max(0.6f, 4.4f * zc), leafCol, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * 0.9f * zc, py - 11.6f * zc), max(0.6f, 4.9f * zc), leafCol, 12);

                    // fruit : four oranges with a lit spot on the upper left
                    const float frX[4] = { -4.2f, 0.9f, 4.6f, -0.8f };
                    const float frY[4] = { -6.2f, -4.4f, -7.4f, -10.4f };
                    for (int fr = 0; fr < 4; fr++)
                    {
                        ImVec2 fc(px + frX[fr] * zc + gust * 0.8f * zc, py + frY[fr] * zc);
                        float frr = max(0.55f, (1.05f + 0.10f * (float)((i + fr) % 2)) * zc);
                        draw_list->AddCircleFilled(fc, frr, fruitCol, 8);
                        if (bLush)
                            draw_list->AddCircleFilled(ImVec2(fc.x - frr * 0.30f, fc.y - frr * 0.34f), max(0.3f, frr * 0.34f), fruitHi, 6);
                    }
                    break;
                }
                case PLANT_BANANA:
                {
                    // banana : short pseudostem, huge leaves arching out and drooping,
                    // a small hand of yellow bananas and the purple bud hanging below
                    float gust = sinf(time * 1.15f + phase);
                    bool bLush = zc > 0.72f;
                    const ImU32 stemCol = ImGui::GetColorU32(ImVec4(rad->r * 1.35f, rad->g * 1.12f, rad->b * 0.80f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(rad->r * 1.12f, rad->g * 1.10f, rad->b * 0.95f, 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.78f, rad->g * 0.86f, rad->b * 0.66f, 1.f));
                    const ImU32 fruitCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 budCol = ImGui::GetColorU32(ImVec4(0.55f, 0.20f, 0.34f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.6f * zc),
                        ImVec2(max(0.7f, 6.6f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // pseudostem : short and thick, not a palm trunk
                    ImVec2 btop(px + gust * 0.55f * zc, py - 12.0f * zc);
                    taperCurve(ImVec2(px, py), btop, ImVec2(px + gust * 0.25f * zc, py - 6.0f * zc),
                        max(0.7f, 1.9f * zc), max(0.5f, 1.1f * zc), stemCol, stemCol, 3);
                    // leaves : broad blades whose tips droop below the crown
                    int nBl = bLush ? 4 : 2;
                    for (int lf = 0; lf < nBl; lf++)
                    {
                        float side = (lf & 1) ? 1.f : -1.f;
                        float tier = (float)(lf / 2);
                        ImVec2 lb(btop.x, py - (11.6f - 1.5f * tier) * zc);
                        float reach = (4.4f + 1.5f * tier) * zc;
                        ImVec2 ltip(lb.x + side * reach, lb.y + (2.4f + 1.3f * tier) * zc + gust * 0.55f * zc * side);
                        ImVec2 lctrl(lb.x + side * reach * 0.62f, lb.y - 3.2f * zc);
                        taperCurve(lb, ltip, lctrl, max(0.6f, 1.45f * zc), max(0.3f, 0.32f * zc),
                            (side > 0.f) ? leafCol : leafDim, (side > 0.f) ? leafCol : leafDim, 3);
                    }
                    if (bLush)
                    {
                        // fruit : three small bananas fanned under the crown
                        ImVec2 fc(btop.x, py - 10.2f * zc);
                        for (int bn = 0; bn < 3; bn++)
                        {
                            float ba = -0.55f + 0.55f * (float)bn;
                            draw_list->AddEllipseFilled(
                                ImVec2(fc.x + sinf(ba) * 1.0f * zc, fc.y + cosf(ba) * 0.7f * zc - 0.2f * zc),
                                ImVec2(max(0.35f, 1.05f * zc), max(0.3f, 0.38f * zc)), fruitCol, ba, 6);
                        }
                        // purple bud on its string
                        draw_list->AddLine(ImVec2(fc.x, fc.y + 0.4f * zc), ImVec2(fc.x + 0.3f * zc, fc.y + 1.1f * zc),
                            stemCol, max(0.3f, 0.22f * zc));
                        draw_list->AddEllipseFilled(ImVec2(fc.x + 0.35f * zc, fc.y + 2.1f * zc),
                            ImVec2(max(0.35f, 0.75f * zc), max(0.4f, 1.05f * zc)), budCol, 0.30f, 8);
                    }
                    break;
                }
                case PLANT_INCENSE:
                {
                    // incense : a sparse desert shrub of bare woody twigs with pale
                    // resinous tufts, and slow wisps of aromatic smoke curling off it
                    float gust = sinf(time * 0.85f + phase);
                    bool bLush = zc > 0.72f;
                    const ImU32 twigCol = ImGui::GetColorU32(ImVec4(rad->r * 0.82f, rad->g * 0.74f, rad->b * 0.62f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(rad->r * 1.20f, rad->g * 1.14f, rad->b * 1.02f, 1.f));
                    const ImU32 resinCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 5.2f * zc), max(0.4f, 1.5f * zc)), groundCol, 0.f, 8);

                    // three bare twigs fanning up
                    for (int tw = 0; tw < 3; tw++)
                    {
                        float side = (float)tw - 1.f;
                        ImVec2 tb(px + side * 0.35f * zc, py);
                        ImVec2 ttip(tb.x + (side * (2.4f + 0.6f * (float)((i + tw) % 2)) + gust * 0.5f) * zc,
                            py - (7.6f + 1.6f * (float)(tw % 2)) * zc);
                        ImVec2 tctrl(tb.x + side * 0.8f * zc, py - 4.2f * zc);
                        taperCurve(tb, ttip, tctrl, max(0.4f, 0.65f * zc), max(0.28f, 0.24f * zc), twigCol, twigCol, 2);
                        if (bLush)
                        {
                            // pale leafy tufts and a drop of resin at the twig tips
                            draw_list->AddEllipseFilled(ImVec2(ttip.x - 0.35f * zc, ttip.y),
                                ImVec2(max(0.3f, 0.55f * zc), max(0.25f, 0.32f * zc)), leafCol, -0.4f, 6);
                            draw_list->AddEllipseFilled(ImVec2(ttip.x + 0.35f * zc, ttip.y - 0.25f * zc),
                                ImVec2(max(0.3f, 0.55f * zc), max(0.25f, 0.32f * zc)), leafCol, 0.4f, 6);
                            draw_list->AddCircleFilled(ImVec2(ttip.x, ttip.y + 0.45f * zc), max(0.25f, 0.26f * zc), resinCol, 6);
                        }
                    }

                    // smoke : puffs rising on a slow loop, fading as they climb
                    if (bLush)
                    {
                        for (int w = 0; w < 2; w++)
                        {
                            float life = fmodf(time * 0.30f + (float)w * 0.5f + phase * 0.16f, 1.f);
                            for (int p = 0; p < 3; p++)
                            {
                                float pp = life - 0.11f * (float)p;
                                if (pp < 0.f)
                                    continue;
                                float sy = py - (7.4f + 10.f * pp) * zc;
                                float sx = px + ((float)w - 0.4f) * 1.5f * zc
                                    + sinf(pp * 5.2f + phase + (float)w * 1.7f) * 1.3f * zc;
                                float fade = 0.34f * (1.f - pp) * (0.35f + 0.65f * sinf(pp * 3.14159f));
                                draw_list->AddCircleFilled(ImVec2(sx, sy), max(0.35f, (0.34f + 0.62f * pp) * zc),
                                    ImGui::GetColorU32(ImVec4(0.96f, 0.94f, 0.86f, fade)), 6);
                            }
                        }
                    }
                    break;
                }
                case PLANT_WHEAT:
                {
                    // golden wheat : a clump of short bent stalks, each carrying a
                    // herringbone ear with bristly awns. Heights come from the shared
                    // crop standard, so wheat reads at the same scale as rice / maize
                    float gust = sinf(time * 1.35f - px * 0.011f + phase * 0.45f);
                    float gust2 = sinf(time * 2.4f - px * 0.021f + phase * 1.7f);
                    bool bLush = zc > 0.72f;
                    const ImU32 stemCol = ImGui::GetColorU32(ImVec4(rad->r * 0.78f, rad->g * 0.88f, rad->b * 0.48f, 1.f));
                    const ImU32 stemTop = ImGui::GetColorU32(ImVec4(rad->r, rad->g, rad->b, 1.f));
                    const ImU32 earCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 earDim = ImGui::GetColorU32(ImVec4(rad->ar * 0.80f, rad->ag * 0.70f, rad->ab * 0.44f, 1.f));
                    const ImU32 awnCol = ImGui::GetColorU32(ImVec4(0.98f, 0.92f, 0.68f, 0.55f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    // soft contact shadow so the clump sits in the soil
                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.35f * zc), ImVec2(max(0.5f, 2.2f * zc), max(0.35f, 0.6f * zc)), groundCol, 0.f, 8);

                    int nStalks = bLush ? 3 : 2;
                    for (int k = 0; k < nStalks; k++)
                    {
                        float dk = (float)k - (float)(nStalks - 1) * 0.5f;
                        float adk = (dk < 0.f) ? -dk : dk;
                        float baseX = px + dk * 0.62f * zc;
                        float h = cropStdH * (0.88f + 0.10f * (float)((i + k) % 3));
                        // the tips travel further than the bases : a real wind bend
                        float lean = (gust * 1.05f + gust2 * 0.35f) * zc * (0.75f + 0.25f * adk) + dk * 0.55f * zc;
                        ImVec2 tip(baseX + lean, py - h);
                        taperCurve(ImVec2(baseX, py), tip, ImVec2(baseX + lean * 0.16f, py - h * 0.58f),
                            max(0.4f, 0.55f * zc), max(0.28f, 0.25f * zc), stemCol, stemTop, bLush ? 3 : 2);

                        // ear : grains alternating left and right along a short spine
                        float eh = (2.6f + 0.5f * (float)((i + k) % 2)) * zc;
                        float ex = tip.x + lean * 0.12f;
                        if (bLush)
                        {
                            ImVec2 e0(ex, tip.y - 0.4f * zc);
                            ImVec2 e1(ex + lean * 0.18f, tip.y - eh);
                            for (int g = 0; g < 5; g++)
                            {
                                float t = (float)g / 4.f;
                                float gx = e0.x + (e1.x - e0.x) * t;
                                float gy = e0.y + (e1.y - e0.y) * t;
                                float side = (g & 1) ? 1.f : -1.f;
                                float gw = max(0.3f, (0.62f - 0.28f * t) * zc);
                                float gh = max(0.3f, (0.48f - 0.15f * t) * zc);
                                draw_list->AddEllipseFilled(ImVec2(gx + side * gw * 0.9f, gy - gh * 0.45f),
                                    ImVec2(gw, gh), (side > 0.f) ? earCol : earDim, side * 0.55f, 6);
                            }
                            // awns bristling off the top of the ear
                            for (int a = 0; a < 4; a++)
                            {
                                float fa = ((float)a - 1.5f) * 0.32f;
                                ImVec2 a0(e1.x + sinf(fa) * 0.35f * zc, e1.y + 0.4f * zc);
                                ImVec2 a1(a0.x + sinf(fa) * 1.5f * zc, a0.y - cosf(fa) * 1.75f * zc);
                                draw_list->AddLine(a0, a1, awnCol, max(0.32f, 0.22f * zc));
                            }
                        }
                        else
                        {
                            // far out : one lean grain head reads better than a
                            // cluster of dots that would just become noise
                            draw_list->AddEllipseFilled(ImVec2(ex + lean * 0.1f, tip.y - eh * 0.5f),
                                ImVec2(max(0.35f, 0.5f * zc), eh * 0.62f), earCol, lean * 0.02f, 8);
                        }
                    }
                    break;
                }
                case PLANT_MAIZE:
                {
                    // maize : a stout stalk, broad leaves arching out in opposite
                    // pairs and a golden tassel on top, with one husked cob in a
                    // leaf axil. At crop-standard height the wide leaves and the
                    // tassel are what separate corn from wheat in silhouette
                    float gust = sinf(time * 1.10f - px * 0.010f + phase * 0.55f);
                    bool bLush = zoom > 0.72f;
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(rad->r * 1.30f, rad->g * 1.15f, rad->b * 0.85f, 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.95f, rad->g * 0.98f, rad->b * 0.70f, 1.f));
                    const ImU32 stalkCol = ImGui::GetColorU32(ImVec4(rad->r * 1.45f, rad->g * 1.12f, rad->b * 0.70f, 1.f));
                    const ImU32 tasselCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 cobCol = ImGui::GetColorU32(ImVec4(rad->ar * 0.95f, rad->ag * 0.82f, rad->ab * 0.42f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.35f * zc), ImVec2(max(0.5f, 2.2f * zc), max(0.35f, 0.6f * zc)), groundCol, 0.f, 8);

                    float h = cropStdH * (0.96f + 0.12f * (float)(i % 3));
                    float lean = gust * 1.20f * zc;
                    ImVec2 top(px + lean, py - h);
                    taperCurve(ImVec2(px, py), top, ImVec2(px + lean * 0.30f, py - h * 0.55f),
                        max(0.45f, 0.80f * zc), max(0.3f, 0.35f * zc), stalkCol, stalkCol, bLush ? 3 : 2);

                    // leaves : attach low on the stalk, sweep out, then droop
                    int nLeaves = bLush ? 4 : 2;
                    for (int lf = 0; lf < nLeaves; lf++)
                    {
                        float side = (lf & 1) ? 1.f : -1.f;
                        float lt = 0.20f + 0.20f * (float)(lf / 2);
                        ImVec2 a(px + lean * lt * 0.6f, py - h * lt);
                        float reach = (1.8f + 0.7f * (float)((i + lf) % 2)) * zc;
                        float droop = (0.5f + 0.45f * gust * side) * zc;
                        ImVec2 ltip(a.x + side * reach, a.y + 0.3f * zc + droop);
                        ImVec2 ctrl(a.x + side * reach * 0.55f, a.y - 1.1f * zc);
                        taperCurve(a, ltip, ctrl, max(0.4f, 0.78f * zc), max(0.28f, 0.18f * zc),
                            (side > 0.f) ? leafCol : leafDim, (side > 0.f) ? leafCol : leafDim, 3);
                    }

                    // tassel : golden spikes fanning off the tip
                    if (bLush)
                    {
                        for (int tf = 0; tf < 3; tf++)
                        {
                            float fa = ((float)tf - 1.f) * 0.50f + gust * 0.12f;
                            ImVec2 t0(top.x, top.y - 0.2f * zc);
                            ImVec2 t1(t0.x + sinf(fa) * 0.9f * zc, t0.y - cosf(fa) * 1.1f * zc);
                            draw_list->AddLine(t0, t1, tasselCol, max(0.32f, 0.30f * zc));
                        }
                        // one cob peeking from a leaf axil, with a silk thread
                        ImVec2 cb(px + lean * 0.20f + 0.55f * zc, py - h * 0.40f + 0.50f * zc);
                        draw_list->AddEllipseFilled(cb, ImVec2(max(0.35f, 0.50f * zc), max(0.50f, 1.00f * zc)),
                            cobCol, 0.42f, 8);
                        draw_list->AddLine(ImVec2(cb.x, cb.y - 0.9f * zc), ImVec2(cb.x + 0.6f * zc, cb.y - 1.7f * zc),
                            tasselCol, max(0.30f, 0.22f * zc));
                    }
                    break;
                }
                case PLANT_RICE:
                {
                    // rice : slender blades arching out of the paddy, with a drooping
                    // panicle of grains at the tip of the tallest one. The droop is
                    // what reads as rice rather than as short wheat
                    float gust = sinf(time * 1.30f - px * 0.011f + phase * 0.50f);
                    bool bLush = zc > 0.72f;
                    const ImU32 bladeCol = ImGui::GetColorU32(ImVec4(rad->r * 1.12f, rad->g * 1.12f, rad->b * 0.90f, 1.f));
                    const ImU32 bladeDim = ImGui::GetColorU32(ImVec4(rad->r * 0.82f, rad->g * 0.86f, rad->b * 0.62f, 1.f));
                    const ImU32 grainCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.35f * zc), ImVec2(max(0.5f, 2.4f * zc), max(0.35f, 0.6f * zc)), groundCol, 0.f, 8);

                    // three long blades fanning sideways, the far one shaded
                    for (int bl = 0; bl < 3; bl++)
                    {
                        float side = (float)bl - 1.f;
                        float bh = cropStdH * (0.74f + 0.09f * (float)((i + bl) % 3));
                        ImVec2 bb(px + side * 0.30f * zc, py);
                        ImVec2 btip(bb.x + side * 1.9f * zc + gust * 1.1f * zc, py - bh);
                        ImVec2 bctrl(bb.x + side * 1.05f * zc, py - bh * 0.72f);
                        taperCurve(bb, btip, bctrl, max(0.4f, 0.55f * zc), max(0.28f, 0.16f * zc),
                            (side < 0.f) ? bladeDim : bladeCol, (side < 0.f) ? bladeDim : bladeCol, 3);
                    }

                    // panicle : the tallest blade ends in a head that bends over
                    float ph = cropStdH * (1.02f + 0.06f * (float)(i % 2));
                    ImVec2 ptop(px + gust * 1.2f * zc, py - ph);
                    taperCurve(ImVec2(px, py), ptop, ImVec2(px + gust * 0.5f * zc, py - ph * 0.64f),
                        max(0.4f, 0.45f * zc), max(0.28f, 0.18f * zc), bladeCol, grainCol, 3);
                    ImVec2 drop(ptop.x + (0.95f + gust * 0.30f) * zc, ptop.y + 1.55f * zc);
                    taperCurve(ptop, drop, ImVec2(ptop.x + 0.75f * zc, ptop.y - 0.35f * zc),
                        max(0.35f, 0.34f * zc), max(0.28f, 0.16f * zc), grainCol, grainCol, 2);
                    if (bLush)
                    {
                        // grains hanging off the drooping part of the panicle
                        for (int g = 0; g < 3; g++)
                        {
                            float gt = 0.35f + 0.22f * (float)g;
                            ImVec2 gc(ptop.x + (drop.x - ptop.x) * gt, ptop.y + (drop.y - ptop.y) * gt + 0.45f * zc);
                            draw_list->AddEllipseFilled(gc, ImVec2(max(0.3f, 0.30f * zc), max(0.35f, 0.45f * zc)),
                                grainCol, 0.25f, 6);
                        }
                    }
                    break;
                }
                case PLANT_COTTON:
                {
                    // cotton : a low bushy plant, dark leaves and three white bolls
                    // bursting from their calyxes. Each boll is three tiny puffs, not
                    // one white disc, so it reads as fluff
                    float gust = sinf(time * 1.20f + phase) * 0.55f;
                    bool bLush = zc > 0.72f;
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(rad->r * 1.15f, rad->g * 1.10f, rad->b * 0.95f, 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.80f, rad->g * 0.84f, rad->b * 0.72f, 1.f));
                    const ImU32 bollCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 bollDim = ImGui::GetColorU32(ImVec4(rad->ar * 0.84f, rad->ag * 0.84f, rad->ab * 0.86f, 1.f));
                    const ImU32 calyxCol = ImGui::GetColorU32(ImVec4(rad->r * 0.58f, rad->g * 0.60f, rad->b * 0.48f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.6f * zc),
                        ImVec2(max(0.6f, 6.5f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);
                    // foliage : two low puffs plus a higher one, kept dark so the
                    // white bolls stay the strongest shape on the tile
                    draw_list->AddCircleFilled(ImVec2(px - 3.4f * zc, py - 5.2f * zc), max(0.6f, 5.4f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + 3.6f * zc, py - 4.6f * zc), max(0.6f, 4.9f * zc), leafDim, 12);
                    draw_list->AddCircleFilled(ImVec2(px + gust * zc, py - 9.6f * zc), max(0.7f, 5.8f * zc), leafCol, 12);

                    // three bolls at slightly different heights
                    const float bollX[3] = { -4.2f, 0.6f, 4.8f };
                    const float bollY[3] = { -10.8f, -14.8f, -9.6f };
                    for (int b = 0; b < 3; b++)
                    {
                        ImVec2 bc(px + bollX[b] * zc + gust * 1.2f * zc, py + bollY[b] * zc);
                        float br = max(0.55f, (1.35f + 0.18f * (float)((i + b) % 2)) * zc);
                        draw_list->AddCircleFilled(ImVec2(bc.x, bc.y + br * 0.60f), br * 0.72f, calyxCol, 8);
                        draw_list->AddCircleFilled(ImVec2(bc.x - br * 0.45f, bc.y + br * 0.05f), br * 0.82f, bollCol, 8);
                        draw_list->AddCircleFilled(ImVec2(bc.x + br * 0.42f, bc.y + br * 0.10f), br * 0.78f, bollDim, 8);
                        draw_list->AddCircleFilled(ImVec2(bc.x, bc.y - br * 0.42f), br * 0.82f, bollCol, 8);
                        if (bLush)
                            draw_list->AddCircleFilled(ImVec2(bc.x - br * 0.18f, bc.y - br * 0.55f), br * 0.42f,
                                ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.7f)), 6);
                    }
                    break;
                }
                case PLANT_STALK:
                {
                    // big stems fanning out with a seed / sugar / spice head on top
                    for (int s = 0; s < 3; s++)
                    {
                        float offX = (s - 1) * 9.f * zc + sway;
                        float topY = py - (30.f + (s == 1 ? 6.f : 0.f)) * zc;
                        draw_list->AddLine(ImVec2(px, py), ImVec2(px + offX, topY), baseCol, max(0.4f, 3.6f * zc));
                    }
                    draw_list->AddCircleFilled(ImVec2(px + sway, py - 31.5f * zc), max(0.4f, 6.6f * zc), accCol, 10);
                    break;
                }
                case PLANT_COFFEE:
                {
                    // coffee : a small shrub, not a round bush. A slender trunk
                    // carries three rising branches, pairs of glossy dark leaves
                    // sit along them, and the cherries ripen in tight red clusters
                    // at the nodes. The red clusters plus the white blossoms are
                    // what a coffee field reads as at tile size
                    float gust = sinf(time * 0.95f + phase * 1.25f);
                    bool bLush = zc > 0.72f;
                    const ImU32 barkCol = ImGui::GetColorU32(ImVec4(0.36f, 0.27f, 0.19f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.30f), min(1.f, rad->g * 1.22f), min(1.f, rad->b * 1.10f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.74f, rad->g * 0.82f, rad->b * 0.68f, 1.f));
                    const ImU32 cherryDark = ImGui::GetColorU32(ImVec4(rad->ar * 0.52f, rad->ag * 0.42f, rad->ab * 0.42f, 1.f));
                    const ImU32 bloomCol = ImGui::GetColorU32(ImVec4(0.99f, 0.98f, 0.94f, 1.f));
                    const ImU32 bloomEye = ImGui::GetColorU32(ImVec4(0.95f, 0.84f, 0.50f, 1.f));
                    const ImU32 glintCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 0.94f, 0.78f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.8f * zc), max(0.4f, 1.9f * zc)), groundCol, 0.f, 10);

                    // trunk and three branches fanning up out of the crown
                    const float brX[3] = { -5.6f, 0.4f, 5.8f };
                    const float brY[3] = { -15.2f, -18.4f, -14.8f };
                    ImVec2 crown(px + gust * 0.55f * zc, py - 9.0f * zc);
                    taperCurve(ImVec2(px, py), crown, ImVec2(px + 0.5f * zc, py - 4.8f * zc),
                        max(0.55f, 1.15f * zc), max(0.4f, 0.68f * zc), barkCol, barkCol, 3);
                    for (int b = 0; b < 3; b++)
                    {
                        ImVec2 tip(px + brX[b] * zc + gust * (0.5f + 0.30f * (float)b) * zc, py + brY[b] * zc);
                        taperCurve(crown, tip,
                            ImVec2((crown.x + tip.x) * 0.5f, (crown.y + tip.y) * 0.5f - 1.6f * zc),
                            max(0.4f, 0.55f * zc), max(0.25f, 0.26f * zc), barkCol, barkCol, 3);
                    }

                    // opposite leaf pairs along each branch : two pointed blades
                    // leaving one node in a V, the pair getting shorter toward
                    // the tip. That V is the coffee silhouette
                    for (int b = 0; b < 3; b++)
                    {
                        for (int l = 0; l < 2; l++)
                        {
                            float lt = 0.40f + 0.44f * (float)l;
                            float lx = px + brX[b] * lt * zc + gust * (0.40f + 0.25f * (float)b) * zc;
                            float ly = py + brY[b] * lt * zc;
                            for (int sd = 0; sd < 2; sd++)
                            {
                                float side = (sd == 0) ? -1.f : 1.f;
                                ImVec2 lb(lx, ly);
                                ImVec2 lt2(lx + side * (3.40f - 0.55f * (float)l) * zc, ly - 1.30f * zc);
                                leafShape(lb, lt2, max(0.45f, 1.05f * zc), (sd == 0) ? leafDim : leafCol);
                            }
                        }
                    }

                    // cherries : three clusters of three, the ripe red mass that
                    // makes the shrub read as coffee from a distance
                    const float ckX[3] = { -3.2f, 1.2f, 4.4f };
                    const float ckY[3] = { -12.2f, -14.8f, -11.4f };
                    for (int c = 0; c < 3; c++)
                    {
                        ImVec2 cc(px + ckX[c] * zc + gust * 0.6f * zc, py + ckY[c] * zc);
                        float cr = max(0.4f, 0.55f * zc);
                        // four cherries in a tight diamond : two shaded ones in
                        // front, two catching the light behind
                        draw_list->AddCircleFilled(ImVec2(cc.x - cr * 0.80f, cc.y + cr * 0.55f), cr, cherryDark, 8);
                        draw_list->AddCircleFilled(ImVec2(cc.x + cr * 0.82f, cc.y + cr * 0.38f), cr, cherryDark, 8);
                        draw_list->AddCircleFilled(ImVec2(cc.x - cr * 0.18f, cc.y - cr * 0.55f), cr * 0.95f, accCol, 8);
                        draw_list->AddCircleFilled(ImVec2(cc.x + cr * 0.10f, cc.y + cr * 0.10f), cr * 1.02f, accCol, 8);
                        if (bLush)
                            draw_list->AddCircleFilled(ImVec2(cc.x - cr * 0.42f, cc.y - cr * 0.78f),
                                max(0.2f, cr * 0.28f), glintCol, 5);
                    }

                    // a few white blossoms still on the bush
                    if (bLush)
                    {
                        for (int f = 0; f < 2; f++)
                        {
                            ImVec2 fc(px + ((f == 0) ? -6.0f : 6.2f) * zc + gust * 0.5f * zc,
                                py - (16.8f + 1.4f * (float)f) * zc);
                            for (int pd = 0; pd < 5; pd++)
                            {
                                float pa = (float)pd * 1.2566371f + gust * 0.20f;
                                draw_list->AddCircleFilled(
                                    ImVec2(fc.x + cosf(pa) * 0.62f * zc, fc.y + sinf(pa) * 0.62f * zc),
                                    max(0.25f, 0.34f * zc), bloomCol, 5);
                            }
                            draw_list->AddCircleFilled(fc, max(0.2f, 0.24f * zc), bloomEye, 5);
                        }
                    }
                    break;
                }
                case PLANT_TOBACCO:
                {
                    // tobacco : one thick unbranched stalk with big drooping
                    // ovate leaves alternating up it, biggest at the bottom, and a
                    // crown of pink tubular flowers on top. The leaf silhouette
                    // and that flower crown are what identify the crop
                    float gust = sinf(time * 0.85f + phase * 1.15f);
                    bool bLush = zc > 0.72f;
                    const ImU32 stalkCol = ImGui::GetColorU32(ImVec4(rad->r * 0.92f, rad->g * 0.96f, rad->b * 0.80f, 1.f));
                    const ImU32 leafCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.28f), min(1.f, rad->g * 1.20f), min(1.f, rad->b * 1.05f), 1.f));
                    const ImU32 leafDim = ImGui::GetColorU32(ImVec4(rad->r * 0.80f, rad->g * 0.88f, rad->b * 0.72f, 1.f));
                    const ImU32 veinCol = ImGui::GetColorU32(ImVec4(rad->r * 0.60f, rad->g * 0.70f, rad->b * 0.52f, 0.85f));
                    const ImU32 flowerCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
                    const ImU32 flowerHi = ImGui::GetColorU32(ImVec4(min(1.f, rad->ar * 1.06f + 0.05f), min(1.f, rad->ag * 1.10f + 0.06f), min(1.f, rad->ab * 1.08f + 0.06f), 1.f));
                    const ImU32 flowerEye = ImGui::GetColorU32(ImVec4(0.84f, 0.58f, 0.66f, 1.f));
                    const ImU32 groundCol = ImGui::GetColorU32(ImVec4(0.32f, 0.24f, 0.10f, 0.15f));

                    draw_list->AddEllipseFilled(ImVec2(px, py + 0.5f * zc),
                        ImVec2(max(0.6f, 6.6f * zc), max(0.4f, 1.8f * zc)), groundCol, 0.f, 10);

                    // one heavy stalk, no branching : that is the tobacco habit
                    ImVec2 top(px + gust * 1.5f * zc, py - 26.f * zc);
                    taperCurve(ImVec2(px, py), top, ImVec2(px + gust * 0.5f * zc, py - 13.f * zc),
                        max(0.7f, 1.9f * zc), max(0.4f, 0.72f * zc), stalkCol, stalkCol, 4);

                    // four leaves alternating up the stalk, each one shorter and
                    // narrower than the one below it
                    for (int l = 0; l < 5; l++)
                    {
                        float lv = (float)l;
                        float ly = py - (6.6f + 3.7f * lv) * zc;
                        float side = (l % 2) ? 1.f : -1.f;
                        float reach = 6.4f - 0.65f * lv;   // the low leaves are the big ones
                        float droop = 2.4f - 0.20f * lv;   // and they hang, they do not stick out
                        ImVec2 lb(px + side * 0.7f * zc + gust * 0.9f * zc, ly);
                        ImVec2 ltp(lb.x + side * reach * zc, ly + droop * zc);
                        leafShape(lb, ltp, max(0.5f, (2.70f - 0.20f * lv) * zc), (l % 2) ? leafDim : leafCol);
                        if (bLush)
                            draw_list->AddLine(lb,
                                ImVec2(lb.x + (ltp.x - lb.x) * 0.72f, lb.y + (ltp.y - lb.y) * 0.72f),
                                veinCol, max(0.3f, 0.34f * zc));
                    }

                    // flower crown : three short tubes opening into pink stars
                    for (int f = 0; f < 3; f++)
                    {
                        float fx = top.x + ((float)f - 1.f) * 2.4f * zc + gust * 0.45f * zc;
                        float fy = top.y - (0.5f + 0.9f * (float)(f % 2)) * zc;
                        for (int pd = 0; pd < 5; pd++)
                        {
                            float pa = (float)pd * 1.2566371f + 0.30f;
                            draw_list->AddCircleFilled(
                                ImVec2(fx + cosf(pa) * 0.70f * zc, fy + sinf(pa) * 0.52f * zc),
                                max(0.25f, 0.38f * zc), (pd & 1) ? flowerCol : flowerHi, 5);
                        }
                        draw_list->AddCircleFilled(ImVec2(fx, fy), max(0.2f, 0.28f * zc), flowerEye, 5);
                    }
                    break;
                }
                case PLANT_VINE:
                {
                    // big green mound with grape clusters
                    draw_list->AddEllipseFilled(ImVec2(px, py - 6.f * zc),
                        ImVec2(max(0.8f, 15.f * zc), max(0.6f, 9.f * zc)), baseCol, 0.f, 12);
                    draw_list->AddCircleFilled(ImVec2(px - 6.f * zc + sway * 0.5f, py - 15.f * zc), max(0.35f, 3.3f * zc), accCol, 8);
                    draw_list->AddCircleFilled(ImVec2(px + 3.f * zc + sway * 0.7f, py - 16.5f * zc), max(0.35f, 3.3f * zc), accCol, 8);
                    draw_list->AddCircleFilled(ImVec2(px - 1.5f * zc + sway * 0.6f, py - 10.5f * zc), max(0.35f, 3.3f * zc), accCol, 8);
                    break;
                }
                case PLANT_PALM:
                {
                    // tall trunk + drooping fronds + fruit bunch
                    float topX = px + sway;
                    float topY = py - 36.f * zc;
                    draw_list->AddLine(ImVec2(px, py), ImVec2(topX, topY), baseCol, max(0.5f, 4.8f * zc));
                    for (int f = 0; f < 4; f++)
                    {
                        float fa = (f - 1.5f) * 0.55f;
                        float fx = topX + sinf(fa) * 21.f * zc;
                        float fy = topY + cosf(fa) * 12.f * zc + 7.5f * zc;
                        draw_list->AddLine(ImVec2(topX, topY), ImVec2(fx, fy), baseCol, max(0.4f, 3.3f * zc));
                    }
                    draw_list->AddCircleFilled(ImVec2(topX, topY + 7.5f * zc), max(0.45f, 4.8f * zc), accCol, 10);
                    break;
                }
            }
        }
    }

    //-------------
    // mineral cluster with twinkling glints (stone, copper, iron, silver, ...)
    if (rad && rad->kind == RA_MINERAL)
    {
        const ImU32 rockCol = ImGui::GetColorU32(ImVec4(rad->r, rad->g, rad->b, 1.f));
        const ImU32 rockDark = ImGui::GetColorU32(ImVec4(rad->r * 0.7f, rad->g * 0.7f, rad->b * 0.7f, 1.f));
        const ImU32 accCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
        // three boulders with accent ore veins
        const float bx[3] = { 75.f, 108.f, 60.f };
        const float by[3] = { 122.f, 138.f, 150.f };
        const float br[3] = { 15.f, 11.5f, 9.f };
        for (int i = 0; i < 3; i++)
        {
            ImVec2 c(posX + bx[i] * zoom, posY + by[i] * zoom * m_yScale);
            draw_list->AddCircleFilled(c, br[i] * zoom, rockCol, 12);
            draw_list->AddCircleFilled(ImVec2(c.x + br[i] * 0.35f * zoom, c.y + br[i] * 0.35f * zoom * m_yScale), br[i] * 0.55f * zoom, rockDark, 10);
        }
        // twinkling ore glints
        for (int k = 0; k < 3; k++)
        {
            float tw = sinf(time * 2.4f + (float)t.iTile * 0.7f + k * 2.1f);
            if (tw <= 0.2f)
                continue;
            float gx = posX + (66.f + 18.f * k + (k % 2) * 12.f) * zoom;
            float gy = posY + (120.f + 9.f * k) * zoom * m_yScale;
            float s = (2.5f + 4.5f * tw) * zoom;
            draw_list->AddLine(ImVec2(gx - s, gy), ImVec2(gx + s, gy), accCol, max(0.4f, 1.4f * zoom));
            draw_list->AddLine(ImVec2(gx, gy - s), ImVec2(gx, gy + s), accCol, max(0.4f, 1.4f * zoom));
        }
    }

    //-------------
    // ore outcrops : metals and gems all share one layout — a handful of small
    // outcrops spread over the whole cell, so a deposit reads as a field of ore
    // instead of one pile in a corner — and each one then gets the look it really
    // has in the ground : rusted iron, patina crusted copper, needle niter, black
    // pitchblende with a green glow, cubic halite, kimberlite with cut stones and
    // milky opal drifting through its play of colour
    if (rad && (rad->kind == RA_ORE_IRON || rad->kind == RA_ORE_COPPER
        || rad->kind == RA_ORE_NITER || rad->kind == RA_ORE_URANIUM
        || rad->kind == RA_ORE_SALT || rad->kind == RA_ORE_DIAMOND
        || rad->kind == RA_ORE_OPAL || rad->kind == RA_ORE_COAL
        || rad->kind == RA_ORE_STONE || rad->kind == RA_ORE_JADE
        || rad->kind == RA_ORE_ALUMINUM || rad->kind == RA_ORE_SILVER
        || rad->kind == RA_ORE_MERCURY || rad->kind == RA_ORE_MARBLE
        || rad->kind == RA_ORE_GYPSUM || rad->kind == RA_ORE_AMBER))
    {
        const int oreKind = rad->kind;
        const bool bIron = oreKind == RA_ORE_IRON;
        const bool bCopper = oreKind == RA_ORE_COPPER;
        const bool bNiter = oreKind == RA_ORE_NITER;
        const bool bUranium = oreKind == RA_ORE_URANIUM;
        const bool bSalt = oreKind == RA_ORE_SALT;
        const bool bDiamond = oreKind == RA_ORE_DIAMOND;
        const bool bOpal = oreKind == RA_ORE_OPAL;
        const bool bCoal = oreKind == RA_ORE_COAL;
        const bool bStone = oreKind == RA_ORE_STONE;
        const bool bJade = oreKind == RA_ORE_JADE;
        const bool bAluminum = oreKind == RA_ORE_ALUMINUM;
        const bool bSilver = oreKind == RA_ORE_SILVER;
        const bool bMercury = oreKind == RA_ORE_MERCURY;
        const bool bMarble = oreKind == RA_ORE_MARBLE;
        const bool bGypsum = oreKind == RA_ORE_GYPSUM;
        const bool bAmber = oreKind == RA_ORE_AMBER;
        const bool bGem = bDiamond || bOpal;

        const ImU32 rockCol = ImGui::GetColorU32(ImVec4(rad->r, rad->g, rad->b, 1.f));
        const ImU32 rockDark = ImGui::GetColorU32(ImVec4(rad->r * 0.68f, rad->g * 0.68f, rad->b * 0.74f, 1.f));
        const ImU32 facetCol = ImGui::GetColorU32(ImVec4(min(1.f, rad->r * 1.55f + 0.08f), min(1.f, rad->g * 1.50f + 0.08f), min(1.f, rad->b * 1.46f + 0.08f), 1.f));
        const ImU32 veinCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, bIron ? 0.95f : 0.78f));
        const ImU32 patinaCol = ImGui::GetColorU32(ImVec4(0.34f, 0.66f, 0.48f, 0.90f));
        const ImU32 glintCol = ImGui::GetColorU32(ImVec4(bIron ? 0.86f : 1.f, bIron ? 0.92f : 0.96f, 1.f, 0.85f));
        const ImU32 shadowCol = ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.18f));
        const bool bFine = zoom > 0.55f;

        // mercury is cinnabar, not a lump of metal : it gets its own pass, with
        // the red veins and crystals spread evenly over the whole cell
        if (bMercury)
        {
            DrawCinnabarDeposit(draw_list, t, posX, posY, zoom, m_yScale, time,
                ImVec4(rad->r, rad->g, rad->b, 1.f), ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
        }

        // five outcrops on a staggered grid, jittered per tile : even coverage
        static const float oreX[5] = { 58.f, 100.f, 142.f, 78.f, 126.f };
        static const float oreY[5] = { 92.f, 88.f, 98.f, 136.f, 132.f };
        const int oreCount = bMercury ? 0 : 5;
        for (int k = 0; k < oreCount; k++)
        {
            unsigned int h = t.iTile * 2654435761u + (unsigned int)k * 40503u;
            h = (h ^ (h >> 11)) * 2246822519u;
            float jx = ((float)(h & 0xFF) / 255.f - 0.5f) * 9.f;
            float jy = ((float)((h >> 8) & 0xFF) / 255.f - 0.5f) * 7.f;
            float rr = ((bGem ? 4.6f : 5.6f) + 2.2f * (float)((h >> 16) & 0xFF) / 255.f) * zoom;
            ImVec2 c(posX + (oreX[k] + jx) * zoom, posY + (oreY[k] + jy) * zoom * m_yScale);

            // uranium light sits behind the rock, amber keeps a warm halo of its own
            if (bUranium)
            {
                float gl = 0.10f + 0.05f * sinf(time * 1.8f + (float)t.iTile * 0.6f + (float)k);
                draw_list->AddCircleFilled(c, rr * 2.1f, ImGui::GetColorU32(ImVec4(0.45f, 1.f, 0.40f, gl)), 12);
            }
            if (bAmber)
            {
                float gl = 0.10f + 0.04f * sinf(time * 1.4f + (float)k);
                draw_list->AddCircleFilled(c, rr * 1.9f, ImGui::GetColorU32(ImVec4(1.f, 0.72f, 0.25f, gl)), 12);
            }
            draw_list->AddEllipseFilled(ImVec2(c.x, c.y + rr * 0.66f),
                ImVec2(rr * 1.15f, max(0.4f, rr * 0.42f * m_yScale)), shadowCol, 0.f, 8);

            if (bSalt)
            {
                // halite : crystal cubes, so the lumps are rotated squares with a
                // lit top face instead of round pebbles
                draw_list->AddQuadFilled(ImVec2(c.x - rr * 0.92f, c.y - rr * 0.08f), ImVec2(c.x + rr * 0.02f, c.y - rr * 0.74f),
                    ImVec2(c.x + rr * 0.92f, c.y + rr * 0.10f), ImVec2(c.x - rr * 0.02f, c.y + rr * 0.72f), rockCol);
                draw_list->AddQuadFilled(ImVec2(c.x - rr * 0.28f, c.y + rr * 0.22f), ImVec2(c.x + rr * 0.46f, c.y - rr * 0.30f),
                    ImVec2(c.x + rr * 1.04f, c.y + rr * 0.34f), ImVec2(c.x + rr * 0.30f, c.y + rr * 0.82f), rockDark);
                draw_list->AddQuadFilled(ImVec2(c.x - rr * 0.54f, c.y - rr * 0.30f), ImVec2(c.x - rr * 0.06f, c.y - rr * 0.62f),
                    ImVec2(c.x + rr * 0.40f, c.y - rr * 0.34f), ImVec2(c.x - rr * 0.10f, c.y - rr * 0.02f), facetCol);
            }
            else if (bStone)
            {
                // granite boulders : irregular outlines, not smooth discs
                ImVec2 poly[6];
                for (int v = 0; v < 6; v++)
                {
                    float va = (float)v * 1.0472f + (float)k * 0.70f;
                    float vr = rr * (0.84f + 0.12f * sinf((float)v * 2.3f + (float)k * 1.7f));
                    poly[v] = ImVec2(c.x + cosf(va) * vr, c.y + sinf(va) * vr * 0.84f);
                }
                draw_list->AddConvexPolyFilled(poly, 6, rockCol);
                draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.16f, c.y - rr * 0.32f), rr * 0.44f, facetCol, 7);
                draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.46f, c.y + rr * 0.26f), rr * 0.36f, rockDark, 7);
            }
            else if (bAmber)
            {
                // amber arrives as rounded nodules, so the main mass is an ellipse
                // with a smaller nodule tucked against it
                draw_list->AddEllipseFilled(ImVec2(c.x - rr * 0.20f, c.y), ImVec2(rr * 0.92f, rr * 0.78f), rockCol, 0.18f, 10);
                draw_list->AddEllipseFilled(ImVec2(c.x + rr * 0.52f, c.y + rr * 0.22f),
                    ImVec2(max(0.4f, rr * 0.52f), max(0.35f, rr * 0.44f)), rockDark, -0.20f, 8);
            }
            else
            {
                // a main boulder, a smaller chip beside it, then the lit facet
                draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.30f, c.y), rr * 0.82f, rockCol, 9);
                draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.48f, c.y + rr * 0.22f), rr * 0.62f, rockDark, 9);
                draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.18f, c.y - rr * 0.34f), rr * 0.52f, facetCol, 9);
            }

            if (bFine)
            {
                if (bIron)
                {
                    // rust : a seam creeping across the metal plus a rust bloom
                    ImVec2 rv[3] = {
                        ImVec2(c.x - rr * 0.85f, c.y + rr * 0.10f),
                        ImVec2(c.x - rr * 0.05f, c.y - rr * 0.18f),
                        ImVec2(c.x + rr * 0.80f, c.y + rr * 0.34f) };
                    draw_list->AddPolyline(rv, 3, veinCol, 0, max(0.45f, 0.85f * zoom));
                    draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.42f, c.y - rr * 0.44f),
                        max(0.4f, rr * 0.30f), veinCol, 7);
                }
                else if (bCopper)
                {
                    // copper : green patina crusts eating into the bright metal
                    draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.42f, c.y - rr * 0.30f),
                        max(0.45f, rr * 0.36f), patinaCol, 7);
                    draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.52f, c.y + rr * 0.38f),
                        max(0.4f, rr * 0.28f), patinaCol, 7);
                    // a streak of bare native copper along the shoulder of the lump
                    draw_list->AddLine(ImVec2(c.x - rr * 0.55f, c.y - rr * 0.45f), ImVec2(c.x + rr * 0.25f, c.y - rr * 0.62f),
                        veinCol, max(0.4f, 0.75f * zoom));
                }
                else if (bNiter)
                {
                    // niter : a crust of tiny radiating saltpeter needles
                    for (int nd = 0; nd < 3; nd++)
                    {
                        float na = (float)nd * 2.1f + (float)k;
                        ImVec2 n0(c.x + cosf(na) * rr * 0.28f, c.y + sinf(na) * rr * 0.20f - rr * 0.34f);
                        ImVec2 n1(n0.x + cosf(na) * (1.4f + 0.8f * (float)((k + nd) % 2)) * zoom,
                            n0.y - (1.5f + 0.9f * (float)(nd % 2)) * zoom);
                        draw_list->AddLine(n0, n1, veinCol, max(0.35f, 0.34f * zoom));
                    }
                    draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.15f, c.y - rr * 0.44f),
                        max(0.4f, rr * 0.28f), veinCol, 6);
                }
                else if (bUranium)
                {
                    // pitchblende : black ore with green crystals, slowly breathing
                    float ug = 0.55f + 0.22f * sinf(time * 2.4f + (float)k);
                    ImVec2 gc0(c.x - rr * 0.10f, c.y - rr * 0.52f);
                    draw_list->AddTriangleFilled(ImVec2(gc0.x - 0.70f * zoom, gc0.y + 0.60f * zoom),
                        ImVec2(gc0.x, gc0.y - 1.10f * zoom), ImVec2(gc0.x + 0.70f * zoom, gc0.y + 0.60f * zoom),
                        ImGui::GetColorU32(ImVec4(0.55f, 1.f, 0.45f, ug)));
                    draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.34f, c.y + rr * 0.10f),
                        max(0.35f, rr * 0.22f), ImGui::GetColorU32(ImVec4(0.70f, 1.f, 0.55f, 0.80f)), 5);
                }
                else if (bDiamond)
                {
                    // kimberlite with cut stones : a faceted lozenge plus the bright
                    // crown triangle, hard against the dark blue rock
                    for (int gm = 0; gm < 2; gm++)
                    {
                        ImVec2 gc(c.x + ((gm == 0) ? -0.28f : 0.38f) * rr, c.y - ((gm == 0) ? 0.30f : 0.02f) * rr);
                        float gr = (0.80f + 0.28f * (float)((k + gm) % 2)) * zoom;
                        draw_list->AddQuadFilled(ImVec2(gc.x, gc.y - gr), ImVec2(gc.x + gr * 0.82f, gc.y),
                            ImVec2(gc.x, gc.y + gr * 0.82f), ImVec2(gc.x - gr * 0.82f, gc.y), veinCol);
                        draw_list->AddTriangleFilled(ImVec2(gc.x, gc.y - gr * 1.25f),
                            ImVec2(gc.x + gr * 0.52f, gc.y - gr * 0.18f), ImVec2(gc.x - gr * 0.52f, gc.y - gr * 0.18f),
                            ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.70f)));
                    }
                }
                else if (bOpal)
                {
                    // opal : milky rock speckled with a play of colour that drifts
                    // slowly through the rainbow
                    for (int op = 0; op < 4; op++)
                    {
                        float oh = fmodf(time * 0.10f + (float)t.iTile * 0.07f + (float)k * 0.17f + (float)op * 0.23f, 1.f);
                        float orr = 1.f, ogg = 1.f, obb = 1.f;
                        ImGui::ColorConvertHSVtoRGB(oh, 0.45f, 1.f, orr, ogg, obb);
                        float ox = c.x + ((float)op - 1.5f) * 0.52f * rr;
                        float oy = c.y - rr * 0.22f + sinf((float)op * 2.0f + (float)k) * rr * 0.28f;
                        draw_list->AddCircleFilled(ImVec2(ox, oy), max(0.35f, rr * 0.26f),
                            ImGui::GetColorU32(ImVec4(orr, ogg, obb, 0.85f)), 6);
                    }
                }
                else if (bSalt)
                {
                    // bright edge along the top cube
                    draw_list->AddLine(ImVec2(c.x - rr * 0.55f, c.y - rr * 0.30f), ImVec2(c.x + rr * 0.30f, c.y - rr * 0.62f),
                        ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f)), max(0.4f, 0.70f * zoom));
                }
                else if (bCoal)
                {
                    // bituminous coal : a glossy conchoidal facet catching the light,
                    // plus a pale mineral parting along the seam
                    ImVec2 gq[4] = {
                        ImVec2(c.x - rr * 0.55f, c.y - rr * 0.20f), ImVec2(c.x - rr * 0.10f, c.y - rr * 0.62f),
                        ImVec2(c.x + rr * 0.42f, c.y - rr * 0.16f), ImVec2(c.x - rr * 0.05f, c.y + rr * 0.24f) };
                    draw_list->AddQuadFilled(gq[0], gq[1], gq[2], gq[3],
                        ImGui::GetColorU32(ImVec4(0.34f, 0.38f, 0.44f, 0.55f)));
                    draw_list->AddLine(ImVec2(c.x - rr * 0.70f, c.y + rr * 0.20f), ImVec2(c.x + rr * 0.28f, c.y + rr * 0.52f),
                        ImGui::GetColorU32(ImVec4(0.66f, 0.66f, 0.62f, 0.32f)), max(0.3f, 0.30f * zoom));
                }
                else if (bStone)
                {
                    // granite : pale mineral speckles and one dark crack
                    for (int sp = 0; sp < 4; sp++)
                    {
                        float sa = (float)sp * 1.62f + (float)k * 1.1f;
                        draw_list->AddCircleFilled(
                            ImVec2(c.x + cosf(sa) * rr * 0.44f, c.y + sinf(sa) * rr * 0.32f - rr * 0.06f),
                            max(0.28f, rr * 0.14f), ImGui::GetColorU32(ImVec4(0.86f, 0.85f, 0.82f, 0.55f)), 5);
                    }
                    draw_list->AddLine(ImVec2(c.x - rr * 0.20f, c.y + rr * 0.62f), ImVec2(c.x + rr * 0.10f, c.y - rr * 0.30f),
                        ImGui::GetColorU32(ImVec4(0.30f, 0.28f, 0.26f, 0.45f)), max(0.3f, 0.28f * zoom));
                }
                else if (bJade)
                {
                    // jade : a waxy green core inside a pale weathered rind
                    draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.16f, c.y + rr * 0.12f), rr * 0.60f,
                        ImGui::GetColorU32(ImVec4(0.80f, 0.85f, 0.76f, 0.80f)), 8);
                    draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.08f, c.y - rr * 0.06f), rr * 0.48f, veinCol, 8);
                    draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.20f, c.y - rr * 0.22f), rr * 0.24f,
                        ImGui::GetColorU32(ImVec4(0.68f, 0.98f, 0.74f, 0.50f)), 6);
                }
                else if (bAluminum)
                {
                    // bauxite : pea ore, so the crust is a cluster of small pisolites,
                    // with one grey metallic chip hinting at the metal inside
                    for (int pz = 0; pz < 4; pz++)
                    {
                        float pa = (float)pz * 1.57f + (float)k * 0.9f;
                        float pr2 = max(0.32f, rr * 0.26f);
                        ImVec2 pc(c.x + cosf(pa) * rr * 0.44f, c.y + sinf(pa) * rr * 0.32f - rr * 0.10f);
                        draw_list->AddCircleFilled(pc, pr2, rockDark, 6);
                        draw_list->AddCircleFilled(ImVec2(pc.x - pr2 * 0.30f, pc.y - pr2 * 0.32f),
                            pr2 * 0.45f, facetCol, 5);
                    }
                    draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.34f, c.y - rr * 0.52f), max(0.35f, rr * 0.24f),
                        ImGui::GetColorU32(ImVec4(0.82f, 0.85f, 0.88f, 1.f)), 6);
                }
                else if (bSilver)
                {
                    // native silver : wiry dendrites of hackly bright metal shot
                    // through dark rock, with one lumpy silver mass
                    ImVec2 d1[3] = {
                        ImVec2(c.x - rr * 0.72f, c.y + rr * 0.12f),
                        ImVec2(c.x - rr * 0.10f, c.y - rr * 0.22f),
                        ImVec2(c.x + rr * 0.62f, c.y + rr * 0.20f) };
                    draw_list->AddPolyline(d1, 3, veinCol, 0, max(0.45f, 0.75f * zoom));
                    draw_list->AddLine(ImVec2(c.x - rr * 0.10f, c.y - rr * 0.22f), ImVec2(c.x + rr * 0.18f, c.y - rr * 0.66f),
                        veinCol, max(0.4f, 0.55f * zoom));
                    draw_list->AddCircleFilled(ImVec2(c.x + rr * 0.40f, c.y - rr * 0.34f),
                        max(0.4f, rr * 0.26f), veinCol, 6);
                }
                else if (bMercury)
                {
                    // cinnabar matrix with quicksilver beading out of it : droplets
                    // rather than veins, because mercury is a liquid metal
                    for (int dq = 0; dq < 3; dq++)
                    {
                        ImVec2 dc(c.x + ((float)dq - 1.f) * rr * 0.42f, c.y - rr * 0.10f + rr * 0.22f * (float)(dq % 2));
                        float dr2 = max(0.35f, rr * (0.22f + 0.06f * (float)(dq % 2)));
                        draw_list->AddCircleFilled(dc, dr2, veinCol, 7);
                        draw_list->AddCircleFilled(ImVec2(dc.x - dr2 * 0.32f, dc.y - dr2 * 0.34f), dr2 * 0.42f,
                            ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.85f)), 5);
                    }
                }
                else if (bMarble)
                {
                    // marble : soft grey veins wandering through the pale stone, and
                    // a polished sheen along the lit face
                    ImVec2 v1[3] = {
                        ImVec2(c.x - rr * 0.80f, c.y - rr * 0.18f),
                        ImVec2(c.x - rr * 0.05f, c.y + rr * 0.06f),
                        ImVec2(c.x + rr * 0.78f, c.y - rr * 0.30f) };
                    draw_list->AddPolyline(v1, 3, veinCol, 0, max(0.35f, 0.42f * zoom));
                    ImVec2 v2[3] = {
                        ImVec2(c.x - rr * 0.42f, c.y + rr * 0.62f),
                        ImVec2(c.x - rr * 0.10f, c.y - rr * 0.04f),
                        ImVec2(c.x + rr * 0.30f, c.y - rr * 0.58f) };
                    draw_list->AddPolyline(v2, 3, veinCol, 0, max(0.3f, 0.32f * zoom));
                    draw_list->AddLine(ImVec2(c.x - rr * 0.55f, c.y - rr * 0.46f), ImVec2(c.x + rr * 0.10f, c.y - rr * 0.64f),
                        ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.55f)), max(0.35f, 0.50f * zoom));
                }
                else if (bGypsum)
                {
                    // gypsum : a fan of selenite blades sticking out of the rock
                    for (int bl = 0; bl < 4; bl++)
                    {
                        float ba = ((float)bl - 1.5f) * 0.42f;
                        ImVec2 b0(c.x + sinf(ba) * rr * 0.30f, c.y - rr * 0.20f);
                        ImVec2 b1(b0.x + sinf(ba) * rr * 0.85f, b0.y - cosf(ba) * rr * 1.05f);
                        draw_list->AddLine(b0, b1, ImGui::GetColorU32(ImVec4(1.f, 1.f, 0.99f, 0.92f)),
                            max(0.4f, 0.42f * zoom));
                        draw_list->AddCircleFilled(b1, max(0.28f, 0.20f * zoom),
                            ImGui::GetColorU32(ImVec4(0.86f, 0.88f, 0.90f, 0.85f)), 5);
                    }
                }
                else if (bAmber)
                {
                    // amber : translucent nodule, warm inner core, darker rind and the
                    // odd dark speck of a trapped insect
                    draw_list->AddEllipseFilled(ImVec2(c.x - rr * 0.06f, c.y - rr * 0.06f),
                        ImVec2(rr * 0.62f, rr * 0.52f), ImGui::GetColorU32(ImVec4(1.f, 0.82f, 0.36f, 0.55f)), 0.15f, 8);
                    draw_list->AddCircleFilled(ImVec2(c.x - rr * 0.30f, c.y - rr * 0.34f), max(0.3f, rr * 0.20f),
                        ImGui::GetColorU32(ImVec4(1.f, 0.95f, 0.72f, 0.85f)), 5);
                    for (int ic = 0; ic < 2; ic++)
                        draw_list->AddCircleFilled(
                            ImVec2(c.x + rr * (0.10f + 0.18f * (float)ic), c.y + rr * (0.08f - 0.16f * (float)ic)),
                            max(0.24f, rr * 0.10f), ImGui::GetColorU32(ImVec4(0.32f, 0.18f, 0.05f, 0.75f)), 4);
                }
            }

            // glint : gems sparkle harder and more often than metal, and plain stone
            // or jade never glint at all
            float tw = sinf(time * 2.1f + (float)t.iTile * 0.7f + (float)k * 1.9f);
            float twMin = bGem ? 0.10f : (bSilver ? 0.20f : (bCoal ? 0.55f
                : (bGypsum ? 0.60f : (bAluminum ? 0.45f : 0.35f))));
            if (!bStone && !bJade && !bMarble && !bAmber && tw > twMin)
            {
                float sp = (1.2f + (bGem ? 3.4f : 2.6f) * tw) * zoom;
                ImVec2 gp(c.x - rr * 0.20f, c.y - rr * 0.36f);
                draw_list->AddLine(ImVec2(gp.x - sp, gp.y), ImVec2(gp.x + sp, gp.y), glintCol, max(0.4f, 1.1f * zoom));
                draw_list->AddLine(ImVec2(gp.x, gp.y - sp), ImVec2(gp.x, gp.y + sp), glintCol, max(0.4f, 1.1f * zoom));
            }
        }
    }

    //-------------
    // diamond sparkles twinkling on the tile
    if (rad && rad->kind == RA_SPARKLE)
    {
        int n = 5 + (int)(t.iTile % 3);
        for (int i = 0; i < n; i++)
        {
            unsigned int h = t.iTile * 747796405u + (unsigned int)i * 2891336453u;
            h = (h ^ (h >> 13)) * 1274126177u;
            float rx = (float)(h & 0xFFFF) / 65535.f;
            float ry = (float)((h >> 16) & 0xFFFF) / 65535.f;
            float tw = sinf(time * (1.8f + rx * 1.5f) + ry * 6.2831853f);
            if (tw <= 0.15f)
                continue;
            float gx = posX + (40.f + rx * 106.f) * zoom;
            float gy = posY + (85.f + ry * 90.f) * zoom * m_yScale;
            float s = (3.f + 9.f * tw) * zoom;
            const ImU32 col = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.55f + 0.45f * tw));
            draw_list->AddLine(ImVec2(gx - s, gy), ImVec2(gx + s, gy), col, max(0.4f, 1.6f * zoom));
            draw_list->AddLine(ImVec2(gx, gy - s), ImVec2(gx, gy + s), col, max(0.4f, 1.6f * zoom));
            draw_list->AddLine(ImVec2(gx - s * 0.5f, gy - s * 0.5f), ImVec2(gx + s * 0.5f, gy + s * 0.5f), col, max(0.4f, 0.9f * zoom));
            draw_list->AddLine(ImVec2(gx - s * 0.5f, gy + s * 0.5f), ImVec2(gx + s * 0.5f, gy - s * 0.5f), col, max(0.4f, 0.9f * zoom));
        }
    }

    //-------------
    // truffles : a wild boar rooting for them, drawn like the cattle, over the
    // mounds of turned soil it has already dug up
    if (rad && rad->kind == RA_TRUFFLE)
    {
        const ImU32 moundCol = ImGui::GetColorU32(ImVec4(rad->r, rad->g, rad->b, 1.f));
        const ImU32 accCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
        // turned soil, flat on the ground at the front of the tile
        for (int i = 0; i < 3; i++)
        {
            float px = posX + (62.f + 32.f * i) * zoom;
            float py = posY + (140.f + 8.f * (i % 2)) * zoom * m_yScale;
            draw_list->AddEllipseFilled(ImVec2(px, py), ImVec2(12.f * zoom, 6.f * zoom * m_yScale), moundCol, 0.f, 12);
            draw_list->AddCircleFilled(ImVec2(px - 5.f * zoom, py - 2.f * zoom * m_yScale), 1.8f * zoom, accCol, 6);
            draw_list->AddCircleFilled(ImVec2(px + 5.f * zoom, py - 1.f * zoom * m_yScale), 1.4f * zoom, accCol, 6);
        }
        // the boar working the ground behind them
        int n = 1 + (int)(t.iTile % 2);
        const float s = 0.66f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.21f + (float)i * 2.4f;
            float hx = posX + (58.f + 60.f * i) * zoom;
            float hy = posY + (104.f + 16.f * (i % 2)) * zoom * m_yScale;
            float x = hx + cosf(time * 0.42f + phase) * 13.f * zoom;
            float y = hy + sinf(time * 0.55f + phase * 1.3f) * 6.f * zoom;
            // rooting comes in bursts : the snout ploughs the soil, then the head
            // lifts to chew and sniff around
            float cycle = 0.5f + 0.5f * sinf(time * 0.7f + phase * 2.f);
            float root = cycle * cycle * cycle;
            float dir = (sinf(time * 0.42f + phase) < 0.f) ? 1.f : -1.f;
            DrawBoar(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, root, (t.iTile + i) % 2);
        }
        // a truffle surfacing under the snout twinkles for a moment
        float tw = sinf(time * 2.f + (float)t.iTile);
        if (tw > 0.3f)
            draw_list->AddCircleFilled(ImVec2(posX + 104.f * zoom, posY + 132.f * zoom * m_yScale),
                (1.5f + tw) * zoom, ImGui::GetColorU32(ImVec4(1.f, 0.95f, 0.7f, 0.8f)), 6);
    }

    //-------------
    // fish resource : a small shoal cruising below the surface, in the same
    // inked cartoon language as the cattle (see DrawFish). Each fish surges and
    // glides on its own beat, so the school breathes instead of sliding
    if (rad && rad->kind == RA_FISH)
    {
        const ImU32 wakeCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.22f));
        int n = 3 + (int)(t.iTile % 2); // 3-4 fish, stable per tile
        const float s = 0.68f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 0.53f + (float)i * 0.41f;
            float u = fmodf(time * 0.10f + phase, 1.f);
            float x = posX + (14.f + u * 156.f) * zoom;
            float y = posY + (92.f + 20.f * (i % 3) + sinf(time * 1.2f + phase * 6.f) * 8.f) * zoom * m_yScale;
            bool bLeft = ((int)(time * 0.10f + phase) % 2) == 1;
            if (bLeft)
                x = posX + 170.f * zoom - (x - posX); // mirrored run
            float dir = bLeft ? -1.f : 1.f;
            float swim = 0.40f + 0.60f * (0.5f + 0.5f * sinf(time * 0.9f + phase * 3.f));
            DrawFish(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, swim, (t.iTile + i) % 3);
            // thin surface wake keeps the fish tied to the water it swims in
            draw_list->AddLine(ImVec2(x - dir * 9.f * zoom, y - 9.f * zoom * m_yScale),
                ImVec2(x + dir * 9.f * zoom, y - 9.f * zoom * m_yScale), wakeCol, max(0.4f, 1.f * zoom));
        }
    }

    //-------------
    // crabs scuttling sideways on a crab resource tile, drawn from above like
    // the turtle and the whale (see DrawCrab) : serrated carapace, eight
    // jointed legs shuffling in sequence and pincers opening in front
    if (rad && rad->kind == RA_CRAB)
    {
        int n = 2 + (int)(t.iTile % 2);
        const float s = 0.62f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 0.91f + (float)i * 2.2f;
            // quick back and forth scuttle
            float osc = time * (1.6f + 0.4f * i) + phase;
            float x = posX + (70.f + 42.f * i + sinf(osc) * 26.f) * zoom;
            float y = posY + (118.f + 22.f * (i % 2) + sinf(time * 0.7f + phase) * 4.f) * zoom * m_yScale;
            float dir = cosf(osc) >= 0.f ? 1.f : -1.f;
            // the legs only churn while the animal is actually on the move
            float scuttle = fabsf(cosf(osc));
            DrawCrab(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, scuttle, (t.iTile + i) % 2);
        }
    }

    //-------------
    // whale surfacing : the back rolls out of the water, blows, and slides
    // under again (see DrawWhale). The body sinks with the breach value, so the
    // animal rides high at the top of the blow and is only a ripple between
    if (rad && rad->kind == RA_WHALE)
    {
        const float period = 8.f;
        float phase = (float)t.iTile * 1.7f;
        float local = fmodf(time + phase, period);
        // a short gap between blows keeps the tile from looking frozen
        if (local < 6.2f)
        {
            float u = local / 6.2f;              // 0..1 through the surfacing
            float breach = sinf(u * 3.14159f);
            breach = breach * breach * (3.f - 2.f * breach); // ease, flat at both ends
            float waterY = posY + 132.f * zoom * m_yScale;
            float cx = posX + 96.f * zoom;
            // awash = sunk to the shoulders, breach = clear of the surface
            float cy = waterY - 4.f * zoom * m_yScale + (1.f - breach) * 16.f * zoom * m_yScale;
            float dir = (((int)t.iTile) % 2) ? 1.f : -1.f;
            DrawWhale(draw_list, ImVec2(cx, cy), 0.70f * zoom, m_yScale, dir, time, phase, breach, (t.iTile) % 2);
        }
    }

    //-------------
    // pearls : bubbles rising with a pearly glint
    if (rad && rad->kind == RA_BUBBLES)
    {
        int n = 5;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 0.47f + i * 0.203f;
            float u = fmodf(time * 0.18f + phase, 1.f);
            float bx = posX + (72.f + 22.f * (i % 3) + sinf(time * 1.5f + phase * 6.f) * 5.f) * zoom;
            float by = posY + (160.f - u * 70.f) * zoom * m_yScale;
            float alpha = 0.5f * (1.f - u) + 0.1f;
            draw_list->AddCircle(ImVec2(bx, by), (2.5f + u * 3.5f) * zoom, ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, alpha)), 10, max(0.4f, 1.1f * zoom));
            // pearl glint at the top of each rise
            if (u > 0.85f)
            {
                float tw = sinf(time * 6.f + phase * 8.f);
                draw_list->AddCircleFilled(ImVec2(bx, by - 3.f * zoom), (1.f + tw * 0.8f) * zoom, ImGui::GetColorU32(ImVec4(1.f, 0.98f, 0.95f, 0.9f)), 6);
            }
        }
    }

    //-------------
    // sea turtles : shells drifting with rowing flippers, seen from above so the
    // scutes stay visible (see DrawTurtle). The hind pair trails the front pair
    // by half a beat, and the stroke comes in pulses rather than a constant flutter
    if (rad && rad->kind == RA_TURTLE)
    {
        int n = 1 + (int)(t.iTile % 2);
        const float s = 0.70f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 0.83f + (float)i * 1.9f;
            float x = posX + (72.f + 45.f * i + cosf(time * 0.25f + phase) * 14.f) * zoom;
            float y = posY + (112.f + 26.f * i + sinf(time * 0.35f + phase) * 6.f) * zoom * m_yScale;
            bool bFaceLeft = cosf(time * 0.25f + phase + 1.57f) < 0.f;
            float dir = bFaceLeft ? -1.f : 1.f;
            float row = 0.45f + 0.55f * (0.5f + 0.5f * sinf(time * 1.1f + phase * 1.7f));
            DrawTurtle(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, row, (t.iTile + i) % 2);
        }
    }

    //-------------
    // elephants on an ivory resource tile : big grey herds with tusks
    if (rad && rad->kind == RA_ELEPHANT)
    {
        const ImU32 bodyCol = ImGui::GetColorU32(ImVec4(rad->r, rad->g, rad->b, 1.f));
        const ImU32 darkCol = ImGui::GetColorU32(ImVec4(rad->r * 0.75f, rad->g * 0.75f, rad->b * 0.75f, 1.f));
        const ImU32 tuskCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 1.f));
        const float zA = 0.5f * zoom; // body geometry scale (half size)
        int n = 1 + (int)(t.iTile % 2); // 1-2 elephants
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.11f + (float)i * 2.9f;
            float hx = posX + (70.f + 46.f * i) * zoom;
            float hy = posY + (112.f + 24.f * i) * zoom * m_yScale;
            float x = hx + cosf(time * 0.22f + phase) * 12.f * zoom;
            float y = hy + sinf(time * 0.3f + phase) * 6.f * zoom;
            float graze = 0.5f + 0.5f * sinf(time * 0.5f + phase * 2.f);
            bool bFaceLeft = cosf(time * 0.22f + phase + 1.57f) < 0.f;
            float dir = bFaceLeft ? -1.f : 1.f;

            // contact shadow
            draw_list->AddEllipseFilled(ImVec2(x, y + 22.f * zA * m_yScale), ImVec2(42.f * zA, 12.f * zA * m_yScale),
                ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.2f)), 0.f, 12);
            // thick legs
            for (int l = 0; l < 4; l++)
                draw_list->AddLine(ImVec2(x + (l - 1.5f) * 18.f * zA, y + 10.f * zA),
                    ImVec2(x + (l - 1.5f) * 18.f * zoom, y + 26.f * zoom), bodyCol, max(0.5f, 9.f * zoom));
            // big body
            draw_list->AddEllipseFilled(ImVec2(x, y), ImVec2(38.f * zA, 23.f * zA), bodyCol, 0.f, 16);
            // head with big ear
            float headY = y - 12.f * zA + graze * 8.f * zA;
            draw_list->AddCircleFilled(ImVec2(x + dir * 40.f * zA, headY), 14.f * zA, bodyCol, 12);
            draw_list->AddEllipseFilled(ImVec2(x + dir * 32.f * zA, headY - 2.f * zA), ImVec2(8.f * zA, 11.f * zA), darkCol, 0.f, 10);
            // tusks
            draw_list->AddLine(ImVec2(x + dir * 48.f * zA, headY + 6.f * zA), ImVec2(x + dir * 56.f * zA, headY + 14.f * zA + graze * 4.f * zA), tuskCol, max(0.4f, 3.f * zA));
            // trunk swinging down
            float swing = sinf(time * 1.1f + phase) * 5.f * zA;
            draw_list->PathClear();
            draw_list->PathLineTo(ImVec2(x + dir * 50.f * zA, headY + 4.f * zA));
            draw_list->PathBezierQuadraticCurveTo(ImVec2(x + dir * (54.f + swing * 0.1f) * zA, headY + 20.f * zA),
                ImVec2(x + dir * (46.f + swing) * zA, headY + 34.f * zA));
            draw_list->PathStroke(bodyCol, 0, max(0.5f, 7.f * zA));
            // tail
            draw_list->AddLine(ImVec2(x - dir * 36.f * zA, y - 4.f * zA), ImVec2(x - dir * 40.f * zA, y + 12.f * zA), bodyCol, max(0.5f, 3.f * zA));
        }
    }

    //-------------
    // beavers on a furs resource tile : each one working its own log, in the
    // same cartoon language as the cattle (see DrawBeaver), with the flat paddle
    // tail and the chisel teeth that say "beaver" at a glance
    if (rad && rad->kind == RA_BEAVER)
    {
        int n = 2 + (int)(t.iTile % 2);
        const float s = 0.62f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.37f + (float)i * 2.6f;
            float hx = posX + (56.f + 46.f * i) * zoom;
            float hy = posY + (112.f + 14.f * (i % 2)) * zoom * m_yScale;
            float x = hx + cosf(time * 0.3f + phase) * 9.f * zoom;
            float y = hy + sinf(time * 0.4f + phase) * 5.f * zoom;
            // a chewing animal does not walk off : it only turns to face the
            // side it happens to be working, and that stays stable per tile
            float dir = (((int)t.iTile + i) % 2) ? 1.f : -1.f;
            // chewing bursts : the head nods fast for a while, then rests
            float cycle = 0.5f + 0.5f * sinf(time * 0.55f + phase * 2.f);
            float gnaw = cycle * cycle * cycle;
            DrawBeaver(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, gnaw, (t.iTile + i) % 2);
        }
    }

    //-------------
    // penguins on a penguins resource tile : a small colony rocking on the ice,
    // inked and flat coloured like the cattle (see DrawPenguin)
    if (rad && rad->kind == RA_PENGUIN)
    {
        int n = 3 + (int)(t.iTile % 3); // 3-5 penguins, stable per tile
        const float s = 0.56f * zoom;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 1.09f + (float)i * 2.4f;
            // the colony stands in a loose group, not on a line
            float hx = posX + (42.f + 44.f * (i % 3) + 22.f * (i / 3)) * zoom;
            float hy = posY + (110.f + 26.f * (i / 3) + 12.f * (i % 2)) * zoom * m_yScale;
            float x = hx + cosf(time * 0.45f + phase) * 10.f * zoom;
            float y = hy + sinf(time * 0.65f + phase) * 4.f * zoom;
            // penguins shuffle rather than walk : a fast side to side rock with
            // the odd turn to face the neighbour
            float waddle = sinf(time * 2.6f + phase);
            float dir = (cosf(time * 0.45f + phase) < 0.f) ? 1.f : -1.f;
            DrawPenguin(draw_list, ImVec2(x, y), s, m_yScale, dir, time, phase, waddle, (t.iTile + i) % 2);
        }
    }

    //-------------
    // oil seep : dark pool with sheen and rising bubbles
    if (rad && rad->kind == RA_OIL)
    {
        const ImU32 poolCol = ImGui::GetColorU32(ImVec4(rad->r, rad->g, rad->b, 0.85f));
        const ImU32 sheenCol = ImGui::GetColorU32(ImVec4(rad->ar, rad->ag, rad->ab, 0.35f));
        ImVec2 c(posX + 93.f * zoom, posY + 130.f * zoom * m_yScale);
        // pool with a rainbow sheen edge
        draw_list->AddEllipseFilled(c, ImVec2(46.f * zoom, 20.f * zoom * m_yScale), poolCol, 0.f, 16);
        draw_list->AddEllipse(c, ImVec2(42.f * zoom, 17.f * zoom * m_yScale), sheenCol, 0.f, 16, max(0.5f, 1.4f * zoom));
        // bubbles rising and popping inside the pool
        for (int i = 0; i < 4; i++)
        {
            float phase = (float)t.iTile * 0.61f + i * 0.27f;
            float u = fmodf(time * 0.5f + phase, 1.f);
            float bx = c.x + cosf(phase * 6.28f) * 30.f * zoom;
            float by = c.y + 8.f * zoom * m_yScale - u * 14.f * zoom * m_yScale;
            float r = (1.5f + u * 2.5f) * zoom;
            if (u < 0.85f)
                draw_list->AddCircleFilled(ImVec2(bx, by), r, ImGui::GetColorU32(ImVec4(0.05f, 0.05f, 0.05f, 0.9f)), 8);
            else
                draw_list->AddCircle(ImVec2(bx, by), r * 1.6f, sheenCol, 8, max(0.4f, 1.f * zoom));
        }
    }

    //-------------
    // swarm of bees around the honey resource
    if (t.resource == honeyRes)
    {
        const int n = 12;
        const ImU32 beeCol = ImGui::GetColorU32(ImVec4(0.95f, 0.75f, 0.10f, 0.9f));
        const ImU32 beeDim = ImGui::GetColorU32(ImVec4(0.75f, 0.58f, 0.08f, 0.7f));
        // swarm center wanders slowly around the tile center
        float cx = posX + (93.f + cosf(time * 0.3f + (float)t.iTile) * 40.f) * zoom;
        float cy = posY + (110.f + sinf(time * 0.4f + (float)t.iTile * 1.7f) * 24.f) * zoom * m_yScale;
        for (int i = 0; i < n; i++)
        {
            float phase = (float)t.iTile * 0.61f + (float)i * 2.39996f; // golden angle spread
            float orbitR = (30.f + 24.f * ((i * 7) % 5) / 4.f) * zoom;
            float wobble = 1.f + 0.4f * sinf(time * 3.f + phase);
            float a = time * (2.2f + 0.5f * ((i * 3) % 4) / 3.f) + phase;
            float x = cx + cosf(a) * orbitR * wobble;
            float y = cy + sinf(a) * orbitR * 0.55f * wobble * m_yScale;
            // bees twinkle in and out of focus (3x size)
            ImU32 col = sinf(time * 5.f + phase * 3.f) > 0.f ? beeCol : beeDim;
            draw_list->AddCircleFilled(ImVec2(x, y), max(0.5f, 4.8f * zoom), col, 8);
        }
    }

    //-------------
    // fish leaping out of the water on fishing boats tiles
    if (t.improvment == fishBoatsImpr)
    {
        // one jump every ~4.5 s, staggered per tile
        const float period = 4.5f;
        const float jumpDur = 1.1f;
        float phase = (float)t.iTile * 0.37f;
        float local = fmodf(time + phase * period, period);
        // water line and arc endpoints inside the tile
        float waterY = posY + 120.f * zoom * m_yScale;
        float x0 = posX + 58.f * zoom;
        float x1 = posX + 128.f * zoom;

        // expanding ripples right after the splash moments
        float tSinceExit = local;              // time since the fish left the water
        float tSinceEntry = local - jumpDur;   // time since it dived back in
        const ImU32 rippleCol = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.5f));
        for (int e = 0; e < 2; e++)
        {
            float tr = e ? tSinceEntry : tSinceExit;
            if (tr < 0.f || tr > 1.f)
                continue;
            float rx = (3.f + tr * 20.f) * zoom;
            float ry = rx * 0.35f * m_yScale;
            ImU32 col = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.45f * (1.f - tr)));
            draw_list->AddEllipse(ImVec2(e ? x1 : x0, waterY), ImVec2(rx, ry), col, 0.f, 12, max(0.5f, 1.2f * zoom));
            draw_list->AddEllipse(ImVec2(e ? x1 : x0, waterY), ImVec2(rx * 0.55f, ry * 0.55f), rippleCol, 0.f, 10, max(0.5f, 0.8f * zoom));
            // splash droplets at the very start
            if (tr < 0.25f)
            {
                for (int d = 0; d < 4; d++)
                {
                    float da = 0.5f + d * 0.55f;
                    float dd = (6.f + 6.f * ((d * 5) % 3) / 2.f) * zoom * (1.f - tr / 0.25f);
                    draw_list->AddCircleFilled(ImVec2((e ? x1 : x0) + cosf(da) * dd, waterY - sinf(da) * dd * m_yScale),
                        max(0.4f, 1.1f * zoom), rippleCol, 5);
                }
            }
        }

        // the fish itself : parabolic arc between the two splash points
        if (local < jumpDur)
        {
            float u = local / jumpDur;
            float x = x0 + (x1 - x0) * u;
            float arcH = 92.f * zoom;
            float y = waterY - arcH * sinf(u * 3.14159f);
            // body follows the flight direction
            float dx = (x1 - x0);
            float dy = -arcH * 3.14159f * cosf(u * 3.14159f) * 0.9f; // scaled slope
            float ang = atan2f(dy, dx);
            // dive into the water : rotate steeply near the entry point
            const ImU32 fishCol = ImGui::GetColorU32(ImVec4(0.65f, 0.78f, 0.88f, 1.f));
            const ImU32 finCol = ImGui::GetColorU32(ImVec4(0.42f, 0.56f, 0.70f, 1.f));
            // body (rotated ellipse) + tail
            draw_list->AddEllipseFilled(ImVec2(x, y), ImVec2(12.f * zoom, 4.8f * zoom), fishCol, ang, 12);
            float tx = x - cosf(ang) * 16.f * zoom;
            float ty = y - sinf(ang) * 16.f * zoom;
            draw_list->AddTriangleFilled(ImVec2(tx, ty),
                ImVec2(tx - cosf(ang + 2.6f) * 9.f * zoom, ty - sinf(ang + 2.6f) * 9.f * zoom),
                ImVec2(tx - cosf(ang - 2.6f) * 9.f * zoom, ty - sinf(ang - 2.6f) * 9.f * zoom), finCol);
            // glint while airborne
            draw_list->AddCircleFilled(ImVec2(x + cosf(ang) * 4.f * zoom, y + sinf(ang) * 4.f * zoom - 3.f * zoom),
                max(0.4f, 2.f * zoom), ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.7f)), 6);
        }
    }

    //-------------
    // rolling surf foam on coast tiles
    if (t.terrain == coastTerrain)
    {
        for (int k = 0; k < 2; k++)
        {
            float u = fmodf(time * 0.16f + (float)t.iTile * 0.11f + k * 0.5f, 1.f);
            float fade = sinf(u * 3.14159f); // in at the top, out at the bottom
            if (fade <= 0.02f)
                continue;
            float yc = posY + (26.f + u * 158.f) * zoom * m_yScale;
            float alpha = 0.30f * fade;
            ImU32 foam = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, alpha));
            ImU32 foamSoft = ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, alpha * 0.5f));
            // two staggered curved crests reading as a breaking wave
            for (int s = 0; s < 2; s++)
            {
                float cx = posX + (48.f + s * 92.f) * zoom;
                float w = 34.f * zoom;
                float bow = 6.f * zoom * fade;
                draw_list->PathClear();
                draw_list->PathLineTo(ImVec2(cx - w, yc));
                draw_list->PathBezierQuadraticCurveTo(ImVec2(cx, yc + bow), ImVec2(cx + w, yc));
                draw_list->PathStroke(s ? foamSoft : foam, 0, max(0.6f, 2.2f * zoom));
            }
        }
    }
}


//-------------
// horse girls on a horses resource tile : a single sprite per girl, animated
// only by translation - a left/right drift plus a light up/down bob. She turns
// around (mirrored sprite) when the drift reverses and kicks dust up behind
// her while she moves. The flat horses resource icon stays on the tile.
//
// no longer called : the horses tile now draws a vector herd in the cattle
// language (see DrawHorse). The sprite is kept so the art can come back.
void Viewer::DrawHorseGirls(const Tile& t, float posX, float posY)
{
    std::map<unsigned int, Asset>::iterator iter = loader.assets.assets.find(loader.assets.horseGirlSprite);
    if (iter == loader.assets.assets.end() || !iter->second.loaded)
        return;
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    ImTextureID tex = (ImTextureID)(uintptr_t)iter->second.TextureID;

    const float SPRITE_AR = 300.f / 572.f;          // sprite width / height
    float time = (float)ImGui::GetTime();
    int n = 2 + (int)(t.iTile % 2);                 // 2-3 horse girls per tile

    for (int i = 0; i < n; i++)
    {
        float sc = (0.88f + 0.12f * (float)((t.iTile + i) % 2)) * zoom;
        float w = 78.f * SPRITE_AR * sc;            // sprite size in screen space
        float h = 78.f * sc * m_yScale;
        float phase = (float)t.iTile * 0.83f + (float)i * 2.31f;
        // left / right drift and up / down bob
        float drift = sinf(time * 0.8f + phase);
        float vel = cosf(time * 0.8f + phase);      // d(drift)/dt, sign = heading
        float speed = fabsf(vel);                   // 0 at the turn, 1 mid stride
        // she runs toward the side she is drifting to : mirror the sprite
        float dir = (vel >= 0.f) ? 1.f : -1.f;
        bool bFlip = dir < 0.f;
        float x = posX + (26.f + 47.f * i) * zoom + drift * 7.f * zoom;
        float gy = posY + (150.f - 7.f * (float)((t.iTile / 2 + i) % 2)) * zoom * m_yScale;
        float y = gy - h + sinf(time * 1.7f + phase) * 3.5f * zoom * m_yScale;

        // contact shadow
        draw_list->AddEllipseFilled(ImVec2(x + w * 0.5f, gy + 2.5f * zoom * m_yScale),
            ImVec2(13.f * sc, 4.f * sc * m_yScale),
            ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.14f)), 0.f, 10);

        // dust kicked up behind the trailing feet, fading out at the turn
        for (int k = 0; k < 3; k++)
        {
            float pu = fmodf(time * 1.5f + k / 3.f + phase * 0.2f, 1.f);
            float px = x + w * 0.5f - dir * (5.f + 18.f * pu) * zoom;
            float py = gy - (1.5f + 5.f * pu) * zoom * m_yScale;
            draw_list->AddCircleFilled(ImVec2(px, py), (1.1f + 2.4f * pu) * zoom,
                ImGui::GetColorU32(ImVec4(0.78f, 0.74f, 0.66f, 0.30f * (1.f - pu) * speed)), 8);
        }

        float u0 = bFlip ? 1.f : 0.f, u1 = bFlip ? 0.f : 1.f;
        draw_list->AddImageQuad(tex,
            ImVec2(x, y), ImVec2(x + w, y), ImVec2(x + w, y + h), ImVec2(x, y + h),
            ImVec2(u0, 0.f), ImVec2(u1, 0.f), ImVec2(u1, 1.f), ImVec2(u0, 1.f));
    }
}




//-------------
// unit engagement symbols in the style of ww2 operational maps : every non
// ranged military unit opens a streamlined arrow toward each adjacent military
// unit, its head replaced by a solid shield when the neighbour is friendly and
// kept pointed when it is hostile. Both sides of a pair open their own arrow,
// so neighbouring units mark each other and the symbols face each other. The
// colour is the marking civ's own colour, ink outlines like a period map.
static unsigned char GetUnitFlags(unsigned int type)
{
	std::map<unsigned int, unsigned char>::const_iterator it = loader.assets.unitFlags.find(type);
	return it == loader.assets.unitFlags.end() ? 0 : it->second;
}

// first military unit of the tile, ranged or not
static const Unit* GetSoldier(const Tile& t)
{
	for (size_t i = 0; i < t.units.size(); i++)
		if (GetUnitFlags(t.units[i]->type) & Assets::UNIT_MILITARY)
			return t.units[i];
	return NULL;
}

// first non ranged military unit : only those mark their neighbours
static const Unit* GetFighter(const Tile& t)
{
	for (size_t i = 0; i < t.units.size(); i++)
	{
		unsigned char f = GetUnitFlags(t.units[i]->type);
		if ((f & Assets::UNIT_MILITARY) && !(f & Assets::UNIT_RANGED))
			return t.units[i];
	}
	return NULL;
}

//-------------------------
// unit flags : the game gives every unit class its own silhouette, and that
// outline is what the eye reads before the glyph inside it :
//   military -> a shield, dome on top and a point at the bottom
//   civilian -> a triangle, point up, whose three edges bow outwards
//               (settler, builder, great people)
//   support  -> a diamond (ram, siege tower, medic, military engineer)
//   trade    -> a cup on land, a disc with a wedge cut out of it at sea
enum UNIT_FLAG_SHAPE
{
	FLAG_SHIELD = 0,
	FLAG_PICK,
	FLAG_DIAMOND,
	FLAG_CUP,
	FLAG_DISC_NOTCH
};

// round the corners of a convex outline : every corner becomes a short
// quadratic arc inside it, which is what makes the plates read as soft
static int RoundPolygon(ImVec2* pts, int n, float radius)
{
	if (n < 3 || n > 12 || radius < 0.5f)
		return n;
	ImVec2 src[12];
	for (int i = 0; i < n; i++)
		src[i] = pts[i];
	int out = 0;
	for (int i = 0; i < n; i++)
	{
		const ImVec2 p = src[i];
		const ImVec2 a = src[(i + n - 1) % n];
		const ImVec2 b = src[(i + 1) % n];
		float dax = a.x - p.x, day = a.y - p.y;
		float dbx = b.x - p.x, dby = b.y - p.y;
		float la = sqrtf(dax * dax + day * day);
		float lb = sqrtf(dbx * dbx + dby * dby);
		if (la < 0.01f || lb < 0.01f)
		{
			pts[out++] = p;
			continue;
		}
		float d = min(radius, min(la, lb) * 0.45f);
		ImVec2 pa(p.x + dax / la * d, p.y + day / la * d);
		ImVec2 pb(p.x + dbx / lb * d, p.y + dby / lb * d);
		for (int s = 0; s <= 4; s++)
		{
			float t = (float)s / 4.f;
			float u = 1.f - t;
			pts[out++] = ImVec2(u * u * pa.x + 2.f * u * t * p.x + t * t * pb.x,
				u * u * pa.y + 2.f * u * t * p.y + t * t * pb.y);
		}
	}
	return out;
}

// outline of one unit flag, centred on c, w wide and h tall. pickBase and
// cupBase are the width of the bottom edge of the civilian and trade plates as
// a fraction of the full width : the glyph sits in the middle of the plate, so
// a narrow base cuts the figure off at the bottom and both are exposed to the
// settings panel
static int BuildUnitFlag(int shape, const ImVec2& c, float w, float h,
	float pickBase, float cupBase, ImVec2* out)
{
	const float hw = w * 0.5f;
	const float top = c.y - h * 0.5f;
	const float bottom = c.y + h * 0.5f;

	if (shape == FLAG_SHIELD)
	{
		// military plate, traced from the game screenshots : a semicircle dome
		// as wide as the plate, a flank that keeps bulging out to its widest
		// point at mid height, and from there a short run into the bottom point
		const float hh = h * 0.5f;
		static const float half[9][2] = {
			{ 0.00f, -1.00f }, { 0.50f, -0.92f }, { 0.78f, -0.72f },
			{ 0.93f, -0.48f }, { 1.00f, -0.18f }, { 0.95f,  0.18f },
			{ 0.80f,  0.50f }, { 0.50f,  0.78f }, { 0.00f,  1.00f },
		};
		ImVec2 cp[16];
		int nCp = 0;
		for (int i = 0; i < 9; i++)          // right flank, apex down to the point
			cp[nCp++] = ImVec2(c.x + half[i][0] * hw, c.y + half[i][1] * hh);
		for (int i = 7; i >= 1; i--)         // left flank, mirrored back up
			cp[nCp++] = ImVec2(c.x - half[i][0] * hw, c.y + half[i][1] * hh);
		// closed Catmull-Rom keeps the dome round and the point crisp
		const int seg = 3;
		int n = 0;
		for (int i = 0; i < nCp; i++)
		{
			const ImVec2& p0 = cp[(i + nCp - 1) % nCp];
			const ImVec2& p1 = cp[i];
			const ImVec2& p2 = cp[(i + 1) % nCp];
			const ImVec2& p3 = cp[(i + 2) % nCp];
			for (int s = 0; s < seg; s++)
			{
				const float t = (float)s / (float)seg;
				const float t2 = t * t, t3 = t2 * t;
				out[n++] = ImVec2(
					0.5f * (2.f * p1.x + (-p0.x + p2.x) * t
						+ (2.f * p0.x - 5.f * p1.x + 4.f * p2.x - p3.x) * t2
						+ (-p0.x + 3.f * p1.x - 3.f * p2.x + p3.x) * t3),
					0.5f * (2.f * p1.y + (-p0.y + p2.y) * t
						+ (2.f * p0.y - 5.f * p1.y + 4.f * p2.y - p3.y) * t2
						+ (-p0.y + 3.f * p1.y - 3.f * p2.y + p3.y) * t3));
			}
		}
		return n;
	}
	if (shape == FLAG_PICK)
	{
		// civilian plate, traced from the game screenshot : a round point at
		// the top, two shoulders that bow outwards and a base that sags below
		// the line joining them. The three corners plus two points on every
		// edge are handed to a closed Catmull-Rom, which is what rounds the
		// corners while keeping the edges convex
		// pickBase is the bow : 1 is the standard bend, 0 straightens the edges
		// until the plate reads as a plain triangle again, and the setting goes
		// past 1 for a plate that is almost a rounded blob
		const float bow = 0.18f * ImClamp(pickBase, 0.f, 2.f);
		const float k = 0.8660254f;
		// unit circumradius, apex up, centroid on the origin. Two points sit on
		// every edge, so the whole edge bows instead of only its middle, which
		// is what keeps the flanks from reading as straight lines
		const ImVec2 corner[3] = {
			ImVec2(0.f, -1.f),   // apex
			ImVec2(k, 0.5f),     // lower right
			ImVec2(-k, 0.5f),    // lower left
		};
		ImVec2 cp[9];
		int nCp = 0;
		for (int e = 0; e < 3; e++)
		{
			const ImVec2& p = corner[e];
			const ImVec2& q = corner[(e + 1) % 3];
			const float dx = q.x - p.x, dy = q.y - p.y;
			const float len = sqrtf(dx * dx + dy * dy);
			const float ux = dx / len, uy = dy / len;
			float nx = uy, ny = -ux;                  // outward normal
			if (nx * (p.x + q.x) + ny * (p.y + q.y) < 0.f)
			{
				nx = -nx;
				ny = -ny;
			}
			cp[nCp++] = p;
			for (int s = 1; s < 3; s++)
			{
				const float t = (float)s / 3.f;
				// parabolic profile : the edge leaves the corners in the
				// straight direction and swells by bow at its middle
				const float off = bow * 4.f * t * (1.f - t);
				cp[nCp++] = ImVec2(p.x + ux * len * t + nx * off,
					p.y + uy * len * t + ny * off);
			}
		}
		const int seg = 6;                            // 54 samples in all
		ImVec2 raw[54];
		int n = 0;
		float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
		for (int i = 0; i < nCp; i++)
		{
			const ImVec2& p0 = cp[(i + nCp - 1) % nCp];
			const ImVec2& p1 = cp[i];
			const ImVec2& p2 = cp[(i + 1) % nCp];
			const ImVec2& p3 = cp[(i + 2) % nCp];
			for (int s = 0; s < seg; s++)
			{
				const float t = (float)s / (float)seg;
				const float t2 = t * t, t3 = t2 * t;
				// the bows overshoot the triangle in both directions, so the
				// sample is fitted into the plate box afterwards
				ImVec2 q(
					0.5f * (2.f * p1.x + (-p0.x + p2.x) * t
						+ (2.f * p0.x - 5.f * p1.x + 4.f * p2.x - p3.x) * t2
						+ (-p0.x + 3.f * p1.x - 3.f * p2.x + p3.x) * t3),
					0.5f * (2.f * p1.y + (-p0.y + p2.y) * t
						+ (2.f * p0.y - 5.f * p1.y + 4.f * p2.y - p3.y) * t2
						+ (-p0.y + 3.f * p1.y - 3.f * p2.y + p3.y) * t3));
				raw[n++] = q;
				minX = min(minX, q.x);
				maxX = max(maxX, q.x);
				minY = min(minY, q.y);
				maxY = max(maxY, q.y);
			}
		}
		const float ix = w / max(maxX - minX, 0.01f);
		const float iy = h / max(maxY - minY, 0.01f);
		const float mx = (maxX + minX) * 0.5f;
		const float my = (maxY + minY) * 0.5f;
		for (int i = 0; i < n; i++)
			out[i] = ImVec2(c.x + (raw[i].x - mx) * ix,
				c.y + (raw[i].y - my) * iy);
		return n;
	}
	if (shape == FLAG_DIAMOND)
	{
		out[0] = ImVec2(c.x, top);
		out[1] = ImVec2(c.x + hw, c.y);
		out[2] = ImVec2(c.x, bottom);
		out[3] = ImVec2(c.x - hw, c.y);
		return RoundPolygon(out, 4, min(w, h) * 0.15f);
	}
	if (shape == FLAG_CUP)
	{
		// land trade flag, traced from the game screenshot : a wide flat top that
		// tapers to a narrow neck, two small wings stepping out at the bottom of
		// the taper, and from the wings the edges run into a centre point. cupBase
		// moves the wings in or out
		const float neck = hw * 0.51f;                          // half width at the neck
		const float wing = hw * ImClamp(cupBase, 0.30f, 1.f);    // half width at the wings
		const float neckY = bottom - h * 0.30f;
		const float wingY = bottom - h * 0.275f;
		out[0] = ImVec2(c.x - hw, top);
		out[1] = ImVec2(c.x + hw, top);
		out[2] = ImVec2(c.x + neck, neckY);
		out[3] = ImVec2(c.x + wing, wingY);
		out[4] = ImVec2(c.x, bottom);
		out[5] = ImVec2(c.x - wing, wingY);
		out[6] = ImVec2(c.x - neck, neckY);
		return RoundPolygon(out, 7, hw * 0.12f);
	}
	// FLAG_DISC_NOTCH : the sea trade flag, traced from the game screenshot : a
	// round left side, flat top and bottom running into two sharp right corners,
	// and a wide wedge notched out of the right edge between them
	int n = 0;
	const float rx = hw;
	const float ry = h * 0.5f;
	const int arcSteps = 26;
	for (int i = 0; i <= arcSteps; i++)      // left side, bottom to top
	{
		float a = (110.f + 140.f * (float)i / arcSteps) * 3.14159265f / 180.f;
		out[n++] = ImVec2(c.x + cosf(a) * rx, c.y + sinf(a) * ry);
	}
	out[n++] = ImVec2(c.x + rx, c.y - ry * 0.98f);           // upper right corner
	out[n++] = ImVec2(c.x + rx * 0.66f, c.y);                // apex of the wedge
	out[n++] = ImVec2(c.x + rx, c.y + ry * 0.98f);           // lower right corner
	return n;
}

// five pointed star, traced from the game screenshots : the army and corps
// badges over a military plate are cream stars with a dark rim, a little
// stubbier than a textbook star. Drawn rather than textured so it stays crisp
// at every zoom, and modelled so it reads as a solid object : a cast shadow
// under it, a face lit from the upper left, a bevel along the facets and one
// hot spot on the lit side
static void DrawStar(ImDrawList* dl, ImVec2 c, float r, ImU32 rim)
{
	ImVec2 pts[10];
	for (int i = 0; i < 10; i++)
	{
		const float a = -1.5707964f + (float)i * 0.62831853f;   // pi / 5 apart
		const float rr = (i & 1) ? r * 0.47f : r;
		pts[i] = ImVec2(c.x + cosf(a) * rr, c.y + sinf(a) * rr);
	}

	dl->PushTextureID(ImGui::GetIO().Fonts->TexID);
	const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();

	// cast shadow : the badge floats over the plate, so it drops one a little
	// down and to the right of the light
	{
		ImVec2 sh[10];
		for (int i = 0; i < 10; i++)
			sh[i] = ImVec2(pts[i].x + r * 0.08f, pts[i].y + r * 0.13f);
		const ImVec2 hub(c.x + r * 0.08f, c.y + r * 0.13f);
		dl->PrimReserve(30, 30);
		for (int k = 0; k < 10; k++)
		{
			dl->PrimVtx(hub, uv, IM_COL32(24, 16, 4, 100));
			dl->PrimVtx(sh[k], uv, IM_COL32(24, 16, 4, 30));
			dl->PrimVtx(sh[(k + 1) % 10], uv, IM_COL32(24, 16, 4, 30));
		}
	}

	// face : the upper left half takes the light and the lower right half is
	// covered by shadow, split along the diagonal. Each fan triangle is diced
	// into a small lattice, so the split runs straight along that diagonal
	// instead of breaking at the fan edges
	auto faceAt = [&](const ImVec2& p)
	{
		const float nx = ImClamp((p.x - c.x) / max(r, 1.f), -1.f, 1.f);
		const float ny = ImClamp((p.y - c.y) / max(r, 1.f), -1.f, 1.f);
		// -1 at the upper left corner, +1 at the lower right one
		const float d = 0.5f * (nx + ny);
		float lit = ImClamp(0.5f - 1.55f * d, 0.f, 1.f);
		lit = lit * lit * (3.f - 2.f * lit);          // smoothstep : steep, still soft
		return ImGui::GetColorU32(ImVec4(
			0.28f + 0.72f * lit,
			0.20f + 0.79f * lit,
			0.10f + 0.82f * lit, 1.f));
	};
	const int sub = 3;                                // lattice layers per fan slice
	dl->PrimReserve(3 * 10 * sub * sub, 3 * 10 * sub * sub);
	for (int k = 0; k < 10; k++)
	{
		const ImVec2& a = pts[k];
		const ImVec2& b = pts[(k + 1) % 10];
		ImVec2 g[4][4];
		for (int i = 0; i <= sub; i++)
			for (int j = 0; i + j <= sub; j++)
			{
				const float u = (float)i / (float)sub, v = (float)j / (float)sub;
				g[i][j] = ImVec2(c.x + (a.x - c.x) * u + (b.x - c.x) * v,
					c.y + (a.y - c.y) * u + (b.y - c.y) * v);
			}
		for (int i = 0; i < sub; i++)
			for (int j = 0; i + j < sub; j++)
			{
				dl->PrimVtx(g[i][j], uv, faceAt(g[i][j]));
				dl->PrimVtx(g[i + 1][j], uv, faceAt(g[i + 1][j]));
				dl->PrimVtx(g[i][j + 1], uv, faceAt(g[i][j + 1]));
				if (i + j < sub - 1)
				{
					dl->PrimVtx(g[i + 1][j], uv, faceAt(g[i + 1][j]));
					dl->PrimVtx(g[i + 1][j + 1], uv, faceAt(g[i + 1][j + 1]));
					dl->PrimVtx(g[i][j + 1], uv, faceAt(g[i][j + 1]));
				}
			}
	}

	// bevel : only the lit half of the outline takes a bright turn, the way a
	// stamped facet catches the light. The trailing half is left plain, so the
	// inner star never reads as a second shape inside the first
	{
		ImVec2 inner[10];
		for (int i = 0; i < 10; i++)
			inner[i] = ImVec2(c.x + (pts[i].x - c.x) * 0.90f,
				c.y + (pts[i].y - c.y) * 0.90f);
		const float bw = max(0.6f, r * 0.10f);
		for (int k = 0; k < 10; k++)
		{
			const ImVec2& a = inner[k];
			const ImVec2& b = inner[(k + 1) % 10];
			const float mx = 0.5f * (a.x + b.x) - c.x;
			const float my = 0.5f * (a.y + b.y) - c.y;
			const float lit = ImClamp(0.5f - 0.40f * mx / max(r, 1.f) - 0.55f * my / max(r, 1.f), 0.f, 1.f);
			if (lit > 0.5f)
				dl->AddLine(a, b, ImGui::GetColorU32(ImVec4(1.f, 0.99f, 0.93f, 0.55f * (lit - 0.5f) * 2.f)), bw);
		}
	}

	// specular : one soft hot spot on the lit facet, kept inside the body so
	// the highlight never spills over the silhouette
	{
		const ImVec2 hp(c.x - r * 0.09f, c.y - r * 0.15f);
		const float hx = r * 0.14f, hy = r * 0.09f;
		ImVec2 el[10];
		for (int i = 0; i < 10; i++)
		{
			const float a = 6.2831853f * (float)i / 10.f;
			el[i] = ImVec2(hp.x + cosf(a) * hx, hp.y + sinf(a) * hy);
		}
		dl->AddConvexPolyFilled(el, 10, IM_COL32(255, 255, 250, 165));
	}

	dl->PopTextureID();

	// ink rim last, so it wraps the facets instead of being covered by them
	dl->AddPolyline(pts, 10, rim, ImDrawFlags_Closed, max(1.f, r * 0.11f));
}

// solid heraldic shield : the head of a support arrow
static void DrawShieldHead(ImDrawList* dl, ImVec2 c, float ks, ImU32 fill, ImU32 edge)
{
	float w = 10.5f * ks, h = 14.f * ks;
	ImVec2 pts[5] = {
		ImVec2(c.x - w, c.y - h * 0.85f),
		ImVec2(c.x + w, c.y - h * 0.85f),
		ImVec2(c.x + w, c.y + h * 0.10f),
		ImVec2(c.x, c.y + h),
		ImVec2(c.x - w, c.y + h * 0.10f),
	};
	dl->AddPolyline(pts, 5, edge, true, 3.2f * ks);
	dl->AddConvexPolyFilled(pts, 5, fill);
}

// streamlined engagement arrow : wide at the tail, tapering into a barbed
// point, the way operational arrows are drawn on ww2 maps. For a support arrow
// the shaft is kept and only the point is replaced by a shield.
static void DrawEngageArrow(ImDrawList* dl, ImVec2 a, ImVec2 b, float ks, float th, ImU32 fill, ImU32 edge, bool bShield)
{
	float dx = b.x - a.x, dy = b.y - a.y;
	float len = sqrtf(dx * dx + dy * dy);
	if (len < 8.f)
		return;
	dx /= len;
	dy /= len;
	ImVec2 n(-dy, dx);

	// th is the user thickness factor : every width, outline included, scales
	float wTail = 8.f * ks * th;
	float wNeck = 5.5f * ks * th;
	float edgeW = (1.6f + 1.6f * th) * ks;
	// the shield sits on the point, the barbed head is built just behind it
	float headLen = bShield ? 6.f * ks : min(20.f * ks, len * 0.55f);
	ImVec2 neck(b.x - dx * headLen, b.y - dy * headLen);

	ImVec2 body[4] = {
		ImVec2(a.x + n.x * wTail, a.y + n.y * wTail),
		ImVec2(neck.x + n.x * wNeck, neck.y + n.y * wNeck),
		ImVec2(neck.x - n.x * wNeck, neck.y - n.y * wNeck),
		ImVec2(a.x - n.x * wTail, a.y - n.y * wTail),
	};
	dl->AddPolyline(body, 4, edge, true, edgeW);
	dl->AddConvexPolyFilled(body, 4, fill);

	if (bShield)
	{
		DrawShieldHead(dl, neck, ks, fill, edge);
		return;
	}

	float wBarb = 11.f * ks * th;
	ImVec2 head[5] = {
		body[1],
		ImVec2(neck.x + n.x * wBarb, neck.y + n.y * wBarb),
		b,
		ImVec2(neck.x - n.x * wBarb, neck.y - n.y * wBarb),
		body[2],
	};
	dl->AddPolyline(head, 5, edge, true, edgeW);
	// the barbed head is concave, so it is filled as three triangles
	dl->AddTriangleFilled(head[0], head[1], head[2], fill);
	dl->AddTriangleFilled(head[0], head[2], head[4], fill);
	dl->AddTriangleFilled(head[4], head[2], head[3], fill);
}

void Viewer::DrawUnitArrows(const ImVec2* tilePos)
{
	CivVIState& State = loader.States[iCurrentState];
	ImDrawList* draw_list = ImGui::GetWindowDrawList();
	draw_list->Flags |= ImDrawListFlags_AntiAliasedLines;

	// annotation scale : legible when zoomed out, no billboards when zoomed in
	float ks = zoom < 0.65f ? 0.65f : (zoom > 1.35f ? 1.35f : zoom);
	float mapWidth = State.width * HEX_WIDTH * zoom;

	for (int iTile = 0; iTile < (int)State.tiles.size(); iTile++)
	{
		const Tile& a = State.tiles[iTile];
		if (a.units.empty() || IsVisible(a.iTile) != V_TOTAL)
			continue;
		// every military unit marks its neighbours : a ranged one only shows the
		// support shield, a non ranged one opens the attack arrow as well. The
		// reverse arrow of a pair is opened when that neighbour is visited in
		// turn, so adjacent units mark each other and the symbols face each
		// other.
		const Unit* soldierA = GetSoldier(a);
		const Unit* fighterA = GetFighter(a);
		if (!soldierA && !fighterA)
			continue;
		const Unit* unitA = fighterA ? fighterA : soldierA;
		if (!unitA->player)
			continue;
		int iPlayerA = unitA->player->iPlayer;
		if (iPlayerA < 0 || iPlayerA >= 64)
			continue;

		for (int k = 0; k < 6; k++)
		{
			int iOther = getNeighbour(k, iTile, State);
			if (iOther < 0)
				continue;
			const Tile& b = State.tiles[iOther];
			if (b.units.empty() || IsVisible(b.iTile) != V_TOTAL)
				continue;
			const Unit* soldierB = GetSoldier(b);
			if (!soldierB || !soldierB->player)
				continue;
			int iPlayerB = soldierB->player->iPlayer;
			if (iPlayerB < 0 || iPlayerB >= 64)
				continue;

			bool bSupport = (iPlayerA == iPlayerB);
			if (!bSupport && !fighterA)
				continue;                        // ranged units never attack

			ImVec2 ca(tilePos[iTile].x + HEX_WIDTH * 0.5f * zoom, tilePos[iTile].y + HEX_HEIGHT * 0.5f * zoom * m_yScale);
			ImVec2 cb(tilePos[iOther].x + HEX_WIDTH * 0.5f * zoom, tilePos[iOther].y + HEX_HEIGHT * 0.5f * zoom * m_yScale);
			// horizontal wrap : keep the symbol on the near copy of the map
			ImVec2 from = ca;
			ImVec2 to = cb;
			if (fabsf(to.x - from.x) > mapWidth * 0.5f)
			{
				if (from.x < to.x)
					from.x += mapWidth;
				else
					to.x += mapWidth;
			}

			float dx = to.x - from.x, dy = to.y - from.y;
			float len = sqrtf(dx * dx + dy * dy);
			if (len < 8.f)
				continue;
			dx /= len;
			dy /= len;

			// each direction keeps its own right hand side : the two arrows of
			// a mutual pair run parallel instead of covering each other
			ImVec2 n(-dy, dx);
			float off = 10.f * ks;
			from.x += n.x * off;
			from.y += n.y * off;
			to.x += n.x * off;
			to.y += n.y * off;

			// civ colour, softened the way borders and unit plates are
			const ImVec4& prim = State.pGame->playersInfo[iPlayerA].primaryColor;
			ImVec4 col(prim.x * 0.72f + 0.28f * 0.95f,
				prim.y * 0.72f + 0.28f * 0.92f,
				prim.z * 0.72f + 0.28f * 0.86f, 0.95f);
			ImU32 fill = ImGui::GetColorU32(col);
			ImU32 edge = ImGui::GetColorU32(ImVec4(0.12f, 0.10f, 0.07f, 0.85f));

			// symbol starts clear of the marking plate and stops short of the
			// marked one, so both unit icons stay readable
			ImVec2 p0(from.x + dx * len * 0.26f, from.y + dy * len * 0.26f);
			ImVec2 p1(from.x + dx * len * 0.72f, from.y + dy * len * 0.72f);

			// support keeps the shaft and swaps only the point for a shield,
			// attack ends in the barbed point
			DrawEngageArrow(draw_list, p0, p1, ks, arrowThickness, fill, edge, bSupport);
		}
	}
}

const char* types[] = { "", "布尔", "整数", "3","4","字符串","UTF 字符串","7","8","9","对象","数组","12","13","14","15","16","17","18","19","时间戳","21","22","23","压缩" };
//-------------------------
// the plate of one unit, drawn at the corner the caller hands over : the tile
// loop passes the hex the unit stands on
void Viewer::DrawUnitFlag(const Unit& u, float hexX, float hexY, int groupCount,
    int groupIndex, float scale, bool bWater, int phaseSeed)
{
    const float zoom = scale;   // the map passes its own zoom
    if (iCurrentState < 0 || iCurrentState >= loader.loadedStateCount)
        return;
    CivVIState& State = loader.States[iCurrentState];
    // the slots of a group of one to six units, in tile space : a lone unit sits
    // in the middle of its hex, larger groups spread around it
    static const float groupPos[6][12] =
    {
        {0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f},
        {-40.f, 0.f, 40.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f},
        {-40.f, -20.f, 40.f, -20.f, 0.f, 40.f, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f},
        {-40.f, -20.f, 40.f, -20.f, -40.f, 40.f, 40.f, 40.f, 0.f, 0.f, 0.f, 0.f},
        {-40.f, -20.f, 40.f, -20.f, -40.f, 40.f, 40.f, 40.f, 0.f, 80.f, 0.f, 0.f},
        {-40.f, -20.f, 40.f, -20.f, -40.f, 40.f, 40.f, 40.f, -40.f, 80.f, 40.f, 80.f},
    };
                groupCount = ImClamp(groupCount, 0, 5);
                groupIndex = ImClamp(groupIndex, 0, 5);
                const PlayerInfo& pInfo = State.pGame->playersInfo[u.player->iPlayer];
                ImVec2 relativePosGroup = ImVec2(hexX + (50.f + groupPos[groupCount][groupIndex * 2]) * zoom, hexY + (60.f + groupPos[groupCount][(groupIndex * 2) + 1]) * zoom * m_yScale);
                // pseudo 3D : subtle idle bob so units feel alive on the map
                if (bUnitAnim)
                    relativePosGroup.y += sinf((float)ImGui::GetTime() * 2.2f + (float)phaseSeed * 1.7f + (float)groupIndex) * 2.5f * zoom;
                ImGui::SetCursorPos(relativePosGroup);
                ImDrawList* draw_list = ImGui::GetWindowDrawList();
                ImVec2 finalPosA = ImVec2(relativePosGroup.x, relativePosGroup.y);
                ImVec2 finalPosB = finalPosA;
                finalPosB.x += 80.f * zoom;
                finalPosB.y += 80.f * zoom;
                const ImVec2 unitCenter(finalPosA.x + 40.f * zoom, finalPosA.y + 38.f * zoom);

                //-------------------------
                // the game draws a unit at map zoom as a flag whose silhouette
                // tells the class before the glyph does : a shield for the
                // army, a pick for civilians, a diamond for support and a cup
                // (a notched disc at sea) for trade. Pale civ colour on the
                // face, the secondary colour in the glyph, one ink rim
                const unsigned char uFlags = GetUnitFlags(u.type);
                int flagShape = FLAG_SHIELD;
                float uw = 58.f * zoom;      // plate width
                float uh = 66.f * zoom;      // plate height
                // every plate keeps its outline, only the size changes : the
                // civilian and trade shields have their own setting, so a map
                // crowded with caravans can shrink them without touching the
                // settlers standing next to them
                const float flagScale = ImClamp(unitFlagScale, 1.f, 2.5f);
                const float tradeScale = ImClamp(unitFlagTradeScale, 0.5f, 2.5f);
                const float milScale = ImClamp(unitFlagMilitaryScale, 0.5f, 2.5f);
                if (flagShape == FLAG_SHIELD)
                {
                    uw = 58.f * zoom * milScale;
                    uh = 66.f * zoom * milScale;
                }
                if (uFlags & Assets::UNIT_TRADE)
                {
                    if (bWater)
                    {
                        flagShape = FLAG_DISC_NOTCH;
                        uw = 56.f * zoom * tradeScale;
                        uh = 52.f * zoom * tradeScale;
                    }
                    else
                    {
                        flagShape = FLAG_CUP;
                        uw = 56.f * zoom * tradeScale;
                        uh = 54.f * zoom * tradeScale;
                    }
                }
                else if (uFlags & Assets::UNIT_SUPPORT)
                {
                    flagShape = FLAG_DIAMOND;
                    const float supScale = ImClamp(unitFlagSupportScale, 0.5f, 2.5f);
                    uw = 56.f * zoom * supScale;
                    uh = 56.f * zoom * supScale;
                }
                else if (uFlags & Assets::UNIT_CIVILIAN)
                {
                    flagShape = FLAG_PICK;
                    uw = 56.f * zoom * flagScale;
                    uh = 56.f * zoom * flagScale;
                }
                ImVec2 shield[64];
                const int nShield = BuildUnitFlag(flagShape, unitCenter, uw, uh,
                    unitFlagPickBase, unitFlagCupBase, shield);
                const float plateTop = unitCenter.y - uh * 0.5f;
                const float plateBot = unitCenter.y + uh * 0.5f;

                // contact shadow : the flag stands on the tile rather than
                // floating over it
                DrawGroundShadow(ImVec2(unitCenter.x, plateBot - 2.f * zoom),
                    uw * 0.46f, max(3.f, 6.f * zoom * m_yScale), 0.26f);

                // painted face : the light comes from above, so the middle of
                // the plate is the brightest point, the shoulders a touch darker
                // and the lower edge the darkest. Filling with a fan lets every
                // vertex carry its own colour, which is what gives the soft
                // gradient the game's flags have instead of a flat wash
                ImVec4 prim = pInfo.primaryColor;
                ImVec4 litCol(
                    prim.x * 0.26f + 0.74f * 0.98f,
                    prim.y * 0.26f + 0.74f * 0.98f,
                    prim.z * 0.26f + 0.74f * 0.96f, 1.f);
                ImVec4 shadeCol(
                    prim.x * 0.84f + 0.16f * 0.90f,
                    prim.y * 0.84f + 0.16f * 0.88f,
                    prim.z * 0.84f + 0.16f * 0.82f, 1.f);
                auto faceAt = [&](float y, float edge)
                {
                    float t = ImClamp((y - plateTop) / max(uh, 1.f), 0.f, 1.f);
                    // the rim is slightly darker than the middle, which reads as
                    // a rounded face with the light resting on it
                    float k = 1.f - 0.13f * edge;
                    return ImGui::GetColorU32(ImVec4(
                        (litCol.x + (shadeCol.x - litCol.x) * t) * k,
                        (litCol.y + (shadeCol.y - litCol.y) * t) * k,
                        (litCol.z + (shadeCol.z - litCol.z) * t) * k, 1.f));
                };

                // fill : a fan around the plate centre, so the notched trade
                // disc (a concave outline) fills correctly too
                ImVec2 hub(0.f, 0.f);
                for (int k = 0; k < nShield; k++)
                {
                    hub.x += shield[k].x;
                    hub.y += shield[k].y;
                }
                hub.x /= (float)nShield;
                hub.y /= (float)nShield;
                draw_list->PushTextureID(ImGui::GetIO().Fonts->TexID);
                const ImVec2 wuv = ImGui::GetFontTexUvWhitePixel();
                draw_list->PrimReserve(3 * nShield, 3 * nShield);
                for (int k = 0; k < nShield; k++)
                {
                    const ImVec2& a = shield[k];
                    const ImVec2& b = shield[(k + 1) % nShield];
                    draw_list->PrimVtx(hub, wuv, faceAt(hub.y, 0.f));
                    draw_list->PrimVtx(a, wuv, faceAt(a.y, 1.f));
                    draw_list->PrimVtx(b, wuv, faceAt(b.y, 1.f));
                }
                draw_list->PopTextureID();

                // unit glyph : the save only carries white masks, so the
                // secondary colour is what makes the figure readable on the
                // pale face. The mask is cropped to the opaque bounds measured
                // when the texture loaded, so the figure fills the plate the
                // way it does in game instead of sitting in a padded frame
                {
                    ImVec4 ink(
                        pInfo.secondaryColor.x * 0.94f + 0.06f * 0.60f,
                        pInfo.secondaryColor.y * 0.94f + 0.06f * 0.60f,
                        pInfo.secondaryColor.z * 0.94f + 0.06f * 0.60f, 1.f);
                    // each silhouette has its own usable area : the triangle of a
                    // civilian plate is narrow at the top, so the figure it holds
                    // is kept below the shoulders instead of poking out of them
                    float glyphRatio = 0.62f;
                    float glyphDrop = 0.f;
                    if (flagShape == FLAG_PICK)
                    {
                        // the bowed edges take less of the plate than a plain
                        // triangle, so the figure can sit a little larger
                        glyphRatio = 0.52f;
                        glyphDrop = 0.10f;
                    }
                    else if (flagShape == FLAG_DIAMOND)
                        glyphRatio = 0.54f;
                    else if (flagShape == FLAG_CUP)
                    {
                        // the tail takes the bottom of the plate, so the figure
                        // sits above it
                        glyphRatio = 0.60f;
                        glyphDrop = -0.06f;
                    }
                    else if (flagShape == FLAG_DISC_NOTCH)
                        glyphRatio = 0.56f;
                    const float glyphPx = min(uw, uh) * glyphRatio;
                    std::map<unsigned int, Asset>::iterator ua = loader.assets.assets.find(u.type);
                    if (ua != loader.assets.assets.end() && ua->second.loaded)
                    {
                        const Asset& ga = ua->second;
                        const float ax = max(ga.x, 1.f), ay = max(ga.y, 1.f);
                        const float sl = ga.bArtBox ? ga.artLeft : 0.f;
                        const float st = ga.bArtBox ? ga.artTop : 0.f;
                        const float sr = ga.bArtBox ? ga.artRight : ax;
                        const float sb = ga.bArtBox ? ga.artBottom : ay;
                        const float aw = max(sr - sl, 1.f), ah = max(sb - st, 1.f);
                        const float gs = glyphPx / max(aw, ah);
                        const float gw = aw * gs, gh = ah * gs;
                        const ImVec2 g0(unitCenter.x - gw * 0.5f,
                            unitCenter.y - gh * 0.5f + glyphDrop * uh);
                        const ImVec2 g1(g0.x + gw, g0.y + gh);
                        const ImVec2 uv0(sl / ax, st / ay), uv1(sr / ax, sb / ay);
                        ImTextureID gtex = (ImTextureID)(uintptr_t)ga.TextureID;
                        // a darker copy just under the figure gives it the
                        // inked edge the game's glyphs carry
                        draw_list->AddImage(gtex, ImVec2(g0.x + 1.1f * zoom, g0.y + 1.4f * zoom),
                            ImVec2(g1.x + 1.1f * zoom, g1.y + 1.4f * zoom), uv0, uv1,
                            ImGui::GetColorU32(ImVec4(0.20f, 0.13f, 0.08f, 0.55f)));
                        draw_list->AddImage(gtex, g0, g1, uv0, uv1, ImGui::GetColorU32(ink));
                    }
                }

                // halo : the game's flags sit in a faint ring of light, which is
                // what separates them from the terrain behind
                {
                    ImVec2 halo[64];
                    for (int k = 0; k < nShield; k++)
                        halo[k] = ImVec2(unitCenter.x + (shield[k].x - unitCenter.x) * 1.07f,
                            unitCenter.y + (shield[k].y - unitCenter.y) * 1.07f);
                    draw_list->AddPolyline(halo, nShield,
                        ImGui::GetColorU32(ImVec4(0.99f, 0.97f, 0.90f, 0.10f)), ImDrawFlags_Closed, max(2.f, 3.2f * zoom));
                }
                // rim : the ink edge, drawn after the glyph so the figure never
                // breaks the silhouette, plus one pale inner line that keeps
                // the plate from reading as a flat sticker
                draw_list->AddPolyline(shield, nShield,
                    IM_COL32(24, 28, 38, 215), ImDrawFlags_Closed, max(1.f, 1.5f * zoom));
                {
                    // bevel : a pale line just inside the ink edge, bright along
                    // the top where the light lands and fading toward the bottom
                    ImVec2 inner[64];
                    for (int k = 0; k < nShield; k++)
                        inner[k] = ImVec2(unitCenter.x + (shield[k].x - unitCenter.x) * 0.92f,
                            unitCenter.y + (shield[k].y - unitCenter.y) * 0.92f);
                    const float lw = max(1.f, 1.3f * zoom);
                    for (int k = 0; k < nShield; k++)
                    {
                        const ImVec2& a = inner[k];
                        const ImVec2& b = inner[(k + 1) % nShield];
                        float t = ImClamp((0.5f * (a.y + b.y) - plateTop) / max(uh, 1.f), 0.f, 1.f);
                        float alpha = 0.08f + 0.46f * (1.f - t) * (1.f - t);
                        draw_list->AddLine(a, b, ImGui::GetColorU32(ImVec4(1.f, 0.99f, 0.94f, alpha)), lw);
                    }
                }

                // hover / selected : a warm glow around the flag, the way the
                // game rings the unit it has picked
                if (ImGui::IsMouseHoveringRect(finalPosA, finalPosB) || iSelectedTile == phaseSeed)
                    draw_list->AddPolyline(shield, nShield,
                        ImGui::GetColorU32(ImVec4(1.f, 0.95f, 0.82f, 0.85f)), ImDrawFlags_Closed, max(1.5f, 3.f * zoom));

                // health : an arc hugging the left flank of the plate, only once
                // damaged, so a healthy unit keeps the clean silhouette. The
                // plate outline already carries the curve, the bar just walks
                // its left side from the shoulder down toward the point
                if (u.damage != 0)
                {
                    ImVec2 arc[64];
                    int nArc = 0;
                    for (int k = 0; k < nShield; k++)
                        if (shield[k].x < unitCenter.x - 1.f)
                            arc[nArc++] = shield[k];
                    for (int i = 1; i < nArc; i++)             // sort by height
                    {
                        const ImVec2 key = arc[i];
                        int j = i - 1;
                        while (j >= 0 && arc[j].y > key.y)
                        {
                            arc[j + 1] = arc[j];
                            j--;
                        }
                        arc[j + 1] = key;
                    }
                    int lo = 0, hi = nArc - 1;
                    const float yFrom = plateTop + uh * 0.19f;
                    const float yTo = plateBot - uh * 0.11f;
                    while (lo < nArc && arc[lo].y < yFrom) lo++;
                    while (hi > lo && arc[hi].y > yTo) hi--;
                    // the bar covers only part of the flank : the share is a
                    // setting, taken from the middle so the arc stays centred
                    const int nAll = hi - lo;
                    const float lenShare = ImClamp(unitHealthArcLen, 0.15f, 1.f);
                    int nSeg = (int)((float)nAll * lenShare + 0.5f);
                    if (nSeg < 2)
                        nSeg = 2;
                    if (nSeg > nAll)
                        nSeg = nAll;
                    const int start = lo + (nAll - nSeg) / 2;
                    if (nSeg > 1)
                    {
                        // the arc floats clear of the plate, the gap is a
                        // setting so crowded stacks of units can spread out
                        const float off = max(0.f, unitHealthArcGap) * zoom;
                        const float thick = max(2.5f, 6.5f * zoom);
                        ImVec2 e0[64], e1[64];
                        for (int k = 0; k <= nSeg; k++)
                        {
                            const ImVec2& q = arc[start + k];
                            float dx = q.x - unitCenter.x, dy = q.y - unitCenter.y;
                            const float L = max(sqrtf(dx * dx + dy * dy), 0.01f);
                            dx /= L;
                            dy /= L;
                            e0[k] = ImVec2(q.x + dx * off, q.y + dy * off);
                            e1[k] = ImVec2(q.x + dx * (off + thick), q.y + dy * (off + thick));
                        }
                        const float ratio = ImClamp(1.f - (float)u.damage / 100.f, 0.f, 1.f);
                        const ImU32 groove = ImGui::GetColorU32(ImVec4(0.10f, 0.09f, 0.07f, 0.66f));
                        const ImU32 live = ImGui::GetColorU32(HSVtoRGB(96.f - u.damage * 0.62f, 52.f, 80.f));
                        for (int k = 0; k < nSeg; k++)
                        {
                            // the plate empties from the top end, so the lit
                            // part always hugs the bottom of the arc
                            const bool bLit = ((float)k + 0.5f) / (float)nSeg > 1.f - ratio;
                            draw_list->AddQuadFilled(e0[k], e1[k], e1[k + 1], e0[k + 1],
                                bLit ? live : groove);
                        }
                        // ink edge over the whole groove, so the bar reads as a
                        // solid ring rather than a stack of quads
                        const ImU32 inkEdge = IM_COL32(24, 20, 16, 190);
                        const float lw = max(1.f, 1.4f * zoom);
                        draw_list->AddPolyline(e0, nSeg + 1, inkEdge, 0, lw);
                        draw_list->AddPolyline(e1, nSeg + 1, inkEdge, 0, lw);
                    }
                }

                // promotions : the game pins cream chevrons above the flag, one
                // per promotion, three at most
                if (u.level > 1)
                {
                    const int nChev = min(3, (int)u.level - 1);
                    const float cw = 11.f * zoom, chh = 5.f * zoom;
                    const float step = cw * 0.78f;
                    float cx0 = unitCenter.x - step * (nChev - 1) * 0.5f;
                    for (int s = 0; s < nChev; s++)
                    {
                        ImVec2 chev[3] = {
                            ImVec2(cx0 - cw * 0.5f, plateTop - 5.f * zoom),
                            ImVec2(cx0, plateTop - 5.f * zoom - chh),
                            ImVec2(cx0 + cw * 0.5f, plateTop - 5.f * zoom) };
                        draw_list->AddPolyline(chev, 3, IM_COL32(28, 22, 14, 200), 0, max(1.6f, 3.f * zoom));
                        draw_list->AddPolyline(chev, 3, ImGui::GetColorU32(ImVec4(0.99f, 0.95f, 0.84f, 0.96f)), 0, max(0.8f, 1.6f * zoom));
                        cx0 += step;
                    }
                }

                // army : cream stars over the plate, three for an army and two
                // for a corps, the way the game badges them. Drawn instead of
                // textured so the silhouette stays clean at every zoom
                if (u.army != 0 && u.army != 0xffffffff)
                {
                    const float starScale = ImClamp(unitStarScale, 0.4f, 3.f);
                    const float r = max(2.f, 0.17f * uw * starScale);
                    const ImU32 rim = IM_COL32(56, 44, 26, 235);
                    // the badge rides on the top rim : two stars on the low row
                    // and one above their gap, so an army reads as a pyramid
                    // and a corps as a plain pair
                    const float baseY = plateTop - r * 0.18f;
                    const float dx = r * 0.95f;
                    if (u.army >= 2)
                    {
                        DrawStar(draw_list, ImVec2(unitCenter.x, baseY - r * 1.50f), r, rim);
                        DrawStar(draw_list, ImVec2(unitCenter.x - dx, baseY), r, rim);
                        DrawStar(draw_list, ImVec2(unitCenter.x + dx, baseY), r, rim);
                    }
                    else
                    {
                        DrawStar(draw_list, ImVec2(unitCenter.x - dx, baseY), r, rim);
                        DrawStar(draw_list, ImVec2(unitCenter.x + dx, baseY), r, rim);
                    }
                }
}
void Viewer::DrawMap() {
    CivVIState& State = loader.States[iCurrentState];

    ImGuiIO& io = ImGui::GetIO();
    ImVector<ImFont*> Fonts = io.Fonts->Fonts;
    if (zoom < 0.3f)
        ImGui::PushFont(Fonts[1]);
    else if(zoom<0.5f)
        ImGui::PushFont(Fonts[2]);
    else if (zoom < 0.6f)
        ImGui::PushFont(Fonts[3]);
    else if (zoom < 0.8f)
        ImGui::PushFont(Fonts[0]);
    else if (zoom < 1.f)
        ImGui::PushFont(Fonts[4]);
    else
        ImGui::PushFont(Fonts[5]);

    ImVec2 tilePos[10000];
    bool isOnScreen[10000];
    // world map mode : pull the camera back until the whole world fits the
    // plate on both axis and keep it there, so every turn of a replay shows the
    // same overview. The floor is far below the wheel range, a large map needs
    // a tiny zoom to fit at all
    if (bWorldMap && State.width > 0 && !State.tiles.empty())
    {
        const int rows = (int)(State.tiles.size() / State.width);
        const float yScale = bReliefMode ? 1.f - 0.32f * viewTilt : 1.f;
        const float hScale = bReliefMode ? 1.f + 0.55f * viewTilt : 1.f;
        const float mapW = State.width * HEX_WIDTH;
        // raised terrain is drawn lifted by its elevation, so the tallest peak
        // has to be counted in or the top row of the world slides off the plate
        float reliefPx = 0.f;
        if (bReliefMode)
        {
            float maxElev = 0.f;
            for (int i = 0; i < (int)State.tiles.size(); i++)
            {
                const float e = GetTileElevation(State.tiles[i]);
                if (e > maxElev)
                    maxElev = e;
            }
            reliefPx = maxElev * reliefStrength * hScale;
        }
        const float mapH = ((float)(rows / 2) * 1.5f + 1.f) * HEX_HEIGHT * yScale + reliefPx;
        ImVec2 plate = ImGui::GetWindowSize();
        plate.x = min(plate.x, screenSize.x);
        plate.y = min(plate.y, screenSize.y);
        const float pad = 12.f;
        const float availW = max(plate.x - 2.f * pad, 64.f);
        const float availH = max(plate.y - 2.f * pad, 64.f);
        zoom = min(min(availW / mapW, availH / mapH), 1.f);
        // a small margin : the relief prisms of the border tiles stick out a
        // few pixels past the ground their row occupies
        zoom = max(zoom * 0.96f, 0.02f);
        // the wheel in cinema mode scales the fitted board instead of fighting
        // with the fit that is recomputed every frame
        if (bCinemaMode)
            zoom = max(zoom * cinemaZoom, 0.02f);
        scroll.x = -pad - (availW - mapW * zoom) * 0.5f;
        scroll.y = -pad - (availH - mapH * zoom) * 0.5f;
    }

    //--
    if (ImGui::GetIO().MouseWheel != 0.0f && ImGui::IsWindowHovered() && !bWorldMap)
    {
        float previous = zoom;
        ImVec2 mousePos = ImGui::GetMousePos();
        ImVec2 windowPos = ImGui::GetWindowPos();
        zoom += ImGui::GetIO().MouseWheel * 0.1;
        zoom = min(max(0.1f, zoom), 2.f);
        ImVec2 relativePos = ImVec2(mousePos.x + windowPos.x, mousePos.y + windowPos.y);
        scroll.x = (relativePos.x + scroll.x) * (zoom / previous) - relativePos.x;
        scroll.y = (relativePos.y + scroll.y) * (zoom / previous) - relativePos.y;
    }
    if (ImGui::IsMouseClicked(0) && ImGui::IsWindowHovered())
    {
        mousePos = ImGui::GetMousePos();
    }
    if (ImGui::IsMouseDown(0) && ImGui::IsWindowHovered() && !bWorldMap)
    {
        ImVec2 tempPos = ImGui::GetMousePos();
        scroll.x += mousePos.x - tempPos.x;
        scroll.y += mousePos.y - tempPos.y;
        mousePos = tempPos;
    }
    /*float maxX = ImGui::GetWindowScrollMaxX(ImGui::GetCurrentWindow());
    float maxY = ImGui::GetWindowScrollMaxY(ImGui::GetCurrentWindow());
    scroll.x = min(max(0.f, scroll.x), maxX);
    scroll.y = min(max(0.f, scroll.y), maxY);*/
    /*ImGui::SetScrollX(scroll.x);
    ImGui::SetScrollY(scroll.y);*/

    float mapWidth = State.width * HEX_WIDTH * zoom;
    if (!bWorldMap)
    {
        // the world map overview is centred on purpose, so its camera must not
        // be wrapped back into the map the way the free camera is
        if (scroll.x < 0)
            scroll.x += mapWidth;
        if (scroll.x > mapWidth)
            scroll.x -= mapWidth;
    }
    sizeMap = ImGui::GetWindowSize();
    //-------------------------
    // one tone per route grade : packed earth, cobbles, gravel, asphalt. A
    // railway is a separate grade entirely and is drawn as a sleeper pattern,
    // so these four are plain roads and must not borrow that look
    ImColor roadColors[5] = {
       ImColor(0xCD5e3719),   // ancient : packed earth
       ImColor(0xCD836955),   // classical : cobbles
       ImColor(0xCDB0A79C),   // industrial : pale gravel
       ImColor(0xCD4A4A50),   // modern : asphalt
       ImColor(0xCD2B2B30)    // railroad : only used as a rim tone
    };
    //-------------------------
    // 2.5D relief : per tile elevation (flat 0, hills, mountains)
    int tileCount = (int)State.tiles.size();
    std::vector<float> tileElev(tileCount, 0.f);
    // the shading each tile was actually drawn with, so the hill seams can be
    // bridged with the same tint a frame later
    std::vector<ImVec4> tileTint(tileCount, ImVec4(1.f, 1.f, 1.f, 1.f));
    if (bReliefMode)
    {
        for (int iTile = 0; iTile < tileCount; iTile++)
            tileElev[iTile] = GetTileElevation(State.tiles[iTile]);
    }
    // fake camera tilt : the ground is compressed vertically while the relief
    // height is boosted, reading as a camera looking at the map from an angle
    // (civ6 style perspective). 0 = pure top down view
    if (bReliefMode)
    {
        m_yScale = 1.f - 0.32f * viewTilt;
        m_hScale = 1.f + 0.55f * viewTilt;
    }
    else
    {
        m_yScale = 1.f;
        m_hScale = 1.f;
    }
    // relief mode draws the map back to front (top of the map first) so that
    // raised tiles correctly cover the tiles behind them
    for (int iOrder = 0; iOrder < tileCount; iOrder++)
    {
        int iTile = bReliefMode ? (tileCount - 1 - iOrder) : iOrder;
        const Tile& t = State.tiles[iTile];
        //--
        getPos(t, zoom, OUT tilePos[iTile].x, OUT tilePos[iTile].y);
        if (bReliefMode)
            tilePos[iTile].y *= m_yScale; // tilt : vertical compression of the ground
        ImVec4 tintColor = ImVec4(1.f, 1.f, 1.f, 1.f);
        VISIBILITY visi = IsVisible(t.iTile);
        if (visi == V_NONE)
        {
            // unexplored : replaced later by a plain grey brown block, the
            // tint only keeps the texture draw harmless
            tintColor = ImVec4(0.f, 0.f, 0.f, 0.f);
        }
        else if (visi == V_PARTIAL)
        {
            // explored but out of sight : every color settles into grey brown
            tintColor = ImVec4(0.60f, 0.55f, 0.47f, 1.f);
        }
        //--
        if (visi == V_TOTAL && IsWaterTerrain(t))
        {
            // animated water : three travelling sine fields in tile space. The
            // phase advances with the tile coordinates, so the brightening rolls
            // across the sea as one wave front instead of pulsing per tile ;
            // deep ocean carries a stronger swell than the shallows
            static const unsigned int oceanTint = ~Crc32("TERRAIN_OCEAN");
            float deep = (t.terrain == oceanTint) ? 1.f : 0.45f;
            float time = (float)ImGui::GetTime();
            float wx = (float)(t.iTile % State.width);
            float wy = (float)(t.iTile / State.width);
            float wave = sinf(time * 0.9f - (wx * 0.16f + wy * 0.10f) * 6.2831853f)
                + 0.55f * sinf(time * 1.7f + (wy * 0.22f - wx * 0.13f) * 6.2831853f + 2.f)
                + 0.30f * sinf(time * 2.9f + (wx * 0.31f + wy * 0.27f) * 6.2831853f + 4.1f);
            float b = wave / 1.85f;
            tintColor.x *= 1.f + (0.030f + 0.018f * deep) * b;
            tintColor.y *= 1.f + (0.036f + 0.020f * deep) * b;
            tintColor.z *= 1.f + (0.050f + 0.028f * deep) * b;
        }
        //--
        float mapWidth = State.width * HEX_WIDTH * zoom;
        tilePos[iTile].x -= scroll.x;
        tilePos[iTile].y -= scroll.y;
        if (!bWorldMap)
        {
            // wrap the columns around so a free camera never runs out of map ;
            // the overview shows the world once, edge to edge
            if (tilePos[iTile].x > mapWidth - HEX_WIDTH)
                tilePos[iTile].x -= mapWidth;
            if (tilePos[iTile].x < -HEX_WIDTH)
                tilePos[iTile].x += mapWidth;
        }
        //--
        float posX = tilePos[iTile].x;
        float posY = tilePos[iTile].y;
        //--
        if (bReliefMode)
        {
            // raise the whole tile by its elevation ; the vertical extrusion
            // below (terrain material stretched + shaded bands) reads as a
            // natural slope, flat tiles are never deformed
            float elevation = tileElev[iTile];
            posY -= elevation * zoom * reliefStrength * m_hScale;
            tilePos[iTile].y = posY;
            if (visi != V_NONE)
            {
                if (IsWaterTerrain(t))
                {
                    // gentle teal cast, matching the warm hand painted water
                    // art of the game rather than a hard cool shift
                    tintColor.x *= 0.96f;
                    tintColor.y *= 0.99f;
                    tintColor.z *= 1.02f;
                }
                else
                {
                    // soft directional sunlight from the upper left, kept
                    // low contrast on purpose : lit slopes lean golden while
                    // shaded slopes settle into a warm earthy brown, the way
                    // the original terrain art is painted
                    float light = 0.f;
                    int nLeft = getNeighbour(0, iTile, State);
                    int nUpLeft = getNeighbour(1, iTile, State);
                    int nRight = getNeighbour(3, iTile, State);
                    if (nLeft >= 0)
                        light += (elevation - tileElev[nLeft]) * 0.0007f;
                    if (nUpLeft >= 0)
                        light += (elevation - tileElev[nUpLeft]) * 0.0010f;
                    if (nRight >= 0)
                        light -= max(tileElev[nRight] - elevation, 0.f) * 0.0006f; // neighbour casts shadow onto us
                    if (elevation > 100.f)
                        light += 0.06f; // mountain tops catch a bit more light
                    // the screenshots show a strong noon sun : lit slopes go
                    // clearly golden and shaded ones settle into a deeper warm
                    // brown, so the relief reads as solid ground, not a decal
                    float lit = min(max(light, -0.17f), 0.17f);
                    float warm = max(lit, 0.f);
                    float shade = max(-lit, 0.f);
                    tintColor.x *= 1.f + warm * 0.20f - shade * 0.13f; // sun side golden
                    tintColor.y *= 1.f + warm * 0.16f - shade * 0.11f;
                    tintColor.z *= 1.f + warm * 0.07f - shade * 0.14f; // shade side loses blue -> warm brown
                    // subtle deterministic per-tile brightness grain so large
                    // flat areas of the same terrain do not read as one flat
                    // sheet of color
                    unsigned int hg = t.iTile * 2654435761u;
                    hg = (hg ^ (hg >> 13)) * 1274126177u;
                    float grain = ((hg >> 16) & 0xFF) / 255.f - 0.5f;
                    float g = grain * 0.035f;
                    tintColor.x *= 1.f + g;
                    tintColor.y *= 1.f + g;
                    tintColor.z *= 1.f + g;
                }
            }
        }
        //--
        // colour grade of the whole board : the game's atlas is painted under a
        // warm midday sun, while the raw textures here read a touch olive and
        // flat. A warm gain with a small boost of saturation and contrast puts
        // the grass back where the screenshots have it, without touching the
        // texture files themselves
        if (visi == V_TOTAL)
        {
            if (IsWaterTerrain(t))
            {
                // sea : keep the turquoise shallows and deepen the blue, the
                // way the game separates coast from ocean
                tintColor.x *= 0.95f;
                tintColor.y *= 1.02f;
                tintColor.z *= 1.07f;
            }
            else
            {
                // land : warmer, brighter, and a nudge away from grey so the
                // greens read as painted rather than washed
                float lum = 0.299f * tintColor.x + 0.587f * tintColor.y + 0.114f * tintColor.z;
                const float sat = 0.12f;   // how far the channels pull apart
                tintColor.x += (tintColor.x - lum) * sat;
                tintColor.y += (tintColor.y - lum) * sat;
                tintColor.z += (tintColor.z - lum) * sat;
                tintColor.x *= 1.07f;
                tintColor.y *= 1.04f;
                tintColor.z *= 0.95f;
                // a hint of extra contrast : lights up a touch, darks down
                const float c = 0.05f;
                tintColor.x = (tintColor.x - 1.f) * (1.f + c) + 1.f;
                tintColor.y = (tintColor.y - 1.f) * (1.f + c) + 1.f;
                tintColor.z = (tintColor.z - 1.f) * (1.f + c) + 1.f;
            }
        }
        //--
        tileTint[iTile] = tintColor;
        if (bReliefMode && tileElev[iTile] > 0.f)
            DrawTileWalls(t, tileElev[iTile], posX, posY, visi == V_NONE ? 0.85f : 1.f, visi == V_NONE);
        //--
        if (visi == V_NONE)
        {
            // unexplored tile : a solid grey brown hexagon block, no texture,
            // no animation - the raw map hidden under the fog of war
            ImDrawList* draw_list = ImGui::GetWindowDrawList();
            static const float hvx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
            static const float hvy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
            ImVec2 center(posX + 93.f * zoom, posY + 107.f * zoom * m_yScale);
            ImVec2 hexPts[6];
            for (int i = 0; i < 6; i++)
                hexPts[i] = ImVec2(center.x + hvx[i] * zoom, center.y + hvy[i] * zoom * m_yScale);
            // subtle per tile brightness variation so the fog is not one flat sheet
            unsigned int hg = t.iTile * 2654435761u;
            hg = (hg ^ (hg >> 13)) * 1274126177u;
            float gv = 1.f + (((hg >> 16) & 0xFF) / 255.f - 0.5f) * 0.08f;
            draw_list->AddConvexPolyFilled(hexPts, 6,
                ImGui::GetColorU32(ImVec4(0.40f * gv, 0.36f * gv, 0.30f * gv, 1.f)));
            // keep the tile hoverable / clickable through the fog
            ImGui::SetCursorPos(ImVec2(posX, posY));
            ImGui::Dummy(ImVec2(186.f * zoom, 215.f * zoom * m_yScale));
        }
        else if (bReliefMode)
        {
            // tilted ground : the terrain texture is compressed vertically
            DrawImageTilted(t.terrain, posX, posY, zoom, ImVec4(0.f, 0.f, 1.f, 1.f), tintColor);
        }
        else
        {
            ImGui::SetCursorPos(ImVec2(posX, posY));
            //--
            DrawImage(t.terrain, posX, posY, zoom, ImVec4(0.f, 0.f, 1.f, 1.f), tintColor);
        }
        // environment lighting : water glint + relief sun/shadow grading,
        // drawn on top of the terrain but below the decorations
        DrawTileLighting(t, bReliefMode ? tileElev[iTile] : 0.f, posX, posY);

        if (ImGui::IsItemHovered())
        {
            if (ImGui::IsMouseClicked(0))
            {
                iTempSelectedTile = iTile;
            }
            if (ImGui::IsMouseReleased(0))
            {
                if (iTempSelectedTile == iTile)
                    iSelectedTile = iTile;
            }
        }
        if (t.road != 0xff && visi != V_NONE)
        {
            for (int iNeighbor = 0; iNeighbor < 6; iNeighbor++)
            {
                int neighbor = getNeighbour(iNeighbor, iTile, State);
                // in relief mode (back to front) the road is drawn once the tile
                // in front of it has already been drawn
                bool bRoadNeighbor = bReliefMode ? (neighbor > iTile) : (neighbor < iTile);
                if (neighbor != -1 && bRoadNeighbor && State.tiles[neighbor].road != 0xff)
                {
                    ImVec2 myPos = tilePos[iTile];
                    ImVec2 neighborPos = tilePos[neighbor];
                    ImVec2 shift = ImVec2(HEX_WIDTH * zoom / 2, HEX_HEIGHT * zoom / 2 * m_yScale);
                    myPos.x += shift.x;
                    myPos.y += shift.y;
                    neighborPos.x += shift.x;
                    neighborPos.y += shift.y;
                    if (abs(myPos.x - neighborPos.x) > HEX_WIDTH * 2 * zoom)
                    {
                        float mapWidth = State.width * HEX_WIDTH * zoom;
                        if (myPos.x > neighborPos.x)
                        {
                            myPos.x -= mapWidth;
                        }
                        else
                        {
                            neighborPos.x -= mapWidth;
                        }
                    }
                    ImDrawList* draw_list = ImGui::GetWindowDrawList();
                    draw_list->Flags &= ~ImDrawListFlags_AntiAliasedLines;
                    int roadMax = min(4, (int)max(t.road, State.tiles[neighbor].road));
                    const bool bFoggedRoad = !(visi == V_TOTAL && IsVisible(State.tiles[neighbor].iTile) == V_TOTAL);
                    // thickness and depth are settings : a busy map wants thin
                    // pale tracks, a sparse one the heavier ink
                    const float roadWScale = ImClamp(roadWidthScale, 0.2f, 2.5f);
                    const float roadDepth = ImClamp(roadTone, 0.25f, 1.8f);
                    auto tone = [&](ImU32 col)
                    {
                        float r = (float)(col & 0xFF);
                        float g = (float)((col >> 8) & 0xFF);
                        float b = (float)((col >> 16) & 0xFF);
                        const float a = (float)((col >> 24) & 0xFF);
                        if (roadDepth < 1.f)
                        {
                            r *= roadDepth; g *= roadDepth; b *= roadDepth;
                        }
                        else
                        {
                            // above 1 the paint lifts toward white, so a pale
                            // road can still be made paler without clipping
                            const float k = roadDepth - 1.f;
                            r += (255.f - r) * k;
                            g += (255.f - g) * k;
                            b += (255.f - b) * k;
                        }
                        return IM_COL32((int)r, (int)g, (int)b, (int)a);
                    };
                    // roads fade to grey brown under the fog of war
                    ImU32 roadCol = tone(bFoggedRoad
                        ? ImGui::GetColorU32(ImVec4(0.38f, 0.34f, 0.29f, 1.f))
                        : (ImU32)roadColors[roadMax]);
                    if (roadMax >= 4)
                    {
                        // railway : a pale bed with black sleepers laid across it,
                        // the pattern the game uses to mark a line of track. The
                        // sleepers follow the zoom, so the rhythm holds at every
                        // scale instead of smearing into a solid band
                        draw_list->Flags |= ImDrawListFlags_AntiAliasedLines;
                        const float rdx = myPos.x - neighborPos.x;
                        const float rdy = myPos.y - neighborPos.y;
                        const float rlen = sqrtf(rdx * rdx + rdy * rdy);
                        if (rlen > 1.f)
                        {
                            const float ux = rdx / rlen, uy = rdy / rlen;
                            const float nx = -uy, ny = ux;              // across the track
                            const float tieHalf = max(1.6f, 3.2f * zoom) * roadWScale;
                            const float bedW = max(3.2f, 6.4f * zoom) * roadWScale;
                            const ImU32 bedCol = tone(bFoggedRoad
                                ? ImGui::GetColorU32(ImVec4(0.36f, 0.33f, 0.29f, 1.f))
                                : ImGui::GetColorU32(ImVec4(0.81f, 0.77f, 0.69f, 0.98f)));
                            const ImU32 tieCol = tone(bFoggedRoad
                                ? ImGui::GetColorU32(ImVec4(0.24f, 0.22f, 0.20f, 1.f))
                                : ImGui::GetColorU32(ImVec4(0.09f, 0.09f, 0.10f, 0.92f)));
                            // the bed first, so the sleepers sit on it and read as
                            // a striped band rather than a row of loose dashes
                            draw_list->AddLine(neighborPos, myPos, bedCol, bedW);
                            const float step = max(3.5f, 6.f * zoom);
                            const float tieW = max(1.2f, 2.f * zoom) * roadWScale;
                            for (float s = step * 0.5f; s < rlen; s += step)
                            {
                                const ImVec2 p(neighborPos.x + ux * s, neighborPos.y + uy * s);
                                draw_list->AddLine(ImVec2(p.x - nx * tieHalf, p.y - ny * tieHalf),
                                    ImVec2(p.x + nx * tieHalf, p.y + ny * tieHalf),
                                    tieCol, tieW);
                            }
                        }
                    }
                    else
                    {
                        // every road grade has its own weight : a track that has
                        // been paved gets wider and paler, asphalt turns dark
                        // again, so gravel and asphalt never read as track
                        const float roadW = (3.6f + 1.2f * (float)roadMax) * roadWScale;
                        draw_list->AddLine(neighborPos, myPos, roadCol, roadW);
                    }
                    // restore anti aliasing : rivers, borders and everything
                    // drawn later expect smooth lines
                    draw_list->Flags |= ImDrawListFlags_AntiAliasedLines;
                }
            }
        }
        //--
        // in relief mode the decorations are drawn right after the terrain of
        // the tile so that the tiles in front correctly cover them
        // fog of war : no decoration on unexplored tiles, no animation
        // anywhere outside the current line of sight
        if (bReliefMode && visi != V_NONE)
        {
            DrawTileDecorations(t, posX, posY, tintColor);
            if (visi == V_TOTAL)
                DrawTileAnimations(t, posX, posY);
        }
    }

    //-------------------------
    if (!bReliefMode)
    {
        for (int iTile = 0; iTile < State.tiles.size(); iTile++)
        {
            const Tile& t = State.tiles[iTile];
            ImVec4 tintColor = ImVec4(1.f, 1.f, 1.f, 1.f);
            VISIBILITY visi = IsVisible(t.iTile);
            if (visi == V_NONE)
                continue; // unexplored : no decoration at all
            if (visi == V_PARTIAL)
                tintColor = ImVec4(0.60f, 0.55f, 0.47f, 1.f); // grey brown
            //--
            float posX = tilePos[iTile].x;
            float posY = tilePos[iTile].y;
            //--
            DrawTileDecorations(t, posX, posY, tintColor);
            if (visi == V_TOTAL)
                DrawTileAnimations(t, posX, posY);
        }
    }
    //-------------------------
    // neighbouring tiles of the same class read as one mass : the atlas rim is
    // covered along every seam, each side stretching its own material
    DrawTerrainSeams(tilePos, tileTint);
    //-------------------------
    for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
    {
        int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
        const Tile& t = State.tiles[iTile];
        ImVec4 tintColor = ImVec4(1.f, 1.f, 1.f, 1.f);
        VISIBILITY visi = IsVisible(t.iTile);
        //--
        float posX = tilePos[iTile].x;
        float posY = tilePos[iTile].y;
        //--
        if (visi == V_NONE)
            continue;
        DrawRiver(t, posX, posY);
        //--

    }
    //-------------------------
    // territory wash : drawn over the terrain, under the fog veil and the
    // borders - so explored but out of sight land is muted exactly like the
    // terrain, and the border stroke keeps reading on top of the colour
    if (bTerritoryFill && territoryFillDepth > 0.f)
    {
        for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
        {
            int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
            const Tile& t = State.tiles[iTile];
            if (t.iPlayer >= State.players.size())
                continue;
            if (IsVisible(t.iTile) == V_NONE)
                continue;
            DrawTerritoryFill(t, tilePos[iTile].x, tilePos[iTile].y);
        }
    }

    // fog of war overlay : every tile that is explored but out of sight gets
    // a translucent grey brown veil over everything painted on it (terrain,
    // decorations, rivers), so all its colors read as muted grey brown while
    // the shapes underneath stay faintly recognizable
    for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
    {
        int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
        const Tile& t = State.tiles[iTile];
        if (IsVisible(t.iTile) != V_PARTIAL)
            continue;
        float posX = tilePos[iTile].x;
        float posY = tilePos[iTile].y;
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        static const float hvx[6] = { 0.f, 93.f, 93.f, 0.f, -93.f, -93.f };
        static const float hvy[6] = { -107.f, -52.f, 52.f, 107.f, 52.f, -52.f };
        ImVec2 center(posX + 93.f * zoom, posY + 107.f * zoom * m_yScale);
        ImVec2 hexPts[6];
        for (int i = 0; i < 6; i++)
            hexPts[i] = ImVec2(center.x + hvx[i] * zoom, center.y + hvy[i] * zoom * m_yScale);
        ImU32 veilCol = ImGui::GetColorU32(ImVec4(0.42f, 0.38f, 0.31f, 0.55f));
        draw_list->AddConvexPolyFilled(hexPts, 6, veilCol);
        // relief mode : the extruded side walls are veiled too
        float elev = GetTileElevation(t);
        if (bReliefMode && elev > 0.f)
        {
            float wallH = elev * zoom * reliefStrength * m_hScale;
            ImVec2 A(posX, posY + 161.f * zoom * m_yScale);
            ImVec2 B(posX + 93.f * zoom, posY + 215.f * zoom * m_yScale);
            ImVec2 C(posX + 186.f * zoom, posY + 161.f * zoom * m_yScale);
            draw_list->AddQuadFilled(A, B, ImVec2(B.x, B.y + wallH), ImVec2(A.x, A.y + wallH), veilCol);
            draw_list->AddQuadFilled(B, C, ImVec2(C.x, C.y + wallH), ImVec2(B.x, B.y + wallH), veilCol);
        }
    }
    //-------------------------
    for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
    {
        int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
        const Tile& t = State.tiles[iTile];
        VISIBILITY visi = IsVisible(t.iTile);
        if (visi == V_NONE)
            continue;
        float posX = tilePos[iTile].x;
        float posY = tilePos[iTile].y;
        if (t.iPlayer < State.players.size())
        {
            DrawBorders(t, posX, posY);
        }
        // the territory wash paints the ground under the district, so the block
        // on top carries the same dye as a multiplicative tint : it reads as
        // standing in the territory instead of floating on top of the colour
        ImVec4 territoryTint(1.f, 1.f, 1.f, 1.f);
        if (bTerritoryFill && territoryFillDepth > 0.f && t.iPlayer < State.players.size())
        {
            const ImVec4& prim = State.pGame->playersInfo[t.iPlayer].primaryColor;
            const float k = 0.55f * territoryFillDepth;
            territoryTint = ImVec4(
                1.f - k + k * (0.32f + 0.68f * prim.x),
                1.f - k + k * (0.32f + 0.68f * prim.y),
                1.f - k + k * (0.32f + 0.68f * prim.z),
                1.f);
        }
        //--
        if (t.pDistrict && t.pDistrict->type != 1660007689) // avoid wonder
        {
            const District& d = *t.pDistrict;
            ImVec4 tint = ImVec4(1, 1, 1, 1);
            if (visi == V_PARTIAL)
                tint = ImVec4(0.60f, 0.55f, 0.47f, 1.f); // grey brown under the fog
            bool bGrey = (!d.built || d.pillage);
            // the buildings standing on this tile are the ones the owning city
            // actually built there, so the district needs to know its city
            const City* pCity = t.pCity;
            if (!pCity && t.iPlayer < State.players.size())
            {
                const std::vector<City*>& cities = State.players[t.iPlayer].pCities;
                if (d.cityId >= 0 && d.cityId < (int)cities.size())
                    pCity = cities[d.cityId];
            }
            DrawDistrictPrism(d.type, pCity, posX, posY, zoom, tint, bGrey,
                districtBlockScale, territoryTint);
            if (d.yieldType != 0 && d.totalProxi >= 1)
            {
                ImDrawList* draw_list = ImGui::GetWindowDrawList();
                // a small warm pill instead of a big black box : the adjacency
                // reading is a note beside the district, not a second tile
                draw_list->AddRectFilled(ImVec2(posX + 58.f * zoom, posY + 128.f * zoom),
                    ImVec2(posX + 124.f * zoom, posY + 156.f * zoom),
                    ImGui::GetColorU32(ImVec4(0.10f, 0.075f, 0.045f, 0.55f)), 12.f * zoom);

                ImGui::SetCursorPos(ImVec2(posX + 60.f * zoom, posY + 131.f * zoom));
                DrawImage(d.yieldType, posX, posY, zoom * 1.05f, ImVec4(0.f, 1.f, 0.f, 1.f), tint);

                ImVec4 Color;
                switch (d.yieldType)
                {
                    case 0x7f0f8e76: //Faith
                    {
                        Color = ImVec4(1.f, 1.f, 1.f, 1.f);
                        break;
                    }
                    case 0xbb19ce0a: //prod
                    {
                        Color = ImVec4(145.f/256.f, 51.f/256.f, 0.f, 1.f);
                        break;
                    }
                    case 0xb761634a: //gold
                    {
                        Color = ImVec4(229.f/256.f, 213.f/256.f, 66.f/256.f, 1.f);
                        break;
                    }
                    case 0xeb3f55e8: //culture
                    {
                        Color = ImVec4(1.f, 0.f, 1.f, 1.f);
                        break;
                    }
                    case 0x3a81f8ab: //science
                    {
                        Color = ImVec4(95.f/256.f, 145.f/256.f, 1.f, 1.f);
                        break;
                    }
                    default:
                        break;
                }
                ImGui::SetCursorPos(ImVec2(posX + 84.f * zoom, posY + 134.f * zoom));
                ImGuiIO& io = ImGui::GetIO();
                ImGui::TextColored(Color, "+%d", d.totalProxi);
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    for (std::map<std::string, std::pair<int,float>>::const_iterator it = d.proxi.begin(); it != d.proxi.end(); it++)
                    {
                        ImGui::Text("+%.1f x %d %s", it->second.second, it->second.first, it->first.c_str());
                    }
                    ImGui::EndTooltip();
                }

            }
        }
        else if (t.pCity)
        {
            // a city whose center has no district record still stands on the
            // map as a built up center : its buildings come from the same city
            // building list, filtered to the city center district
            static const unsigned int cityCenterType = ~Crc32("DISTRICT_CITY_CENTER");
            ImVec4 tint = ImVec4(1, 1, 1, 1);
            if (visi == V_PARTIAL)
                tint = ImVec4(0.60f, 0.55f, 0.47f, 1.f);
            DrawDistrictPrism(cityCenterType, t.pCity, posX, posY, zoom, tint, false,
                districtBlockScale, territoryTint);
        }
    }
    //-------------------------
    if (filter != FILTER_NONE)
    {
        for (int iTile = 0; iTile < State.tiles.size(); iTile++)
        {
            const Tile& t = State.tiles[iTile];
            VISIBILITY visi = IsVisible(t.iTile);
            if (visi == V_NONE)
                continue;
            ImColor color;
            switch (filter)
            {
            case FILTER_RELIGION:
            {
                ImVec4 colors[] =
                {
                    ImVec4(229.f / 255.f, 117.f / 255.f, 116.f / 255.f, 1.f),
                    ImVec4(255.f / 255.f, 178.f / 255.f, 60.f / 255.f, 1.f),
                    ImVec4(234.f / 255.f, 225.f / 255.f, 157.f / 255.f, 1.f),
                    ImVec4(121.f / 255.f, 224.f / 255.f, 119.f / 255.f, 1.f),
                    ImVec4(125.f / 255.f, 236.f / 255.f, 227.f / 255.f, 1.f),
                    ImVec4(116.f / 255.f, 163.f / 255.f, 243.f / 255.f, 1.f),
                    ImVec4(183.f / 255.f, 128.f / 255.f, 230.f / 255.f, 1.f),
                    ImVec4(255.f / 255.f, 153.f / 255.f, 255.f / 255.f, 1.f),
                    ImVec4(249.f / 255.f, 249.f / 255.f, 249.f / 255.f, 1.f)
                };
                if (t.iCity != 0xff && t.iPlayer < State.players.size())
                {
                    const City& otherCity = *State.players[t.iPlayer].pCities[t.iCity];
                    if (religionsColor.find(otherCity.religion) == religionsColor.end())
                        religionsColor[otherCity.religion] = colors[religionsColor.size()];
                    if (otherCity.religion == -1)
                        break;
                    color = religionsColor[otherCity.religion];
                }
                break;

            }
            case FILTER_APPEAL:
            {
                if (t.appeal >= 4)
                {
                    color.Value.x = 97.f / 255.f;
                    color.Value.y = 191.f / 255.f;
                    color.Value.z = 34.f / 255.f;
                }
                else if (t.appeal >= 2)
                {
                    color.Value.x = 121.f / 255.f;
                    color.Value.y = 224.f / 255.f;
                    color.Value.z = 119.f / 255.f;
                }
                else if (t.appeal >= -1)
                {
                    color.Value.x = 174.f / 255.f;
                    color.Value.y = 174.f / 255.f;
                    color.Value.z = 174.f / 255.f;

                }
                else if (t.appeal >= -3)
                {
                    color.Value.x = 255.f / 255.f;
                    color.Value.y = 129.f / 255.f;
                    color.Value.z = 18.f / 255.f;
                }
                else
                {
                    color.Value.x = 202.f / 255.f;
                    color.Value.y = 20.f / 255.f;
                    color.Value.z = 21.f / 255.f;
                }
                break;
            }
            case FILTER_CONTINENT:
            {
                ImVec4 colors[] =
                {
                    ImVec4(229.f / 255.f, 117.f / 255.f, 116.f / 255.f, 1.f),
                    ImVec4(255.f / 255.f, 178.f / 255.f, 60.f / 255.f, 1.f),
                    ImVec4(234.f / 255.f, 225.f / 255.f, 157.f / 255.f, 1.f),
                    ImVec4(121.f / 255.f, 224.f / 255.f, 119.f / 255.f, 1.f),
                    ImVec4(125.f / 255.f, 236.f / 255.f, 227.f / 255.f, 1.f),
                    ImVec4(116.f / 255.f, 163.f / 255.f, 243.f / 255.f, 1.f),
                    ImVec4(183.f / 255.f, 128.f / 255.f, 230.f / 255.f, 1.f),
                    ImVec4(255.f / 255.f, 153.f / 255.f, 255.f / 255.f, 1.f),
                    ImVec4(249.f / 255.f, 249.f / 255.f, 249.f / 255.f, 1.f)
                };
                if (continentsColor.find(t.continent) == continentsColor.end())
                    continentsColor[t.continent] = colors[continentsColor.size()];
                if (t.continent == -1)
                    continue;
                color = continentsColor[t.continent];
                break;
            }
            default:
                break;
            }

            color.Value.w = 0.5f;
            DrawHexagon(color, zoom, ImVec2(), tilePos[iTile]);
        }
    }
    //-------------------------
    // goody hut cells : drawn above the fog veil so a village nobody has found
    // yet still shows, but below the yields, units and city plates
    DrawHutTiles(tilePos);
    //-------------------------
    // resource badges : drawn after every animation, so the herds and plants
    // that live on a resource tile never cover the icon of the tile itself
    for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
    {
        int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
        const Tile& t = State.tiles[iTile];
        VISIBILITY visi = IsVisible(t.iTile);
        if (visi == V_NONE)
            continue;
        ImVec4 iconTint = ImVec4(1.f, 1.f, 1.f, 1.f);
        if (visi == V_PARTIAL)
            iconTint = ImVec4(0.60f, 0.55f, 0.47f, 1.f); // grey brown under the fog
        DrawTileResource(t, tilePos[iTile].x, tilePos[iTile].y, iconTint);
    }
    //-------------------------
    // yield icons : topmost tile layer, drawn after every decoration,
    // animation, river, border, district and filter overlay
    for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
    {
        int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
        const Tile& t = State.tiles[iTile];
        VISIBILITY visi = IsVisible(t.iTile);
        if (visi == V_NONE)
            continue;
        DrawTileYields(t, tilePos[iTile].x, tilePos[iTile].y);
    }
    //-------------------------
    // land nobody owns : a pale grey wash over every tile outside the borders.
    // Laid down before the units so the plates keep their colours, and under
    // the per tile unit wash that highlights strays
    if (bUnownedTileFilter && unownedTileFilterDepth > 0.f)
    {
        const float alpha = ImClamp(unownedTileFilterDepth, 0.f, 1.f) * 0.45f;
        for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
        {
            int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
            const Tile& t = State.tiles[iTile];
            if (t.iPlayer < State.players.size())   // inside a civilization border
                continue;
            if (IsVisible(t.iTile) == V_NONE)
                continue;
            DrawHexagon(ImColor(0.78f, 0.80f, 0.83f, alpha), zoom, ImVec2(), tilePos[iTile]);
        }
    }
    //-------------------------
    for (int iOrder = 0; iOrder < (int)State.tiles.size(); iOrder++)
    {
        int iTile = bReliefMode ? ((int)State.tiles.size() - 1 - iOrder) : iOrder;
        const Tile& t = State.tiles[iTile];
        VISIBILITY visi = IsVisible(t.iTile);
        if (visi == V_NONE)
            continue;
        float posX = tilePos[iTile].x;
        float posY = tilePos[iTile].y;
        //--
        if (t.pDistrict && t.pDistrict->type != 1660007689) // avoid wonder
        {
            const District& d = *t.pDistrict;
            ImDrawList* draw_list = ImGui::GetWindowDrawList();
            // Health
            if (d.built && (d.type == 0x8a32007d || d.type == 0x66db35b9 || d.type == 0xb45b1b15 || d.type == 0x66fc953d || d.type == 0x79dd476d))
            {
                ImVec2 nameSize = d.type == 0x8a32007d ? ImVec2(0, 0) : ImVec2(0, 60.f);
                draw_list->AddRectFilled(ImVec2(posX, posY+ (nameSize.y - 10.f) * zoom), ImVec2(posX+ 180.f * zoom, posY+ (nameSize.y + 10.f) * zoom), ImGui::GetColorU32(ImVec4(0.14f, 0.10f, 0.06f, 0.60f)));
                int width = (3.f - 178.f) / 200 * d.damage + 178.f;
                draw_list->AddRectFilled(ImVec2(posX + 3.f * zoom, posY+ (nameSize.y - 8.f) * zoom), ImVec2(posX + width * zoom, posY+ (nameSize.y + 8.f) * zoom), ImGui::GetColorU32(HSVtoRGB(200.f - d.damage, 45.f, 74.f)));
                //Wall
                if (d.wall != 0 || d.wallDamage != 0)
                {
                    draw_list->AddRectFilled(ImVec2(posX, posY+ (nameSize.y - 30.f) * zoom), ImVec2(posX+ 180.f * zoom, posY+ (nameSize.y - 10.f) * zoom), ImGui::GetColorU32(ImVec4(0.14f, 0.10f, 0.06f, 0.60f)));
                    int width = (3.f - 178.f) / 100 * d.wallDamage + 178.f;
                    draw_list->AddRectFilled(ImVec2(posX + 3.f * zoom, posY+ (nameSize.y - 28.f) * zoom), ImVec2(posX + width * zoom, posY+ (nameSize.y - 12.f) * zoom), ImGui::GetColorU32(ImVec4(0.72f, 0.78f, 0.70f, 0.9f)));

                }
            }
        }
        //--
        //-------------------------
        if (visi == V_TOTAL)
        {
            for (int iUnit = 0; iUnit < (int)t.units.size(); iUnit++)
            {
                const Unit& u = *t.units[iUnit];
                DrawUnitFlag(u, posX, posY, (int)t.units.size() - 1, iUnit, zoom,
                    IsWaterTerrain(t), t.iTile);
            }
        }
        //--
        if (t.pCity)
        {
            const City& c = *t.pCity;
            const PlayerInfo& pInfo = State.pGame->playersInfo[c.player->iPlayer];
            float posX = tilePos[iTile].x;
            float posY = tilePos[iTile].y;
            ImGui::SetCursorPos(ImVec2(posX + 10.f * zoom, posY + 20.f * zoom));
            ImDrawList* draw_list = ImGui::GetWindowDrawList();
            // banner colors are softened toward a warm parchment so they sit
            // calmly in the hand painted map instead of flashing
            ImVec4 primSoft = ImVec4(
                pInfo.primaryColor.x * 0.68f + 0.32f * 0.93f,
                pInfo.primaryColor.y * 0.68f + 0.32f * 0.85f,
                pInfo.primaryColor.z * 0.68f + 0.32f * 0.72f, 1.f);
            ImVec4 secSoft = ImVec4(
                pInfo.secondaryColor.x * 0.60f + 0.40f * 0.95f,
                pInfo.secondaryColor.y * 0.60f + 0.40f * 0.90f,
                pInfo.secondaryColor.z * 0.60f + 0.40f * 0.80f, 1.f);

            //-----
            // city banner rebuilt after the civ6 design : one golden capsule
            // that splits every piece of information into its own round badge,
            // from left to right : civilization, religion, name, population,
            // governor and current production
            const ImVec4 grayDisc(0.16f, 0.17f, 0.20f, 1.f);
            const ImVec4 darkDisc(0.20f, 0.15f, 0.09f, 0.92f);
            const ImVec4 goldRing(0.42f, 0.30f, 0.09f, 0.9f);
            // the game writes the city name in ivory over the pale capsule and
            // keeps it readable with a dark warm halo, so the capsule itself
            // can carry the civilization colour instead of a gold plate
            const ImVec4 nameCol(0.99f, 0.97f, 0.91f, 1.f);
            const ImVec4 nameHalo(0.20f, 0.11f, 0.06f, 0.80f);
            const float rBig = 20.f * zoom;   // main badge radius
            const float rSm  = 16.f * zoom;   // secondary badge radius

            float bx0 = posX - 46.f * zoom;
            float by0 = posY + 12.f * zoom;
            float by1 = by0 + 54.f * zoom;
            float cy  = (by0 + by1) * 0.5f;
            float rad = (by1 - by0) * 0.5f;  // capsule end radius

            // left group positions, fixed relative to bx0 : civilization
            // badge, then the optional religion badge, then the name
            float civCx = bx0 + 26.f * zoom;
            float nameX = civCx + rBig + 7.f * zoom;
            if (c.religion && c.religion != (unsigned int)-1)
                nameX = civCx + rBig + 6.f * zoom + rSm * 2.f + 8.f * zoom;
            // the name : a CJK face rasterized large, drawn at the size the zoom
            // asks for, so the lettering grows with the capsule and stays sharp
            ImFont* nameFont = CityNameFont(c.pretty_name);
            const float nameSize = CityNameSize(zoom, nameFont);
            const ImVec2 nameTs = nameFont->CalcTextSizeA(nameSize, FLT_MAX, 0.f, c.pretty_name);
            float nameW = nameTs.x;

            // auto length : the capsule stretches with the city name so the
            // text never slides under the population counter; short names
            // keep the original compact size
            float popR = rBig * 0.92f;
            float needBx1 = nameX + nameW + 10.f * zoom + popR + 120.f * zoom;
            float bx1 = max(posX + 226.f * zoom, needBx1);

            // soft drop shadow, then the capsule : a pale tint of the player
            // colour with a sunlit top, the deep civ tone as its rim and one
            // ivory inner line, which is how the game paints its city banner
            ImVec4 capsTop(
                primSoft.x * 0.50f + 0.50f * 0.99f,
                primSoft.y * 0.50f + 0.50f * 0.99f,
                primSoft.z * 0.50f + 0.50f * 0.99f, 1.f);
            ImVec4 capsBot(
                primSoft.x * 0.88f + 0.12f * 0.97f,
                primSoft.y * 0.88f + 0.12f * 0.96f,
                primSoft.z * 0.88f + 0.12f * 0.94f, 1.f);
            ImVec4 rimDeep(
                pInfo.primaryColor.x * 0.32f + 0.20f,
                pInfo.primaryColor.y * 0.32f + 0.19f,
                pInfo.primaryColor.z * 0.32f + 0.19f, 0.95f);
            draw_list->AddRectFilled(ImVec2(bx0 + 3.f * zoom, by0 + 5.f * zoom), ImVec2(bx1 + 3.f * zoom, by1 + 5.f * zoom),
                ImGui::GetColorU32(ImVec4(0.05f, 0.03f, 0.00f, 0.26f)), rad);
            draw_list->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1),
                ImGui::GetColorU32(capsBot), rad);
            // sunlit sheen across the upper half of the capsule
            draw_list->AddRectFilled(ImVec2(bx0 + 3.f * zoom, by0 + 1.5f * zoom), ImVec2(bx1 - 3.f * zoom, cy - 3.f * zoom),
                ImGui::GetColorU32(capsTop), rad * 0.95f);
            draw_list->AddRect(ImVec2(bx0, by0), ImVec2(bx1, by1),
                ImGui::GetColorU32(rimDeep), rad, 0, max(1.2f, 1.7f * zoom));
            draw_list->AddRect(ImVec2(bx0 + 3.f * zoom, by0 + 3.f * zoom), ImVec2(bx1 - 3.f * zoom, by1 - 3.f * zoom),
                ImGui::GetColorU32(ImVec4(0.99f, 0.97f, 0.92f, 0.55f)), rad * 0.9f, 0, max(1.f, 1.4f * zoom));
            // a thin shade along the bottom edge grounds the capsule
            draw_list->AddLine(ImVec2(bx0 + rad * 0.8f, by1 - 2.f * zoom), ImVec2(bx1 - rad * 0.8f, by1 - 2.f * zoom),
                ImGui::GetColorU32(ImVec4(0.12f, 0.10f, 0.08f, 0.25f)), max(1.f, 1.6f * zoom));

            // circular badge : filled disc, ring, and an optional round image
            auto drawBadge = [&](unsigned int imgType, float bcx, float bcy, float r, ImVec4 ringCol, ImVec4 discCol, float inset, ImVec4 imgTint)
            {
                draw_list->AddCircleFilled(ImVec2(bcx, bcy), r, ImGui::GetColorU32(discCol), 40);
                if (imgType)
                {
                    std::map<unsigned int, Asset>::iterator ai = loader.assets.assets.find(imgType);
                    if (ai != loader.assets.assets.end() && ai->second.loaded)
                    {
                        float ir = r * inset;
                        draw_list->AddImageRounded((ImTextureID)(uintptr_t)ai->second.TextureID,
                            ImVec2(bcx - ir, bcy - ir), ImVec2(bcx + ir, bcy + ir),
                            ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), ImGui::GetColorU32(imgTint), ir, ImDrawFlags_RoundCornersAll);
                    }
                }
                draw_list->AddCircle(ImVec2(bcx, bcy), r, ImGui::GetColorU32(ringCol), 40, max(1.1f, 1.8f * zoom));
            };
            // small centered number badge used for promotions and turns to go
            auto drawCountBadge = [&](float bcx, float bcy, float r, int value, ImVec4 discCol, ImVec4 txtCol)
            {
                draw_list->AddCircleFilled(ImVec2(bcx, bcy), r, ImGui::GetColorU32(discCol), 24);
                draw_list->AddCircle(ImVec2(bcx, bcy), r, ImGui::GetColorU32(goldRing), 24, max(1.f, 1.3f * zoom));
                char txt[16];
                sprintf(txt, "%d", value);
                ImVec2 ts = ImGui::CalcTextSize(txt);
                draw_list->AddText(ImVec2(bcx - ts.x * 0.5f, bcy - ts.y * 0.5f), ImGui::GetColorU32(txtCol), txt);
            };

            // 1. civilization : leader portrait in a cream disc
            drawBadge(pInfo.leader, civCx, cy, rBig, rimDeep, grayDisc, 0.86f, ImVec4(1.f, 1.f, 1.f, 1.f));

            // 2. religion : round faith symbol, only when the city has one
            if (c.religion && c.religion != (unsigned int)-1)
            {
                float relCx = civCx + rBig + 6.f * zoom + rSm;
                drawBadge(c.religion, relCx, cy, rSm, goldRing, grayDisc, 0.82f, ImVec4(1.f, 1.f, 1.f, 1.f));
            }

            // 3. right hand badges : population, governor, production
            float prodCx = bx1 - 26.f * zoom;
            float govCx  = bx1 - 74.f * zoom;
            float popCx  = bx1 - 120.f * zoom;

            // population : the game prints it dark on a pale disc, so it reads
            // as a number stamped on the banner rather than a counter
            draw_list->AddCircleFilled(ImVec2(popCx, cy), rBig * 0.92f,
                ImGui::GetColorU32(ImVec4(0.965f, 0.945f, 0.885f, 1.f)), 40);
            draw_list->AddCircle(ImVec2(popCx, cy), rBig * 0.92f, ImGui::GetColorU32(rimDeep), 40, max(1.1f, 1.5f * zoom));
            {
                char popText[16];
                sprintf(popText, "%d", c.population);
                ImVec2 ts = ImGui::CalcTextSize(popText);
                draw_list->AddText(ImVec2(popCx - ts.x * 0.5f, cy - ts.y * 0.5f),
                    ImGui::GetColorU32(ImVec4(0.20f, 0.14f, 0.08f, 1.f)), popText);
            }

            // governor : round portrait with promotion count and, while the
            // governor is still travelling, the turns left to arrive
            if (c.governor)
            {
                float gr = rBig * 1.05f;
                drawBadge(c.governor->type, govCx, cy, gr, rimDeep, grayDisc, 0.9f, ImVec4(1.f, 1.f, 1.f, 1.f));
                drawCountBadge(govCx + gr * 0.78f, cy - gr * 0.78f, rSm * 0.58f,
                    (int)c.governor->promotions.size(), grayDisc, ImVec4(0.97f, 0.93f, 0.82f, 1.f));
                int turnToGo = loader.assets.governorTurnToGo[c.governor->type];
                if (turnToGo - c.governor->turn)
                    drawCountBadge(govCx + gr * 0.78f, cy + gr * 0.78f, rSm * 0.5f,
                        turnToGo - c.governor->turn, darkDisc, ImVec4(1.f, 0.97f, 0.88f, 1.f));
            }

            // production : the item under construction in a cream disc
            if (!c.currentProds.empty())
            {
                ImVec4 prodTint = ImVec4(1.f, 1.f, 1.f, 1.f);
                if (strcmp(loader.assets[c.currentProds[0]].folderName, "unit") == 0)
                    prodTint = secSoft;
                drawBadge(c.currentProds[0], prodCx, cy, rBig * 0.95f, goldRing, grayDisc, 0.78f, prodTint);
            }
            else
            {
                // keep the capsule symmetric when nothing is being built
                drawBadge(0, prodCx, cy, rBig * 0.95f, goldRing, grayDisc, 0.78f, ImVec4(1.f, 1.f, 1.f, 1.f));
            }

            // 4. city name, ivory ink with a warm halo on the pale capsule,
            //    vertically centered between the left badges and the counters
            {
                const float halo = max(1.f, nameSize * 0.055f);
                for (int hx = -1; hx <= 1; hx++)
                    for (int hy = -1; hy <= 1; hy++)
                    {
                        if (!hx && !hy)
                            continue;
                        draw_list->AddText(nameFont, nameSize,
                            ImVec2(nameX + hx * halo, cy - nameTs.y * 0.5f + hy * halo),
                            ImGui::GetColorU32(nameHalo), c.pretty_name);
                    }
                draw_list->AddText(nameFont, nameSize, ImVec2(nameX, cy - nameTs.y * 0.5f),
                    ImGui::GetColorU32(nameCol), c.pretty_name);
            }

            // the name is also the handle of the city : an invisible button over
            // the lettering opens the yield plate, and the ink warms up under
            // the mouse so the handle is visible before the click
            {
                char hdrId[64];
                sprintf(hdrId, "##cityname%u_%d", c.player->iPlayer, c.id);
                const float nameH = nameTs.y;
                ImGui::SetCursorPos(ImVec2(nameX, cy - nameH * 0.5f));
                ImGui::InvisibleButton(hdrId, ImVec2(max(1.f, nameW), max(1.f, nameH)));
                if (ImGui::IsItemHovered())
                {
                    draw_list->AddLine(ImVec2(nameX, cy + nameH * 0.42f),
                        ImVec2(nameX + nameW, cy + nameH * 0.42f),
                        ImGui::GetColorU32(ImVec4(0.62f, 0.30f, 0.10f, 0.85f)), 1.5f);
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                }
                if (ImGui::IsItemClicked(0))
                {
                    iCityCardTile = iTile;
                    iSelectedTile = iTile;
                }
            }

        }
    }
    //---
    // units standing outside every border : a pale grey wash over their tile, so
    // a stray unit reads at a glance as "not inside anybody's land". Drawn after
    // the plates, before the arrows, so nothing of the unit is hidden
    if (bUnownedUnitFilter && unownedUnitFilterDepth > 0.f)
    {
        const float alpha = ImClamp(unownedUnitFilterDepth, 0.f, 1.f) * 0.45f;
        for (int iTile = 0; iTile < (int)State.tiles.size(); iTile++)
        {
            const Tile& t = State.tiles[iTile];
            if (t.units.empty())
                continue;
            if (t.iPlayer < State.players.size())   // inside a civilization border
                continue;
            if (IsVisible(t.iTile) == V_NONE)
                continue;
            DrawHexagon(ImColor(0.78f, 0.80f, 0.83f, alpha), zoom, ImVec2(), tilePos[iTile]);
        }
    }
    //---
    // support / attack symbols between neighbouring units, over the unit
    // plates and under the banners of the cities drawn above
    if (bUnitArrows && zoom >= 0.3f)
        DrawUnitArrows(tilePos);
    //---
    // dual team vision : the two lines of sight are laid over the map, each area
    // with its own filter and the shared area with a third one
    DrawDualVisionFog(tilePos);
    //---
    if (iSelectedTile != -1)
    {
        DrawHexagon(ImColor(1.0f, 0.f, 0.f, 0.2f), zoom, ImVec2(), tilePos[iSelectedTile]);
    }
    //---
    // sun wash : the screenshots are lit from the upper left, one warm key
    // light and one cool bounce. A single diagonal gradient over the board
    // carries that direction across the whole map, so terrain, units and
    // banners all sit in the same light instead of each being lit on its own
    if (bEnvLight)
    {
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        ImVec2 wpos = ImGui::GetWindowPos();
        ImVec2 wsize = ImGui::GetWindowSize();
        draw_list->AddRectFilledMultiColor(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y),
            IM_COL32(255, 240, 196, 18), IM_COL32(255, 246, 214, 5),
            IM_COL32(122, 142, 184, 15), IM_COL32(158, 170, 198, 6));
    }
    //---
    // atmosphere : cool haze from the top, warm glow at the bottom and vignette
    // on the sides, drawn last so every other window stays on top of it
    if (bAtmosphere)
    {
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        ImVec2 wpos = ImGui::GetWindowPos();
        ImVec2 wsize = ImGui::GetWindowSize();
        float hazeH = wsize.y * 0.30f;
        draw_list->AddRectFilledMultiColor(ImVec2(wpos.x, wpos.y), ImVec2(wpos.x + wsize.x, wpos.y + hazeH),
            IM_COL32(115, 155, 210, 44), IM_COL32(115, 155, 210, 44), IM_COL32(115, 155, 210, 0), IM_COL32(115, 155, 210, 0));
        draw_list->AddRectFilledMultiColor(ImVec2(wpos.x, wpos.y + wsize.y - hazeH * 0.6f), ImVec2(wpos.x + wsize.x, wpos.y + wsize.y),
            IM_COL32(255, 205, 135, 0), IM_COL32(255, 205, 135, 0), IM_COL32(255, 195, 125, 26), IM_COL32(255, 195, 125, 26));
        float vw = wsize.x * 0.08f;
        draw_list->AddRectFilledMultiColor(ImVec2(wpos.x, wpos.y), ImVec2(wpos.x + vw, wpos.y + wsize.y),
            IM_COL32(18, 22, 38, 42), IM_COL32(18, 22, 38, 0), IM_COL32(18, 22, 38, 0), IM_COL32(18, 22, 38, 42));
        draw_list->AddRectFilledMultiColor(ImVec2(wpos.x + wsize.x - vw, wpos.y), ImVec2(wpos.x + wsize.x, wpos.y + wsize.y),
            IM_COL32(18, 22, 38, 0), IM_COL32(18, 22, 38, 42), IM_COL32(18, 22, 38, 42), IM_COL32(18, 22, 38, 0));
    }
    //---
    // brightness control : a single translucent pass over the whole map,
    // warm dark below 1.0 and warm sunlight above 1.0, so the hand painted
    // look is preserved in both directions
    if (mapBrightness != 1.f)
    {
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        ImVec2 wpos = ImGui::GetWindowPos();
        ImVec2 wsize = ImGui::GetWindowSize();
        if (mapBrightness < 1.f)
        {
            float a = min((1.f - mapBrightness) * 1.5f, 0.85f);
            draw_list->AddRectFilled(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y),
                ImGui::GetColorU32(ImVec4(0.13f, 0.09f, 0.05f, a)));
        }
        else
        {
            float a = min((mapBrightness - 1.f) * 0.9f, 0.40f);
            draw_list->AddRectFilled(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y),
                ImGui::GetColorU32(ImVec4(1.f, 0.96f, 0.87f, a)));
        }
    }
    //---
    // city yield plate : over the map, under the panels, because it is opened
    // by hand and has to stay on top of the map furniture
    DrawCityYieldCard(tilePos);
    //---
    // world map mode : the data plate of every civilization beside its capital
    DrawWorldMapCards(tilePos);
    ImGui::PopFont();
}

void Viewer::DrawMinimap() {
    CivVIState& State = loader.States[iCurrentState];
    float zoomMinimap = (float)minimapSize / 100;

    float width = State.width * HEX_WIDTH * zoomMinimap;
    float height = ((State.tiles.size() / State.width) + 10) * HEX_HEIGHT * 2/3 * zoomMinimap;

    // the minimap is a framed map plate rather than a window : no title bar,
    // a painted banner across the top and a gilt double frame around the well
    // the hexagons sit in
    const float padX = 9.f;
    const float padTop = 22.f;
    const float padBottom = 9.f;

    // the plate sits in the bottom right corner, opposite the settings panel,
    // so the two utility plates never cover each other by default
    ImGui::SetNextWindowPos(ImVec2(WinSize.x - width - padX * 2.f, WinSize.y - height - padTop - padBottom));
    ImGui::SetNextWindowSize(ImVec2(width + padX * 2.f, height + padTop + padBottom));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padX, padTop));

    if (ImGui::Begin("小地图###Minimap", NULL, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoScrollbar))
    {
        const ImVec2 wpos = ImGui::GetWindowPos();
        const ImVec2 wsize = ImGui::GetWindowSize();
        minimapPanelRect = ImVec4(wpos.x, wpos.y, wpos.x + wsize.x, wpos.y + wsize.y);
        ImDrawList* dlBg = ImGui::GetWindowDrawList();

        const ImVec2 mapA(wpos.x + padX, wpos.y + padTop);
        const ImVec2 mapB(mapA.x + width, mapA.y + height);

        // the well is darker than the plate so the hexes read as a map inlaid
        // into the panel
        dlBg->AddRectFilled(ImVec2(mapA.x - 2.f, mapA.y - 2.f), ImVec2(mapB.x + 2.f, mapB.y + 2.f),
            ImGui::GetColorU32(ImVec4(0.055f, 0.047f, 0.037f, 1.f)), 5.f);
        gameUI::Banner("世界地图", wpos.x + 5.f, wpos.x + wsize.x - 5.f, wpos.y + 3.f, 15.f);
        gameUI::PlateFrame(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y));

        ImGui::SetCursorScreenPos(mapA);
        ImVec2 pos(-mapA.x, -mapA.y);
        for (int iTile = 0; iTile < State.tiles.size(); iTile++)
        {
            const Tile& t = State.tiles[iTile];
            float alpha = 1.0f;
            if (fogOfWarMinimap && iVisibilityFromPlayer != -1 && !State.players[iVisibilityFromPlayer].visible[t.iTile])
            {
                alpha = 0.f;
            }
            else if (fogOfWarMinimap && iVisibilityFromPlayer != -1 && !State.players[iVisibilityFromPlayer].inSightCount[t.iTile])
            {
                alpha = 0.5f;
            }
            ImColor color;
            if (t.pCity)
            {
                color = State.pGame->playersInfo[t.iPlayer].secondaryColor;
                color.Value.w = alpha;
            }
            else if (t.iPlayer < State.players.size())
            {
                color = State.pGame->playersInfo[t.iPlayer].primaryColor;
                color.Value.w = alpha;
            }
            else if (t.terrain == 0x47c909dd) //sea
            {
                color = ImColor(18.f / 256.f, 18.f / 256.f, 34.f / 256.f, alpha);
            }
            else if (t.terrain == 0x4a707a11) //coast and lake
            {
                color = ImColor(20.f / 256.f, 35.f / 256.f, 50.f / 256.f, alpha);
            }
            else if (t.terrain == 0x29b146f4 || t.terrain == 0xe5031280 || t.terrain == 0x67ea840f) //snow
            {
                color = ImColor(80.f / 256.f, 90.f / 256.f, 90.f / 256.f, alpha);
            }
            else if (t.terrain == 0xdf49ddbd || t.terrain == 0xeb62b0f6 || t.terrain == 0x48f29eab) //tundra
            {
                color = ImColor(66.f / 256.f, 65.f / 256.f, 52.f / 256.f, alpha);
            }
            else if (t.terrain == 0x5490bef9 || t.terrain == 0xb94134b3 || t.terrain == 0xe5a80a2c) //desert
            {
                color = ImColor(100.f / 256.f, 80.f / 256.f, 45.f / 256.f, alpha);
            }
            else if (t.terrain == 0x5f83b433 || t.terrain == 0x6e9d0c70 || t.terrain == 0x83e7c630) //grass
            {
                color = ImColor(40.f / 256.f, 50.f / 256.f, 20.f / 256.f, alpha);
            }
            else //plain
            {
                color = ImColor(60.f / 256.f, 65.f / 256.f, 30.f / 256.f, alpha);
            }

            ImVec2 tilePos;
            getPos(t, zoomMinimap, OUT tilePos.x, OUT tilePos.y);

            DrawHexagon(color, zoomMinimap, pos, tilePos);
            if (t.terrain == 0x5f83b433 || t.terrain == 0xa3b9a8f0 || t.terrain == 0x5490bef9 || t.terrain == 0xdf49ddbd || t.terrain == 0x29b146f4 || t.feature == 0xa5329cb5)
            {
                DrawHexagon(ImColor(0.f / 256.f, 0.f / 256.f, 0.f / 256.f, alpha * 0.6), zoomMinimap, pos, tilePos);
            }
        }

        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        draw_list->Flags = ImDrawListFlags_None;
        float factor = zoomMinimap / zoom;
        ImVec2 a = ImVec2(scroll.x* factor - pos.x, scroll.y * factor - pos.y);
        ImVec2 b = a;
        b.x += sizeMap.x * factor;
        b.y += sizeMap.y * factor;

        // camera rectangle : a warm translucent wash inside a gold line, so the
        // visible part of the world reads like the focus frame of the game map
        const ImU32 camFill = ImGui::GetColorU32(ImVec4(0.96f, 0.92f, 0.78f, 0.07f));
        const ImU32 camLine = ImGui::GetColorU32(ImVec4(0.95f, 0.83f, 0.50f, 0.95f));
        draw_list->AddRectFilled(a, b, camFill, 2.f);
        draw_list->AddRect(a, b, camLine, 2.f, ImDrawFlags_None, 2.f);
        if (b.x > mapB.x)
        {
            // the camera straddles the cylinder seam : the wrapped part is shown
            // again on the left edge of the map
            ImVec2 a2(mapA.x, a.y);
            ImVec2 b2(mapA.x + (b.x - mapB.x), b.y);
            draw_list->AddRectFilled(a2, b2, camFill, 2.f);
            draw_list->AddRect(a2, b2, camLine, 2.f, ImDrawFlags_None, 2.f);
        }
        draw_list->Flags = ImDrawListFlags_AntiAliasedLines;

        // vignette and hairline frame around the well, painted over the hexes
        dlBg->AddRectFilledMultiColor(mapA, ImVec2(mapB.x, mapA.y + 9.f),
            ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.38f)), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.38f)),
            ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.f)), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.f)));
        dlBg->AddRect(mapA, mapB, ImGui::GetColorU32(ImVec4(0.55f, 0.43f, 0.22f, 0.55f)), 3.f, 0, 1.f);

        if (ImGui::IsMouseDown(0) && ImGui::IsWindowHovered())
        {
            ImVec2 mousePos = ImGui::GetMousePos();
            if (mousePos.x >= mapA.x && mousePos.x <= mapB.x && mousePos.y >= mapA.y && mousePos.y <= mapB.y)
            {
                ImVec2 relativePos = ImVec2(mousePos.x + pos.x, mousePos.y + pos.y);
                scroll.x = (relativePos.x ) / factor - sizeMap.x / 2 * zoom;
                scroll.y = (relativePos.y ) / factor - sizeMap.y / 2 * zoom;
            }
        }
    }

    ImGui::End();
    ImGui::PopStyleVar();
}

float test(void* data, int index)
{
    std::vector<CivVIState>& States = *(std::vector<CivVIState>*)data;
    if (States[index].players.size() <= 0)
        return 0;

    return States[index].players[0].yields[0xbb19ce0a];
}

void Viewer::DrawEconomicStats()
{

    int loadedStateCount;
    loader.mtx.lock();
    loadedStateCount = loader.loadedStateCount;
    loader.mtx.unlock();

    ImGui::Begin("经济统计###Economic stats");
    ImGui::PlotLines("测试", test, (void*)&loader.States, loadedStateCount);
    ImGui::End();
}


void Viewer::DrawHardTech_(std::vector<HardTech>& techs)
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Columns(4);
    ImGui::Text("玩家");
    ImGui::NextColumn();
    ImGui::Text("回合");
    ImGui::NextColumn();
    ImGui::Text("科技或市政");
    ImGui::NextColumn();
    ImGui::Text("队伍");
    ImGui::NextColumn();
    ImGui::Separator();

    for (int i = 0; i < techs.size(); i++)
    {
        const HardTech& h = techs[i];
        PlayerInfo& playerInfo = State.pGame->playersInfo[h.playerId];
        unsigned int leader = playerInfo.leader;
        DrawImage(leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
        ImGui::SameLine();
        ImGui::Text("%s", playerInfo.pseudo);
        ImGui::NextColumn();
        ImGui::Text("%d", h.turn);
        ImGui::NextColumn();
        ImGui::Text("%s", loader.assets[h.type].name);
        ImGui::NextColumn();
        ImGui::Text("%d", playerInfo.team);
        ImGui::NextColumn();
    }
    ImGui::Columns(1);
}

void Viewer::DrawHardTech()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("硬科技###Hard Tech");

    if (ImGui::BeginTabBar("##Tabs", ImGuiTabBarFlags_None))
        {
        if (ImGui::BeginTabItem("科技"))
        {
            DrawHardTech_(State.pGame->hardTechs);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("市政"))
        {
            DrawHardTech_(State.pGame->hardDogmes);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();

}

void Viewer::DrawMapStats()
{
    CivVIState& State = loader.States[iCurrentState];

    ImGui::Begin("地图统计###Map stats");
    if (ImGui::CollapsingHeader("地形")) {
        for (std::map<unsigned int, unsigned int>::const_iterator it = State.pGame->terrainStats.begin(); it != State.pGame->terrainStats.end(); it++)
        {
            DrawImage(it->first, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
            ImGui::SameLine();
            if (it->first != -1)
                ImGui::Text("%s %d (%f %%)", loader.assets[it->first].name, it->second, (float)it->second / (float)State.tiles.size() * 100);
        }
    }
    if (ImGui::CollapsingHeader("地貌")) {
        for (std::map<unsigned int, unsigned int>::const_iterator it = State.pGame->featureStats.begin(); it != State.pGame->featureStats.end(); it++)
        {
            DrawImage(it->first, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
            ImGui::SameLine();
            if(it->first != -1)
                ImGui::Text("%s %d (%f %%)", loader.assets[it->first].name, it->second, (float)it->second / (float)State.tiles.size() * 100);
        }
    }
    if (ImGui::CollapsingHeader("资源")) {
        for (std::map<unsigned int, unsigned int>::const_iterator it = State.pGame->resourceStats.begin(); it != State.pGame->resourceStats.end(); it++)
        {
            DrawImage(it->first, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
            ImGui::SameLine();
            if (it->first != -1)
                ImGui::Text("%s %d (%f %%)", loader.assets[it->first].name, it->second, (float)it->second / (float)State.tiles.size() * 100);
        }
    }
    ImGui::End();

}

void Viewer::DrawGameProgression()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("游戏进程###Game Progression");

    std::vector<std::string> columnName{ "领袖", "科技", "文化", "砍伐生产力（配合马格努斯）", "区域造价（折扣）", "开拓者/建造者造价"};

    ImGui::Columns(columnName.size(), "mixed");

    for (int i = 0; i < columnName.size(); i++)
    {
        ImGui::Text("%s", columnName[i].c_str());
        ImGui::NextColumn();
    }


    for (int i = 0; i < State.pGame->playersByTeams.size(); i++)
    {
        for (int j = 0; j < State.pGame->playersByTeams[i].size(); j++)
        {
            int iPlayer = State.pGame->playersByTeams[i][j];

            PlayerInfo& playerInfo = State.pGame->playersInfo[iPlayer];
            Player& p = State.players[iPlayer];
            DrawImage(playerInfo.leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
            ImGui::NextColumn();

            float maxProgression = 0.f;
            int totalResearch[] = { 77, 61 };
            for (int k = 0; k < 2; k++)
            {
                float progression = (float)p.techDogmeInfo[k].researchCount / (float)totalResearch[k];
                ImGui::Text("%.1f %%", progression * 100);
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    ImGui::Text("%d / %d", p.techDogmeInfo[k].researchCount, totalResearch[k]);

                    ImGui::EndTooltip();
                }
                ImGui::NextColumn();
                if (progression > maxProgression)
                    maxProgression = floor(progression*100)/100;
            }

            float chopCost = std::floor(10.f * (1.f + 9.f * maxProgression));
            ImGui::Text("%.0f (%.0f)", chopCost, floor(chopCost + chopCost*0.5));
            ImGui::NextColumn();

            float districtCost = std::floor(27.f * (1.f + 9.f * maxProgression));
            ImGui::Text("%.0f (%.0f)", districtCost, floor(districtCost*60/100));
            ImGui::NextColumn();

            ImGui::Text("%d / %d", 40 + 15 * p.settlerBuilt, 25 + 2 * p.builderBuilt);
            ImGui::NextColumn();
        }
    }

    ImGui::End();
}

void Viewer::DrawGoldUsage()
{
    CivVIState& State = loader.States[iCurrentState];
    int size = State.missingGolds.size();
    ImGui::Begin("金币使用###Gold Usage");
    //if (size)
    //{
    //    ImGui::Columns(size);
    //    for (int i = 0; i < size; i++)
    //    {
    //        ImGui::Text("%d", State.missingGolds[i]);
    //    }
        ImGui::Columns(1);
        for (int i = 0; i < 64; i++)
        {
            PlayerInfo& playerInfo = State.pGame->playersInfo[i];
            Player& p = State.players[i];
            if (!p.cities.size() && !p.units.size())
                continue;
            else if (playerInfo.typeCiv == FULL_CIV)
            {
                ImGui::Text("%d / %d", p.unitLost, p.unitUpgraded);
                //ImGui::Text("%d / %d / %d / %d", p.unitLost, p.unitChoppedOrUpgraded, p.unitBuy, p.unitCreated);
            }
        }

    //}

    ImGui::End();

}

void Viewer::DrawDistrict()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("区域###District");
    if (ImGui::BeginTabBar("##Tabs", ImGuiTabBarFlags_FittingPolicyScroll))
    {
        for (int iPlayer = 0; iPlayer < State.pGame->districtStats.size(); iPlayer++)
        {
            if (ImGui::BeginTabItem(State.pGame->playersInfo[iPlayer].pseudo))
            {
                std::map<unsigned int, unsigned int> proxies;
                std::map<unsigned int, unsigned int> districtCount;
                Player& p = State.players[iPlayer];
                for (int iDistrict = 0; iDistrict < p.districts.size(); iDistrict++)
                {
                    if(p.districts[iDistrict].totalProxi)
                        proxies[p.districts[iDistrict].yieldType] += p.districts[iDistrict].totalProxi;
                    if(p.districts[iDistrict].type != 0x62f1b509)
                        districtCount[p.districts[iDistrict].type]++;
                }
                ImGui::Separator();
                ImGui::Text("区域纯产出");
                bool first = false;
                for (std::map<unsigned int, unsigned int>::const_iterator it = proxies.begin(); it != proxies.end(); it++)
                {
                    if (it->second != 0)
                    {
                        if (!first)
                            first = true;
                        else
                            ImGui::SameLine();
                        DrawImage(it->first, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));
                        ImGui::SameLine();
                        ImGui::Text("%d", it->second);
                    }
                }
                first = false;
                ImGui::Text("区域数量");
                for (std::map<unsigned int, unsigned int>::const_iterator it = districtCount.begin(); it != districtCount.end(); it++)
                {
                    if (it->second != 0)
                    {
                        if (!first)
                            first = true;
                        else
                            ImGui::SameLine();
                        DrawImage(it->first, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
                        ImGui::SameLine();
                        ImGui::Text("%d", it->second);
                    }
                }

                ImGui::Separator();

                ImGui::Columns(5);

                ImGui::Text("城市");
                ImGui::NextColumn();
                ImGui::Text("区域");
                ImGui::NextColumn();
                ImGui::Text("开始回合");
                ImGui::NextColumn();
                ImGui::Text("结束回合");
                ImGui::NextColumn();
                ImGui::Text("造价");
                ImGui::NextColumn();
                ImGui::Separator();

                const std::vector<DistrictStat>& vds = State.pGame->districtStats[iPlayer];
                for (int i = 0; i < vds.size(); i++)
                {
                    const DistrictStat& ds = vds[i];

                    if (ds.turnBegin == -1)
                        continue;

                    ImGui::Text("%s", ds.name);
                    ImGui::NextColumn();

                    DrawImage(ds.type, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
                    ImGui::NextColumn();

                    ImGui::Text("%d", ds.turnBegin);
                    ImGui::NextColumn();

                    if(ds.turnEnd == -1)
                        ImGui::Text("-");
                    else
                        ImGui::Text("%d", ds.turnEnd);

                    ImGui::NextColumn();

                    ImGui::Text("%d", ds.cost);
                    ImGui::NextColumn();
                }
                ImGui::Columns(1);

                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    ImGui::End();

}

void Viewer::DrawHuts()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("部落村庄###Goody huts");
    if (ImGui::BeginTabBar("##Tabs", ImGuiTabBarFlags_FittingPolicyScroll))
    {
        for (int iPlayer = 0; iPlayer < State.pGame->nbPlayer; iPlayer++)
        {
            if (ImGui::BeginTabItem(State.pGame->playersInfo[iPlayer].pseudo))
            {
                ImGui::Columns(2);
                ImGui::Text("回合");
                ImGui::NextColumn();
                ImGui::Text("村庄类型");
                ImGui::NextColumn();
                ImGui::Separator();

                for (int i = 0; i < State.pGame->huts.size(); i++)
                {
                    const GoodyHut& h = State.pGame->huts[i];
                    if (h.playerId != iPlayer)
                        continue;
                    ImGui::Text("%d", h.turn);
                    ImGui::NextColumn();
                    ImGui::Text("%s", loader.assets[h.type].name);
                    ImGui::NextColumn();
                }
                ImGui::Columns(1);
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}


void Viewer::DrawMilitaryStats()
{

}

void Viewer::DrawCityStatePanel()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("城邦###City State");
    for (int i = 0; i < 64; i++)
    {
        PlayerInfo& playerInfo = State.pGame->playersInfo[i];
        if (playerInfo.typeCiv == FULL_CIV)
            continue;
        if (playerInfo.typeCiv != CITY_STATE)
            break;
        Player& p = State.players[i];
        ImGui::TextColored(playerInfo.secondaryColor, "%s", &playerInfo.civStr[13]);
        ImGui::Indent();
        for (int k = 0; k < p.emissaries.size(); k++)
        {
            int emissaries = p.emissaries[k];
            if (emissaries)
            {
                unsigned int leader = State.pGame->playersInfo[k].leader;
                DrawImage(leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
                ImGui::SameLine();
                char buf[32];
                sprintf(buf, "%d", emissaries);
                ImGui::ProgressBar((float)emissaries / (float)p.maxEmissary, ImVec2(-1,0), buf);
            }
        }
        ImGui::Unindent();
        ImGui::Separator();

    }
    ImGui::End();

}

void Viewer::DrawGreatPeople()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("伟人###Great People");

    ImGui::Columns(9, "mixed");

    unsigned int greatPeoples[] = { 0xA0426FED, 0x05B84C1A, 0x35A7F88E, 0xD51BB7B6, 0x20FE0A67, 0xFDB5F1E1, 0x9895E813, 0x0E6CA616, 0x90C1D370 }; // we avoid comandante general from colombia
    unsigned int costs[10] = { 0 };
    for (int iGreatPeople = 0; iGreatPeople < 9; iGreatPeople++)
    {
        unsigned int gp = greatPeoples[iGreatPeople];
        for (int i = 0; i < State.greatPeople.size(); i++)
        {
            if (State.greatPeople[i].type == gp)
            {
                ImGui::Dummy(ImVec2(20.f, 1.f));
                ImGui::SameLine();
                DrawImage(State.greatPeople[i].type, 0.f, 0.f, 0.5f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
                if(loader.assets.assets.find(State.greatPeople[i].name) != loader.assets.assets.end())
                    ImGui::Text("%s", loader.assets[State.greatPeople[i].name].name);
                else
                    ImGui::Text("%s", loader.assets[State.greatPeople[i].type].name);
                ImGui::NextColumn();
                costs[iGreatPeople] = State.greatPeople[i].cost > 0xffffff ? 0.f : State.greatPeople[i].cost;
                break;
            }
        }
    }

    ImGui::Separator();

    for (int iGreatPeople = 0; iGreatPeople < 9; iGreatPeople++)
    {
        unsigned int gp = greatPeoples[iGreatPeople];
        for (int i = 0; i < 64; i++)
        {
            PlayerInfo& playerInfo = State.pGame->playersInfo[i];
            const Player& p = State.players[i];
            if (!p.cities.size() && !p.units.size())
                continue;
            else if (playerInfo.typeCiv == FULL_CIV)
            {
                DrawImage(playerInfo.leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
                ImGui::SameLine();
                char buf[32];
                sprintf(buf, "%.1f/%d (+%.1f)", p.greatPeopleCurrent.at(gp), costs[iGreatPeople], p.greatPeopleProd.at(gp));
                ImGui::ProgressBar(p.greatPeopleCurrent.at(gp) / (float)costs[iGreatPeople], ImVec2(0.f, 0.f), buf);
            }
            else if (playerInfo.typeCiv == CITY_STATE)
                continue;
            else
                break;
        }

        ImGui::NextColumn();
    }
    ImGui::End();

}

void Viewer::DrawPolicies()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("政策###Policies");
    ImGui::Columns(6);
    ImGui::Text("领袖"); ImGui::NextColumn();
    ImGui::Text("政体"); ImGui::NextColumn();
    ImGui::Text("经济"); ImGui::NextColumn();
    ImGui::Text("军事"); ImGui::NextColumn();
    ImGui::Text("外交"); ImGui::NextColumn();
    ImGui::Text("通配"); ImGui::NextColumn();
    ImGui::Separator();
    ImGui::Separator();

    for (int i = 0; i < 64; i++)
    {
        PlayerInfo& playerInfo = State.pGame->playersInfo[i];
        Player& p = State.players[i];
        if (!p.cities.size() && !p.units.size())
            continue;
        if (playerInfo.typeCiv == FULL_CIV)
        {
            unsigned int leader = playerInfo.leader;
            DrawImage(leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
            ImGui::NextColumn();
            ImGui::Text("%s", loader.assets[p.government].name);
            ImGui::NextColumn();
            for (int j = 0; j < 4; j++)
            {
                for (int k = 0; k < p.policies[j].size(); k++)
                {
                    if (p.policies[j][k] == 0xffffffff)
                        continue;
                    ImGui::Text("%s", loader.assets[p.policies[j][k]].name);
                }
                ImGui::NextColumn();
            }
            ImGui::Separator();
        }
        else if (playerInfo.typeCiv == CITY_STATE)
            continue;
        else
            break;
    }
    ImGui::End();
}

void Viewer::DrawReligions()
{
    CivVIState& State = loader.States[iCurrentState];
    ImGui::Begin("宗教###Religions");

    if (State.religions.size())
    {
        ImGui::Columns(State.religions.size(), "mixed");
        ImGui::Separator();
        ImGui::Text("信条");
        ImGui::Separator();
        for (int iReligion = 0; iReligion < State.religions.size(); iReligion++)
        {
            const Religion& r = State.religions[iReligion];
            ImGui::Indent();
            PlayerInfo& playerInfo = State.pGame->playersInfo[r.iPlayer];
            DrawImage(playerInfo.leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
            ImGui::SameLine();
            ImGui::BeginGroup();
            for (int iBelief = 0; iBelief < r.beliefs.size(); iBelief++)
            {
                ImGui::Text("%s", loader.assets[r.beliefs[iBelief]].name);
            }
            ImGui::EndGroup();
            ImGui::SameLine();
            DrawImage(r.iSymbol, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
            ImGui::Unindent();
            ImGui::NextColumn();
        }
        ImGui::Separator();
    }
    /*ImGui::Text("Buildings");
    ImGui::Separator();
    for (int iReligion = 0; iReligion < State.religions.size(); iReligion++)
    {
        const Religion& r = State.religions[iReligion];
        ImGui::Indent();
        for (int iBuilding = 0; iBuilding < r.buildings.size(); iBuilding++)
        {
            ImGui::Text("%s", loader.assets[r.buildings[iBuilding]].name);
        }
        ImGui::Unindent();
        ImGui::NextColumn();
    }
    ImGui::Separator();
    ImGui::Text("Units");
    ImGui::Separator();
    for (int iReligion = 0; iReligion < State.religions.size(); iReligion++)
    {
        const Religion& r = State.religions[iReligion];
        ImGui::Indent();
        for (int iUnit = 0; iUnit < r.units.size(); iUnit++)
        {
            ImGui::Text("%s", loader.assets[r.units[iUnit]].name);
        }
        ImGui::Unindent();
        ImGui::NextColumn();
    }
    ImGui::Separator();*/


    ImGui::Columns(1);
    ImGui::Spacing();
    ImGui::Spacing();
    ImGui::Text("万神殿");

    ImGui::Columns(2);
    for (int i = 0; i < 64; i++)
    {
        PlayerInfo& playerInfo = State.pGame->playersInfo[i];
        const Player& p = State.players[i];
        if (!p.cities.size() && !p.units.size())
            continue;
        else if (playerInfo.typeCiv == FULL_CIV)
        {
            PlayerInfo& playerInfo = State.pGame->playersInfo[i];
            DrawImage(playerInfo.leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
            ImGui::NextColumn();
            ImGui::Text("%s", p.pantheon == -1 ? "无" : loader.assets[p.pantheon].name);
            ImGui::NextColumn();
        }
        else if (playerInfo.typeCiv == CITY_STATE)
            continue;
        else
            break;
    }
    ImGui::End();
}

void DrawCivicTechPanel(Viewer& v, const char* name, const std::map<unsigned int, CivicTech>& tree, TechDogmeType techType)
{
    CivVIState& State = loader.States[v.iCurrentState];
    ImGui::Begin(name, 0, ImGuiWindowFlags_HorizontalScrollbar);
    ImVec2 sizeBox = ImVec2(260.f, 80.f);
    for (std::map<unsigned int, CivicTech>::const_iterator it = tree.begin(); it != tree.end(); it++)
    {
        const CivicTech& t = it->second;
        ImVec2 pos = ImVec2(50.f + t.column * 300.f, 800.f * (t.row + 1) / 9);
        ImVec2 winPos = ImGui::GetWindowPos();
        float scroll_x = ImGui::GetScrollX();
        float scroll_y = ImGui::GetScrollY();
        ImVec2 a = ImVec2(winPos.x + pos.x - scroll_x, winPos.y + pos.y - scroll_y);
        ImVec2 b = ImVec2(a.x + sizeBox.x, a.y + sizeBox.y);
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        draw_list->AddRect(a, b, ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 1.f)));

        for (int iParent = 0; iParent < t.parents.size(); iParent++)
        {

            const CivicTech& otherT = tree.at(t.parents[iParent]);
            ImVec2 otherPos = ImVec2(50.f + otherT.column * 300.f, 800.f * (otherT.row + 1) / 9);
            ImVec2 c = ImVec2(a.x, a.y + sizeBox.y/2);
            ImVec2 d = ImVec2(winPos.x + otherPos.x - scroll_x + sizeBox.x, winPos.y + otherPos.y - scroll_y + sizeBox.y / 2);
            draw_list->AddLine(c, d, ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 1.f)));
        }

        ImGui::SetCursorPos(pos);
        v.DrawImage(t.id, 0.f, 0.f, 0.7f, ImVec4(0.f, 0.f, 1.f, 1.f));
        pos.x += 50.f;
        ImGui::SetCursorPos(pos);
        ImGui::Text("%s (%d)", loader.assets[t.id].name, t.cost);
        pos.x -= 70.f;
        pos.y += 30.f;
        for (int i = 0; i < 64; i++)
        {
            PlayerInfo& playerInfo = State.pGame->playersInfo[i];
            const Player& p = State.players[i];
            if (!p.cities.size() && !p.units.size())
                continue;
            else if (playerInfo.typeCiv == FULL_CIV)
            {
                pos.x += 30.f;
                ImGui::SetCursorPos(pos);
                float alpha = p.techDogmeInfo[techType].research.at(t.id) / (float)t.cost;
                if (p.techDogmeInfo[techType].found.at(t.id))
                    alpha = 1.0f;
                v.DrawImage(playerInfo.leader, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, alpha));
                if (p.techDogmeInfo[techType].boost.at(t.id))
                {
                    pos.y += 30.f;
                    ImGui::SetCursorPos(pos);
                    v.DrawImage(loader.assets.inspirationIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
                    pos.y -= 30.f;
                }
                if (p.techDogmeInfo[techType].current.size() && *p.techDogmeInfo[techType].current.begin() == t.id)
                {
                    ImVec2 a = ImVec2(winPos.x + pos.x - scroll_x, winPos.y + pos.y - scroll_y);
                    ImVec2 b = ImVec2(a.x + 25.f, a.y + 45.f);
                    ImDrawList* draw_list = ImGui::GetWindowDrawList();
                    draw_list->AddRect(a, b, ImGui::GetColorU32(ImVec4(1.f, 0.f, 0.f, 1.f)));
                }
            }
            else if (playerInfo.typeCiv == CITY_STATE)
                continue;
            else
                break;
        }
    }
    ImGui::End();
}


void Viewer::DrawCivicPanel()
{
    DrawCivicTechPanel(*this, "市政树###Civics", loader.civicTree2, DOGME);
}

void Viewer::DrawTechPanel()
{
    DrawCivicTechPanel(*this, "科技树###Technologies", loader.techTree2, TECH);
}

typedef void (*resumeFunc)(Viewer& v, int i);

//-------------------------
// Game panel look : warm dark plates with a gilt double frame, a classical
// serif for the headings and a cartoon handwriting face for the numbers. The
// two extra faces are picked from the Windows font folder, so nothing has to
// ship with the build and a missing face simply falls back to the old font
namespace gameUI
{
	const ImVec4 cream(0.96f, 0.92f, 0.80f, 1.00f);
	const ImVec4 gold(0.88f, 0.73f, 0.41f, 1.00f);
	const ImVec4 goldDim(0.56f, 0.44f, 0.22f, 1.00f);
	const ImVec4 good(0.68f, 0.87f, 0.48f, 1.00f);
	const ImVec4 bad(0.95f, 0.47f, 0.38f, 1.00f);

	const ImVec4 teamColored[12] = {
		ImVec4(220.0f / 255.f, 15.0f / 255.f, 20.0f / 255.f, 1.0f),
		ImVec4(10.0f / 255.f, 80.0f / 255.f, 225.0f / 255.f, 1.0f),
		ImVec4(115.0f / 255.f, 160.0f / 255.f, 230.0f / 255.f, 1.0f),
		ImVec4(255.0f / 255.f, 120.0f / 255.f, 5.0f / 255.f, 1.0f),
		ImVec4(20.0f / 255.f, 115.0f / 255.f, 40.0f / 255.f, 1.0f),
		ImVec4(120.0f / 255.f, 0.0f / 255.f, 220.0f / 255.f, 1.0f),
		ImVec4(235.0f / 255.f, 115.0f / 255.f, 105.0f / 255.f, 1.0f),
		ImVec4(0.0f / 255.f, 190.0f / 255.f, 160.0f / 255.f, 1.0f),
		ImVec4(155.0f / 255.f, 250.0f / 255.f, 155.0f / 255.f, 1.0f),
		ImVec4(240.0f / 255.f, 230.0f / 255.f, 0.0f / 255.f, 1.0f),
		ImVec4(100.0f / 255.f, 185.0f / 255.f, 135.0f / 255.f, 1.0f),
		ImVec4(255.0f / 255.f, 255.0f / 255.f, 255.0f / 255.f, 1.0f)
	};

	void PushHead() { if (g_fontHead) ImGui::PushFont(g_fontHead); }
	void PopHead() { if (g_fontHead) ImGui::PopFont(); }
	void PushBody() { if (g_fontBody) ImGui::PushFont(g_fontBody); }
	void PopBody() { if (g_fontBody) ImGui::PopFont(); }
	void PushSmall() { if (g_fontSmall) ImGui::PushFont(g_fontSmall); }
	void PopSmall() { if (g_fontSmall) ImGui::PopFont(); }

	// usable width of a card : the panel also has to work with the columns
	// switched off (single player filter), where the column width reads zero
	float CardWidth()
	{
		float w = ImGui::GetColumnWidth(-1);
		if (w <= 0.f)
			w = ImGui::GetContentRegionAvail().x;
		return max(90.f, w - 8.f);
	}


	// golden hairline across the card, used to split the sections
	void Separator()
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		ImVec2 p = ImGui::GetCursorScreenPos();
		float w = max(40.f, CardWidth() - 18.f);
		ImGui::Dummy(ImVec2(0.f, 3.f));
		dl->AddLine(ImVec2(p.x, p.y + 3.f), ImVec2(p.x + w, p.y + 3.f),
			ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.18f)), 1.f);
		ImGui::Dummy(ImVec2(0.f, 3.f));
	}

	// small classical heading inside a card : TECH, DOGME, DIPLOMATIC ...
	void Heading(const char* text)
	{
		ImGui::Spacing();
		PushHead();
		ImGui::TextColored(gold, "%s", text);
		PopHead();
	}

	// ------------------------------------------------------------------
	// one palette for the whole application : warm dark plates, gilt accents
	// and cream text. Applied once after StyleColorsDark, it turns every
	// window (stats, options, popups) into the same game looking surface
	void ApplyTheme()
	{
		ImGuiStyle& s = ImGui::GetStyle();
		s.WindowRounding = 9.f;
		s.ChildRounding = 7.f;
		s.FrameRounding = 5.f;
		s.PopupRounding = 7.f;
		s.ScrollbarRounding = 7.f;
		s.GrabRounding = 8.f;
		s.WindowBorderSize = 0.f;
		s.FrameBorderSize = 0.f;
		s.WindowPadding = ImVec2(10.f, 9.f);
		s.FramePadding = ImVec2(7.f, 3.f);
		s.ItemSpacing = ImVec2(7.f, 5.f);
		s.ItemInnerSpacing = ImVec2(5.f, 4.f);
		s.GrabMinSize = 9.f;
		s.ScrollbarSize = 12.f;

		ImVec4* c = s.Colors;
		c[ImGuiCol_Text] = ImVec4(0.95f, 0.90f, 0.78f, 1.f);
		c[ImGuiCol_TextDisabled] = ImVec4(0.62f, 0.56f, 0.45f, 1.f);
		c[ImGuiCol_WindowBg] = ImVec4(0.129f, 0.106f, 0.078f, 0.97f);
		c[ImGuiCol_ChildBg] = ImVec4(0.098f, 0.082f, 0.060f, 0.45f);
		c[ImGuiCol_PopupBg] = ImVec4(0.114f, 0.094f, 0.070f, 0.98f);
		c[ImGuiCol_Border] = ImVec4(0.55f, 0.43f, 0.22f, 0.55f);
		c[ImGuiCol_BorderShadow] = ImVec4(0.f, 0.f, 0.f, 0.f);
		c[ImGuiCol_FrameBg] = ImVec4(0.184f, 0.149f, 0.106f, 1.f);
		c[ImGuiCol_FrameBgHovered] = ImVec4(0.247f, 0.200f, 0.137f, 1.f);
		c[ImGuiCol_FrameBgActive] = ImVec4(0.290f, 0.235f, 0.157f, 1.f);
		c[ImGuiCol_TitleBg] = ImVec4(0.145f, 0.118f, 0.086f, 1.f);
		c[ImGuiCol_TitleBgActive] = ImVec4(0.239f, 0.184f, 0.106f, 1.f);
		c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.129f, 0.106f, 0.078f, 0.85f);
		c[ImGuiCol_MenuBarBg] = ImVec4(0.149f, 0.122f, 0.086f, 1.f);
		c[ImGuiCol_ScrollbarBg] = ImVec4(0.086f, 0.071f, 0.055f, 0.85f);
		c[ImGuiCol_ScrollbarGrab] = ImVec4(0.400f, 0.322f, 0.180f, 0.85f);
		c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.529f, 0.427f, 0.235f, 0.95f);
		c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.620f, 0.500f, 0.270f, 1.f);
		c[ImGuiCol_CheckMark] = ImVec4(0.96f, 0.83f, 0.45f, 1.f);
		c[ImGuiCol_SliderGrab] = ImVec4(0.86f, 0.71f, 0.38f, 1.f);
		c[ImGuiCol_SliderGrabActive] = ImVec4(0.98f, 0.88f, 0.60f, 1.f);
		c[ImGuiCol_Button] = ImVec4(0.286f, 0.223f, 0.130f, 1.f);
		c[ImGuiCol_ButtonHovered] = ImVec4(0.392f, 0.306f, 0.173f, 1.f);
		c[ImGuiCol_ButtonActive] = ImVec4(0.478f, 0.373f, 0.208f, 1.f);
		c[ImGuiCol_Header] = ImVec4(0.235f, 0.184f, 0.110f, 0.90f);
		c[ImGuiCol_HeaderHovered] = ImVec4(0.322f, 0.251f, 0.145f, 0.95f);
		c[ImGuiCol_HeaderActive] = ImVec4(0.404f, 0.316f, 0.176f, 1.f);
		c[ImGuiCol_Separator] = ImVec4(0.55f, 0.43f, 0.22f, 0.45f);
		c[ImGuiCol_SeparatorHovered] = ImVec4(0.86f, 0.71f, 0.38f, 0.70f);
		c[ImGuiCol_SeparatorActive] = ImVec4(0.96f, 0.83f, 0.45f, 0.90f);
		c[ImGuiCol_ResizeGrip] = ImVec4(0.55f, 0.43f, 0.22f, 0.45f);
		c[ImGuiCol_ResizeGripHovered] = ImVec4(0.86f, 0.71f, 0.38f, 0.70f);
		c[ImGuiCol_ResizeGripActive] = ImVec4(0.96f, 0.83f, 0.45f, 0.90f);
		c[ImGuiCol_PlotLines] = ImVec4(0.86f, 0.71f, 0.38f, 1.f);
		c[ImGuiCol_PlotHistogram] = ImVec4(0.62f, 0.78f, 0.36f, 1.f);
		c[ImGuiCol_TextSelectedBg] = ImVec4(0.55f, 0.43f, 0.22f, 0.45f);
	}

	// collapsible section header : a framed ribbon in the classical face, used
	// instead of the bare dear imgui header so a long settings panel still
	// reads like a game menu
	bool Section(const char* label, bool bDefaultOpen)
	{
		PushHead();
		ImGui::PushStyleColor(ImGuiCol_Text, gold);
		ImGuiTreeNodeFlags f = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_Framed;
		if (bDefaultOpen)
			f |= ImGuiTreeNodeFlags_DefaultOpen;
		const bool bOpen = ImGui::TreeNodeEx(label, f);
		ImGui::PopStyleColor();
		PopHead();
		return bOpen;
	}

	// gilt double frame around a plate, drawn once the panel rect is known
	void PlateFrame(const ImVec2& a, const ImVec2& b)
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRect(ImVec2(a.x + 3.f, a.y + 3.f), ImVec2(b.x - 3.f, b.y - 3.f),
			ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.34f)), 8.f, 0, 1.f);
		dl->AddRect(ImVec2(a.x + 5.f, a.y + 5.f), ImVec2(b.x - 5.f, b.y - 5.f),
			ImGui::GetColorU32(ImVec4(0.99f, 0.92f, 0.72f, 0.10f)), 7.f, 0, 1.f);
	}

	// painted banner with a title and a gold rule under it, for the plates that
	// hide their own title bar (the minimap does, it is a map, not a window)
	void Banner(const char* title, float x0, float x1, float y, float h = 18.f)
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilledMultiColor(ImVec2(x0, y), ImVec2(x1, y + h),
			ImGui::GetColorU32(ImVec4(0.239f, 0.184f, 0.106f, 0.0f)),
			ImGui::GetColorU32(ImVec4(0.239f, 0.184f, 0.106f, 0.0f)),
			ImGui::GetColorU32(ImVec4(0.239f, 0.184f, 0.106f, 0.95f)),
			ImGui::GetColorU32(ImVec4(0.239f, 0.184f, 0.106f, 0.95f)));
		dl->AddLine(ImVec2(x0 + 8.f, y + h), ImVec2(x1 - 8.f, y + h),
			ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.55f)), 1.2f);
		if (g_fontHead)
		{
			const float fs = 16.f;
			ImVec2 ts = g_fontHead->CalcTextSizeA(fs, FLT_MAX, 0.f, title);
			dl->AddText(g_fontHead, fs,
				ImVec2((x0 + x1 - ts.x) * 0.5f, y + (h - ts.y) * 0.5f - 1.f),
				ImGui::GetColorU32(gold), title);
		}
	}
}

// leader medallion in a double gilt ring, player tag as a ribbon, name and team
// beside it. Clicking the medallion still filters the map on that player
static void DrawPlayerCardHeader(Viewer& v, CivVIState& State, int iPlayer,
	const ImVec2& cardMin, float cardW, bool bSelected)
{
	PlayerInfo& playerInfo = State.pGame->playersInfo[iPlayer];
	ImDrawList* dl = ImGui::GetWindowDrawList();
	const float d = 42.f;

	const ImVec2 pos = ImGui::GetCursorScreenPos();
	ImGui::InvisibleButton("##leader", ImVec2(d, d));
	const bool bHovered = ImGui::IsItemHovered();
	if (ImGui::IsItemClicked())
	{
		if (v.iVisibilityFromPlayer == iPlayer)
			v.iVisibilityFromPlayer = -1;
		else
			v.iVisibilityFromPlayer = iPlayer;
	}

	const ImVec2 c(pos.x + d * 0.5f, pos.y + d * 0.5f);
	// warm halo : brighter on hover and while the map is filtered on the player
	dl->AddCircleFilled(c, d * 0.66f, ImGui::GetColorU32(ImVec4(0.86f, 0.69f, 0.35f, bHovered ? 0.26f : (bSelected ? 0.20f : 0.10f))), 32);

	bool bPortrait = false;
	std::map<unsigned int, Asset>::const_iterator it = loader.assets.assets.find(playerInfo.leader);
	if (it != loader.assets.assets.end() && it->second.loaded && it->second.TextureID && it->second.x > 0.f && it->second.y > 0.f)
	{
		const Asset& a = it->second;
		// square crop from the top so the face stays centred in the medallion
		float side = a.x < a.y ? a.x : a.y;
		float uvW = side / a.x, uvH = side / a.y;
		ImVec2 uv0((1.f - uvW) * 0.5f, 0.f);
		ImVec2 uv1(uv0.x + uvW, uvH);
		dl->AddImageRounded((ImTextureID)(intptr_t)a.TextureID, pos, ImVec2(pos.x + d, pos.y + d), uv0, uv1,
			ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 1.f)), d * 0.5f);
		bPortrait = true;
	}
	if (!bPortrait)
	{
		dl->AddCircleFilled(c, d * 0.5f, ImGui::GetColorU32(ImVec4(0.17f, 0.15f, 0.12f, 1.f)), 24);
	}
	// dark seam, outer gilt ring, inner highlight
	dl->AddCircle(c, d * 0.5f + 0.5f, ImGui::GetColorU32(ImVec4(0.05f, 0.04f, 0.03f, 0.95f)), 32, 3.f);
	dl->AddCircle(c, d * 0.5f + 2.0f, ImGui::GetColorU32(bSelected ? gameUI::gold : gameUI::goldDim), 32, 2.f);
	dl->AddCircle(c, d * 0.5f - 3.0f, ImGui::GetColorU32(ImVec4(0.98f, 0.90f, 0.66f, 0.22f)), 32, 1.f);

	// player ribbon, straddling the top border of the card on the right
	const float ribW = 30.f, ribH = 17.f;
	ImVec2 rbMin(cardMin.x + cardW - ribW, cardMin.y - 10.f);
	ImVec2 rbMax(rbMin.x + ribW, rbMin.y + ribH);
	dl->AddRectFilled(ImVec2(rbMin.x + 1.f, rbMin.y + 2.f), ImVec2(rbMax.x + 1.f, rbMax.y + 2.f),
		ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.45f)), 4.f);
	dl->AddRectFilled(rbMin, rbMax, ImGui::GetColorU32(playerInfo.primaryColor), 4.f);
	dl->AddRect(rbMin, rbMax, ImGui::GetColorU32(gameUI::gold), 4.f, 0, 1.f);
	char tag[16];
	sprintf(tag, "P%d", iPlayer);
	if (g_fontSmall)
	{
		const float fs = 12.5f;
		ImVec2 ts = g_fontSmall->CalcTextSizeA(fs, FLT_MAX, 0.f, tag);
		dl->AddText(g_fontSmall, fs, ImVec2((rbMin.x + rbMax.x - ts.x) * 0.5f, (rbMin.y + rbMax.y - ts.y) * 0.5f),
			ImGui::GetColorU32(playerInfo.secondaryColor), tag);
	}

	// name and team beside the medallion
	ImGui::SameLine(0.f, 9.f);
	ImGui::BeginGroup();
	gameUI::PushBody();
	ImGui::TextColored(gameUI::cream, "%s", playerInfo.pseudo);
	gameUI::PopBody();
	gameUI::PushSmall();
	ImGui::TextColored(gameUI::teamColored[playerInfo.team % 12], "队伍 %d", playerInfo.team);
	gameUI::PopSmall();
	ImGui::EndGroup();

	ImGui::Dummy(ImVec2(0.f, 1.f));
	dl->AddLine(ImVec2(cardMin.x - 1.f, ImGui::GetCursorScreenPos().y), ImVec2(cardMin.x + cardW - 2.f, ImGui::GetCursorScreenPos().y),
		ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.28f)), 1.f);
	ImGui::Dummy(ImVec2(0.f, 2.f));
}

void DrawResumeInternal(Viewer& v, resumeFunc f)
{
    CivVIState& State = loader.States[v.iCurrentState];
    ImDrawList* draw_list = ImGui::GetWindowDrawList();

    if (!v.bLimitResumeToVisibility || v.iVisibilityFromPlayer == -1)
        ImGui::Columns(State.pGame->nbPlayer, "mixed");

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5.f, 3.f));

    for (int i = 0; i < State.pGame->playersByTeams.size(); i++)
    {
        for (int j = 0; j < State.pGame->playersByTeams[i].size(); j++)
        {
            int iPlayer = State.pGame->playersByTeams[i][j];
            if (v.bLimitResumeToVisibility && iPlayer != v.iVisibilityFromPlayer && v.iVisibilityFromPlayer != -1)
                continue;
            PlayerInfo& playerInfo = State.pGame->playersInfo[iPlayer];
            const Player& p = State.players[iPlayer];
            if (!p.cities.size() && !p.units.size())
                continue;

            // head room so the ribbon and the frame are not clipped away, then
            // the plate is painted once the final height of the card is known
            ImGui::PushID(iPlayer);
            ImGui::Dummy(ImVec2(0.f, 13.f));
            const ImVec2 cardMin = ImGui::GetCursorScreenPos();
            const float cardW = max(90.f, ImGui::GetColumnWidth(-1) - 8.f);
            const bool bSelected = v.iVisibilityFromPlayer == iPlayer;

            draw_list->ChannelsSplit(2);
            draw_list->ChannelsSetCurrent(1);   // the content, painted on top

            DrawPlayerCardHeader(v, State, iPlayer, cardMin, cardW, bSelected);

            ImGui::PushStyleColor(ImGuiCol_Text, gameUI::cream);
            gameUI::PushBody();
            f(v, iPlayer);
            gameUI::PopBody();
            ImGui::PopStyleColor();

            const ImVec2 endPos = ImGui::GetCursorScreenPos();

            draw_list->ChannelsSetCurrent(0);   // the plate, painted underneath
            const ImVec2 a(cardMin.x - 8.f, cardMin.y - 10.f);
            const ImVec2 b(cardMin.x + cardW, endPos.y + 3.f);
            const ImU32 top = ImGui::GetColorU32(ImVec4(0.168f, 0.138f, 0.100f, 0.97f));
            const ImU32 bottom = ImGui::GetColorU32(ImVec4(0.098f, 0.082f, 0.062f, 0.98f));
            draw_list->AddRectFilled(ImVec2(a.x + 2.f, a.y + 4.f), ImVec2(b.x + 2.f, b.y + 4.f),
                ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.34f)), 10.f);
            draw_list->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
            draw_list->AddRect(a, b, ImGui::GetColorU32(bSelected ? gameUI::gold : gameUI::goldDim),
                10.f, 0, bSelected ? 2.f : 1.f);
            // gilt bevel : a faint bright line just under the top edge
            draw_list->AddLine(ImVec2(a.x + 11.f, a.y + 1.5f), ImVec2(b.x - 11.f, a.y + 1.5f),
                ImGui::GetColorU32(ImVec4(0.99f, 0.90f, 0.66f, 0.15f)), 1.f);
            draw_list->ChannelsMerge();

            ImGui::PopID();
            ImGui::NextColumn();
        }
    }
    ImGui::PopStyleVar();
    ImGui::Columns(1);
}

void DrawResumeGeneral(Viewer& v, int iPlayer)
{
    CivVIState& State = loader.States[v.iCurrentState];
    const Player& p = State.players[iPlayer];

    /*<Color Name = "COLOR_FLOAT_FOOD"			Color = "85,155,6,255" / >
     <Color Name = "COLOR_FLOAT_GOLD"			Color = "229,213,66,255" / >
     <Color Name = "COLOR_FLOAT_MILITARY"	Color = "188,22,22,255" / >
     <Color Name = "COLOR_FLOAT_PRODUCTION" Color = "145,51,0,255" / >
     <Color Name = "COLOR_FLOAT_SCIENCE"		Color = "95,145,255,255" / >
     <Color Name = "COLOR_FLOAT_FAITH"			Color = "255,255,255,255" / >
     <Color Name = "COLOR_FLOAT_DIPLOMATIC" Color = "140,107,64,255" / >*/

    v.DrawImage(loader.assets.strengthIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
    ImGui::SameLine();
    ImGui::Text("%d", p.militaryStrength);

    v.DrawImage(loader.assets.deathIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));

    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::Text("开局至今损失的单位数。");
        ImGui::EndTooltip();
    }
    ImGui::SameLine();
    ImGui::Text("%d", p.unitLost);
    ImGui::SameLine();
    v.DrawImage(loader.assets.upgradeIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));

    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::Text("开局至今升级的单位数。");
        ImGui::EndTooltip();
    }
    ImGui::SameLine();
    ImGui::Text("%d", p.unitUpgraded);

    v.DrawImage(loader.assets.populationIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
    ImGui::SameLine();
    ImGui::Text("%d", p.totalPop);
    ImGui::SameLine();
    v.DrawImage(loader.assets.citycountIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
    ImGui::SameLine();
    ImGui::Text("%d", p.cities.size());

    v.DrawImage(loader.assets.builderIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f)); //worker

    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::Text("开局至今建造的建造者数。");
        ImGui::EndTooltip();
    }
    ImGui::SameLine();
    ImGui::Text("%d", p.builderBuilt);
    ImGui::SameLine();
    v.DrawImage(loader.assets.tileWorkedIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));

    if (ImGui::IsItemHovered())
    {
        ImGui::BeginTooltip();
        ImGui::Text("已改良地块数 / 可用地块数。");
        ImGui::EndTooltip();
    }
    ImGui::SameLine();
    ImGui::Text("%d/%d", p.tileWorked, p.freeTile);

    v.DrawImage(loader.assets.tradeRouteIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), ImVec4(1.f, 1.f, 1.f, 1.f));
    ImGui::SameLine();
    ImGui::Text("%d/%d", p.unitsCount.at(0xE2BE9ECE), p.availableRoads);

    int techSize = p.techDogmeInfo[TECH].current.size();
    if (techSize)
    {
        gameUI::Separator();
        gameUI::Heading("科技");
        unsigned int currentTech = *p.techDogmeInfo[TECH].current.begin();
        v.DrawTooltipImage(currentTech);
        if (techSize > 1)
        {
            ImGui::SameLine();
            ImGui::TextColored(gameUI::goldDim, ">>");
            ImGui::SameLine();
            v.DrawTooltipImage(p.techDogmeInfo[TECH].current.back());
        }
        ImGui::Text("%d 回合", p.techDogmeInfo[TECH].turnTo.at(currentTech));
        if (p.techDogmeInfo[TECH].boost.at(currentTech))
        {
            ImGui::SameLine();
            ImGui::TextColored(gameUI::good, "(尤里卡)");
        }

    }

    int dogmeSize = p.techDogmeInfo[DOGME].current.size();
    if (dogmeSize)
    {
        gameUI::Separator();
        gameUI::Heading("市政");
        unsigned int currentDogme = *p.techDogmeInfo[DOGME].current.begin();
        v.DrawTooltipImage(currentDogme);
        if (dogmeSize > 1)
        {
            ImGui::SameLine();
            ImGui::TextColored(gameUI::goldDim, ">>");
            ImGui::SameLine();
            v.DrawTooltipImage(p.techDogmeInfo[DOGME].current.back());
        }
        ImGui::Text("%d 回合", p.techDogmeInfo[DOGME].turnTo.at(currentDogme));
        if (p.techDogmeInfo[DOGME].turnTo.at(currentDogme))
        {
            // boost flag lives in the turn counter for the civic path
            ImGui::SameLine();
            ImGui::TextColored(gameUI::good, "(鼓舞)");
        }

    }

}

void DrawResumeYield(Viewer& v, int iPlayer)
{
    CivVIState& State = loader.States[v.iCurrentState];
    const Player& p = State.players[iPlayer];
    if (p.cities.size() && p.yields.size())
    {
        unsigned int yields[] = { 0x24F057EC,  0xBB19CE0A,  0x3A81F8AB,  0xEB3F55E8,  0x7F0F8E76,  0xB761634A };
        for (int iYield = 0; iYield < 6; iYield++)
        {
            unsigned int key = yields[iYield];
            float value = p.yields.at(key);
            v.DrawImage(key, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));
            ImGui::SameLine();
            if (key == 0x7f0f8e76)
            {
                ImGui::Text("%d (+%d)", p.faith, (int)value);
            }
            else if (key == 0xb761634a)
            {
                float goldYield = value - p.maintenance;
                ImGui::Text("%d", p.gold);
                ImGui::SameLine();
                if (goldYield < 0)
                {
                    ImGui::TextColored(gameUI::bad, "(%.1f)", goldYield);
                }
                else
                {
                    ImGui::TextColored(gameUI::good, "(+%.1f)", goldYield);
                }
                if (ImGui::IsItemHovered())
                {
                    ImGui::BeginTooltip();
                    ImGui::TextColored(gameUI::good, "(总产出) +%.1f", value);
                    ImGui::SameLine();
                    ImGui::TextColored(gameUI::bad, "-%.1f (维护费)", p.maintenance);
                    ImGui::EndTooltip();
                }
            }
            else
                ImGui::Text("%.1f", value);
        }

        v.DrawImage(loader.assets.diplomaticFavorIcon, 0.f, 0.f, 1.2f, ImVec4(0.f, 0.f, 1.f, 1.f));
        ImGui::SameLine();
        ImGui::Text("%d", p.diploFavor);

        for (int iStrat = 0; iStrat < p.strats.size(); iStrat++)
        {
            const Resource& r = p.strats[iStrat];
            if (r.current == 0 && r.prod == 0)
                continue;
            if (r.type != 0xe3e70273 && r.type != 0x64ec0edd && r.type != 0x9353a548 && r.type != 0x6f229238 && r.type != 0x6bb73300 && r.type != 0xa6573f0a && r.type != 0x13cb7793)
                continue;

            v.DrawImage(r.type, 0.f, 0.f, 0.1f, ImVec4(0.f, 0.f, 1.f, 1.f));
            ImGui::SameLine();
            ImGui::Text("%d / %d (+%d)", r.current, r.max, r.prod);
        }
    }
}

void DrawResumeEra(Viewer& v, int iPlayer)
{
    CivVIState& State = loader.States[v.iCurrentState];
    const Player& p = State.players[iPlayer];

    int normalGoal = p.eraPointNormal + p.eraPointModifiers;
    int heroicGoal = p.eraPointHeroic + p.eraPointModifiers;
    float progress = 0;
    char buf[32];
    if (p.eraPoint < normalGoal)
    {
        float a = 50.f / (normalGoal - p.eraPointInitEra);
        float b = -50.f * p.eraPointInitEra / (normalGoal - p.eraPointInitEra);
        progress = (a * p.eraPoint + b) / 100;
        sprintf(buf, "%d/%d", p.eraPoint, normalGoal);
    }
    else if (p.eraPoint < heroicGoal)
    {
        float a = 50.f / (heroicGoal - normalGoal);
        float b = -50.f * normalGoal / (heroicGoal - normalGoal) + 50.f;
        progress = (a * p.eraPoint + b) / 100;
        sprintf(buf, "%d/%d", p.eraPoint, heroicGoal);
    }
    else {
        progress = 1.f;
        sprintf(buf, "%d/%d", p.eraPoint, heroicGoal);
    }

    unsigned int ageIcon = p.ageState == DARK ? loader.assets.darkAgeIcon : p.ageState == NORMAL ? loader.assets.normalAgeIcon : p.ageState == GOLDEN ? loader.assets.goldenAgeIcon : loader.assets.heroicAgeIcon;
    v.DrawImage(ageIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));
    ImGui::SameLine(0.f, 8.f);

    // era bar : dark gilt track, molten gold fill, quarter ticks and the score
    // burnt into the middle, instead of the flat default progress bar
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    const float barW = max(50.f, gameUI::CardWidth() - 88.f);
    const float barH = 16.f;
    const ImVec2 q = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(barW, barH));
    const float f = ImClamp(progress, 0.f, 1.f);
    draw_list->AddRectFilled(q, ImVec2(q.x + barW, q.y + barH),
        ImGui::GetColorU32(ImVec4(0.055f, 0.047f, 0.036f, 0.92f)), barH * 0.5f);
    const float fillW = (barW - 3.f) * f;
    if (fillW > 2.f)
    {
        draw_list->AddRectFilledMultiColor(ImVec2(q.x + 1.5f, q.y + 2.f), ImVec2(q.x + 1.5f + fillW, q.y + barH - 2.f),
            ImGui::GetColorU32(ImVec4(0.52f, 0.34f, 0.09f, 1.f)), ImGui::GetColorU32(ImVec4(0.96f, 0.79f, 0.37f, 1.f)),
            ImGui::GetColorU32(ImVec4(0.96f, 0.79f, 0.37f, 1.f)), ImGui::GetColorU32(ImVec4(0.52f, 0.34f, 0.09f, 1.f)));
        draw_list->AddRectFilled(ImVec2(q.x + 4.f, q.y + 2.5f), ImVec2(q.x + 1.5f + fillW - 3.f, q.y + barH * 0.45f),
            ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.14f)), 3.f);
    }
    for (int t = 1; t < 4; t++)
    {
        float x = q.x + barW * (0.25f * (float)t);
        draw_list->AddLine(ImVec2(x, q.y + 2.f), ImVec2(x, q.y + barH - 2.f),
            ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.16f)), 1.f);
    }
    draw_list->AddRect(q, ImVec2(q.x + barW, q.y + barH), ImGui::GetColorU32(gameUI::goldDim), barH * 0.5f, 0, 1.f);
    if (g_fontSmall)
    {
        const float fs = 12.5f;
        ImVec2 ts = g_fontSmall->CalcTextSizeA(fs, FLT_MAX, 0.f, buf);
        ImVec2 tp(q.x + (barW - ts.x) * 0.5f, q.y + (barH - ts.y) * 0.5f);
        draw_list->AddText(g_fontSmall, fs, ImVec2(tp.x + 1.f, tp.y + 1.f), ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 0.55f)), buf);
        draw_list->AddText(g_fontSmall, fs, tp, ImGui::GetColorU32(gameUI::cream), buf);
    }

    ImGui::SameLine(0.f, 8.f);
    if (progress < 0.5f)
        v.DrawImage(loader.assets.darkAgeIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));
    else if (progress < 1.f)
        v.DrawImage(loader.assets.normalAgeIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));
    else
        v.DrawImage(loader.assets.heroicAgeIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));

    for (int iCom = 0; iCom < p.commemorations.size(); iCom++)
    {
        v.DrawTooltipImage(p.commemorations[iCom], 0.5f);
    }

}
void DrawResumeTotal(Viewer& v, int iPlayer)
{
    CivVIState& State = loader.States[v.iCurrentState];
    const Player& p = State.players[iPlayer];
    if (p.cities.size())
    {
        unsigned int yields[] = { 0x24F057EC,  0xBB19CE0A,  0x3A81F8AB,  0xEB3F55E8,  0x7F0F8E76,  0xB761634A };
        for (int iYield = 0; iYield < 6; iYield++)
        {
            unsigned int key = yields[iYield];
            if (!p.totalYields.size())
            {
                v.DrawImage(key, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));
                ImGui::SameLine();
                ImGui::Text("0.0");
            }
            else
            {
                float value = p.totalYields.at(key);
                v.DrawImage(key, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f));
                ImGui::SameLine();
                ImGui::Text("%.1f", value);
            }
        }
        gameUI::PushSmall();
        ImGui::TextColored(gameUI::goldDim, "自第一回合起累计");
        gameUI::PopSmall();
    }
}

void DrawResumeVictory(Viewer& v, int iPlayer)
{
    CivVIState& State = loader.States[v.iCurrentState];
    const Player& p = State.players[iPlayer];
    PlayerInfo& playerInfo = State.pGame->playersInfo[iPlayer];

    gameUI::Heading("外交");
    ImGui::Text("%d / 20", p.diploPoint);
    gameUI::PushSmall();
    ImGui::TextColored(gameUI::goldDim, "外交胜利点数");
    gameUI::PopSmall();

    gameUI::Separator();

    gameUI::Heading("文化");
    ImGui::Text("%d / %d", p.externalTourist, p.counterTourist+1);
    gameUI::PushSmall();
    ImGui::TextColored(gameUI::goldDim, "到访游客 / 所需游客");
    gameUI::PopSmall();

    ImGui::Text("%d",p.internalTourist);
    ImGui::SameLine();
    v.DrawImage(loader.assets.tourismIcon, 0.f, 0.f, 1.f, ImVec4(0.f, 0.f, 1.f, 1.f), playerInfo.primaryColor);
    ImGui::SameLine();
    gameUI::PushSmall();
    ImGui::TextColored(gameUI::goldDim, "本土游客");
    gameUI::PopSmall();
}

void Viewer::DrawResume() {

    CivVIState& State = loader.States[iCurrentState];
    if (!State.pGame)
        return;

    // Civ6 look : dark parchment window, gilt frame, carved golden tabs
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.f, 9.f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.f);
    ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, 6.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.047f, 0.038f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.72f, 0.57f, 0.29f, 0.70f));
    ImGui::PushStyleColor(ImGuiCol_TitleBg, ImVec4(0.145f, 0.112f, 0.062f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, ImVec4(0.235f, 0.180f, 0.093f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TitleBgCollapsed, ImVec4(0.145f, 0.112f, 0.062f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Tab, ImVec4(0.115f, 0.094f, 0.070f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TabHovered, ImVec4(0.255f, 0.196f, 0.098f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TabSelected, ImVec4(0.300f, 0.226f, 0.108f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TabSelectedOverline, ImVec4(0.88f, 0.73f, 0.41f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TabDimmed, ImVec4(0.095f, 0.080f, 0.062f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelected, ImVec4(0.170f, 0.135f, 0.082f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_TabDimmedSelectedOverline, ImVec4(0.62f, 0.50f, 0.27f, 1.f));

    gameUI::PushHead();                 // window title and tab labels in the serif
    // "###Game" keeps the window id (and its saved position) while the title is
    // shown in Chinese
    if (ImGui::Begin("游戏###Game"))
    {
        if (ImGui::BeginTabBar("MyTabBar", ImGuiTabBarFlags_FittingPolicyScroll))
        {
            if (ImGui::BeginTabItem("总览"))
            {
                DrawResumeInternal(*this, DrawResumeGeneral);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("产出"))
            {
                DrawResumeInternal(*this,DrawResumeYield);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("累计"))
            {
                DrawResumeInternal(*this,DrawResumeTotal);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("时代"))
            {
                DrawResumeInternal(*this,DrawResumeEra);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("胜利"))
            {
                DrawResumeInternal(*this, DrawResumeVictory);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        // gold hairline under the tab row, fading out toward both ends
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        float y = ImGui::GetCursorScreenPos().y;
        float x0 = ImGui::GetWindowPos().x + 9.f;
        float x1 = x0 + ImGui::GetWindowSize().x - 18.f;
        draw_list->AddRectFilledMultiColor(ImVec2(x0, y), ImVec2(x1, y + 1.f),
            ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.f)), ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.55f)),
            ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.55f)), ImGui::GetColorU32(ImVec4(0.88f, 0.73f, 0.41f, 0.f)));
    }
    ImGui::End();
    gameUI::PopHead();

    ImGui::PopStyleColor(12);
    ImGui::PopStyleVar(5);
}

//-------------------------
// the six yields a city carries in the save packet, in the order the plate
// shows them : food, production, gold, science, culture, faith. The keys are the
// hashes the game uses for YIELD_* assets, so the icon of each row is the same
// image the rest of the map draws
static const char* kCityYieldLabel[6] = { "食物", "生产力", "金币", "科技", "文化", "信仰" };
static const unsigned int kCityYieldType[6] =
{
    0x24f057ecu, 0xbb19ce0au, 0xb761634au, 0x3a81f8abu, 0xeb3f55e8u, 0x7f0f8e76u
};
static const ImU32 kCityYieldColor[6] =
{
    IM_COL32(132, 200, 96, 255), IM_COL32(212, 122, 48, 255), IM_COL32(240, 210, 92, 255),
    IM_COL32(110, 170, 240, 255), IM_COL32(198, 122, 222, 255), IM_COL32(240, 234, 216, 255)
};

void Viewer::DrawCityYieldCard(const ImVec2* tilePos)
{
    if (iCityCardTile < 0 || loader.loadedStateCount <= 0)
        return;
    CivVIState& State = loader.States[iCurrentState];
    if (iCityCardTile >= (int)State.tiles.size())
    {
        iCityCardTile = -1;
        return;
    }
    const Tile& tile = State.tiles[iCityCardTile];
    if (!tile.pCity || !tile.pCity->player || IsVisible(iCityCardTile) == V_NONE)
    {
        iCityCardTile = -1;
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        iCityCardTile = -1;
        return;
    }
    const City& c = *tile.pCity;
    const PlayerInfo& pInfo = State.pGame->playersInfo[c.player->iPlayer];
    ImFont* font = g_fontBody ? g_fontBody : ImGui::GetFont();
    if (!font)
        return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 winPos = ImGui::GetWindowPos();
    const ImVec2 winSize = ImGui::GetWindowSize();

    // a fixed size in pixels : the plate is read, not measured against the map,
    // so it keeps the same size at every zoom
    const float pad = 13.f;
    const float headH = 48.f;
    const float rowH = 25.f;
    const float footH = 42.f;
    const float cardW = 254.f;
    // six pixels of air under the last bar, so its rule never lands on the
    // gilt line that opens the footer
    const float cardH = headH + rowH * 6.f + footH + 6.f;

    // anchored to the right of the city, flipped left when the window runs out,
    // and always kept inside the map
    const float hexW = 186.f * zoom;
    float cardX = tilePos[iCityCardTile].x + hexW + 12.f;
    if (cardX + cardW > winPos.x + winSize.x - 10.f)
        cardX = tilePos[iCityCardTile].x - cardW - 12.f;
    cardX = max(winPos.x + 10.f, min(cardX, winPos.x + winSize.x - cardW - 10.f));
    float cardY = tilePos[iCityCardTile].y + 8.f * zoom;
    cardY = max(winPos.y + 10.f, min(cardY, winPos.y + winSize.y - cardH - 10.f));

    const ImVec2 p0(cardX, cardY);
    const ImVec2 p1(cardX + cardW, cardY + cardH);

    // the plate : a drop shadow, a dark parchment body and a gilt frame, the
    // same furniture as the other windows of the viewer
    dl->AddRectFilled(ImVec2(p0.x + 4.f, p0.y + 6.f), ImVec2(p1.x + 4.f, p1.y + 6.f), IM_COL32(0, 0, 0, 80), 10.f);
    dl->AddRectFilled(p0, p1, IM_COL32(24, 20, 15, 244), 10.f);
    dl->AddRect(p0, p1, IM_COL32(184, 148, 84, 210), 10.f, 0, 1.6f);
    // header washed with the colour of the owner, so the plate belongs to a civ
    const ImU32 owner = ImGui::GetColorU32(ImVec4(
        pInfo.primaryColor.x * 0.62f + 0.10f,
        pInfo.primaryColor.y * 0.62f + 0.09f,
        pInfo.primaryColor.z * 0.62f + 0.07f, 0.92f));
    dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + headH), owner, 10.f, ImDrawFlags_RoundCornersTop);
    // sun sheen across the header
    dl->AddRectFilledMultiColor(ImVec2(p0.x + 2.f, p0.y + 2.f), ImVec2(p1.x - 2.f, p0.y + headH * 0.62f),
        IM_COL32(255, 248, 226, 34), IM_COL32(255, 248, 226, 34), IM_COL32(255, 248, 226, 0), IM_COL32(255, 248, 226, 0));

    // city name in the CJK city face, drawn from its large raster so the
    // lettering keeps the same crisp stroke as on the map banner
    ImFont* nameFont = CityNameFont(c.pretty_name);
    float nameSize = 24.f;
    ImVec2 nameTs = nameFont->CalcTextSizeA(nameSize, FLT_MAX, 0.f, c.pretty_name);
    // a long name shrinks instead of running under the population chip
    const float nameMaxW = cardW - pad * 2.f - 104.f;
    if (nameTs.x > nameMaxW && nameTs.x > 1.f)
    {
        nameSize = max(15.f, nameSize * nameMaxW / nameTs.x);
        nameTs = nameFont->CalcTextSizeA(nameSize, FLT_MAX, 0.f, c.pretty_name);
    }
    dl->AddText(nameFont, nameSize, ImVec2(p0.x + pad, p0.y + (headH - nameTs.y) * 0.5f - 1.f),
        IM_COL32(250, 242, 222, 255), c.pretty_name);
    {
        char pop[32];
        sprintf(pop, "人口 %d", c.population);
        const float popSize = 15.f;
        ImVec2 popTs = font->CalcTextSizeA(popSize, FLT_MAX, 0.f, pop);
        const float popW = popTs.x + 16.f;
        // the close cross sits in the top right corner : keep the population
        // chip clear of it, or the two "handles" of the header would overlap
        const float popRight = p1.x - pad - 24.f;
        const ImVec2 q0(popRight - popW, p0.y + headH * 0.5f - 11.f);
        const ImVec2 q1(popRight, p0.y + headH * 0.5f + 11.f);
        dl->AddRectFilled(q0, q1, IM_COL32(18, 15, 11, 150), 8.f);
        dl->AddRect(q0, q1, IM_COL32(214, 186, 130, 120), 8.f, 0, 1.f);
        dl->AddText(font, popSize, ImVec2(q0.x + 8.f, q0.y + (q1.y - q0.y - popTs.y) * 0.5f),
            IM_COL32(246, 236, 212, 255), pop);
    }
    // a hairline of gold under the header
    dl->AddLine(ImVec2(p0.x + 6.f, p0.y + headH), ImVec2(p1.x - 6.f, p0.y + headH), IM_COL32(184, 148, 84, 150), 1.f);

    // the six rows : icon, label, figure, and a bar measured against the
    // strongest yield of the city so its shape reads at a glance
    float maxValue = 0.f;
    for (int i = 0; i < 6; i++)
    {
        std::map<unsigned int, float>::const_iterator it = c.yields.find(kCityYieldType[i]);
        if (it != c.yields.end())
            maxValue = max(maxValue, it->second);
    }
    if (maxValue <= 0.f)
        maxValue = 1.f;

    for (int i = 0; i < 6; i++)
    {
        const float rowY = p0.y + headH + 3.f + rowH * i;
        const float rowCy = rowY + rowH * 0.5f;
        std::map<unsigned int, float>::const_iterator it = c.yields.find(kCityYieldType[i]);
        const float value = (it != c.yields.end()) ? it->second : 0.f;

        // icon, straight from the asset set so it matches the map
        const ImVec2 iconPos(p0.x + pad + 9.f, rowCy);
        std::map<unsigned int, Asset>::iterator ai = loader.assets.assets.find(kCityYieldType[i]);
        if (ai != loader.assets.assets.end() && ai->second.loaded)
            dl->AddImage((ImTextureID)(uintptr_t)ai->second.TextureID,
                ImVec2(iconPos.x - 9.f, iconPos.y - 9.f), ImVec2(iconPos.x + 9.f, iconPos.y + 9.f),
                ImVec2(0.f, 0.f), ImVec2(1.f, 1.f), IM_COL32(255, 255, 255, 240));
        else
            dl->AddCircleFilled(iconPos, 7.f, kCityYieldColor[i], 16);

        // label, then the figure right aligned on the frame
        const float labelSize = 15.f;
        dl->AddText(font, labelSize, ImVec2(iconPos.x + 15.f, rowCy - 8.f),
            IM_COL32(206, 190, 160, 255), kCityYieldLabel[i]);
        char figure[32];
        if (value >= 100.f)
            sprintf(figure, "%.0f", value);
        else
            sprintf(figure, "%.1f", value);
        const float figSize = 16.f;
        ImVec2 figTs = font->CalcTextSizeA(figSize, FLT_MAX, 0.f, figure);
        dl->AddText(font, figSize, ImVec2(p1.x - pad - figTs.x, rowCy - 8.5f),
            (value > 0.f) ? IM_COL32(252, 246, 230, 255) : IM_COL32(150, 138, 118, 255), figure);

        // bar : a thin warm rule that grows with the yield
        const float barX0 = iconPos.x + 15.f;
        const float barX1 = p1.x - pad;
        const float barW = (barX1 - barX0) * min(1.f, value / maxValue);
        dl->AddLine(ImVec2(barX0, rowCy + 10.f), ImVec2(barX1, rowCy + 10.f), IM_COL32(255, 255, 255, 14), 1.f);
        if (barW > 1.f)
            dl->AddLine(ImVec2(barX0, rowCy + 10.f), ImVec2(barX0 + barW, rowCy + 10.f),
                (kCityYieldColor[i] & 0x00FFFFFFu) | (120u << 24), 1.6f);
    }

    // footer : what the city is building right now
    dl->AddLine(ImVec2(p0.x + 6.f, p1.y - footH), ImVec2(p1.x - 6.f, p1.y - footH), IM_COL32(184, 148, 84, 110), 1.f);
    {
        const float footCy = p1.y - footH * 0.5f;
        // the caption sits on its own line, the item under it : the icon keeps
        // the same bottom margin as the rows above
        const float itemCy = footCy + 4.f;
        dl->AddText(font, 14.f, ImVec2(p0.x + pad, footCy - 16.f), IM_COL32(178, 162, 132, 255), "建造中");
        if (!c.currentProds.empty())
        {
            const unsigned int prodType = c.currentProds[0];
            std::map<unsigned int, Asset>::iterator ai = loader.assets.assets.find(prodType);
            const float iconX = p0.x + pad + 9.f;
            if (ai != loader.assets.assets.end() && ai->second.loaded)
                dl->AddImage((ImTextureID)(uintptr_t)ai->second.TextureID,
                    ImVec2(iconX - 9.f, itemCy - 9.f), ImVec2(iconX + 9.f, itemCy + 9.f));
            else
                dl->AddCircleFilled(ImVec2(iconX, itemCy), 7.f, IM_COL32(200, 180, 140, 255), 16);
            const char* prodName = (ai != loader.assets.assets.end() && ai->second.name[0]) ? ai->second.name : "???";
            dl->AddText(font, 15.f, ImVec2(iconX + 15.f, itemCy - 8.f), IM_COL32(248, 240, 220, 255), prodName);
        }
        else
            dl->AddText(font, 15.f, ImVec2(p0.x + pad, itemCy - 8.f), IM_COL32(160, 150, 130, 255), "无");
    }

    // the close cross : a real item, so it is the only part of the plate that
    // consumes a click and the rest of the plate stays transparent to the map
    ImGui::SetCursorScreenPos(ImVec2(p1.x - 30.f, p0.y + 4.f));
    ImGui::InvisibleButton("##closeCityYieldCard", ImVec2(24.f, 24.f));
    const bool bCloseHovered = ImGui::IsItemHovered();
    const ImU32 cross = bCloseHovered ? IM_COL32(255, 226, 190, 255) : IM_COL32(226, 210, 180, 170);
    dl->AddLine(ImVec2(p1.x - 24.f, p0.y + 12.f), ImVec2(p1.x - 14.f, p0.y + 22.f), cross, 1.8f);
    dl->AddLine(ImVec2(p1.x - 14.f, p0.y + 12.f), ImVec2(p1.x - 24.f, p0.y + 22.f), cross, 1.8f);
    if (ImGui::IsItemClicked(0))
    {
        iCityCardTile = -1;
        return;
    }
    // clicking the very tile the plate is about closes it as well : the handle
    // toggles its own plate
    if (iSelectedTile != iCityCardTile)
        iCityCardTile = -1;
}

void Viewer::DrawInfo() {
    const CivVIState& s = loader.States[iCurrentState];

    if (iSelectedTile == -1 || !s.tiles.size())
        return;
    if (iSelectedTile >= s.tiles.size())
    {
        iSelectedTile = -1;
        return;
    }
    const Tile& t = s.tiles[iSelectedTile];
    if (ImGui::Begin("信息###Info"))
    {
        ImGuiTabBarFlags tab_bar_flags = ImGuiTabBarFlags_None;
        if (ImGui::BeginTabBar("MyTabBar", tab_bar_flags))
        {
            //--
            if (t.pCity && ImGui::BeginTabItem("城市"))
            {
                ImGui::Text("城市");
                ImGui::Text("名称：%s (%d)", t.pCity->name.c_str(), t.pCity->id);
                ImGui::Text("生产");
                ImGui::Indent();
                for (std::vector<unsigned int>::iterator it = t.pCity->currentProds.begin(); it != t.pCity->currentProds.end(); it++)
                {
                    ImGui::Text("%s : %d", loader.assets[*it].name, t.pCity->prod[*it ]>>8);
                }
                ImGui::Unindent();
                ImGui::Text("建筑");
                ImGui::Indent();
                for (std::map<unsigned int, unsigned int>::iterator it = t.pCity->built.begin(); it != t.pCity->built.end(); it++)
                {
                    if (it->second != 0xffff) //I may clean this in post parse !
                    {
                        ImGui::Text("%s", loader.assets[it->first].name);//ImGui::Text("%s : %d", loader.assets[it->first].name, it->second);
                    }
                }
                ImGui::Unindent();
                ImGui::Text("产出");
                ImGui::Indent();
                for (std::map<unsigned int, float>::iterator it = t.pCity->yields.begin(); it != t.pCity->yields.end(); it++)
                {
                    ImGui::Text("%s %.2f | %.2f", loader.assets[it->first].name, it->second, t.pCity->yields2[it->first]);
                }
                ImGui::Unindent();

                ImGui::EndTabItem();
            }
            //--
            if (t.pDistrict && ImGui::BeginTabItem("区域"))
            {
                const District& d = *t.pDistrict;
                ImGui::Text("区域 %d", d.id, d.cityId);
                ImGui::Text("类型：%s (%x)", d.type == -1 ? "未知" : loader.assets[d.type].name, d.type);
                if (d.type == 1660007689)
                {
                    ImGui::Text("类型：%s (%x)", loader.assets[t.wonder].name, t.wonder);
                }
                ImGui::Text("城市：%s", s.players[t.iPlayer].pCities[d.cityId]->name.c_str());
                if (d.built && (d.type == 0x8a32007d || d.type == 0x66db35b9 || d.type == 0xb45b1b15 || d.type == 0x66fc953d || d.type == 0x79dd476d))
                {
                    ImGui::Text("耐久：%d（损伤 %d，城墙损伤 %d）", 200-d.damage, d.damage, d.wallDamage);
                }

                ImGui::Text("城墙 %d %d", t.pDistrict->wall, t.pDistrict->wallDamage);
                if (t.pDistrict->pillage)
                    ImGui::Text("已被劫掠");
                ImGui::EndTabItem();
            }
            //--
            if (t.units.size() && ImGui::BeginTabItem("单位"))
            {
                for (int i = 0; i < t.units.size(); i++)
                {
                    ImGui::Text("类型：%s (%x)", t.units[i]->type == -1 ? "未知" : loader.assets[t.units[i]->type].name, t.units[i]->type);
                    ImGui::Text("编号：%d", t.units[i]->id);
                    ImGui::Text("经验：%d", t.units[i]->xp);
                    ImGui::Text("损伤：%d", t.units[i]->damage);
                    ImGui::Text("等级：%d", t.units[i]->level);
                    ImGui::Text("军队：%d", t.units[i]->army);
                    ImGui::Text("已升级：%d", t.units[i]->fortified);
                    ImGui::Spacing();
                }
                ImGui::EndTabItem();
            }
            //--
            if (ImGui::BeginTabItem("地形"))
            {
                int x = (iSelectedTile % s.width);
                int y = (iSelectedTile / s.width);
                ImGui::Text("地块：%d，x：%d (%02x)，y：%d (%02x)", t.iTile, x, x, y, y);
                ImGui::Text("地形：%s (%x)", loader.assets[t.terrain].name, t.terrain);
                if (t.feature != -1 && loader.assets.assets.find(t.feature) != loader.assets.assets.end())
                    ImGui::Text("地貌：%s (%x)", loader.assets[t.feature].name, t.feature);
                if (t.resource != -1)
                    ImGui::Text("资源：%s (%d)", loader.assets[t.resource].name, t.resourceCount);
                ImGui::Text("产出：");

                for (std::map<unsigned int, unsigned int>::const_iterator it = t.yields.begin(); it != t.yields.end(); it++)
                {
                    if (!it->second)
                        continue;
                    ImGui::Text("%d", it->second); ImGui::SameLine();
                    DrawImage(it->first, 0.f, 0.f, 1.f, ImVec4(1.f, 1.f, 1.f, 1.f));
                    if (t.disaster.size() && t.disaster.at(it->first) != 0)
                    {
                        ImGui::SameLine();
                        ImGui::Text("（其中 %d 来自灾害）", t.disaster.at(it->first));
                    }
                }
                ImGui::Text("魅力：%d", t.appeal);
                ImGui::Text("河流：%d", t.river);
                if(t.improvment != 0xffffffff)
                    ImGui::Text("改良设施：%s (%x)", loader.assets[t.improvment].name, t.improvment);
                if (t.continent != 0xffffffff)
                    ImGui::Text("大陆：%s", loader.assets[t.continent].name);
                if(t.pillage)
                    ImGui::Text("劫掠：%d", t.pillage);
                if (t.road)
                    ImGui::Text("道路等级 %d / %d", t.road, t.roadLvl);


                if (t.iCity != 0xff && t.iPlayer < s.players.size())
                {
                    const City& otherCity = *s.players[t.iPlayer].pCities[t.iCity];
                    if(otherCity.religion != -1)
                        ImGui::Text("宗教：%s", loader.assets[otherCity.religion].name);
                }
                ImGui::EndTabItem();
            }
            //--
        }
        ImGui::EndTabBar();
        //--
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// startup preset : every knob of the Navigation panel plus the yield overlay,
// written to a small text file next to the executable. The panel stores the
// current state with one click and the constructor reads it back at launch,
// which is what makes the saved look the default look of this install
static const char* presetFileName = "viewer_preset.ini";

// the two tables are shared by the writer and the reader, so a setting can
// never be saved under a name the reader does not know
static void CollectPresetFloats(Viewer& v, std::vector<std::pair<const char*, float*>>& out)
{
	out.clear();
	out.push_back({ "relief_strength", &v.reliefStrength });
	out.push_back({ "view_tilt", &v.viewTilt });
	out.push_back({ "crop_scale", &v.cropAnimScale });
	out.push_back({ "seam_blend", &v.seamBlend });
	out.push_back({ "seam_line_alpha", &v.seamLineAlpha });
	out.push_back({ "seam_line_width", &v.seamLineWidth });
	out.push_back({ "border_opacity", &v.borderOpacity });
	out.push_back({ "border_width", &v.borderWidth });
	out.push_back({ "brightness", &v.mapBrightness });
	out.push_back({ "territory_depth", &v.territoryFillDepth });
	out.push_back({ "arrow_thickness", &v.arrowThickness });
	out.push_back({ "yield_scale", &v.yieldIconScale });
	out.push_back({ "yield_opacity", &v.yieldOpacity });
	out.push_back({ "district_scale", &v.districtBlockScale });
	out.push_back({ "unit_flag_pick_base", &v.unitFlagPickBase });
	out.push_back({ "unit_flag_cup_base", &v.unitFlagCupBase });
	out.push_back({ "unit_flag_scale", &v.unitFlagScale });
	out.push_back({ "unit_flag_military_scale", &v.unitFlagMilitaryScale });
	out.push_back({ "unit_flag_support_scale", &v.unitFlagSupportScale });
	out.push_back({ "unit_health_arc_gap", &v.unitHealthArcGap });
	out.push_back({ "unit_health_arc_len", &v.unitHealthArcLen });
	out.push_back({ "unit_star_scale", &v.unitStarScale });
	out.push_back({ "unit_flag_trade_scale", &v.unitFlagTradeScale });
	out.push_back({ "road_width_scale", &v.roadWidthScale });
	out.push_back({ "road_tone", &v.roadTone });
	out.push_back({ "unowned_unit_filter_depth", &v.unownedUnitFilterDepth });
	out.push_back({ "unowned_tile_filter_depth", &v.unownedTileFilterDepth });
	out.push_back({ "cinema_cursor_scale", &v.cinemaCursorScale });
}

static void CollectPresetBools(Viewer& v, std::vector<std::pair<const char*, bool*>>& out)
{
	out.clear();
	out.push_back({ "relief", &v.bReliefMode });
	out.push_back({ "unit_anim", &v.bUnitAnim });
	out.push_back({ "tile_anim", &v.bTileAnim });
	out.push_back({ "env_light", &v.bEnvLight });
	out.push_back({ "seam_flat", &v.bSeamFlat });
	out.push_back({ "seam_hills", &v.bSeamHills });
	out.push_back({ "seam_mountains", &v.bSeamMountains });
	out.push_back({ "seam_coast", &v.bSeamCoast });
	out.push_back({ "seam_ocean", &v.bSeamOcean });
	out.push_back({ "atmosphere", &v.bAtmosphere });
	out.push_back({ "unit_arrows", &v.bUnitArrows });
	out.push_back({ "territory_fill", &v.bTerritoryFill });
	out.push_back({ "dual_vision_filter", &v.bDualVisionFilter });
	out.push_back({ "unowned_unit_filter", &v.bUnownedUnitFilter });
	out.push_back({ "unowned_tile_filter", &v.bUnownedTileFilter });
	out.push_back({ "show_yield", &v.bShowYieldOnTile });
}

void Viewer::SavePreset()
{
	std::vector<std::pair<const char*, float*>> fs;
	std::vector<std::pair<const char*, bool*>> bs;
	CollectPresetFloats(*this, fs);
	CollectPresetBools(*this, bs);

	std::ofstream file(presetFileName, std::ios::out | std::ios::trunc);
	if (!file.is_open())
	{
		snprintf(presetNotice, sizeof(presetNotice), "无法写入 %s", presetFileName);
		presetNoticeTimer = 4.f;
		return;
	}
	file << "; CivVIReplay view preset, written by the Navigation panel\n";
	for (size_t i = 0; i < fs.size(); i++)
		file << fs[i].first << "=" << *fs[i].second << "\n";
	for (size_t i = 0; i < bs.size(); i++)
		file << bs[i].first << "=" << (*bs[i].second ? 1 : 0) << "\n";
	file.close();

	snprintf(presetNotice, sizeof(presetNotice), "已将 %d 项设置保存到 %s",
		(int)(fs.size() + bs.size()), presetFileName);
	presetNoticeTimer = 4.f;
	bPresetActive = true;
}

bool Viewer::LoadPreset()
{
	std::ifstream file(presetFileName);
	if (!file.is_open())
		return false;

	std::vector<std::pair<const char*, float*>> fs;
	std::vector<std::pair<const char*, bool*>> bs;
	CollectPresetFloats(*this, fs);
	CollectPresetBools(*this, bs);

	std::string line;
	int nRead = 0;
	while (std::getline(file, line))
	{
		size_t eq = line.find('=');
		if (eq == std::string::npos)
			continue; // comment or blank line
		std::string key = line.substr(0, eq);
		while (!key.empty() && (key.back() == ' ' || key.back() == '\t' || key.back() == '\r'))
			key.pop_back();
		const float val = (float)atof(line.c_str() + eq + 1);
		for (size_t i = 0; i < fs.size(); i++)
		{
			if (key == fs[i].first)
			{
				*fs[i].second = val;
				nRead++;
			}
		}
		for (size_t i = 0; i < bs.size(); i++)
		{
			if (key == bs[i].first)
			{
				*bs[i].second = (val != 0.f);
				nRead++;
			}
		}
	}
	file.close();

	// keep every value inside the range its slider allows, so a hand edited
	// file cannot push the renderer out of bounds
	reliefStrength = max(0.1f, min(1.5f, reliefStrength));
	viewTilt = max(0.f, min(1.f, viewTilt));
	cropAnimScale = max(0.4f, min(3.f, cropAnimScale));
	seamBlend = max(0.f, min(1.f, seamBlend));
	seamLineAlpha = max(0.f, min(1.f, seamLineAlpha));
	seamLineWidth = max(0.4f, min(6.f, seamLineWidth));
	borderOpacity = max(0.f, min(1.f, borderOpacity));
	borderWidth = max(2.f, min(40.f, borderWidth));
	mapBrightness = max(0.6f, min(1.4f, mapBrightness));
	territoryFillDepth = max(0.f, min(1.f, territoryFillDepth));
	arrowThickness = max(0.3f, min(1.5f, arrowThickness));
	yieldIconScale = max(0.4f, min(2.5f, yieldIconScale));
	yieldOpacity = max(0.1f, min(1.f, yieldOpacity));
	districtBlockScale = max(0.4f, min(2.f, districtBlockScale));
	unitFlagPickBase = max(0.f, min(2.f, unitFlagPickBase));
	unitFlagCupBase = max(0.30f, min(1.f, unitFlagCupBase));
	unitFlagScale = max(1.f, min(2.5f, unitFlagScale));
	unitFlagMilitaryScale = max(0.5f, min(2.5f, unitFlagMilitaryScale));
	unitFlagSupportScale = max(0.5f, min(2.5f, unitFlagSupportScale));
	unitHealthArcGap = max(0.f, min(12.f, unitHealthArcGap));
	unitHealthArcLen = max(0.15f, min(1.f, unitHealthArcLen));
	unitStarScale = max(0.4f, min(3.f, unitStarScale));
	unitFlagTradeScale = max(0.5f, min(2.5f, unitFlagTradeScale));
	roadWidthScale = max(0.2f, min(2.5f, roadWidthScale));
	roadTone = max(0.25f, min(1.8f, roadTone));
	unownedUnitFilterDepth = max(0.f, min(1.f, unownedUnitFilterDepth));
	unownedTileFilterDepth = max(0.f, min(1.f, unownedTileFilterDepth));
	cinemaCursorScale = max(0.5f, min(2.5f, cinemaCursorScale));
	return nRead > 0;
}

void Viewer::DrawNavigation() {

    int loadedStateCount;
    int maxStateCount;

    loader.mtx.lock();
    loadedStateCount = loader.loadedStateCount;
    maxStateCount = loader.States.size() + loader.paths.size();
    loader.mtx.unlock();

    // a narrow plate of its own : the panel is a companion to the map, not a
    // second main window, so it keeps a fixed compact width and never grows a
    // long single column of controls
    ImGui::SetNextWindowSize(ImVec2(344.f, 232.f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(312.f, 200.f), ImVec2(560.f, 1200.f));
    ImGui::SetNextWindowPos(ImVec2(60.f, 76.f), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(9.f, 7.f));

    if (ImGui::Begin("导航###Navigation", NULL, ImGuiWindowFlags_NoCollapse))
    {
        const ImVec2 wpos = ImGui::GetWindowPos();
        const ImVec2 wsize = ImGui::GetWindowSize();
        navPanelRect = ImVec4(wpos.x, wpos.y, wpos.x + wsize.x, wpos.y + wsize.y);
        const float avail = ImGui::GetContentRegionAvail().x;

        if (loadedStateCount != maxStateCount)
            ImGui::TextDisabled("加载中 %d/%d", loadedStateCount, maxStateCount);
        if (loadedStateCount <= 0)
        {
            ImGui::TextDisabled("未加载存档");
            gameUI::PlateFrame(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y));
            ImGui::End();
            ImGui::PopStyleVar();
            return;
        }

        // ---- turn row : two round step seals with the gilt counter between
        // them, laid out by hand so the three pieces always sit on one line
        {
            const float rowH = 26.f;
            const float x0 = ImGui::GetCursorPosX();
            const float y0 = ImGui::GetCursorPosY();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, rowH * 0.5f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.31f, 0.25f, 0.14f, 1.f));
            if (ImGui::Button("<##prev", ImVec2(rowH, rowH)) || (!bAutomatic && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)))
            {
                if (iCurrentState > 0)
                    iCurrentState--;
            }
            ImGui::SetCursorPos(ImVec2(x0 + avail - rowH, y0));
            if (ImGui::Button(">##next", ImVec2(rowH, rowH)) || (!bAutomatic && ImGui::IsKeyPressed(ImGuiKey_RightArrow)))
            {
                if (iCurrentState < loadedStateCount - 1)
                    iCurrentState++;
            }
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();

            char turnBuf[32];
            sprintf(turnBuf, "%d", loader.States[iCurrentState].turn);
            char rangeBuf[32];
            sprintf(rangeBuf, "/ %d", loadedStateCount - 1);

            gameUI::PushHead();
            const ImVec2 ts = ImGui::CalcTextSize(turnBuf);
            gameUI::PopHead();
            gameUI::PushSmall();
            const ImVec2 rs = ImGui::CalcTextSize(rangeBuf);
            gameUI::PopSmall();

            const float blockW = ts.x + 5.f + rs.x;
            float bx = x0 + (avail - blockW) * 0.5f;
            bx = max(bx, x0 + rowH + 3.f);
            gameUI::PushHead();
            dl->AddText(ImVec2(bx, y0 + (rowH - ts.y) * 0.5f),
                ImGui::GetColorU32(gameUI::gold), turnBuf);
            gameUI::PopHead();
            dl->AddText(ImVec2(bx + ts.x + 5.f, y0 + (rowH - rs.y) * 0.5f),
                ImGui::GetColorU32(ImVec4(0.62f, 0.56f, 0.45f, 1.f)), rangeBuf);

            ImGui::SetCursorPos(ImVec2(x0, y0 + rowH + 5.f));

            if (loader.States[iCurrentState].error != "")
                ImGui::TextColored(gameUI::bad, "%s", loader.States[iCurrentState].error.c_str());

            ImGui::SetNextItemWidth(-1.f);
            ImGui::SliderInt("##turn", &iCurrentState, 0, max(1, loadedStateCount - 1), "第 %d 回合");
        }

        // ---- playback row
        {
            if (bAutomatic)
            {
                std::chrono::time_point<std::chrono::high_resolution_clock> t_end = std::chrono::high_resolution_clock::now();
                double elapsed_time_s = std::chrono::duration<double>(t_end - t_start).count();
                if (elapsed_time_s > timeBeforeNext && iCurrentState < loadedStateCount - 1)
                {
                    iCurrentState++;
                    t_start = t_end;
                }
            }
            const float bw = max(64.f, avail * 0.5f - 4.f);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.f);
            if (!bAutomatic)
            {
                if (ImGui::Button("播放", ImVec2(bw, 23.f)))
                {
                    bAutomatic = true;
                    t_start = std::chrono::high_resolution_clock::now();
                }
            }
            else
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.44f, 0.24f, 0.14f, 1.f));
                if (ImGui::Button("停止", ImVec2(bw, 23.f)))
                    bAutomatic = false;
                ImGui::PopStyleColor();
            }
            ImGui::PopStyleVar();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(max(60.f, avail - bw - 8.f));
            ImGui::InputFloat("##speed", &timeBeforeNext, 0.2f, 1.f, "%.1f s");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("自动播放时每回合之间的间隔秒数");
        }

        // ---- fullscreen shortcut : hands the viewer straight to the show with
        // the yield board and the dual team vision already on
        {
            ImGui::Spacing();
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.38f, 0.29f, 0.14f, 1.f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.50f, 0.38f, 0.19f, 1.f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.58f, 0.45f, 0.23f, 1.f));
            if (ImGui::Button("全屏模式", ImVec2(-1.f, 28.f)))
            {
                bCinemaYieldBoard = true;
                bDualVision = true;
                iVisibilityFromPlayer = -1;    // the dual view owns the fog
                CivVIState& State = loader.States[iCurrentState];
                const int nbTeams = (int)State.teams.size();
                if (nbTeams > 0)
                {
                    if (iDualTeamA >= nbTeams)
                        iDualTeamA = 0;
                    if (iDualTeamB >= nbTeams)
                        iDualTeamB = nbTeams > 1 ? 1 : 0;
                }
                EnterCinemaMode();
            }
            ImGui::PopStyleColor(3);
            ImGui::PopStyleVar();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("进入影院模式（全屏），同时开启产出总览与双队伍视野；ESC 退出");
        }

        // ---- game info
        if (gameUI::Section("对局信息", false))
        {
            const CivVIGame& Game = *loader.States[iCurrentState].pGame;
            gameUI::PushSmall();
            ImGui::TextColored(gameUI::cream, "%s", Game.map);
            ImGui::TextDisabled("%s  ·  %s", Game.mapSize, Game.gamespeed);
            struct tm* dt;
            const time_t rawtime = (const time_t)Game.timestamp;
            dt = localtime(&rawtime);
            char buffer[30];
            strftime(buffer, sizeof(buffer), "%d/%m/%y %H:%M", dt);
            ImGui::TextDisabled("%s  ·  %s", buffer, Game.multiPlayer ? "多人游戏" : "单人游戏");
            gameUI::PopSmall();
            ImGui::TreePop();
        }

        gameUI::PlateFrame(wpos, ImVec2(wpos.x + wsize.x, wpos.y + wsize.y));
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void DrawArrayPacket(CivVIPacket& packet)
{
    char title[100];
    sprintf(title, "%x (%u)", packet.marker, packet.packets.size());
    //ImGui::SetNextTreeNodeOpen(true)
    if (ImGui::TreeNode(title))
    {
        if (packet.type == DATA_TYPES::ARRAY || packet.type == DATA_TYPES::OBJECT)
        {
            ImGui::Text("标记：%x", packet.marker);
            ImGui::Text("长度：%x", packet.length);
        }
        else {
            ImGui::Text("标记：%x", packet.marker);
            ImGui::Text("信息：%x", packet.info);
            ImGui::Text("类型：%s", types[packet.type]);
        }
        switch (packet.type) {
        case DATA_TYPES::BOOLEAN_:
            ImGui::Text("数据：%d", packet.data.bool_);
            break;
        case DATA_TYPES::POINTER:
            ImGui::Text("数据：%x", packet.data.int_);
            break;
        case DATA_TYPES::INTEGER:
            ImGui::Text("数据：%d", packet.data.int_);
            break;
        case DATA_TYPES::STRING:
            ImGui::Text("数据：%s", packet.data.pointer);
            break;
        case DATA_TYPES::ARRAY:
        case DATA_TYPES::OBJECT:
        {
            for (std::map<unsigned int, CivVIPacket>::iterator it = packet.packets.begin(); it != packet.packets.end(); it++)
            {
                ImGui::PushID(it->first);
                DrawArrayPacket(it->second);
                ImGui::PopID();
            }
            break;
        }
        case DATA_TYPES::COMPRESSED:
            ImGui::Text("压缩数据：%x", packet.data.int_);
            break;

        }
        ImGui::TreePop();
    }
}

void Viewer::DrawPackets() {
#ifdef _DEBUG
    CivVIParser& Parser = loader.ParserCpy;

    if (ImGui::Begin("数据包###Packets"))
    {
        for (int i = 0; i < Parser.packets.size(); i++)
        {
            ImGui::PushID(i);
            DrawArrayPacket(Parser.packets[i]);
            ImGui::PopID();
        }
    }
    ImGui::End();
#endif
}

// ---------------------------------------------------------------------------
// single-file distribution : the runtime assets (font, image, shader and the
// default preset) are packed into a zip that is linked into the executable as
// an RCDATA resource (id 201). On startup the payload is unpacked next to the
// exe, or into %LOCALAPPDATA%\CivVIReplay when the exe folder is read-only,
// and the working directory is moved there so every relative path of the
// viewer still resolves. A marker file holds the payload id, so extraction
// runs only once per build.
bool PrepareBundleAssets()
{
    HRSRC hRes = FindResourceW(NULL, MAKEINTRESOURCEW(201), MAKEINTRESOURCEW(10)); // RT_RCDATA
    if (!hRes)
        return true;                 // no embedded payload : keep the old layout
    HGLOBAL hData = LoadResource(NULL, hRes);
    if (!hData)
        return false;
    const void* pData = LockResource(hData);
    const DWORD dataSize = SizeofResource(NULL, hRes);
    if (!pData || !dataSize)
        return false;

    wchar_t exePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(NULL, exePath, MAX_PATH))
        return false;
    std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();

    const unsigned int crc = (unsigned int)mz_crc32(MZ_CRC32_INIT, (const unsigned char*)pData, dataSize);
    char bundleId[64];
    snprintf(bundleId, sizeof(bundleId), "%08x-%u", crc, (unsigned)dataSize);

    auto assetsReady = [&](const std::filesystem::path& dir) -> bool
    {
        std::error_code ec;
        if (!std::filesystem::is_directory(dir / L"image", ec))
            return false;
        if (!std::filesystem::is_regular_file(dir / L"viewer_preset.ini", ec))
            return false;
        std::ifstream marker(dir / L".civreplay_bundle", std::ios::binary);
        std::string got;
        if (!marker || !std::getline(marker, got))
            return false;
        return got == bundleId;
    };

    auto isWritable = [](const std::filesystem::path& dir) -> bool
    {
        std::error_code ec;
        std::filesystem::path probe = dir / L".civreplay_write_test";
        {
            std::ofstream file(probe, std::ios::binary);
            if (!file)
                return false;
        }
        std::filesystem::remove(probe, ec);
        return true;
    };

    std::filesystem::path dir = exeDir;
    if (!assetsReady(dir))
    {
        if (!isWritable(dir))
        {
            wchar_t localApp[MAX_PATH] = {};
            DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH);
            if (len > 0 && len < MAX_PATH)
                dir = std::filesystem::path(localApp) / L"CivVIReplay";
            else
                dir = std::filesystem::temp_directory_path() / L"CivVIReplay";
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
        }

        mz_zip_archive zip;
        memset(&zip, 0, sizeof(zip));
        bool ok = mz_zip_reader_init_mem(&zip, pData, dataSize, 0) != MZ_FALSE;
        if (ok)
        {
            const mz_uint count = mz_zip_reader_get_num_files(&zip);
            std::error_code ec;
            for (mz_uint i = 0; i < count && ok; i++)
            {
                if (mz_zip_reader_is_file_a_directory(&zip, i))
                    continue;
                char nameBuf[1024] = {};
                const mz_uint nameLen = mz_zip_reader_get_filename(&zip, i, nameBuf, sizeof(nameBuf));
                if (nameLen <= 1 || nameLen >= sizeof(nameBuf))
                    continue;
                std::string rel(nameBuf, nameLen - 1);
                for (size_t c = 0; c < rel.size(); c++)
                    if (rel[c] == '\\')
                        rel[c] = '/';
                if (rel.empty() || rel[0] == '/' || rel.find("..") != std::string::npos)
                    continue;

                std::filesystem::path outPath = dir;
                size_t start = 0;
                while (start <= rel.size())
                {
                    size_t slash = rel.find('/', start);
                    std::string part = rel.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                    if (!part.empty())
                        outPath /= std::filesystem::u8path(part);
                    if (slash == std::string::npos)
                        break;
                    start = slash + 1;
                }
                std::filesystem::create_directories(outPath.parent_path(), ec);

                mz_zip_archive_file_stat stat;
                if (!mz_zip_reader_file_stat(&zip, i, &stat))
                {
                    ok = false;
                    break;
                }
                void* raw = NULL;
                if (stat.m_uncomp_size > 0)
                {
                    raw = mz_zip_reader_extract_to_heap(&zip, i, NULL, 0);
                    if (!raw)
                    {
                        ok = false;
                        break;
                    }
                }
                std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
                if (out && stat.m_uncomp_size > 0)
                    out.write((const char*)raw, (std::streamsize)stat.m_uncomp_size);
                out.close();
                if (!out)
                    ok = false;
                if (raw)
                    mz_free(raw);
            }
            mz_zip_reader_end(&zip);
        }
        if (ok)
        {
            std::ofstream marker(dir / L".civreplay_bundle", std::ios::binary | std::ios::trunc);
            marker << bundleId << "\n";
        }
    }

    SetCurrentDirectoryW(dir.c_str());
    return true;
}

static void glfw_error_callback(int error, const char* description)
{
    fprintf(stderr, "GLFW Error %d: %s\n", error, description);
}

void Viewer::Start(HINSTANCE hInstance, unsigned int Width, unsigned int Height) {

    glfwSetErrorCallback(glfw_error_callback);
    if (!glfwInit())
        return;

    GLFWwindow* window = glfwCreateWindow(Width, Height, "CivReplay 文明6回放", nullptr, nullptr);
    this->pWindow = window;      // cinema mode drives full screen on this one
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    Assets::setIcon(window);


    // setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    (void)io;

    // typography : every face is taken from the Windows font folder, so nothing
    // has to ship with the build. The Game panel uses a classical serif for the
    // headings and a cartoon hand writing face for the values, and a Chinese
    // face is merged on every size : player names come straight out of the save
    // and may hold any CJK codepoint, which used to show up as '?'
    char winDir[MAX_PATH] = "";
    GetWindowsDirectoryA(winDir, MAX_PATH);

    static const char* cjkBodyNames[] = { "msyh.ttc", "Deng.ttf", "simhei.ttf", "simsun.ttc" };
    static const char* cjkHeadNames[] = { "simkai.ttf", "STKAITI.TTF", "simsun.ttc", "msyh.ttc" };
    char cjkBodyPath[MAX_PATH] = "";
    char cjkHeadPath[MAX_PATH] = "";
    auto findFont = [&](const char* const* names, int count, char* out) -> bool
    {
        for (int i = 0; i < count; i++)
        {
            sprintf(out, "%s\\Fonts\\%s", winDir, names[i]);
            if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES)
                return true;
        }
        out[0] = 0;
        return false;
    };
    const bool bCJKBody = findFont(cjkBodyNames, 4, cjkBodyPath);
    const bool bCJKHead = findFont(cjkHeadNames, 4, cjkHeadPath);
    const ImWchar* cjkFull = io.Fonts->GetGlyphRangesChineseFull();
    const ImWchar* cjkCommon = io.Fonts->GetGlyphRangesChineseSimplifiedCommon();

    // small ranges for the fixed labels of the Game panel : the common block
    // plus every character those labels can print, so a heading can never fall
    // back to '?' on a machine with a leaner CJK face
    static ImVector<ImWchar> labelRanges;
    {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(cjkCommon);
        builder.AddText("总览产出累计时代胜利科技市政外交文化队伍回合尤里卡鼓舞自第一回合起胜利点数到访游客所需本土"
            "开局至今损失升级建造者数已改良地块可用维护费");
        builder.BuildRanges(&labelRanges);
    }
    const ImWchar* cjkLabel = labelRanges.Data;

    // merges a Chinese face into the font that was added last. The CJK block is
    // huge, so the merge is rasterized without horizontal oversampling : that
    // keeps the atlas at a sane size and still reads sharp at these sizes
    auto mergeCJK = [&](bool bFound, const char* path, float size, const ImWchar* ranges)
    {
        if (!bFound)
            return;
        ImFontConfig cfg;
        cfg.MergeMode = true;
        cfg.FontNo = 0;          // first face of a .ttc collection
        cfg.GlyphOffset = ImVec2(0.f, 0.f);
        cfg.OversampleH = 1;
        cfg.OversampleV = 1;
        cfg.PixelSnapH = true;
        io.Fonts->AddFontFromFileTTF(path, size, &cfg, ranges);
    };

    io.Fonts->AddFontDefault();
    // the rest of the app prints player names too, so the default UI font learns
    // the whole CJK block as well
    mergeCJK(bCJKBody, cjkBodyPath, 13.f, cjkFull);

    io.Fonts->AddFontFromFileTTF("./Font/ProggyTiny.ttf", 6.0f);
    io.Fonts->AddFontFromFileTTF("./Font/ProggyTiny.ttf", 8.0f);
    io.Fonts->AddFontFromFileTTF("./Font/ProggyTiny.ttf", 10.0f);
    io.Fonts->AddFontFromFileTTF("./Font/ProggyTiny.ttf", 14.0f);
    io.Fonts->AddFontFromFileTTF("./Font/ProggyTiny.ttf", 16.0f);

    {
        static const char* headNames[] = { "constan.ttf", "pala.ttf", "georgia.ttf" };
        static const char* bodyNames[] = { "comic.ttf", "Inkfree.ttf", "segoepr.ttf" };
        char path[MAX_PATH];

        // headings : serif latin, Chinese in a brush face
        if (findFont(headNames, 3, path))
        {
            g_fontHead = io.Fonts->AddFontFromFileTTF(path, 18.f);
            if (g_fontHead)
                mergeCJK(bCJKHead, cjkHeadPath, 18.f, cjkLabel);
        }
        // values and names : cartoon latin, Chinese in the UI face. Player names
        // get the full block so no real name falls back to '?'
        if (findFont(bodyNames, 3, path))
        {
            g_fontBody = io.Fonts->AddFontFromFileTTF(path, 14.5f);
            if (g_fontBody)
                mergeCJK(bCJKBody, cjkBodyPath, 15.f, cjkFull);
        }
        if (findFont(bodyNames, 3, path))
        {
            g_fontSmall = io.Fonts->AddFontFromFileTTF(path, 12.5f);
            if (g_fontSmall)
                mergeCJK(bCJKBody, cjkBodyPath, 13.f, cjkLabel);
        }
    }

    // 城市名 : 单独一份大字号图集。地图上的名字随缩放一起放大，若沿用 13px 的
    // UI 字体，放大只是把点阵拉大，字会糊。这里按 36px 栅格化，字形只取译名里
    // 真正出现的字（几百个），再用 AddText(font, size) 缩到当前字号 : 缩小是降
    // 采样，放大到 2 倍仍等于原尺寸，都锐利。楷体与题头的笔一致，读起来更雅
    CityNamesZhLoadOverrides("./city_names_zh.txt");
    {
        // 城市名的字要压得住金色底 : 先找粗体（雅黑粗、等线粗、黑体），再退到常规
        // 字重；楷体只是最后的兜底，笔画细，缩小后容易糊成一片
        static const char* cityNames[] = { "msyhbd.ttc", "Dengb.ttf", "simhei.ttf", "msyh.ttc", "simkai.ttf" };
        char cityPath[MAX_PATH];
        if (findFont(cityNames, 5, cityPath))
        {
            static ImVector<ImWchar> cityRanges;
            ImFontGlyphRangesBuilder builder;
            builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
            builder.AddText(CityNamesZhGlyphs());
            builder.BuildRanges(&cityRanges);

            ImFontConfig cfg;
            cfg.OversampleH = 2;
            cfg.OversampleV = 2;
            cfg.PixelSnapH = false;
            g_fontCity = io.Fonts->AddFontFromFileTTF(cityPath, kCityNameRaster, &cfg, cityRanges.Data);
        }
    }
    io.Fonts->Build();

    //io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;     // Enable keyboard controls
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;      // Enable Gamepad Controls
    //io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;         // Enable Docking
    //io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;       // Enable Multi-Viewport / Platform Windows

    // theme : one warm plate and gilt accent palette for the whole application
    ImGui::StyleColorsDark();
    gameUI::ApplyTheme();

    const char* glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

    // Setup Platform/Renderer backends
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl_version);

    initIniHandler();

    bool keep_window_open = true;
    while (!glfwWindowShouldClose(window))
    {
        glfwPollEvents();
        if (glfwGetWindowAttrib(window, GLFW_ICONIFIED) != 0)
        {
            //ImGui_ImplGlfw_Sleep(10);
            Sleep(10);
            continue;
        }

        // Start the Dear ImGui frame
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();

        ImGui::NewFrame();

        this->DrawGUI();

        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        this->WinSize = ImVec2(display_w, display_h);
        // the window can be smaller than its framebuffer on a scaled display ;
        // the overview fits what the player sees, not what is rendered
        int win_w = 0, win_h = 0;
        glfwGetWindowSize(window, &win_w, &win_h);
        if (win_w > 0 && win_h > 0)
            this->screenSize = ImVec2((float)win_w, (float)win_h);
        // on a scaled display the framebuffer can be larger than the window, and
        // anything laid out past the client area is simply not shown : the plate
        // sizes have to follow the window, not the render target
        {
            ImGuiViewport* vp = ImGui::GetMainViewport();
            HWND hwnd = vp ? (HWND)vp->PlatformHandleRaw : NULL;
            RECT rc;
            if (hwnd && GetClientRect(hwnd, &rc))
            {
                const float cw = (float)(rc.right - rc.left);
                const float ch = (float)(rc.bottom - rc.top);
                if (cw > 0.f && ch > 0.f)
                    this->screenSize = ImVec2(min(this->screenSize.x, cw), min(this->screenSize.y, ch));
            }
        }
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();
}
