/// @file
/// Builds the item list behind gotoitem_catalog.h.
///
/// The list is built from the asset registry, the way the SDK's item icon helper finds items: every item is an AuItemBlueprint asset,
/// its package is loaded and the data sits on the default object of the generated "<asset>_C" class. The unique name and the localized
/// name are read from there. The registry scan is one call; loading the packages is spread over many ticks (at most one package that is
/// not in memory yet per tick) so a game with hundreds of items does not hitch. The list is published first; the crafting-station scan
/// (gotoitem_recipes.h) then runs the same way and adds each item's station text. Everything that touches an object runs on the game
/// thread; the finished list is plain strings under a mutex.

#include "gotoitem_catalog.h"
#include "gotoitem_fields.h"
#include "gotoitem_itemkey.h"
#include "gotoitem_names.h"
#include "gotoitem_recipes.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include "Engine_classes.hpp"
#include "AuItems_classes.hpp"
#include "AuItems_structs.hpp"
#include "AssetRegistry_classes.hpp"
#include "AssetRegistry_parameters.hpp"
#include "gotoitem_icons.h"
#include "plugin_images.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>

namespace GoToItemCatalog
{
	namespace
	{
		// How many item packages one tick reads when they are already in memory.
		// A package that has to be loaded ends the tick's work.
		constexpr int kAssetsPerTick = 16;
		// The registry may not answer right after a session loads; ask again at this interval.
		constexpr float kRetrySeconds = 2.0f;
		constexpr int   kMaxAttempts  = 10;

		// Stations: the item list is published, and the recipe scan fills in each
		// item's station text over the next ticks.
		enum class Phase
		{
			Idle,
			Scanning,
			Stations,
			Done
		};

		// Game thread only.
		Phase                  g_phase = Phase::Idle;
		std::vector<AssetName> g_queue;
		size_t                 g_next = 0;
		std::vector<Item>      g_building;
		float                  g_retryTimer = 0.0f;
		int                    g_attempts   = 0;
		bool                   g_queued     = false;

		// Read from any thread.
		std::mutex        g_mutex;
		std::vector<Item> g_items;
		using KeyIndex = std::map<std::string, size_t, GoToItem::NameLess>;
		KeyIndex              g_index; // key -> g_items position
		std::atomic<State>    g_state{ State::Loading };
		std::atomic<uint32_t> g_version{ 0 };

		using StaticFindObjectByNameFn = SDK::UObject*(__fastcall*)(SDK::UClass*, SDK::UObject*, const wchar_t*, bool);
		using FindPackageFn            = SDK::UPackage*(__fastcall*)(SDK::UObject*, const wchar_t*);
		using PackageFullyLoadFn       = void(__fastcall*)(SDK::UPackage*);
		using LoadPackageFn            = SDK::UPackage*(__fastcall*)(SDK::UPackage*, const wchar_t*, uint32_t, void*, const void*);

		StaticFindObjectByNameFn g_staticFindObjectByName = nullptr;
		FindPackageFn            g_findPackage            = nullptr;
		PackageFullyLoadFn       g_packageFullyLoad       = nullptr;
		LoadPackageFn            g_loadPackage            = nullptr;

		/// Looks up the loader's engine functions for finding and loading packages and keeps the addresses.
		/// @return true when all four are known; false makes a later call try again.
		bool ResolveEngineLookupFunctions()
		{
			if (g_staticFindObjectByName && g_findPackage && g_packageFullyLoad && g_loadPackage) return true;

			IPluginHooks*        hooks  = GetHooks();
			IPluginEngineEvents* engine = hooks ? hooks->Engine : nullptr;
			if (!engine) return false;

			if (uintptr_t address = engine->GetStaticFindObjectByNameAddress())
				g_staticFindObjectByName = reinterpret_cast<StaticFindObjectByNameFn>(address);
			if (uintptr_t address = engine->GetFindPackageAddress()) g_findPackage = reinterpret_cast<FindPackageFn>(address);
			if (uintptr_t address = engine->GetPackageFullyLoadAddress())
				g_packageFullyLoad = reinterpret_cast<PackageFullyLoadFn>(address);
			if (uintptr_t address = engine->GetLoadPackageAddress()) g_loadPackage = reinterpret_cast<LoadPackageFn>(address);

			return g_staticFindObjectByName && g_findPackage && g_packageFullyLoad && g_loadPackage;
		}

