#include "Asset.h"
#include "Imgui/imgui.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include <ctype.h>
#include <crc.h>
#include <string>
#include <utility>

GLuint init_texture(const char* imagepath, float* newWidth, float* newHeight)
{

	int width = 0, height = 0, nrChannels = 0;
	// decode straight to RGBA : the upload below asks the driver for GL_RGBA
	// pixels, so letting stb return the file's own channel count (often RGB)
	// makes the driver read past the end of the buffer
	unsigned char* data = stbi_load(imagepath, &width, &height, &nrChannels, 4);
	*newWidth = (float)width;
	*newHeight = (float)height;

	// Create one OpenGL texture
	GLuint textureID;
	glGenTextures(1, &textureID);

	// "Bind" the newly created texture : all future texture functions will modify this texture
	glBindTexture(GL_TEXTURE_2D, textureID);

	// Nice trilinear filtering.
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	//glGenerateMipmap(GL_TEXTURE_2D);

	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
	// Read the file, call glTexImage2D with the right parameters
	//glfwLoadTexture2D(imagepath, 0);

	GLenum  err = glGetError();

	stbi_image_free(data);
	// Return the ID of the texture we just created
	return textureID;
}

bool Asset::LoadAsset(const char* filePath)
{
	if (loaded)
		return false;
	if (!bImage)
		return true;
	int channels;

	TextureID = init_texture(filePath, &x, &y);

	// measure the opaque bounds : the map draws building art by these, so the
	// transparent padding of the frame neither floats the model above the ground
	// nor shrinks it inside its tile. Decoded once here, never again
	int w = 0, h = 0, n = 0;
	unsigned char* pixels = stbi_load(filePath, &w, &h, &n, 4);
	if (pixels && w > 0 && h > 0)
	{
		int minX = w, minY = h, maxX = -1, maxY = -1;
		for (int py = 0; py < h; py++)
		{
			const unsigned char* row = pixels + (size_t)py * (size_t)w * 4;
			for (int px = 0; px < w; px++)
			{
				if (row[px * 4 + 3] <= 8)
					continue;
				if (px < minX) minX = px;
				if (px > maxX) maxX = px;
				if (py < minY) minY = py;
				if (py > maxY) maxY = py;
			}
		}
		if (maxX >= minX && maxY >= minY)
		{
			artLeft = (float)minX;
			artTop = (float)minY;
			artRight = (float)(maxX + 1);
			artBottom = (float)(maxY + 1);
			bArtBox = true;
		}
		stbi_image_free(pixels);
	}

	loaded = true;
	return loaded;
}

void Assets::prettifyName(char* name)
{
	char* c = name;
	bool upper = true;
	while (*c) {
		if (*c == '_')
		{
			*c = ' ';
			upper = true;
		}
		else
		{
			if (!upper)
			{
				*c = (char)tolower(*c);
			}
			upper = false;
		}
		c++;
	}
}

void Assets::setIcon(GLFWwindow* window)
{
	// Set icon
	GLFWimage image;
	image.pixels = stbi_load("image/icon/icon1.png", &image.width, &image.height, 0, 4);

	if (image.pixels)
	{
		glfwSetWindowIcon(window, 1, &image);
		stbi_image_free(image.pixels);
	}
}

void Asset::prettifyName()
{
	Assets::prettifyName(name);
}

void Asset::Draw(float zoom, const ImVec4& tint_col /*= ImVec4(1, 1, 1, 1)*/) const
{
	ImGui::Image((ImTextureID)TextureID, ImVec2(x * zoom, y * zoom), ImVec2(0, 0), ImVec2(1, 1), tint_col);
}

bool exists(const char* name) {
	if (FILE* file = fopen(name, "r")) {
		fclose(file);
		return true;
	}
	else {
		return false;
	}
}

unsigned int Assets::GetCrc(const char* _folder, const char* _name)
{
	char fullName[512];
	char* out = fullName;

	const char* s1 = _folder;
	while (*s1) {
		*out = toupper((unsigned char)*s1);
		s1++;
		out++;
	}

	*out = '_';
	out++;
	const char* s2 = _name;
	while (*s2) {
		*out = toupper((unsigned char)*s2);
		s2++;
		out++;
	}
	*out = 0;

	return ~Crc32(fullName);
}

