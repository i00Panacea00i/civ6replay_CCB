#pragma once
//#include "stb_image.h"
#include "imgui.h"
#include <map>
#include <vector>
#include "CivVIDatabase.h"
#include <GLFW/glfw3.h>

enum LAYERTYPE
{
	TERRAIN,
	FEATURE,
	RESOURCE,
	IMPROVEMENT,
	BONUS_IMPROVEMENT,
};

struct StaticModifier
{
	StaticModifier():reqTech(0),reqCivic(0), yield(0), count(0){}
	LAYERTYPE layerType;
	unsigned int type;
	unsigned int yield;
	unsigned int count;

	//Bonus improvment
	unsigned int reqTech;
	unsigned int reqCivic;
};

struct Asset
{
	float x;
	float y;
	unsigned int Index;
	GLuint TextureID;
	bool loaded;
	bool bImage;

	// opaque bounds inside the texture, in pixels, measured once when the image
	// loads. Building art keeps transparent padding around the model, so the map
	// uses these to draw the art itself instead of the padded frame
	bool bArtBox;
	float artLeft, artTop, artRight, artBottom;

	char name[256];
	char imageName[256];
	char folderName[256];

	Asset()
	{
		loaded = false;
		bArtBox = false;
		artLeft = artTop = artRight = artBottom = 0.f;
	}
	bool LoadAsset(const char* filePath);

	void Draw(float zoom, const ImVec4& tint_col = ImVec4(1, 1, 1, 1)) const;
	void prettifyName();
};

struct Assets
{
	CivVIDatabase database;

	std::vector<unsigned int> imageAssets;
	std::map<unsigned int, Asset> assets;

	// From DB
	std::map<unsigned int, unsigned int > unitUpgrade;
	std::map<unsigned int, std::vector<unsigned int> > unitReplace;
	// unit class bits from the DB Units table (FormationClass / Range / RangedCombat).
	// The map draws a different flag silhouette for each of the four classes the
	// game uses : military, civilian, support and trade
	enum
	{
		UNIT_MILITARY = 1,
		UNIT_RANGED = 2,
		UNIT_CIVILIAN = 4,
		UNIT_SUPPORT = 8,
		UNIT_TRADE = 16
	};
	std::map<unsigned int, unsigned char> unitFlags;
	std::vector<StaticModifier> staticYieldModifiers;
	std::vector<unsigned int> naturalWonders;
	std::map<unsigned int, unsigned int > governorTurnToGo;
	void InitTileYieldModifier();


	static void setIcon(GLFWwindow* window);
	static void prettifyName(char* name);
	static unsigned int GetCrc(const char* _folder, const char* _name);

	void InitAsset(const char* _prename, const char* _name);

	void InitAll(const wchar_t* RootFolder, const wchar_t* WorkshopFolder);
	void InitIcons();
	// optional per terrain sprite of every feature, e.g. FOREST_GRASS_HILLS
	void InitTerrainVariants();
	const Asset& operator[](unsigned int id) const { return assets.at(id); }

	unsigned int starIcon;
	unsigned int eurekaIcon;
	unsigned int inspirationIcon;
	unsigned int populationIcon;
	unsigned int strengthIcon;
	unsigned int citycountIcon;
	unsigned int darkAgeIcon;
	unsigned int normalAgeIcon;
	unsigned int goldenAgeIcon;
	unsigned int heroicAgeIcon;
	unsigned int diplomaticFavorIcon;
	unsigned int tourismIcon;
	unsigned int tradeRouteIcon;
	unsigned int tileWorkedIcon;
	unsigned int deathIcon;
	unsigned int upgradeIcon;
	unsigned int builderIcon;
	unsigned int cursorIcon;        // roman arrow drawn in place of the os pointer in cinema mode
	unsigned int horseGirlSprite;   // run cycle atlas drawn on horses resource tiles
};