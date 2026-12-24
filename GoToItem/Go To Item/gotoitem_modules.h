#pragma once

/// @file
/// The feature module switches in the running plugin: they are read from the config and follow a
/// change while the game runs. Each part reads its own switch where it needs it, so a change acts as
/// soon as it is stored. The switches themselves and their config keys are in
/// gotoitem_modules_pure.h.

#include "gotoitem_modules_pure.h"
#include "plugin_interface.h"

namespace GoToItemModules
{
	/// Reads the switch of every module this build has and takes them as the applied state, so a start
	/// is never an edge. Call it after GoToItemConfig::Initialize() and before the parts start.
	///
	/// @param self The plugin's handle. It must stay valid until Shutdown(). Nothing happens when null.
	void Init(IPluginSelf* self);

	/// Stores the switch a settings page change names. A key that is no module's is ignored.
	///
	/// @param key The key in kSection.
	/// @note Any thread: it stores atomics only.
	void OnConfigChanged(const char* key, bool on);

	/// Logs each switch that changed since the last call; it turns no part on or off itself. The server
	/// build has no settings page to report a change, so it first reads its switches again, at most
	/// once a second.
	///
	/// @note Game thread only.
	void ApplyEdges();

	/// Puts every switch back to its default and forgets the handle. No module is turned off by it:
	/// each part cleans up in its own shutdown. Call it after the tick is unregistered.
	void Shutdown();
}
