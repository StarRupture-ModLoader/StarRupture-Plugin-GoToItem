/// @file
/// The game side of the recipe scan declared in gotoitem_recipes.h.
///
/// The crafting buildings are the game's own: each building data asset points at
/// a Mass entity config whose crafting trait names a recipe collection, and the
/// game features add more collections to it (the linked collections). A recipe's
/// output item gives the item's key. This is the walk Codex makes to list its
/// recipes, kept to what the station text needs: no inputs, times or counts.
///
/// A building is read start to finish inside one tick, so no game object is kept
/// between ticks: only the plain Crafter list. A few buildings are read per tick
/// (a building that needs a package loaded ends the tick's work), so a game with
/// hundreds of building data assets does not hitch.

#include "gotoitem_recipes.h"
#include "gotoitem_catalog.h"
#include "gotoitem_fields.h"
#include "gotoitem_itemkey.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include "Chimera_classes.hpp"
#include "Chimera_structs.hpp"
#include "AuCrafting_classes.hpp"
#include "AuCrafting_structs.hpp"
#include "AuItems_classes.hpp"
#include "AuItems_structs.hpp"
#include "AuActorPlacement_classes.hpp"
#include "MassSpawner_classes.hpp"

#include <mutex>
#include <unordered_set>

namespace GoToItemRecipes
{
	namespace
	{
		namespace Rows = GoToItemFields::RecipeRows;

		constexpr int kBuildingsPerTick = 4;

		using CollectionList      = std::vector<SDK::UCrItemRecipeCollection*>;
		using LinkedCollectionMap = std::unordered_map<SDK::UCrItemRecipeCollection*, CollectionList>;

		std::vector<GoToItemCatalog::AssetName> g_queue;
		size_t                                  g_next = 0;
		std::vector<Crafter>                    g_crafters;
		// Set when a game struct or function is not what this reads: the scan ends and
		// offers no text, the same as the group being off.
		bool g_rejected = false;

		// Kept after the scan, for the sources part: it names a machine by the recipe
		// it crafted. Plain strings, so nothing in it can go stale.
		std::mutex                                   g_stationMutex;
		std::unordered_map<std::string, std::string> g_stationOfRecipe;

		/// True when a display name is the engine's placeholder for a missing string.
		bool LooksBroken(const std::string& text)
		{
			return text.find("MISSING STRING TABLE ENTRY") != std::string::npos;
		}

		/// True when GetOutputItem returns the item stack type the sources part reads,
		/// by the sizes the version map resolved.
		bool OutputStackMatches()
		{
			namespace Src = GoToItemFields::SourceRows;
			return Src::OutputItemReturn.resolvedSize == Src::ItemStackSize.resolvedSize;
		}

		/// Marks the scan as failed, so it offers no station text. Logs the first
		/// failure only.
		///
		/// @param what the game struct or map that did not match.
		void Reject(const char* what)
		{
			if (!g_rejected) LOG_WARN("GoToItemRecipes: %s does not match the running game; no station text.", what);
			g_rejected = true;
		}

		/// Reads UCrItemRecipeCollectionSubsystem::LinkedCollections: base collection ->
		/// the collections game features added to it. One subsystem per world and a
		/// stale world can linger until GC, so every instance is merged. The map's
		/// values are walked at the size the running game reflects.
		///
		/// @return empty when the object walker is not ready, or when a map is
		/// rejected, which also fails the scan.
		/// @pre Game thread. The pointers are only good for this tick.
		LinkedCollectionMap CollectLinkedCollections()
		{
			LinkedCollectionMap result;

			IPluginHooks*        hooks  = GetHooks();
			IPluginObjectWalker* walker = hooks ? hooks->ObjectWalker : nullptr;
			if (!walker || !walker->IsReady()) return result;

			constexpr int    kMaxSubsystems = 8;
			PluginObjectInfo infos[kMaxSubsystems]{};
			int total = walker->FindObjectsByClassNameInto("CrItemRecipeCollectionSubsystem", PluginObjectLookup_InstanceOnly, infos,
			                                               kMaxSubsystems);
			total     = (std::min)(total, kMaxSubsystems);

			for (int i = 0; i < total; ++i)
			{
				auto* subsystem = reinterpret_cast<SDK::UCrItemRecipeCollectionSubsystem*>(infos[i].object);
				auto* linkedMap = subsystem ? Rows::LinkedCollections.In(subsystem) : nullptr;
				if (!linkedMap) continue;
				try
				{
					// The key is a pointer; the value is a struct of one TArray, so it
					// aligns as a TArray does.
					const PluginMap::ScriptMapView map(linkedMap, PluginMap::MapLayout(sizeof(void*), alignof(void*),
					                                                                   Rows::NestedCollectionsSize.resolvedSize,
					                                                                   alignof(SDK::TArray<uint8_t>)));
					if (!map)
					{
						Reject("LinkedCollections");
						return LinkedCollectionMap();
					}
					map.ForEach(
						[&](uint8_t* key, uint8_t* value)
						{
							auto*       base   = *reinterpret_cast<SDK::UCrItemRecipeCollection**>(key);
							const auto* extras = base ? Rows::LinkedList.In(value) : nullptr;
							if (!extras) return;
							CollectionList& linked = result[base];
							for (SDK::UCrItemRecipeCollection* extra : *extras)
							{
								if (extra && std::find(linked.begin(), linked.end(), extra) == linked.end()) linked.push_back(extra);
							}
						});
				}
				catch (...)
				{
				}
			}
			return result;
		}

