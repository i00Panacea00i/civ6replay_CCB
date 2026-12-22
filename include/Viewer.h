#pragma once
#include "SaveLoader.h"
#include "DistrictSimulator.h"
#include "Tile.h"
#include "Asset.h"
#include <iostream>
#include <fstream>
#include <chrono>
#include <vector>
#include <map>
#include <Windows.h>
#include "imgui.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"
#include <GLFW/glfw3.h>
#include "imgui_internal.h"
#include "ImGuiFileBrowser.h"


extern SaveLoader loader;

enum FILTER
{
	FILTER_NONE = 0,
	FILTER_APPEAL,
	FILTER_CONTINENT,
	FILTER_RELIGION
};
enum VISIBILITY
{
	V_NONE = 0,
	V_PARTIAL,
	V_TOTAL
};

struct Viewer
{
	Viewer(HINSTANCE hInstance, unsigned int Width, unsigned int Height);
	~Viewer()
	{
	}
	void Start(HINSTANCE hInstance, unsigned int Width, unsigned int Height);

	static imgui_addons::ImGuiFileBrowser file_dialog;
	static imgui_addons::ImGuiFileBrowser file_dialog_civ;
	int iCurrentState;

	bool bAutomatic;
	float timeBeforeNext;

	ImVec2 mousePos;
	ImVec2 scroll;
	ImVec2 centerTo;
	ImVec2 sizeMap;
	float zoom;
	int iTempSelectedTile;
	int iSelectedTile;
	// city yield card : the tile of the city whose plate is open, -1 when the
	// card is closed. Clicking the name on a city banner opens it
	int iCityCardTile;
	std::chrono::time_point<std::chrono::high_resolution_clock> t_start;

	void DrawGUI();

	void initIniHandler();
	void showMainMenu();
	void DrawPackets();
	void DrawNavigation();
	void DrawInfo();
	void DrawMap();
	// the plate of yields of one city, laid over the map beside its banner
	void DrawCityYieldCard(const ImVec2* tilePos);
	bool DrawImage(unsigned int type, float posX, float posY, float zoom, ImVec4 defaultColor, ImVec4 tintColor = ImVec4(1, 1, 1, 1), bool bGrey = false);
	void DrawMinimap();
	void DrawResume();

	//Stats
	void DrawEconomicStats();
	void DrawMilitaryStats();
	void DrawHuts();
	void DrawHardTech();
	void DrawHardTech_(std::vector<HardTech>& techs);
	void DrawDistrict();
	void DrawGoldUsage();
	void DrawGameProgression();
	void DrawDatabaseInfo();
	void DrawMapStats();



	//Panels
	void DrawTechPanel();
	void DrawCivicPanel();
	void DrawCityStatePanel();
	void DrawPolicies();
	void DrawReligions();
	void DrawGreatPeople();


	bool LoadAssets();
	bool loaded;

	VISIBILITY IsVisible(int iTile);
	// dual team vision helpers : a tile counts as seen when either selected
	// team currently looks at it, as explored when either of them ever did
	bool TeamSees(int iTeam, int iTile) const;
	bool TeamExplored(int iTeam, int iTile) const;
	void DrawDualVisionFog(const ImVec2* tilePos);
	// goody hut cells : every tribal village still standing on the map gets a
	// coloured hex, fog or not
	void DrawHutTiles(const ImVec2* tilePos);
	// world map mode : the whole board fitted inside one screen, with a data
	// plate beside the capital of every civilization
	void DrawWorldMapCards(const ImVec2* tilePos);