void Assets::InitAsset(const char* _folder, const char* _name)
{
	unsigned int crc = Assets::GetCrc(_folder, _name);
	assets[crc] = Asset();
	strcpy(assets[crc].name, _name);
	assets[crc].prettifyName();
	strcpy(assets[crc].imageName, _name);
	strcpy(assets[crc].folderName, _folder);


    char selected_path[] = "./image";
	char path[512];

	sprintf(path, "%s\\%s\\%s.png", selected_path, assets[crc].folderName, assets[crc].imageName);
	if (exists(path))
	{
		imageAssets.push_back(crc);
		assets[crc].bImage = true;
	}
	else
		assets[crc].bImage = false;

}

void Assets::InitIcons()
{
	Assets::InitAsset("icon", "star");
	Assets::starIcon = ~Crc32("ICON_STAR");
	Assets::InitAsset("icon", "eureka");
	Assets::eurekaIcon = ~Crc32("ICON_EUREKA");
	Assets::InitAsset("icon", "inspiration");
	Assets::inspirationIcon = ~Crc32("ICON_INSPIRATION");
	Assets::InitAsset("icon", "population");
	Assets::populationIcon = ~Crc32("ICON_POPULATION");
	Assets::InitAsset("icon", "settle");
	Assets::citycountIcon = ~Crc32("ICON_SETTLE");
	Assets::InitAsset("icon", "strength");
	Assets::strengthIcon = ~Crc32("ICON_STRENGTH");
	Assets::InitAsset("icon", "Dark_Age");
	Assets::darkAgeIcon = ~Crc32("ICON_DARK_AGE");
	Assets::InitAsset("icon", "Normal_Age");
	Assets::normalAgeIcon = ~Crc32("ICON_NORMAL_AGE");
	Assets::InitAsset("icon", "Golden_Age");
	Assets::goldenAgeIcon = ~Crc32("ICON_GOLDEN_AGE");
	Assets::InitAsset("icon", "Heroic_Age");
	Assets::heroicAgeIcon = ~Crc32("ICON_HEROIC_AGE");
	Assets::InitAsset("icon", "diplomatic_favor");
	Assets::diplomaticFavorIcon = ~Crc32("ICON_DIPLOMATIC_FAVOR");
	Assets::InitAsset("icon", "tourism");
	Assets::tourismIcon = ~Crc32("ICON_TOURISM");
	Assets::InitAsset("icon", "tradeRoute");
	Assets::tradeRouteIcon = ~Crc32("ICON_TRADEROUTE");
	Assets::InitAsset("icon", "tileWorked");
	Assets::tileWorkedIcon = ~Crc32("ICON_TILEWORKED");
	Assets::InitAsset("icon", "death");
	Assets::deathIcon = ~Crc32("ICON_DEATH");
	Assets::InitAsset("icon", "upgrade");
	Assets::upgradeIcon = ~Crc32("ICON_UPGRADE");
	Assets::InitAsset("icon", "buildericon");
	Assets::builderIcon = ~Crc32("ICON_BUILDERICON");
	// cinema mode pointer : a roman pixel arrow that stands in for the os cursor
	Assets::InitAsset("icon", "cursor");
	Assets::cursorIcon = ~Crc32("ICON_CURSOR");
	// run cycle atlas drawn on horses resource tiles, not a civ6 asset : only
	// exists when image/resource/HorseGirl.png has been added
	Assets::InitAsset("resource", "horseGirl");
	Assets::horseGirlSprite = ~Crc32("RESOURCE_HORSEGIRL");
}

// a feature sprite can be specialised for the terrain it sits on, so that a
// forest on hills uses its own art instead of the flat one. The variant simply
// appends the terrain name to the feature name :
//   FEATURE/FOREST + TERRAIN/GRASS_HILLS -> image/FEATURE/FOREST_GRASS_HILLS.png
// Assets without a matching png are registered as "no image" and cost nothing.
void Assets::InitTerrainVariants()
{
	std::vector<std::pair<std::string, std::string> > features;
	std::vector<std::string> terrains;

	std::map<unsigned int, Asset>::iterator it;
	for (it = assets.begin(); it != assets.end(); it++)
	{
		if (!strcmp(it->second.folderName, "FEATURE"))
			features.push_back(std::make_pair(std::string(it->second.folderName), std::string(it->second.imageName)));
		else if (!strcmp(it->second.folderName, "TERRAIN"))
			terrains.push_back(std::string(it->second.imageName));
	}

	char variant[512];
	for (size_t f = 0; f < features.size(); f++)
	{
		for (size_t t = 0; t < terrains.size(); t++)
		{
			sprintf(variant, "%s_%s", features[f].second.c_str(), terrains[t].c_str());
			InitAsset(features[f].first.c_str(), variant);
		}
	}
}