		/// The building's recipe collection, found the way ACrCraftingRecipeOwner does:
		/// the UCrBuildingCraftingTrait on its Mass entity config (parents too).
		///
		/// @param building the building data asset.
		/// @param[out] loadedPackage set when the entity config had to be loaded,
		/// which stalls the game for a moment.
		/// @return null when the building cannot be read or does not craft.
		/// @pre Game thread. The pointer is only good for this tick.
		SDK::UCrItemRecipeCollection* FindBuildingCollection(SDK::UCrBuildingData* building, bool& loadedPackage)
		{
			const auto* entityType = Rows::EntityType.In(building);
			if (!entityType) return nullptr;

			SDK::UMassEntityConfigAsset* config =
				GoToItemFields::ValueOr<SDK::UMassEntityConfigAsset*>(Rows::EntityConfigPtr, entityType, nullptr);
			const auto* configRef = Rows::EntityConfigRef.In(entityType);
			if (!config && configRef) config = configRef->Get();
			if (!config && configRef)
			{
				const auto& path = configRef->ObjectID.AssetPath;
				config           = static_cast<SDK::UMassEntityConfigAsset*>(GoToItemCatalog::LoadAsset(
					path.PackageName.GetRawString(), path.AssetName.ToString(), SDK::UMassEntityConfigAsset::StaticClass(), loadedPackage));
			}

			SDK::UClass* traitClass = SDK::UCrBuildingCraftingTrait::StaticClass();
			for (int depth = 0; config && depth < 8; ++depth)
			{
				for (SDK::UMassEntityTraitBase* trait : config->Config.Traits)
				{
					if (trait && trait->IsA(traitClass))
					{
						const auto* parameters = Rows::CraftingParameters.In(static_cast<SDK::UCrBuildingCraftingTrait*>(trait));
						return GoToItemFields::ValueOr<SDK::UCrItemRecipeCollection*>(Rows::RecipeCollection, parameters, nullptr);
					}
				}
				config = config->Config.Parent;
			}
			return nullptr;
		}

		/// True for building types that cannot craft anything. They are skipped before
		/// their entity config is touched, so the scan does not load every wall and
		/// foundation.
		///
		/// @pre Game thread.
		bool CanSkipBuildingType(SDK::UCrBuildingData* building)
		{
			using Type = decltype(SDK::UCrBuildingData::Type);
			switch (GoToItemFields::ValueOr<Type>(Rows::BuildingType, building, static_cast<Type>(0xFF)))
			{
				case SDK::ECrBuildingType::Habitat:
				case SDK::ECrBuildingType::Power:
				case SDK::ECrBuildingType::Transport:
				case SDK::ECrBuildingType::Defensive:
				case SDK::ECrBuildingType::CustomBuilding:
				case SDK::ECrBuildingType::TemperatureManagement:
				case SDK::ECrBuildingType::Test: return true;
				default: return false;
			}
		}

		/// Reads one building: its recipes (linked collections first, then its own) and
		/// each one's output item. Adds a Crafter when it makes anything. Placeholder
		/// and blueprint recipes are left out.
		///
		/// @param building the building data asset.
		/// @param linked the map from CollectLinkedCollections, read this tick.
		/// @param[out] loadedPackage set when a package had to be loaded.
		/// @pre Game thread.
		void ReadBuilding(SDK::UCrBuildingData* building, const LinkedCollectionMap& linked, bool& loadedPackage)
		{
			SDK::UCrItemRecipeCollection* collection = nullptr;
			try
			{
				collection = FindBuildingCollection(building, loadedPackage);
			}
			catch (...)
			{
				return;
			}
			if (!collection) return;

			Crafter crafter;
			crafter.assetName = building->GetName();
			if (const SDK::FText* name = Rows::BuildingName.In(building))
				crafter.displayName = SDK::UKismetTextLibrary::Conv_TextToString(*name).ToString();
			if (crafter.displayName.empty() || LooksBroken(crafter.displayName)) crafter.displayName = crafter.assetName;

			CollectionList sources;
			if (auto it = linked.find(collection); it != linked.end()) sources = it->second;
			sources.push_back(collection);

			std::unordered_set<SDK::UCrItemRecipeData*> seen;
			for (SDK::UCrItemRecipeCollection* source : sources)
			{
				const auto* recipes = source ? Rows::Recipes.In(source) : nullptr;
				if (!recipes) continue;
				for (SDK::UCrItemRecipeData* recipe : *recipes)
				{
					if (!recipe || !seen.insert(recipe).second || g_rejected) continue;

					// Buildings without real recipes yet ship a placeholder recipe.
					const std::string recipeName = recipe->GetName();
					if (ToLowerAscii(recipeName).find("placeholder") != std::string::npos) continue;

					SDK::UAuItemDataBase* output = OutputItemOf(recipe);
					if (!output) continue;
					const SDK::EUIItemType* type = GoToItemFields::UIItemType.In(output);
					if (type && *type == SDK::EUIItemType::BlueprintItem) continue;

					const std::string key = GoToItem::ItemKeyOf(output);
					if (!key.empty()) crafter.recipes.push_back({ recipe->GetFullName(), key });
				}
			}

			if (!crafter.recipes.empty()) g_crafters.push_back(std::move(crafter));
		}
	}

