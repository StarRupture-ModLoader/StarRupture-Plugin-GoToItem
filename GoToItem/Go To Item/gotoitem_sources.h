#pragma once

/// @file
/// Where each item is made: the machines that produce it, found through the
/// craft-completion hook, each cached with its own location and a name (its
/// station, and the name of the base core around it when the player gave it one).
/// Game thread: ResolvePatterns, Init, OnSessionLoaded, Tick, Resync.
/// Any thread: the queries below, which read the cache Tick keeps.
/// Multiplayer: a client's sources come from the server, flagged remote.

#include "gotoitem_sources_store.h"
#include "gotoitem_state.h"

#include <string>
#include <vector>

struct IPluginSelf;
struct IPluginHookScanner;
namespace SDK
{
	class UWorld;
}

namespace GoToItemSources
{
	/// Looks up the engine functions and the version map values the sources need.
	/// A miss turns off the feature group it belongs to; the rest of the plugin
	/// keeps running.
	///
	/// @pre Call before Init. Does nothing without self and scanner.
	void ResolvePatterns(IPluginSelf* self, IPluginHookScanner* scanner);
	/// Installs the craft hook. Without it, or with the group off, items have no
	/// known source; a warning is logged.
	void Init(IPluginSelf* self);
	/// Removes the craft hook and drops the cache.
	///
	/// @param onGameThread false at process exit or an off-thread unload. Unused:
	/// no UObject is held, so it is the same on any thread.
	void Shutdown(IPluginSelf* self, bool onGameThread);

	/// A save finished loading: drop every cached source. Entity handles only hold
	/// for one session, so nothing is known again until factories finish a craft
	/// cycle.
	///
	/// @pre Game thread.
	void OnSessionLoaded();

	/// Reads the crafts the hook queued and, every few seconds, rechecks the known
	/// machines, base cores and receivers. Does nothing without a world, the craft
	/// hook or the feature group.
	///
	/// @param world this tick's world; not kept.
	/// @param deltaSeconds time since the last tick.
	/// @pre Game thread.
	void Tick(SDK::UWorld* world, float deltaSeconds);

	/// The plugin was off and is on again: sweep the machines and base cores on the
	/// next tick, since crafts and demolitions made meanwhile were not seen.
	///
	/// @pre Game thread.
	void Resync();

	/// @return false when the loader turned the sources group off on this game build.
	bool FeatureOn();

	/// @param kind GOTO_KIND_MAP or GOTO_KIND_ORE; any other value gives false.
	/// @return false when the loader turned off the group behind a MAP target (the
	/// things the game map shows) or an ORE target (ore nodes) on this game build,
	/// and always on the server build, which has neither.
	bool TargetGroupOn(uint32_t kind);

	/// @return true once Tick has run with a world, the craft hook and the feature
	/// on. Only Shutdown clears it.
	/// @note Any thread.
	bool WorldReady();

	/// @return true when CopySources would give at least one source.
	/// @note Any thread. Takes the lock but copies nothing, for callers that ask
	/// every frame.
	bool HasSource(const std::string& itemKey);

	/// Every known source of the item, in no particular order: the ones this
	/// process found first, then the server's that it did not.
	///
	/// @param itemKey the item to look up.
	/// @param[out] out replaced; empty when there are none or the feature is off.
	/// @note Any thread.
	void CopySources(const std::string& itemKey, std::vector<GoToItemState::SourceData>& out);

	/// Every item with a known source, each with its sources as CopySources gives
	/// them, in one pass. On a client that is what the server reported, which is
	/// only the items the player tracks.
	///
	/// @param[out] out replaced; empty when the feature is off.
	/// @note Any thread.
	void CopyAllSources(std::vector<LocalItemSources>& out);

	/// For the multiplayer layer. On a client: stores the sources the server
	/// reported for one item, replacing the last report. They are flagged remote.
	/// Stored whether or not the feature is on.
	///
	/// @param itemKey the item reported.
	/// @param sources the server's list; an empty list forgets the item.
	/// @note Any thread.
	void SetRemoteSources(const std::string& itemKey, const std::vector<GoToItemState::SourceData>& sources);

	/// For the multiplayer layer. On the server (or solo): every item this process
	/// found a source for itself, with those sources, to send to clients.
	///
	/// @param[out] out replaced; empty on a client.
	/// @note Any thread.
	void CopyLocalSources(std::vector<LocalItemSources>& out);
}