struct YieldModifierData {
	YieldModifierData(LAYERTYPE layerType, const char* typeName, std::vector<StaticModifier>& staticYieldModifiers) :layerType(layerType), typeName(typeName), staticYieldModifiers(staticYieldModifiers){}
	LAYERTYPE layerType;
	const char* typeName;
	std::vector<StaticModifier>& staticYieldModifiers;
};

int storeYieldModifier(void* data, int argc, char** argv, char** colNames)
{
	YieldModifierData& yieldModifier = *((YieldModifierData*)data);
	yieldModifier.staticYieldModifiers.emplace_back();
	StaticModifier& modifier = yieldModifier.staticYieldModifiers.back();
	modifier.layerType = yieldModifier.layerType;
	for (int i = 0; i < argc; i++) {
		if (argv[i] == NULL)
			continue;

		if (!strcmp(colNames[i], yieldModifier.typeName))
			modifier.type = ~Crc32(argv[i]);
		if (!strcmp(colNames[i], "YieldType"))
			modifier.yield = ~Crc32(argv[i]);
		if (!strcmp(colNames[i], "YieldChange"))
		{
			modifier.count = atoi(argv[i]);
		}
		//bonus
		if (!strcmp(colNames[i], "BonusYieldChange"))
		{
			modifier.count = atoi(argv[i]);
		}
		if (!strcmp(colNames[i], "PrereqTech") && argv[i])
		{
			modifier.reqTech = ~Crc32(argv[i]);
		}
		if (!strcmp(colNames[i], "PrereqCivic") && argv[i])
		{
			modifier.reqCivic = ~Crc32(argv[i]);
		}
	}
	return 0;
}

int storeNaturalWonders(void* data, int argc, char** argv, char** colNames)
{
	Assets& assets = *((Assets*)data);

	unsigned int type = 0;
	bool naturalWonder = false;
	for (int i = 0; i < argc; i++) {
		if (argv[i] == NULL)
			continue;
		if (!strcmp(colNames[i], "NaturalWonder")) {
			if (!strcmp(argv[i], "1")) {
				naturalWonder = true;
			}
			else {
				return 0;
			}
		}
		if (!strcmp(colNames[i], "FeatureType")) {
			type = ~Crc32(argv[i]);
		}
	}
	if(type)
		assets.naturalWonders.push_back(type);
	return 0;

}

int storeGovernors(void* data, int argc, char** argv, char** colNames)
{
	Assets& assets = *((Assets*)data);

	unsigned int governorType = 0;
	unsigned int turnToGo = 0;
	for (int i = 0; i < argc; i++) {
		if (argv[i] == NULL)
			continue;

		if (!strcmp(colNames[i], "GovernorType"))
			governorType = ~Crc32(argv[i]);
		if (!strcmp(colNames[i], "TransitionStrength"))
			turnToGo = (225 - atoi(argv[i])) / 25; // 150 = 3 turns, 100 = 5 turns
	}
	if (governorType && turnToGo)
	{
		assets.governorTurnToGo[governorType] = turnToGo;
	}
	return 0;
}

// class of every unit : military / ranged, plus the civilian, support and trade
// families that get their own flag silhouette on the map. The engagement arrows
// between adjacent stacks only care about the military bits
int storeUnitClass(void* data, int argc, char** argv, char** colNames)
{
	Assets& assets = *((Assets*)data);
	unsigned int type = 0;
	bool military = false;
	bool civilian = false;
	bool support = false;
	int range = 0;
	int rangedCombat = 0;
	for (int i = 0; i < argc; i++)
	{
		if (!argv[i])
			continue;
		if (!strcmp(colNames[i], "UnitType"))
			type = ~Crc32(argv[i]);
		else if (!strcmp(colNames[i], "FormationClass"))
		{
			// FORMATION_CLASS_LAND_COMBAT / _NAVAL / _AIR, _SUPPORT (ram, medic,
			// military engineer ...) and _CIVILIAN (settler, builder, trader,
			// great people, spy ...)
			const char* fc = argv[i];
			if (strstr(fc, "COMBAT") || strstr(fc, "NAVAL") || strstr(fc, "AIR"))
				military = true;
			else if (strstr(fc, "_SUPPORT"))
				support = true;
			else if (strstr(fc, "_CIVILIAN"))
				civilian = true;
		}
		else if (!strcmp(colNames[i], "Range"))
			range = atoi(argv[i]);
		else if (!strcmp(colNames[i], "RangedCombat"))
			rangedCombat = atoi(argv[i]);
	}
	if (!type)
		return 0;
	unsigned char flags = 0;
	if (military)
	{
		flags |= Assets::UNIT_MILITARY;
		// machine guns have range 1 but a ranged strength, catapults the
		// opposite : either one makes the unit a ranged attacker
		if (rangedCombat > 0 || range > 1)
			flags |= Assets::UNIT_RANGED;
	}
	else if (support)
		flags |= Assets::UNIT_SUPPORT;
	else if (civilian)
	{
		// the trader is a civilian formation in the database but the game gives
		// it its own flag, so it is split out of the civilian family here
		if (type == ~Crc32("UNIT_TRADER"))
			flags |= Assets::UNIT_TRADE;
		else
			flags |= Assets::UNIT_CIVILIAN;
	}
	// the military engineer belongs to the support formation, but several
	// database builds file it under another class : the map always draws it with
	// the support diamond, the way the game does
	if (type == ~Crc32("UNIT_MILITARY_ENGINEER"))
		flags = Assets::UNIT_SUPPORT;
	assets.unitFlags[type] = flags;
	return 0;
}

