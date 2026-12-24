/// @file
/// The map scan: reads the map menu lists, points of interest and ore from the running game on the game thread, keeps a
/// plain copy by category under a mutex and answers the queries from it. The server build compiles the same calls doing
/// nothing.
///
/// What the scan reads is listed in gotoitem_fields.h (MapRows, OreResource); each read goes through the loader's rows. No
/// object pointer outlives the tick that fetched it, apart from type and function lookups.

#include "gotoitem_mapscan.h"

#if defined(MODLOADER_SERVER_BUILD)

// The server build has no map to read: the same calls, doing nothing.
namespace GoToItemMapScan
{
	void Init(IPluginSelf*) {}
	void Shutdown(IPluginSelf*, bool) {}
	void OnSessionLoaded() {}
	void Tick(SDK::UWorld*, float) {}
	void Release(SDK::UWorld*) {}
	bool HasScanned()
	{
		return false;
	}
	void CopyCategories(std::vector<Category>& out)
	{
		out.clear();
	}
	void CopySources(uint32_t, const std::string&, std::vector<GoToItemState::SourceData>& out)
	{
		out.clear();
	}
	std::string DisplayName(uint32_t, const std::string&)
	{
		return std::string();
	}
	uint32_t IconId(uint32_t, const std::string&)
	{
		return 0;
	}
	bool Known(uint32_t, const std::string&)
	{
		return false;
	}
	void SetWanted(bool) {}
}

#else

#include "Chimera_parameters.hpp"
#include "gotoitem_fields.h"
#include "gotoitem_icons.h"
#include "gotoitem_itemkey.h"
#include "gotoitem_modules_pure.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include <map>
#include <mutex>
#include <new>
#include <unordered_map>
#include <vector>

namespace GoToItemMapScan
{
	namespace
	{
		using namespace GoToItemMapScanLogic;
		using GoToItemState::SourceData;

		struct CategoryData
		{
			uint32_t                kind = 0;
			std::string             name;
			std::vector<SourceData> entries;
		};
		using Categories = std::map<std::string, CategoryData, GoToItem::NameLess>;

		// The game's icon id and name for a MAP category, kept once its asset is loaded.
		struct Asset
		{
			uint32_t    icon         = 0;
			int         iconAttempts = 0; // FromTexture tries, at most kIconAttempts
			std::string name;
		};

		std::mutex                                       g_lock;
		Categories                                       g_cats;
		std::map<std::string, Asset, GoToItem::NameLess> g_assets;
		bool                                             g_scanned = false;
		NeedTimer                                        g_need;
		IPluginSelf*                                     g_self = nullptr;

		// The game map is open: set from the UI state callback on the game thread.
		std::atomic<bool> g_mapOpen{ false };
		bool              g_mapWatched = false; // the callback is registered
		// GoToItem raised bMapMenuOpen and has not put it back. Game thread only.
		bool g_raisedMapOpen = false;

		/// UI state callback: records whether the game map is open. Game thread.
		void OnUiState(uint64_t, uint64_t newState, void*)
		{
			g_mapOpen.store((newState & PLUGIN_UI_MAP) != 0);
		}

		/// The array a container member of the map helper holds.
		/// @return Null when the loader has no row for either member.
		template <class Container, class Array, class Helper>
		const Array* ArrayIn(const PluginField<Container>& container, const PluginField<Array>& array, const Helper* helper)
		{
			const Container* held = container.In(static_cast<const void*>(helper));
			return held ? array.In(static_cast<const void*>(held)) : nullptr;
		}

		/// Appends one entry to its category, creating the category on first use.
		/// @param locationKey Source key of the entry, stable between scans.
		/// @param x World position, cm (y and z likewise).
		/// @param name The entry's own name; empty takes the category's.
		void Add(Categories& cats, const std::string& key, uint32_t kind, uint64_t locationKey, double x, double y, double z,
		         const std::string& name)
		{
			CategoryData& cat = cats[key];
			if (cat.name.empty())
			{
				cat.kind = kind;
				cat.name = ReadableName(key);
			}
			SourceData source;
			source.key  = locationKey;
			source.x    = x;
			source.y    = y;
			source.z    = z;
			source.name = name.empty() ? cat.name : name;
			cat.entries.push_back(std::move(source));
		}