		/// Calls AssetRegistryHelpers::GetAssetRegistry.
		/// @return the registry object, or null when the helpers or the function are not found, or off the thread that may flip function
		///         flags. Game thread only; do not keep the pointer.
		SDK::UObject* CallGetAssetRegistry()
		{
			SDK::UAssetRegistryHelpers* cdo = SDK::UAssetRegistryHelpers::GetDefaultObj();
			if (!cdo) return nullptr;

			if (!GoToItemFields::MayFlipFunctionFlags()) return nullptr;

			static SDK::UFunction* func = nullptr;
			if (!func) func = SDK::UAssetRegistryHelpers::StaticClass()->GetFunction("AssetRegistryHelpers", "GetAssetRegistry");
			if (!func) return nullptr;

			SDK::Params::AssetRegistryHelpers_GetAssetRegistry parms{};
			const auto                                         flags = func->FunctionFlags;
			func->FunctionFlags |= 0x400;
			cdo->ProcessEvent(func, &parms);
			func->FunctionFlags = flags;

			return parms.ReturnValue.GetObjectRef();
		}

		/// @return a lower-case copy, for sorting names without regard to case.
		std::string ToLower(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return s;
		}

		/// Stores the state, and the list when there is one, in one step under the lock, so a reader never sees one without the other.
		/// Moves the version counter.
		///
		/// @param items  moved into the published list, or null to leave the list as it is.
		/// @param index  moved into the key index; read only when items is not null.
		void SetState(State state, std::vector<Item>* items, KeyIndex* index)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			if (items)
			{
				g_items = std::move(*items);
				g_index = std::move(*index);
			}
			g_state.store(state);
			g_version.fetch_add(1);
		}

		/// Adds one item data asset to the list being built. Skipped: no key, and blueprint items (unlock tokens). An item with no name to
		/// show stays known (its key stands in for the name); the window's list leaves it out.
		/// @pre Game thread; item is live.
		void AddItem(SDK::UAuItemDataBase* item)
		{
			const SDK::EUIItemType* type = GoToItemFields::UIItemType.In(item);
			if (type && *type == SDK::EUIItemType::BlueprintItem) return;

			Item entry;
			entry.key = GoToItem::ItemKeyOf(item);
			if (entry.key.empty()) return;

			const SDK::FText* text = GoToItemFields::ItemName.In(static_cast<const void*>(item));
			if (text) entry.displayName = SDK::UKismetTextLibrary::Conv_TextToString(*text).ToString();
			entry.hasShownName = HasShownName(entry.displayName);
			if (!entry.hasShownName) entry.displayName = entry.key;

			g_building.push_back(std::move(entry));
		}

		/// Sorts by name, drops repeated keys and publishes the list.
		void Publish()
		{
			std::sort(g_building.begin(), g_building.end(),
			          [](const Item& a, const Item& b)
			          {
						  const std::string la = ToLower(a.displayName);
						  const std::string lb = ToLower(b.displayName);
						  return la != lb ? la < lb : a.key < b.key;
					  });

			std::vector<Item> items;
			KeyIndex          index;
			for (Item& item : g_building)
			{
				if (index.emplace(item.key, items.size()).second) items.push_back(std::move(item));
			}
			g_building.clear();

			const size_t count = items.size();
			SetState(State::Ready, &items, &index);
			LOG_INFO("GoToItemCatalog: %d item(s) listed.", static_cast<int>(count));
		}

