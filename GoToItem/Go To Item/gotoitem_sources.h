#pragma once

// Where each item is made: the machines that produce it, found through the
// craft-completion hook, each cached with its own location and a name (its
// station, and the name of the base core around it when the player gave it one).
// Game thread: ResolvePatterns, Init, Shutdown, OnSessionLoaded, Tick.
// Any thread: the queries below, which read the cache Tick keeps.
// Multiplayer: a client's sources come from the server, flagged remote.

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
	void ResolvePatterns(IPluginSelf* self, IPluginHookScanner* scanner);
	void Init(IPluginSelf* self);
	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(IPluginSelf* self, bool onGameThread);

	// A save finished loading: drop every cached source (nothing is known again
	// until factories finish a craft cycle).
	void OnSessionLoaded();

	void Tick(SDK::UWorld* world, float deltaSeconds);

	// The plugin was off and is on again (game thread): sweep the machines and
	// base cores on the next tick, since crafts and demolitions made meanwhile
	// were not seen.
	void Resync();

	// False when the loader turned the sources group off on this game build.
	bool FeatureOn();

	// False when the loader turned off the group behind a MAP target (the things
	// the game map shows) or an ORE target (ore nodes) on this game build, and
	// always on the server build, which has neither.
	bool TargetGroupOn(uint32_t kind);

	// True once a world is loaded and the cache is being kept.
	bool WorldReady();

	// True when CopySources would give at least one source. Takes the lock but
	// copies nothing, for callers that ask every frame.
	bool HasSource(const std::string& itemKey);

	// Every known source of the item, in no particular order. Empty when none.
	// The ones this process found first, then the server's that it did not.
	void CopySources(const std::string& itemKey, std::vector<GoToItemState::SourceData>& out);

	// Every item with a known source, each with its sources as CopySources gives
	// them, in one pass. On a client that is what the server reported, which is
	// only the items the player tracks. Any thread.
	void CopyAllSources(std::vector<LocalItemSources>& out);

	// For the multiplayer layer. On a client: the sources the server reported for
	// one item, replacing the last report (an empty list forgets them); they are
	// flagged remote. Any thread.
	void SetRemoteSources(const std::string& itemKey, const std::vector<GoToItemState::SourceData>& sources);

	// For the multiplayer layer. On the server (or solo): every item this process
	// found a source for itself, with those sources, to send to clients. Empty on
	// a client. Any thread.
	void CopyLocalSources(std::vector<LocalItemSources>& out);
}