		/// An FText as a string. Game thread only.
		std::string TextOf(const SDK::FText& text)
		{
			return SDK::UKismetTextLibrary::Conv_TextToString(text).ToString();
		}

		template <class Map>
		struct MapTypes;
		template <class K, class V>
		struct MapTypes<UC::TMap<K, V>>
		{
			using Key   = K;
			using Value = V;
		};

		/// The value of a map of soft pointers whose key `isKey` accepts. The pairs are stepped at the stride the engine's
		/// own layout rule gives for the compiled key and value sizes, and the view refuses a map whose memory does not fit
		/// it, so a build with another layout reads nothing.
		/// @return Null when there is no such key or its asset is not loaded.
		template <class Map, class Pred>
		const SDK::UCrMapMenuCategoryData* AssetOf(const Map* map, Pred&& isKey)
		{
			using Key   = typename MapTypes<Map>::Key;
			using Value = typename MapTypes<Map>::Value;
			if (!map) return nullptr;
			const PluginMap::ScriptMapView view(static_cast<const void*>(map),
			                                    PluginMap::MapLayout(sizeof(Key), alignof(Key), sizeof(Value), alignof(Value)));
			if (!view) return nullptr;
			const uint8_t* value = view.Find([&](const uint8_t* key) { return isKey(*reinterpret_cast<const Key*>(key)); });
			return value ? reinterpret_cast<const Value*>(value)->Get() : nullptr;
		}

		/// The category asset the game keeps for a MAP key. Game thread only.
		/// @return Null while it is not loaded.
		const SDK::UCrMapMenuCategoryData* CategoryAsset(const std::string& key)
		{
			namespace R                          = GoToItemFields::MapRows;
			SDK::UCrMapMenuDevSettings* settings = SDK::UCrMapMenuDevSettings::GetDefaultObj();
			if (!settings) return nullptr;
			const void* owner = static_cast<const void*>(settings);

			const SDK::UCrMapMenuCategoryData* asset = nullptr;
			if (key == "player")
			{
				const auto* soft = R::DevPlayerCategory.In(owner);
				asset            = soft ? soft->Get() : nullptr;
			}
			else if (key == "pin")
			{
				const auto* soft = R::DevPersonalCategory.In(owner);
				asset            = soft ? soft->Get() : nullptr;
			}
			else if (StartsWith(key, "poi."))
			{
				for (int type = 1; type <= 7; ++type)
					if (key.compare(4, std::string::npos, PoiTypeName(type)) == 0)
					{
						const auto want = static_cast<SDK::ECrPointOfInterestType>(type);
						asset = AssetOf(R::DevPoiCategories.In(owner), [&](const SDK::ECrPointOfInterestType& k) { return k == want; });
					}
			}
			else if (StartsWith(key, "foundable."))
			{
				const SDK::ECrFoundableType type =
					key == "foundable.Drone" ? SDK::ECrFoundableType::Drone : SDK::ECrFoundableType::DeadBody;
				asset = AssetOf(R::DevFoundableCategories.In(owner), [&](const SDK::ECrFoundableType& k) { return k == type; });
			}
			else if (StartsWith(key, "building."))
			{
				const std::string name = key.substr(9);
				asset                  = AssetOf(R::DevBuildingCategories.In(owner),
				                                 [&](const SDK::FName& k) { return GoToItem::SameName(k.ToString(), name); });
			}
			return (asset && asset->IsA(SDK::UCrMapMenuCategoryData::StaticClass())) ? asset : nullptr;
		}

		/// The loader's image id for the asset's brush texture. Game thread only.
		/// @return 0 when there is no texture or no image library.
		uint32_t IconOfAsset(const SDK::UCrMapMenuCategoryData* asset)
		{
			namespace R           = GoToItemFields::MapRows;
			IPluginHooks*  hooks  = g_self ? g_self->hooks : nullptr;
			IPluginImages* images = hooks ? hooks->Images : nullptr;
			if (!images || !images->FromTexture) return 0;
			const SDK::FSlateBrush* brush    = R::CategoryIcon.In(static_cast<const void*>(asset));
			SDK::UObject* const*    resource = brush ? R::BrushResource.In(static_cast<const void*>(brush)) : nullptr;
			if (!resource || !*resource || !(*resource)->IsA(SDK::UTexture2D::StaticClass())) return 0;
			return images->FromTexture(g_self, static_cast<SDK::UTexture2D*>(*resource));
		}