		/// Gives up on the build: the window says so and the API stops waiting for the list.
		/// @param reason  text for the log warning.
		void Fail(const char* reason)
		{
			LOG_WARN("GoToItemCatalog: %s; the item list is not available.", reason);
			g_building.clear();
			g_phase = Phase::Done;
			SetState(State::Unavailable, nullptr, nullptr);
		}

		/// Runs a few crafting buildings' share of the station scan. At the end the text goes onto the published items in one step under
		/// the lock, and the version moves so a window copies the list again. Game thread.
		void StepStations()
		{
			if (!GoToItemFields::Recipes.On())
			{
				// A host's rule took the rows away mid-scan: stop with what is shown.
				GoToItemRecipes::Reset();
				g_phase = Phase::Done;
				return;
			}
			if (!GoToItemRecipes::Step()) return;

			g_phase = Phase::Done;
			std::unordered_map<std::string, std::string> stations;
			if (!GoToItemRecipes::Result(stations) || stations.empty()) return;

			std::lock_guard<std::mutex> lock(g_mutex);
			for (Item& item : g_items)
			{
				auto it = stations.find(item.key);
				if (it != stations.end()) item.hint = std::move(it->second);
			}
			g_version.fetch_add(1);
		}
	}

	bool ScanAssets(const wchar_t* classPackage, const wchar_t* className, std::vector<AssetName>& out)
	{
		if (!GoToItemFields::MayFlipFunctionFlags()) return false;
		SDK::UObject* registryObject = CallGetAssetRegistry();
		if (!registryObject) return false;

		static SDK::UFunction* func = nullptr;
		if (!func) func = SDK::IAssetRegistry::StaticClass()->GetFunction("AssetRegistry", "GetAssetsByClass");
		if (!func) return false;

		SDK::Params::AssetRegistry_GetAssetsByClass parms{};
		parms.ClassPathName     = SDK::UKismetSystemLibrary::MakeTopLevelAssetPath(SDK::FString(classPackage), SDK::FString(className));
		parms.bSearchSubClasses = true;

		const auto flags = func->FunctionFlags;
		func->FunctionFlags |= 0x400;
		registryObject->ProcessEvent(func, &parms);
		func->FunctionFlags = flags;

		out.clear();
		for (const SDK::FAssetData& asset : parms.OutAssetData)
			out.push_back({ asset.PackageName.GetRawString(), asset.AssetName.ToString() });

		return !out.empty();
	}

	SDK::UObject* LoadAsset(const std::string& packageName, const std::string& assetName, SDK::UClass* cls, bool& loadedPackage)
	{
		// A null FName stringifies as "None", and FindPackage raises a
		// Fatal log (crash) when asked for a package named "None".
		if (packageName.empty() || assetName.empty() || packageName == "None" || assetName == "None") return nullptr;
		if (!ResolveEngineLookupFunctions()) return nullptr;

		const std::wstring packageNameW(packageName.begin(), packageName.end());
		const std::wstring assetNameW(assetName.begin(), assetName.end());

		SDK::UPackage* package = g_findPackage(nullptr, packageNameW.c_str());
		if (package)
			g_packageFullyLoad(package);
		else
		{
			package       = g_loadPackage(nullptr, packageNameW.c_str(), 0, nullptr, nullptr);
			loadedPackage = true;
		}
		if (!package) return nullptr;

		SDK::UObject* obj = g_staticFindObjectByName(cls, package, assetNameW.c_str(), false);
		return (obj && obj->IsA(cls)) ? obj : nullptr;
	}

	void Init(IPluginSelf* self)
	{
		// Item icons come from the loader's image library: its preload covers the item set.
		IPluginHooks* hooks = self ? self->hooks : nullptr;
		if (IPluginImages* images = hooks ? hooks->Images : nullptr) images->UseSets(self, PLUGIN_IMAGE_SET_ITEMS);
	}

	void Shutdown(IPluginSelf* self, bool onGameThread)
	{
		IPluginHooks* hooks = self ? self->hooks : nullptr;
		if (IPluginImages* images = hooks ? hooks->Images : nullptr) images->UseSets(self, 0);
		GoToItemIcons::Clear();
		g_queue.clear();
		g_building.clear();
		g_phase = Phase::Idle;
		GoToItemRecipes::Reset();
		g_attempts   = 0;
		g_retryTimer = 0.0f;
		std::vector<Item> none;
		KeyIndex          noIndex;
		SetState(State::Loading, &none, &noIndex);
		(void)onGameThread;
	}

	// Items do not change between sessions: the first session that loads starts the build.
	void OnSessionLoaded()
	{
		if (g_phase == Phase::Idle) g_queued = true;
	}

	void Resync()
	{
		OnSessionLoaded();
	}

	void Tick(SDK::UWorld*, float deltaSeconds)
	{
		if (g_phase == Phase::Done) return;

		if (g_phase == Phase::Idle)
		{
			if (!g_queued) return;
			if (!GoToItemFields::Catalog.On())
			{
				// Not Done: a host's rule can be lifted, and the first tick with the
				// group on then builds the list without a RELOAD.
				if (g_state.load() != State::Unavailable)
				{
					LOG_WARN("GoToItemCatalog: the item rows are off; the item list is not available.");
					SetState(State::Unavailable, nullptr, nullptr);
				}
				return;
			}

			g_retryTimer -= deltaSeconds;
			if (g_retryTimer > 0.0f) return;
			g_retryTimer = kRetrySeconds;

			if (!ScanAssets(L"/Script/AuItems", L"AuItemBlueprint", g_queue))
			{
				if (++g_attempts >= kMaxAttempts) Fail("the asset registry gave no items");
				return;
			}
			g_next  = 0;
			g_phase = Phase::Scanning;
			if (g_state.load() == State::Unavailable) SetState(State::Loading, nullptr, nullptr);
			return;
		}

		if (g_phase == Phase::Stations)
		{
			StepStations();
			return;
		}

		// Every item is an AuItemBlueprint asset; its data sits on the generated
		// "<asset>_C" class's default object.
		SDK::UClass* classClass = SDK::UClass::StaticClass();
		for (int i = 0; i < kAssetsPerTick && g_next < g_queue.size(); ++i, ++g_next)
		{
			const AssetName& asset         = g_queue[g_next];
			bool             loadedPackage = false;
			if (auto* generated = static_cast<SDK::UClass*>(LoadAsset(asset.package, asset.asset + "_C", classClass, loadedPackage)))
			{
				SDK::UObject* cdo = generated->ClassDefaultObject;
				if (cdo && cdo->IsA(SDK::UAuItemDataBase::StaticClass())) AddItem(static_cast<SDK::UAuItemDataBase*>(cdo));
			}
			if (loadedPackage)
			{
				++g_next;
				break;
			}
		}

		if (g_next >= g_queue.size())
		{
			g_queue.clear();
			g_queue.shrink_to_fit();
			if (g_building.empty())
			{
				// Nothing could be read (the engine lookups may not be ready): ask again.
				if (++g_attempts >= kMaxAttempts)
					Fail("no item could be read");
				else
					g_phase = Phase::Idle;
				return;
			}
			Publish();
			// The station text is a bonus: without the rows, or when no building list
			// comes, the items stay listed and only the text is missing.
			g_phase = GoToItemFields::Recipes.On() && GoToItemRecipes::Begin() ? Phase::Stations : Phase::Done;
		}
	}

	State GetState()
	{
		return g_state.load();
	}

	bool Loaded()
	{
		return g_state.load() == State::Ready;
	}

	uint32_t Version()
	{
		return g_version.load();
	}

	bool Known(const std::string& itemKey)
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		return g_index.find(itemKey) != g_index.end();
	}

	std::string DisplayName(const std::string& itemKey)
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		auto                        it = g_index.find(itemKey);
		return it != g_index.end() ? g_items[it->second].displayName : std::string();
	}

	uint32_t CopyAll(std::vector<Item>& out, State& state)
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		out   = g_items;
		state = g_state.load();
		return g_version.load();
	}
}