	// cinema mode : the map alone on the whole screen, arrow keys to cut between
	// turns, wheel to zoom, F to cycle the look filter and escape to leave
	void EnterCinemaMode();
	void LeaveCinemaMode();
	void HandleCinemaInput();
	void DrawCinemaOverlay();
	// all player yield board across the top of the show : science, culture, food,
	// production, gold per turn and faith, the leader of every column lit up
	void DrawCinemaYieldBoard();
	// hides the os pointer and paints the roman arrow at the mouse position
	void DrawCinemaCursor();
	void getPos(const Tile& t, float zoom, OUT float& posX, OUT float& posY);
	void DrawRiver(const Tile& t, float posX, float posY);
	void DrawHexagon(const ImColor& color, float zoom, const ImVec2& scroll, const ImVec2& pos);
	void DrawBorders(const Tile& t, float posX, float posY);
	void DrawTerrainSeams(const ImVec2* tilePos, const std::vector<ImVec4>& tint);
	void DrawTerritoryFill(const Tile& t, float posX, float posY);
	void DrawUnitArrows(const ImVec2* tilePos);
	void DrawTileDecorations(const Tile& t, float posX, float posY, ImVec4 tintColor);
	void DrawTileResource(const Tile& t, float posX, float posY, ImVec4 tintColor);
	void DrawTileYields(const Tile& t, float posX, float posY);
	void DrawTileLighting(const Tile& t, float elevation, float posX, float posY);
	void DrawWaterSurface(const Tile& t, float posX, float posY, float time);
	void DrawTileAnimations(const Tile& t, float posX, float posY);
	void DrawHorseGirls(const Tile& t, float posX, float posY);
	void DrawTileWalls(const Tile& t, float elevation, float posX, float posY, float shade = 1.f, bool bFog = false);
	bool DrawImageTilted(unsigned int type, float posX, float posY, float zoom, ImVec4 defaultColor, ImVec4 tintColor, bool bGrey = false);
	void DrawDistrictPrism(unsigned int type, const City* pCity, float posX, float posY, float zoom, ImVec4 tintColor, bool bGrey,
		float sizeMul = 1.f, const ImVec4& territoryTint = ImVec4(1.f, 1.f, 1.f, 1.f));
	void DrawGroundShadow(ImVec2 c, float rx, float ry, float alpha);
	void DrawTooltipImage(unsigned int type, float zoom = 1.0f);

	bool bDrawMinimap;
	bool bDrawResume;

	bool bDrawTech;
	bool bDrawCivic;
	bool bDrawCityState;
	bool bDrawReligions;
	bool bDrawPolicies;
	bool bDrawGreatPeople;

	bool bDrawHuts;
	// map overlay : paint a coloured cell over every tribal village of the map,
	// including the ones nobody has explored yet
	bool bDrawHutTiles;
	ImVec4 hutTileColor;
	bool bDrawHardTech;
	bool bDrawDistrict;
	bool bDrawMapStats;
	bool bDrawGoldUsage;
	bool bDrawGameProgression;
	bool bShowYieldOnTile;

	// 2.5D relief rendering (fake 3D, civ6 look)
	bool bReliefMode;
	float reliefStrength;
	bool bAtmosphere;
	float viewTilt;   // 0 = top down, 1 = strong civ6 style camera tilt
	float m_yScale;   // per frame : vertical compression of the ground
	float m_hScale;   // per frame : relief height boost of the tilt
	bool bUnitAnim;   // subtle idle bob on units
	bool bTileAnim;   // ambient tile animations : eagles, cattle, surf
	float cropAnimScale; // size factor of the resource plant / crop animations
	bool bEnvLight;   // environment lighting : sun/shadow on relief, water glint
	float mapBrightness; // 1 = default, <1 darker, >1 brighter
	bool bTerritoryFill;      // wash every owned tile with its owner's colour
	float territoryFillDepth; // 0 = invisible, 1 = strongest wash
	// terrain seams : neighbouring tiles of the same kind (flat land, hills,
	// mountains) are stitched into one mass. The atlas rim between them is
	// covered, and a faint ink line keeps the cells readable.
	float seamBlend;          // 0 = leave the atlas rim, 1 = erase it
	float seamLineAlpha;      // opacity of the faint line along a joined seam
	float seamLineWidth;      // its thickness in pixels, scaled by zoom
	bool bSeamFlat;           // stitch flat land (grassland, plains, desert ...)
	bool bSeamHills;          // stitch hills
	bool bSeamMountains;      // stitch mountains
	bool bSeamCoast;          // stitch shallow water
	bool bSeamOcean;          // stitch deep water
	float borderOpacity;      // opacity of the civ border stroke
	float borderWidth;        // outer border stroke width in pixels at zoom 1
	float yieldIconScale;     // size factor of the yield icons drawn on tiles
	float yieldOpacity;       // opacity of those icons
	float districtBlockScale; // size factor of the building drawn on a district
	float unitFlagPickBase;   // bow of the civilian flag edges, 1 = game look, 0 = straight
	float unitFlagCupBase;    // bottom edge of the land trade flag, 1 = full width
	float unitFlagScale;      // overall size of the civilian and trade plates
	float unitFlagMilitaryScale; // overall size of the military shield
	float unitFlagSupportScale;  // overall size of the support diamond
	float unitHealthArcGap;      // pixels between the plate rim and the health arc at zoom 1
	float unitHealthArcLen;      // share of the left flank the health arc covers, 0.15 - 1
	float unitStarScale;         // overall size of the army / corps star badge
	float unitFlagTradeScale;    // overall size of the trade plates, land and sea
	float roadWidthScale;        // thickness factor of every road and railway
	float roadTone;              // brightness factor of the roads, 1 = as painted
	bool bUnownedUnitFilter;     // grey wash over tiles holding units outside any border
	float unownedUnitFilterDepth;
	bool bUnownedTileFilter;     // grey wash over every tile outside any border
	float unownedTileFilterDepth;
	bool bUnitArrows;         // ww2 style support / attack symbols between units
	float arrowThickness;     // width factor of those symbols, 0.3 = hairline