		/// Looks up the game's icon and name for each MAP category not resolved yet, and puts the game's name on the
		/// category and on the entries that carried the made-up one. A category whose asset is not loaded is asked again at
		/// the next scan.
		/// @note Game thread only.
		void ApplyAssets(Categories& cats)
		{
			if (!GoToItemFields::MapIcons.On()) return;
			for (auto& entry : cats)
			{
				if (entry.second.kind != GOTO_KIND_MAP) continue;
				Asset asset;
				bool  known = false;
				{
					std::lock_guard<std::mutex> lock(g_lock);
					auto                        it = g_assets.find(entry.first);
					if (it != g_assets.end())
					{
						asset = it->second;
						known = true;
					}
				}
				// A failed FromTexture is asked again, at most kIconAttempts times in all.
				if (!known || ShouldRetryIcon(asset.icon, asset.iconAttempts))
				{
					const SDK::UCrMapMenuCategoryData* source = CategoryAsset(entry.first);
					if (source)
					{
						if (!known)
						{
							const SDK::FText* text = GoToItemFields::MapRows::CategoryName.In(static_cast<const void*>(source));
							if (text) asset.name = TextOf(*text);
						}
						asset.icon = IconOfAsset(source);
						if (asset.icon == 0) ++asset.iconAttempts;
						std::lock_guard<std::mutex> lock(g_lock);
						g_assets[entry.first] = asset;
					}
					else if (!known)
						continue;
				}
				if (!asset.name.empty() && asset.name != entry.second.name)
				{
					for (SourceData& source : entry.second.entries)
						if (source.name == entry.second.name) source.name = asset.name;
					entry.second.name = asset.name;
				}
			}
		}

		/// The icon of a target. An ore node shows its resource's item icon when the resource is an item; a MAP entry shows
		/// the game's category icon.
		/// @return 0 when unknown.
		/// @pre The caller holds g_lock.
		uint32_t IconOf(uint32_t kind, const std::string& key)
		{
			if (kind == GOTO_KIND_ORE && WellFormed(kind, key) && g_self) return GoToItemIcons::ItemIcon(g_self, key.substr(4));
			if (kind == GOTO_KIND_MAP)
			{
				auto it = g_assets.find(key);
				return it != g_assets.end() ? it->second.icon : 0;
			}
			return 0;
		}

		/// The local player's controller. The main menu's controller is a smaller class, and a game member read or written
		/// on it lands in other objects' memory, so it is refused.
		/// @return Null when it is not an ACrPlayerControllerBase. Valid for this tick only.
		SDK::ACrPlayerControllerBase* LocalController(SDK::UWorld* world)
		{
			SDK::APlayerController* pc = SDK::UGameplayStatics::GetPlayerController(world, 0);
			if (!pc || !pc->IsA(SDK::ACrPlayerControllerBase::StaticClass())) return nullptr;
			return static_cast<SDK::ACrPlayerControllerBase*>(pc);
		}

