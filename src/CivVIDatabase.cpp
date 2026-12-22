#include <CivVIDatabase.h>
#include <sstream>
#include <filesystem>

CivVIDatabase::CivVIDatabase() : database(":memory:")
{
}


void CivVIDatabase::LoadDatabase()
{
	std::filesystem::path appdata = std::getenv("LOCALAPPDATA");
	std::filesystem::path filePath = appdata / "Firaxis Games" / "Sid Meier's Civilization VI" / "Cache" / "DebugGameplay.sqlite";
	if (std::filesystem::exists(filePath))
	{
		database.openFile(filePath);
		// the game regenerates this cache and a fresh one can miss tables the
		// replay needs (e.g. Governors) -> fall back to the bundled backup
		static const char* required[] = { "Types", "UnitUpgrades", "UnitReplaces", "Governors", "Features",
			"TERRAIN_YIELDCHANGES", "FEATURE_YIELDCHANGES", "Resource_YieldChanges",
			"IMPROVEMENT_YIELDCHANGES", "IMPROVEMENT_BONUSYIELDCHANGES" };
		bool complete = true;
		for (const char* table : required)
			if (!database.tableExists(table)) { complete = false; break; }
		if (complete)
			return;
	}
	database.openFile(std::filesystem::path("./image") / "database" / "backup.sqlite");
}

void CivVIDatabase::GetTable(const std::string tableName, Database::RowCallback callback, void* data)
{
	try
	{
		database.query("SELECT * FROM " + tableName, callback, data);
	}
	catch (const std::exception&)
	{
		// table missing in this database version - nothing to load from it
	}
}