	// the plate of one unit, at the scale, on the water or on the land the
	// caller says
	void DrawUnitFlag(const Unit& u, float hexX, float hexY, int groupCount,
		int groupIndex, float scale, bool bWater, int phaseSeed);


	int  filter;
	std::map<unsigned int, ImVec4> continentsColor;
	std::map<unsigned int, ImVec4> religionsColor;

	int minimapSize;
	bool fogOfWarMinimap;

	bool bDrawEconomicStats;
	bool bDrawMilitaryStats;

	ImVec2 WinSize;
	// size of the window as the player sees it : the framebuffer can be larger
	// under a display scale, and anything laid out past it is simply cut off
	ImVec2 screenSize;

	int iVisibilityFromPlayer;
	bool bLimitResumeToVisibility;

	// world map mode : the camera is pulled back until the whole world fits the
	// plate, then locked so every turn of a replay shows the same overview, and
	// every civilization gets a data plate beside its capital
	bool bWorldMap;
	// the same capital plates, but on the normal camera : a toggle of its own so
	// the labels can be shown while the map is panned and zoomed by hand
	bool bCapitalPlates;
	// screen rectangles (x0, y0, x1, y1) of the utility plates, kept for the
	// world map layout so no civilization plate hides under them
	ImVec4 navPanelRect;
	ImVec4 minimapPanelRect;
	// user drag offset of each civilization plate, keyed by player : a plate the
	// player moved by hand keeps that spot instead of being auto placed
	std::map<int, ImVec2> worldCardOffset;

	// cinema mode : full screen map, no panel, keyboard driven playback
	bool bCinemaMode;
	// toggleable board of every player's yields, pinned to the top of the show
	bool bCinemaYieldBoard;
	int iCinemaFilter;
	float cinemaZoom;            // zoom multiplier over the world map fit
	float cinemaCursorScale;     // size factor of the roman pointer in the show
	float cinemaHintTimer;       // seconds the control hint stays on screen
	float cinemaGrace;           // start up delay before escape is listened to
	float cinemaFlash;           // white flash that covers a change of look
	GLFWwindow* pWindow;
	int savedWinX, savedWinY, savedWinW, savedWinH;

	// dual team vision : the map answers to the line of sight of two teams at
	// once, each team area carrying its own colour filter and the area both of
	// them cover a third one. The alpha of each colour is its opacity, so the
	// whole filter set is tuned from the colour pickers of the Option menu
	bool bDualVision;
	bool bDualVisionFilter;   // off : shared line of sight only, no colour wash
	int iDualTeamA;
	int iDualTeamB;
	ImVec4 dualVisionColorA;
	ImVec4 dualVisionColorB;
	ImVec4 dualVisionColorOverlap;

	DistrictSimulator dSimulator;

	HANDLE hsicon;

	bool searchFocus;

	ImGuiTextFilter Search;

	// startup preset : the knobs of the Navigation panel plus the yield
	// overlay, written to a small file next to the executable by one click
	void SavePreset();
	bool LoadPreset();
	bool bPresetActive;      // viewer_preset.ini was found and applied
	char presetNotice[96];   // feedback line under the save button
	float presetNoticeTimer; // seconds the notice stays on screen
};