		/// Adds the map menu's buildings, foundables, players and personal pins. The lists carry X and Y only, so entries
		/// take the local player's Z. The local player is left out.
		/// @param lists Include buildings, foundables and pins.
		/// @param players Include other players.
		/// @note Game thread only.
		void ScanLists(SDK::UWorld* world, Categories& cats, bool lists, bool players)
		{
			if (!world->GameState || !world->GameState->IsA(SDK::ACrGameStateBase::StaticClass())) return;
			auto* gameState = static_cast<SDK::ACrGameStateBase*>(world->GameState);

			double      localZ = 0.0;
			std::string localName;
			if (SDK::ACrPlayerControllerBase* pc = LocalController(world))
			{
				if (SDK::APawn* pawn = pc->K2_GetPawn()) localZ = pawn->K2_GetActorLocation().Z;
				if (pc->PlayerState) localName = pc->PlayerState->PlayerNamePrivate.ToString();
			}

			namespace R  = GoToItemFields::MapRows;
			auto* helper = GoToItemFields::ValueOr<SDK::ACrMapMenuDataReplicationHelper*>(R::MapMenuHelper, gameState, nullptr);
			if (helper)
			{
				if (const auto* list = lists ? ArrayIn(R::BuildingsContainer, R::BuildingsData, helper) : nullptr)
					for (int i = 0; i < list->Num(); ++i)
					{
						const auto&           item = (*list)[i];
						const SDK::FName*     name = R::BuildingUniqueName.In(&item);
						const SDK::FVector2f* at   = R::BuildingLocation.In(&item);
						if (!name || !at) continue;
						const std::string key = "building." + name->ToString();
						Add(cats, key, GOTO_KIND_MAP, PositionKey(key, at->X, at->Y), at->X, at->Y, localZ, std::string());
					}

				if (const auto* list = lists ? ArrayIn(R::FoundableContainer, R::FoundableData, helper) : nullptr)
					for (int i = 0; i < list->Num(); ++i)
					{
						const auto&                  item = (*list)[i];
						const SDK::ECrFoundableType* type = R::FoundableType.In(&item);
						const SDK::FVector2f*        at   = R::FoundableLocation.In(&item);
						if (!type || !at) continue;
						const char* part = *type == SDK::ECrFoundableType::DeadBody ? "DeadBody"
						                   : *type == SDK::ECrFoundableType::Drone  ? "Drone"
						                                                            : nullptr;
						if (!part) continue;
						const std::string key = std::string("foundable.") + part;
						Add(cats, key, GOTO_KIND_MAP, PositionKey(key, at->X, at->Y), at->X, at->Y, localZ, std::string());
					}

				if (const auto* list = players ? ArrayIn(R::PlayersContainer, R::PlayersData, helper) : nullptr)
					for (int i = 0; i < list->Num(); ++i)
					{
						const auto&           item   = (*list)[i];
						const SDK::FString*   player = R::PlayerName.In(&item);
						const SDK::FVector2f* at     = R::PlayerLocation.In(&item);
						if (!player || !at) continue;
						const std::string name = player->ToString();
						if (!localName.empty() && name == localName) continue; // never the local player
						Add(cats, "player", GOTO_KIND_MAP, Fnv1a(name), at->X, at->Y, localZ, name);
					}
			}

			if (const auto* pins = lists ? R::PlayerPersonalMarkers.In(gameState) : nullptr)
				for (int i = 0; i < pins->Num(); ++i)
				{
					const auto&           item  = (*pins)[i];
					const SDK::FVector2f* at    = R::PinPosition.In(&item);
					const SDK::FString*   owner = R::PinPlayerName.In(&item);
					if (!at) continue;
					const std::string who = owner ? owner->ToString() : std::string();
					Add(cats, "pin", GOTO_KIND_MAP, PositionKey("pin", at->X, at->Y), at->X, at->Y, localZ,
					    who.empty() ? std::string() : who + "'s pin");
				}
		}

		/// Adds the points of interest the game map shows, named by whether they are discovered. Game thread only.
		void ScanPois(SDK::UWorld* world, Categories& cats)
		{
			namespace R = GoToItemFields::MapRows;
			SDK::TArray<SDK::AActor*> actors;
			SDK::UGameplayStatics::GetAllActorsOfClass(world, SDK::ACrPointOfInterestMarkerActor::StaticClass(), &actors);
			for (int i = 0; i < actors.Num(); ++i)
			{
				SDK::AActor* actor = actors[i];
				if (!actor) continue;
				const SDK::EPointOfInterestState*  state = R::PoiState.In(static_cast<const void*>(actor));
				const SDK::ECrPointOfInterestType* type  = R::PoiType.In(static_cast<const void*>(actor));
				const SDK::FGuid*                  guid  = R::PoiGuid.In(static_cast<const void*>(actor));
				if (!state || !type || !guid || !PoiStateCounts(static_cast<int>(*state))) continue;
				const char* part = PoiTypeName(static_cast<int>(*type));
				if (!part) continue;
				const bool         discovered = *state == SDK::EPointOfInterestState::VisibleDiscovered;
				const SDK::FText*  text       = (discovered ? R::PoiDiscoveredName : R::PoiUnknownName).In(static_cast<const void*>(actor));
				const SDK::FVector at         = actor->K2_GetActorLocation();
				Add(cats, std::string("poi.") + part, GOTO_KIND_MAP, Fnv1a(guid, sizeof(SDK::FGuid)), at.X, at.Y, at.Z,
				    text ? TextOf(*text) : std::string());
			}
		}

