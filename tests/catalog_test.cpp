// Unit test for the station text (StationsByItem and the name parsing in
// gotoitem_recipes.h) and the catalog's name check, outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I"GoToItem\Go To Item" tests\catalog_test.cpp /Fe:catalog_test.exe && catalog_test.exe

#include "gotoitem_catalog.h"
#include "gotoitem_recipes.h"

#include <cstdio>

using namespace GoToItemRecipes;

static int g_fail = 0;
#define CHECK(cond)                                                                                                                        \
	do                                                                                                                                     \
	{                                                                                                                                      \
		if (!(cond))                                                                                                                       \
		{                                                                                                                                  \
			++g_fail;                                                                                                                      \
			std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                            \
		}                                                                                                                                  \
	} while (0)

static std::string Text(const std::unordered_map<std::string, std::string>& m, const char* item)
{
	auto it = m.find(item);
	return it != m.end() ? it->second : std::string("<none>");
}

int main()
{
	// Asset names split into a tier-independent key and a tier.
	{
		std::string key;
		int         tier = 0;
		ParseBuildingAssetName("BD_Crafter", key, tier);
		CHECK(key == "bd_crafter" && tier == 1);
		ParseBuildingAssetName("BD_CrafterTier2", key, tier);
		CHECK(key == "bd_crafter" && tier == 2);
		ParseBuildingAssetName("BD_Crafter_Tier_3", key, tier);
		CHECK(key == "bd_crafter" && tier == 3);
		ParseBuildingAssetName("BD_Crafter_Variant", key, tier);
		CHECK(key == "bd_crafter" && tier == 1);
		ParseBuildingAssetName("BD_Something_T3", key, tier);
		CHECK(key == "bd_something" && tier == 3);
		// "Tier" inside a word is not a tier.
		ParseBuildingAssetName("BD_Frontier", key, tier);
		CHECK(key == "bd_frontier" && tier == 1);
	}

	// The same names spelled with other capitals read the same way.
	{
		std::string key;
		int         tier = 0;
		ParseBuildingAssetName("BD_CRAFTERTIER2", key, tier);
		CHECK(key == "bd_crafter" && tier == 2);
		ParseBuildingAssetName("bd_crafter_tier_3", key, tier);
		CHECK(key == "bd_crafter" && tier == 3);
		ParseBuildingAssetName("bd_something_t3", key, tier);
		CHECK(key == "bd_something" && tier == 3);
		ParseBuildingAssetName("BD_FRONTIER", key, tier);
		CHECK(key == "bd_frontier" && tier == 1);
	}

	// A tier written into a localized name is dropped.
	{
		CHECK(StripTierFromDisplayName("Fabricator Tier 2") == "Fabricator");
		CHECK(StripTierFromDisplayName("Fabricator T2") == "Fabricator");
		CHECK(StripTierFromDisplayName("Fabricator Mk.2") == "Fabricator");
		CHECK(StripTierFromDisplayName("Fabricator (Tier 3)") == "Fabricator");
		CHECK(StripTierFromDisplayName("Fabricator II") == "Fabricator");
		CHECK(StripTierFromDisplayName("Smelter") == "Smelter");
	}

	// A building with one tier shows its plain name.
	{
		std::vector<Crafter> crafters = { { "BD_Smelter", "Smelter", { { "R_Plate", "Plate" } } } };
		auto                 result   = StationsByItem(crafters);
		CHECK(Text(result, "Plate") == "Smelter");
		CHECK(result.size() == 1);
	}

	// A building with several tiers names the tier; the same recipe in two tiers
	// counts for the lower one, and a recipe only a higher tier has shows that tier.
	{
		std::vector<Crafter> crafters = {
			{ "BD_Furnace", "Furnace", { { "R_Bar", "Bar" } } },
			{ "BD_FurnaceTier2", "Furnace Tier 2", { { "R_Bar", "Bar" }, { "R_Alloy", "Alloy" } } },
		};
		auto result = StationsByItem(crafters);
		CHECK(Text(result, "Bar") == "Furnace (Tier 1)");
		CHECK(Text(result, "Alloy") == "Furnace (Tier 2)");
	}

	// An item made at two stations lists both, joined with ", " in name order.
	{
		std::vector<Crafter> crafters = {
			{ "BD_Smelter", "Smelter", { { "R_Rod_A", "Rod" } } },
			{ "BD_Assembler", "Assembler", { { "R_Rod_B", "Rod" } } },
		};
		auto result = StationsByItem(crafters);
		CHECK(Text(result, "Rod") == "Assembler, Smelter");
	}

	// Different recipes for one item in the tiers of one building list each tier.
	{
		std::vector<Crafter> crafters = {
			{ "BD_Furnace", "Furnace", { { "R_Rod_1", "Rod" } } },
			{ "BD_FurnaceTier2", "Furnace Tier 2", { { "R_Rod_2", "Rod" } } },
		};
		auto result = StationsByItem(crafters);
		CHECK(Text(result, "Rod") == "Furnace (Tier 1), Furnace (Tier 2)");
	}

	// Without a tier-1 building the name comes from the tiered one, tier stripped.
	{
		std::vector<Crafter> crafters = {
			{ "BD_FabricatorTier2", "Fabricator Tier 2", { { "R_Chip", "Chip" } } },
			{ "BD_FabricatorTier3", "Fabricator Tier 3", { { "R_Core", "Core" } } },
		};
		auto result = StationsByItem(crafters);
		CHECK(Text(result, "Chip") == "Fabricator (Tier 2)");
		CHECK(Text(result, "Core") == "Fabricator (Tier 3)");
	}

	// A building that makes nothing, and a recipe with no item, add nothing.
	{
		std::vector<Crafter> crafters = {
			{ "BD_Empty", "Empty", {} },
			{ "BD_Smelter", "Smelter", { { "R_None", "" }, { "R_Plate", "Plate" } } },
		};
		auto result = StationsByItem(crafters);
		CHECK(result.size() == 1);
		CHECK(Text(result, "Plate") == "Smelter");
		CHECK(Text(result, "Empty") == "<none>");
	}

	CHECK(StationsByItem({}).empty());

	// An item is listed only when it has a name to show.
	{
		CHECK(GoToItemCatalog::HasShownName("Advanced Electronics"));
		CHECK(!GoToItemCatalog::HasShownName(""));
		CHECK(!GoToItemCatalog::HasShownName("MISSING STRING TABLE ENTRY: Item.Name"));
	}

	if (g_fail == 0) std::printf("catalog_test: all checks passed\n");
	return g_fail == 0 ? 0 : 1;
}
