#pragma once

// Every item the game has: unique name, display name and icon id, built on the
// game thread once the item data is loaded. Game thread: Init, Shutdown,
// OnSessionLoaded, Tick. Any thread: the queries below. Until Loaded() is true
// (and for good when the list cannot be built) the API accepts any non-empty
// key, so a restored tracked item is not refused.

#include <cstdint>
#include <string>
#include <vector>

struct IPluginSelf;
namespace SDK
{
	class UWorld;
	class UObject;
	class UClass;
}

namespace GoToItemCatalog
{
	// Whether an item's display name is one a player can read: not empty and not the
	// game's "missing string" marker. An item without one stays known to the catalog
	// and the API, and is left out of the window's list.
	inline bool HasShownName(const std::string& displayName)
	{
		return !displayName.empty() && displayName.find("MISSING STRING TABLE ENTRY") == std::string::npos;
	}

	struct Item
	{
		std::string key;                 // UAuItemDataBase::UniqueItemName
		std::string displayName;         // the key when the game has no name for the item
		bool        hasShownName = true; // false = displayName is the key, not a name to show a player
		// The stations that make the item ("Furnace (Tier 1)"), joined with ", ";
		// empty when none is known. Filled in after the list is first published.
		std::string hint;
	};

	// Asset lookups the item scan and the recipe scan share. Game thread only.
	struct AssetName
	{
		std::string package;
		std::string asset;
	};
	// The package and asset name of every asset of a native class, subclasses included.
	bool ScanAssets(const wchar_t* classPackage, const wchar_t* className, std::vector<AssetName>& out);
	// Finds (loading the package if needed) the object assetName in packageName, of
	// class cls. loadedPackage is set when the package had to be loaded, which can stall.
	SDK::UObject* LoadAsset(const std::string& packageName, const std::string& assetName, SDK::UClass* cls, bool& loadedPackage);

	void Init(IPluginSelf* self);
	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(IPluginSelf* self, bool onGameThread);
	void OnSessionLoaded();
	// The plugin was off and is on again: queue the build if it never ran (a
	// session that loaded while off, or whose load event was missed).
	void Resync();
	void Tick(SDK::UWorld* world, float deltaSeconds);

	enum class State
	{
		Loading,     // not built yet
		Ready,       // built
		Unavailable, // could not be built on this game build; stays so until RELOAD
	};

	State GetState();

	// True once the item list has been built.
	bool Loaded();

	// Changes whenever the list or the state changes. Cheap: poll it each frame
	// and copy the list only when it moves.
	uint32_t Version();

	// Only meaningful while Loaded().
	bool Known(const std::string& itemKey);

	// The display name, or empty when the key is not in the list.
	std::string DisplayName(const std::string& itemKey);

	// Copy of the whole list for a picker window, with the state and the version it
	// belongs to.
	uint32_t CopyAll(std::vector<Item>& out, State& state);
}
