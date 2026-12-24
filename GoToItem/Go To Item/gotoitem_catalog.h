#pragma once

/// @file
/// The item catalog: every item the game has, with its unique name, display name and station text, built on the game thread once the item
/// data is loaded. The API (gotoitem_api.cpp) checks keys against it and the window (gotoitem_window.cpp) copies it for the picker.
///
/// Init, OnSessionLoaded, Resync, Tick and the asset lookups run on the game thread; Shutdown may also run off it (see its onGameThread). The queries (GetState, Loaded, Version,
/// Known, DisplayName, CopyAll) may be called from any thread. Until Loaded() is true (and for good when the list cannot be built) the API
/// accepts any non-empty key, so a restored tracked item is not refused.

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
	/// Whether an item's display name is one a player can read: not empty and not the game's "missing string" marker. An item without one
	/// stays known to the catalog and the API, and is left out of the window's list.
	inline bool HasShownName(const std::string& displayName)
	{
		return !displayName.empty() && displayName.find("MISSING STRING TABLE ENTRY") == std::string::npos;
	}

	/// One item of the list. Plain strings only, so a copy outlives the game objects it was read from.
	struct Item
	{
		std::string key;                 ///< UAuItemDataBase::UniqueItemName
		std::string displayName;         ///< the key when the game has no name for the item
		bool        hasShownName = true; ///< false = displayName is the key, not a name to show a player
		/// The stations that make the item ("Furnace (Tier 1)"), joined with ", ";
		/// empty when none is known. Filled in after the list is first published.
		std::string hint;
	};

	/// One asset of the asset registry, as LoadAsset takes it.
	struct AssetName
	{
		std::string package;
		std::string asset;
	};
	/// Lists the package and asset name of every asset of a native class, subclasses included, through the asset registry.
	///
	/// @param classPackage  package of the class, such as "/Script/AuItems".
	/// @param className     the class name without its package.
	/// @param out           replaced with the assets found; left as it was when the registry cannot be asked.
	/// @return false when the registry cannot be asked (off the allowed thread, or the engine functions are not found) or it lists nothing.
	/// @note Game thread only.
	bool ScanAssets(const wchar_t* classPackage, const wchar_t* className, std::vector<AssetName>& out);
	/// Finds the object assetName in packageName, of class cls, loading the package when it is not in memory.
	///
	/// @param loadedPackage  set to true when the package had to be loaded, which can stall; otherwise left as it was.
	/// @return the object, or null when a name is empty or "None", the engine lookups are not resolved, the package does not load or the
	///         object is not of class cls. Do not keep the pointer past the tick that fetched it.
	/// @note Game thread only.
	SDK::UObject* LoadAsset(const std::string& packageName, const std::string& assetName, SDK::UClass* cls, bool& loadedPackage);

	/// Asks the loader's image library to keep the item icon set loaded.
	/// @note Game thread.
	void Init(IPluginSelf* self);
	/// Releases the icon set, clears the icon and station caches and drops the list, so the state goes back to Loading.
	///
	/// @param onGameThread  false at process exit or an off-thread unload. It touches no UObject either way.
	void Shutdown(IPluginSelf* self, bool onGameThread);
	/// Queues the build. Items do not change between sessions, so only the first session that loads starts it.
	/// @note Game thread.
	void OnSessionLoaded();
	/// The plugin was off and is on again: queues the build if it never ran (a session that loaded while off, or whose load event was
	/// missed).
	/// @note Game thread.
	void Resync();
	/// Runs the next slice of the build: the registry scan, then a few item packages, then the station scan. Does nothing until the build
	/// is queued and after it has finished.
	///
	/// @param world         not used.
	/// @param deltaSeconds  time since the last tick, used to space the registry retries.
	/// @note Game thread only.
	void Tick(SDK::UWorld* world, float deltaSeconds);

	/// Where the list build stands.
	enum class State
	{
		Loading,     ///< not built yet
		Ready,       ///< built
		Unavailable, ///< not available: the build failed (stays until RELOAD), or the item rows are off (leaves if they come back on)
	};

	/// @return where the list build stands. Any thread.
	State GetState();

	/// @return true once the item list has been built. Any thread.
	bool Loaded();

	/// @return a counter that changes whenever the list, its station text or the state changes. Cheap: poll it each frame and copy the list
	///         only when it moves. Any thread.
	uint32_t Version();

	/// Whether the key is in the list. Letter case is ignored, as in the game's names. Only meaningful while Loaded(). Any thread.
	bool Known(const std::string& itemKey);

	/// @return a copy of the item's display name, or empty when the key is not in the list. Any thread.
	std::string DisplayName(const std::string& itemKey);

	/// Copies the whole list for a picker window.
	///
	/// @param out    replaced with the list, sorted by display name.
	/// @param state  set to the state the copy belongs to.
	/// @return the version the copy belongs to. Any thread.
	uint32_t CopyAll(std::vector<Item>& out, State& state);
}