	SDK::UAuItemDataBase* OutputItemOf(SDK::UObject* recipe)
	{
		// Resolved once: a UFunction lives as long as its class.
		static SDK::UFunction* s_function = SDK::UAuItemRecipeData::StaticClass()->GetFunction("AuItemRecipeData", "GetOutputItem");
		namespace Src                     = GoToItemFields::SourceRows;

		PluginMap::ParamsBlock call = PluginMap::ParamsBlockOf(Src::OutputItemParamsSize, { &Src::OutputItemReturn });
		if (!s_function || !call || !OutputStackMatches())
		{
			static bool s_logged = false;
			if (!s_logged)
			{
				s_logged = true;
				LOG_WARN("GoToItem: GetOutputItem does not return an item stack of 0x%X bytes (return value 0x%X), "
				         "recipe outputs are not read",
				         static_cast<unsigned>(Src::ItemStackSize.resolvedSize), static_cast<unsigned>(Src::OutputItemReturn.resolvedSize));
			}
			return nullptr;
		}

		// Native flag set around the call, as the SDK's own wrappers do, on the
		// game thread only.
		if (!GoToItemFields::MayFlipFunctionFlags()) return nullptr;
		const auto flags = s_function->FunctionFlags;
		s_function->FunctionFlags |= 0x400;
		bool called = false;
		try
		{
			called = PluginMap::Call(recipe, s_function, call);
		}
		catch (...)
		{
		}
		s_function->FunctionFlags = flags;
		if (!called) return nullptr;

		return GoToItemFields::ValueOr<SDK::UAuItemDataBase*>(Src::ItemStackData, call.Param("ReturnValue"), nullptr);
	}

	std::string StationOfRecipe(const std::string& recipeId)
	{
		std::lock_guard<std::mutex> lock(g_stationMutex);
		auto                        it = g_stationOfRecipe.find(recipeId);
		return it != g_stationOfRecipe.end() ? it->second : std::string();
	}

	void Reset()
	{
		g_queue.clear();
		g_queue.shrink_to_fit();
		g_next = 0;
		g_crafters.clear();
		g_rejected = false;
	}

	bool Begin()
	{
		Reset();
		if (!OutputStackMatches()) return false;
		return GoToItemCatalog::ScanAssets(L"/Script/Chimera", L"CrBuildingData", g_queue);
	}

	bool Step()
	{
		SDK::UClass* buildingClass = SDK::UCrBuildingData::StaticClass();
		// The linked-collection walk is a whole-object-table search: once per tick, and
		// only when a building is read.
		LinkedCollectionMap linked;
		bool                haveLinked = false;
		for (int i = 0; i < kBuildingsPerTick && g_next < g_queue.size() && !g_rejected; ++i, ++g_next)
		{
			const GoToItemCatalog::AssetName& asset         = g_queue[g_next];
			bool                              loadedPackage = false;
			if (auto* building = static_cast<SDK::UCrBuildingData*>(
					GoToItemCatalog::LoadAsset(asset.package, asset.asset, buildingClass, loadedPackage)))
			{
				if (!CanSkipBuildingType(building))
				{
					if (!haveLinked)
					{
						linked     = CollectLinkedCollections();
						haveLinked = true;
					}
					ReadBuilding(building, linked, loadedPackage);
				}
			}
			if (loadedPackage)
			{
				++g_next;
				break;
			}
		}
		return g_rejected || g_next >= g_queue.size();
	}

	bool Result(std::unordered_map<std::string, std::string>& out)
	{
		out.clear();
		if (!g_rejected) out = StationsByItem(g_crafters);
		const bool ok = !g_rejected;
		if (ok)
		{
			std::unordered_map<std::string, std::string> byRecipe = StationsByRecipe(g_crafters);
			std::lock_guard<std::mutex>                  lock(g_stationMutex);
			g_stationOfRecipe = std::move(byRecipe);
		}
		LOG_INFO("GoToItemRecipes: %d crafting building(s) read, station text for %d item(s).", static_cast<int>(g_crafters.size()),
		         static_cast<int>(out.size()));
		Reset();
		return ok;
	}
}
