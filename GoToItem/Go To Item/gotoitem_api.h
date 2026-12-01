#pragma once

#include "plugin_go_to_item.h"

// The plugin's side of plugin_go_to_item.h: the function table other plugins get
// through GoToItem_GetApi. Every function is callable from any thread and goes
// through GoToItemState (commands queue for the game tick, readers use the
// snapshot).

namespace GoToItemApiImpl
{
	// The table is served only while the plugin is initialised and enabled, so a
	// caller sees "not there" rather than a half-started plugin.
	void SetActive(bool active);

	// Tells the table whether GoToItem is on right now (GoToItemFields::AnyFeatureOn).
	// While it answers false every call (version 1 and 2) that returns a result code
	// gives GOTO_OFF and does nothing; the count and value calls give 0.
	// Set once, before SetActive(true); null (the default) means on. The call comes
	// from any thread, so the function reads only flags the loader keeps.
	void SetFeatureProbe(bool (*anyFeatureOn)());

	// Shutdown: from now on every entry returns at once with a "not ready" answer,
	// then waits up to waitMs for calls already inside to finish. Returns true when
	// none is left.
	bool Close(unsigned waitMs);
}

extern "C" __declspec(dllexport) const GoToItemApi* GoToItem_GetApi(uint32_t wantedVersion);