		/// The target key of an ore resource given as a class: "ore." plus the item key, as the item lists name it, or plus
		/// the class name without one.
		/// @param resourceClass Not null.
		/// @return Empty when the class has no name.
		std::string OreKeyOf(const SDK::UClass* resourceClass)
		{
			std::string item;
			if (resourceClass->ClassDefaultObject)
				item = GoToItem::ItemKeyOf(static_cast<const SDK::UAuItemDataBase*>(resourceClass->ClassDefaultObject));
			if (item.empty()) item = resourceClass->GetName();
			return item.empty() ? std::string() : "ore." + item;
		}

		/// Appends one ore deposit; an empty key is ignored. Position in cm.
		void AddOre(Categories& cats, const std::string& key, double x, double y, double z)
		{
			if (key.empty()) return;
			Add(cats, key, GOTO_KIND_ORE, PositionKey(key, x, y), x, y, z, std::string());
		}

		/// What an ACrOreMassBaseActor yields, asked through the reflected interface function
		/// (CrMassMineableInterface::GetResource): found by name, so no per-build row. The SDK's own wrapper is not linked
		/// into this plugin.
		/// @return Null when the call is missing or the function flags may not be changed on this thread.
		/// @note Game thread only.
		const SDK::UCrItemDataBase* OreActorResource(SDK::ACrOreMassBaseActor* actor)
		{
			if (!GoToItemFields::MayFlipFunctionFlags()) return nullptr;

			static SDK::UFunction* func = nullptr;
			if (!func)
				if (SDK::UClass* owner = SDK::UObject::FindObjectFast<SDK::UClass>("CrMassMineableInterface"))
					func = owner->GetFunction("CrMassMineableInterface", "GetResource");
			if (!func) return nullptr;

			SDK::Params::CrMassMineableInterface_GetResource parms{};
			const auto                                       flags = func->FunctionFlags;
			func->FunctionFlags |= 0x400;
			actor->ProcessEvent(func, &parms);
			func->FunctionFlags = flags;
			return parms.ReturnValue;
		}

		/// Adds the ore actors the world has loaded: the meteor chunks, and the deposit actors (ACrOreMassBaseActor and its
		/// subclasses) the game spawns around the player. Game thread only.
		void ScanOreActors(SDK::UWorld* world, Categories& cats)
		{
			SDK::TArray<SDK::AActor*> actors;
			SDK::UGameplayStatics::GetAllActorsOfClass(world, SDK::ACrOreActor::StaticClass(), &actors);
			for (int i = 0; i < actors.Num(); ++i)
			{
				SDK::AActor* actor         = actors[i];
				const auto*  resource      = actor ? GoToItemFields::OreResource.In(static_cast<const void*>(actor)) : nullptr;
				SDK::UClass* resourceClass = resource ? SDK::TSubclassOf<SDK::UCrItemDataBase>(*resource).Get() : nullptr;
				if (!resourceClass) continue;
				const SDK::FVector at = actor->K2_GetActorLocation();
				AddOre(cats, OreKeyOf(resourceClass), at.X, at.Y, at.Z);
			}

			SDK::TArray<SDK::AActor*> massActors;
			SDK::UGameplayStatics::GetAllActorsOfClass(world, SDK::ACrOreMassBaseActor::StaticClass(), &massActors);
			for (int i = 0; i < massActors.Num(); ++i)
			{
				auto*                       actor    = static_cast<SDK::ACrOreMassBaseActor*>(massActors[i]);
				const SDK::UCrItemDataBase* resource = actor ? OreActorResource(actor) : nullptr;
				if (!resource) continue;
				const SDK::FVector at   = actor->K2_GetActorLocation();
				const std::string  item = GoToItem::ItemKeyOf(resource);
				AddOre(cats, item.empty() ? item : "ore." + item, at.X, at.Y, at.Z);
			}
		}