void Assets::InitTileYieldModifier()
{
	staticYieldModifiers.reserve(256);

	YieldModifierData yieldModifier1 = YieldModifierData(TERRAIN, "TerrainType", staticYieldModifiers);
	database.GetTable("TERRAIN_YIELDCHANGES", storeYieldModifier, &yieldModifier1);
	YieldModifierData yieldModifier2 = YieldModifierData(FEATURE, "FeatureType", staticYieldModifiers);
	database.GetTable("FEATURE_YIELDCHANGES", storeYieldModifier, &yieldModifier2);
	YieldModifierData yieldModifier3 = YieldModifierData(RESOURCE, "ResourceType", staticYieldModifiers);
	database.GetTable("Resource_YieldChanges", storeYieldModifier, &yieldModifier3);
	YieldModifierData yieldModifier4 = YieldModifierData(IMPROVEMENT, "ImprovementType", staticYieldModifiers);
	database.GetTable("IMPROVEMENT_YIELDCHANGES", storeYieldModifier, &yieldModifier4);
	YieldModifierData yieldModifier5 = YieldModifierData(BONUS_IMPROVEMENT, "ImprovementType", staticYieldModifiers);
	database.GetTable("IMPROVEMENT_BONUSYIELDCHANGES", storeYieldModifier, &yieldModifier5);
}

int storeAssets(void* data, int argc, char** argv, char** colNames)
{
	Assets& assets = *((Assets*)data);
	for (int i = 0; i < argc; i++) {
		if (!strcmp(colNames[i], "Type")) {

			const char* ptr = argv[i];
			int size = 0;
			while (*ptr != '_') {
				size++;
				ptr++;
			}
			char folder[256] = "";
			char name[256] = "";
			strncpy(folder, argv[i], size);
			strncpy(name, ++ptr, strlen(argv[i]) - size);

			assets.InitAsset(folder, name);
			if (!strcmp(folder, "DISTRICT"))
			{
				sprintf(folder, "%s//GREY", folder);
				assets.InitAsset(folder, name);
			}
			return 0;
		}
	}
	return 0;
}

int storeUnitsUpgrade(void* data, int argc, char** argv, char** colNames)
{
	Assets& assets = *((Assets*)data);
	unsigned int unit = 0;
	unsigned int upgrade = 0;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(colNames[i], "Unit")) {
			unit = ~Crc32(argv[i]);
		}
		if (!strcmp(colNames[i], "UpgradeUnit"))
		{
			upgrade = ~Crc32(argv[i]);
		}
	}
	assets.unitUpgrade[unit] = upgrade;
	return 0;
}

int storeUnitsReplaces(void* data, int argc, char** argv, char** colNames)
{
	Assets& assets = *((Assets*)data);
	unsigned int replace = 0;
	unsigned int unit = 0;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(colNames[i], "CivUniqueUnitType")) {
			replace = ~Crc32(argv[i]);
		}
		if (!strcmp(colNames[i], "ReplacesUnitType"))
		{
			unit = ~Crc32(argv[i]);
		}
	}
	assets.unitReplace[unit].push_back(replace);
	return 0;
}

void Assets::InitAll(const wchar_t* RootFolder, const wchar_t* WorkshopFolder)
{
	database.LoadDatabase();

	database.GetTable("Types", storeAssets, this);
	database.GetTable("UnitUpgrades", storeAssets, this);
	database.GetTable("UnitReplaces", storeAssets, this);
	database.GetTable("Units", storeUnitClass, this);

	InitTileYieldModifier();
	database.GetTable("Governors", storeGovernors, this);
	database.GetTable("Features", storeNaturalWonders, this);


	//LogA("End Loading database \n");
	Assets::InitIcons();
	InitTerrainVariants();
}