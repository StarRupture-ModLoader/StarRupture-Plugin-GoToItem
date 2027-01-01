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

	/// A save finished loading: drop every cached source, since entity handles only
	/// hold for one session. Tick finds them again from the crafters' recipes and
	/// outputs, the Cargo Receivers and finished crafts (on a client, from the
	/// server).
	///
	/// @pre Game thread.
	void OnSessionLoaded();

	/// Reads the crafts the hook queued, lists the crafters every 30 seconds to
	/// read their recipes and outputs, and every few seconds rechecks the known
	/// machines and base cores and reads the receivers again. Without a world, the
	/// craft hook or the feature group it finds nothing.
	///
	/// @param world this tick's world; not kept.
	/// @param deltaSeconds time since the last tick.
	/// @pre Game thread.
	void Tick(SDK::UWorld* world, float deltaSeconds);

	/// The plugin or the sources group was off and is on again: on the next tick,
	/// sweep the machines, base cores and receivers and start a new pass over the
	/// crafters, since changes made meanwhile were not seen.
	///
	/// @pre Game thread.
	void Resync();

	/// @return false while the sources group is off: the game build lacks something
	/// it needs, or a server rule switched it off. The answer can change during a
	/// session.
	bool FeatureOn();

	/// @param kind GOTO_KIND_MAP or GOTO_KIND_ORE; any other value gives false.
	/// @return false while the group behind a MAP target (the things the game map
	/// shows) or an ORE target (ore nodes) is off, because the game build lacks
	/// something it needs or a server rule switched it off, and always on the server
	/// build, which has neither. The answer can change during a session.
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

	/// @return what the machine or receiver with this key makes (see SourceStore::ProductOf); empty when not known
	/// or the feature is off.
	/// @note Any thread.
	std::string ProductOf(uint64_t key);

	/// @return the key of the source of the item within maxCm of the point (see SourceStore::SourceNear), 0 when
	/// there is none or the feature is off.
	/// @note Any thread.
	uint64_t SourceNear(const std::string& itemKey, double x, double y, double z, double maxCm);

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
	/// @param[out] out replaced; empty on a client. Filled even while the feature
	/// is off, unlike the other queries.
	/// @note Any thread.
	void CopyLocalSources(std::vector<LocalItemSources>& out);
}