		/// Adds the ore deposits that exist as Mass entities: every entity with the ore tag and a transform (a client sees
		/// its replication bubble). The handles and fragments are read and dropped within the call. Game thread only.
		void ScanOreMass(SDK::UWorld* world, Categories& cats)
		{
			namespace M = GoToItemFields::MassQuery;
			if (!GoToItemFields::OreMass::Feature.On()) return;

			// Native structs live as long as the process, so the lookups are kept.
			static SDK::UScriptStruct* s_oreTag    = nullptr;
			static SDK::UScriptStruct* s_initData  = nullptr;
			static SDK::UScriptStruct* s_transform = nullptr;
			if (!s_oreTag) s_oreTag = SDK::UObject::FindObjectFast<SDK::UScriptStruct>("CrMassOreTag");
			if (!s_initData) s_initData = SDK::UObject::FindObjectFast<SDK::UScriptStruct>("MassOreInitData");
			if (!s_transform) s_transform = SDK::UObject::FindObjectFast<SDK::UScriptStruct>("TransformFragment");
			if (!s_oreTag || !s_initData || !s_transform) return;

			void*                  manager = nullptr;
			std::vector<M::Handle> handles;
			if (!M::Run(world, s_oreTag, false, manager, handles)) return;

			// A scan sees a handful of resources over thousands of entities: the key of each
			// class is made once. The pointers are only map keys, dropped with the scan.
			std::unordered_map<const SDK::UClass*, std::string> keys;
			for (const M::Handle& handle : handles)
			{
				const void* init     = M::FragmentPtr(manager, handle, s_initData);
				const void* fragment = init ? M::FragmentPtr(manager, handle, s_transform) : nullptr;
				if (!fragment) continue;
				const auto*         resource      = GoToItemFields::OreMass::Resource.In(init);
				SDK::UClass*        resourceClass = resource ? SDK::TSubclassOf<SDK::UCrItemDataBase>(*resource).Get() : nullptr;
				const SDK::FVector* at            = GoToItemFields::SourceRows::TransformTranslation.In(
					GoToItemFields::SourceRows::TransformFragmentTransform.In(fragment));
				if (!resourceClass || !at) continue;
				std::string& key = keys[resourceClass];
				if (key.empty()) key = OreKeyOf(resourceClass);
				AddOre(cats, key, at->X, at->Y, at->Z);
			}
		}

		/// Adds both ore sources and merges them into one entry per deposit. Game thread only.
		void ScanOre(SDK::UWorld* world, Categories& cats)
		{
			// The Mass entities first: they outlive the actors, so a deposit keeps one position.
			ScanOreMass(world, cats);
			if (GoToItemFields::Ore.On()) ScanOreActors(world, cats);
			for (auto& entry : cats)
				if (entry.second.kind == GOTO_KIND_ORE) DedupeNear(entry.second.entries);
		}

		/// Keeps bMapMenuOpen set while the lists are needed, on solo and listen host only, and puts it back to false only
		/// when the scan raised it and the map is surely closed.
		/// @param world This tick's world; may be null.
		/// @param needed The lists are needed.
		/// @param scanDue The lists are scanned this tick.
		/// @note Game thread only.
		void UpdateMapMenuOpen(SDK::UWorld* world, bool needed, bool scanDue)
		{
			if (!needed && !g_raisedMapOpen) return;

			SDK::ACrPlayerControllerBase* pc   = world ? LocalController(world) : nullptr;
			uint8_t*                      flag = pc ? GoToItemFields::MapRows::MapMenuOpen.In(static_cast<void*>(pc)) : nullptr;

			bool mayWrite = false;
			if (needed)
			{
				IPluginHooks*        hooks = g_self ? g_self->hooks : nullptr;
				const EPluginNetMode mode =
					hooks && hooks->NetMode && hooks->NetMode->GetNetMode ? hooks->NetMode->GetNetMode() : EPluginNetMode::Unknown;
				mayWrite = g_mapWatched && (mode == EPluginNetMode::Standalone || mode == EPluginNetMode::ListenServer);
			}

			// Back to false only when the map is closed and we are sure of that.
			switch (GoToItemMapScanLogic::MapFlagStep(flag != nullptr, needed, g_raisedMapOpen, mayWrite, scanDue, flag ? *flag : 0,
			                                          g_mapWatched && !g_mapOpen.load()))
			{
				case GoToItemMapScanLogic::MapFlagAction::Raise:
					*flag           = 1;
					g_raisedMapOpen = true;
					return;
				case GoToItemMapScanLogic::MapFlagAction::Lower: *flag = 0; break;
				case GoToItemMapScanLogic::MapFlagAction::None: break;
			}
			if (!needed || !flag) g_raisedMapOpen = false;
		}
	}

	void Init(IPluginSelf* self)
	{
		g_self              = self;
		IPluginHooks* hooks = self ? self->hooks : nullptr;
		if (hooks && hooks->GameMenu && hooks->GameMenu->RegisterOnUIStateChanged)
		{
			hooks->GameMenu->RegisterOnUIStateChanged(PLUGIN_UI_MAP, &OnUiState, nullptr);
			g_mapWatched = true;
		}
	}

	void Shutdown(IPluginSelf* self, bool onGameThread)
	{
		IPluginHooks* hooks = self ? self->hooks : nullptr;
		if (g_mapWatched && hooks && hooks->GameMenu && hooks->GameMenu->UnregisterOnUIStateChanged)
			hooks->GameMenu->UnregisterOnUIStateChanged(&OnUiState, nullptr);
		// Off the game thread (process exit, or an older loader's render-thread unload)
		// no UObject is touched, so a flag GoToItem raised is not put back there; the
		// game clears it on the next map close.
		if (onGameThread) UpdateMapMenuOpen(PluginSdkRuntime::GetWorld(), false, false);
		g_raisedMapOpen = false;
		g_mapWatched    = false;
		g_self          = nullptr;
	}

	void OnSessionLoaded()
	{
		{
			std::lock_guard<std::mutex> lock(g_lock);
			g_cats.clear();
			g_scanned = false;
		}
		// The controller may survive the load: put the flag back before the record goes.
		UpdateMapMenuOpen(PluginSdkRuntime::GetWorld(), false, false);
		g_raisedMapOpen = false;
		g_need.ScanSoon();
	}

	void Release(SDK::UWorld* world)
	{
		UpdateMapMenuOpen(world, false, false);
	}

	/// The local pawn's ground position, cm.
	/// @return False, leaving x and y alone, when there is no pawn.
	static bool PawnXY(SDK::UWorld* world, double& x, double& y)
	{
		SDK::ACrPlayerControllerBase* pc   = LocalController(world);
		SDK::APawn*                   pawn = pc ? pc->K2_GetPawn() : nullptr;
		if (!pawn) return false;
		const SDK::FVector at = pawn->K2_GetActorLocation();
		x                     = at.X;
		y                     = at.Y;
		return true;
	}

	void Tick(SDK::UWorld* world, float deltaSeconds)
	{
		// Only called while the plugin is on; Release puts the flag back when it goes off.
		if (!world) return;

		// With a switch off nothing of that family is due, and a flag raised for the lists is put back below.
		const bool playersOn = GoToItemModules::EffectiveOn(GoToItemModules::Id::MapEntries, GoToItemFields::MapTargets.On());
		const bool poisOn    = playersOn;
		const bool listsOn   = GoToItemModules::EffectiveOn(GoToItemModules::Id::MapEntries, GoToItemFields::MapLists.On());
		const bool oreOn     = GoToItemModules::EffectiveOn(GoToItemModules::Id::OreDeposits,
		                                                    GoToItemFields::Ore.On() || GoToItemFields::OreMass::Feature.On());
		// A click on the open map may track a game icon, so the map being open needs the scan.
		const bool marksOn = GoToItemModules::EffectiveOn(GoToItemModules::Id::MapMarks, GoToItemFields::MapMarks.On());
		g_need.SetMapOpen(g_mapOpen.load() && marksOn);
		unsigned due = g_need.Advance(deltaSeconds);
		if (!(listsOn || playersOn)) due &= ~FamilyBit(kLists);
		if (!poisOn) due &= ~FamilyBit(kPois);
		if (!oreOn) due &= ~FamilyBit(kOre);
		UpdateMapMenuOpen(world, listsOn && g_need.Needed(kLists), (due & FamilyBit(kLists)) != 0);
		if (!due) return;

		Categories cats;
		if (due & FamilyBit(kLists)) ScanLists(world, cats, listsOn, playersOn);
		if (due & FamilyBit(kPois)) ScanPois(world, cats);
		if (due & FamilyBit(kOre)) ScanOre(world, cats);
		ApplyAssets(cats);

		// Nearest first, so a query copies the entries closest to the player.
		double px = 0.0, py = 0.0;
		if (PawnXY(world, px, py))
			for (auto& entry : cats)
				SortNearest(entry.second.entries, px, py);

		// The scanned families are replaced; the others keep their last scan.
		std::lock_guard<std::mutex> lock(g_lock);
		for (auto it = g_cats.begin(); it != g_cats.end();)
		{
			const int family = FamilyOf(it->second.kind, it->first);
			it               = (family >= 0 && (due & FamilyBit(family))) ? g_cats.erase(it) : std::next(it);
		}
		for (auto& entry : cats)
			g_cats[entry.first] = std::move(entry.second);
		g_scanned = true;
	}
	bool HasScanned()
	{
		std::lock_guard<std::mutex> lock(g_lock);
		return g_scanned;
	}

	void CopyCategories(std::vector<Category>& out)
	{
		out.clear();
		std::lock_guard<std::mutex> lock(g_lock);
		for (const auto& entry : g_cats)
		{
			if (!KindSwitchedOn(entry.second.kind)) continue;
			Category category;
			category.key    = entry.first;
			category.kind   = entry.second.kind;
			category.name   = entry.second.name;
			category.iconId = IconOf(entry.second.kind, entry.first);
			category.count  = static_cast<uint32_t>(entry.second.entries.size());
			out.push_back(std::move(category));
		}
	}

	void CopySources(uint32_t kind, const std::string& key, std::vector<SourceData>& out)
	{
		out.clear();
		if ((kind != GOTO_KIND_MAP && kind != GOTO_KIND_ORE) || !KindSwitchedOn(kind)) return;
		g_need.Touch(FamilyOf(kind, key));
		std::lock_guard<std::mutex> lock(g_lock);
		auto                        it = g_cats.find(key);
		if (it != g_cats.end() && it->second.kind == kind)
			out.assign(it->second.entries.begin(), it->second.entries.begin() + std::min(it->second.entries.size(), kMaxSources));
	}

	std::string DisplayName(uint32_t kind, const std::string& key)
	{
		{
			std::lock_guard<std::mutex> lock(g_lock);
			auto                        it = g_cats.find(key);
			if (it != g_cats.end() && it->second.kind == kind) return it->second.name;
		}
		return WellFormed(kind, key) ? ReadableName(key) : std::string();
	}

	uint32_t IconId(uint32_t kind, const std::string& key)
	{
		std::lock_guard<std::mutex> lock(g_lock);
		return IconOf(kind, key);
	}

	bool Known(uint32_t kind, const std::string& key)
	{
		if (!WellFormed(kind, key)) return false;
		const int  family  = FamilyOf(kind, key);
		const bool groupOn = family == kOre                        ? GoToItemFields::Ore.On() || GoToItemFields::OreMass::Feature.On()
		                     : family == kLists && NeedsLists(key) ? GoToItemFields::MapLists.On()
		                                                           : GoToItemFields::MapTargets.On();
		if (!groupOn) return false;
		g_need.Touch(family);
		return true;
	}

	void SetWanted(bool wanted)
	{
		g_need.SetWanted(wanted);
	}
}

#endif
