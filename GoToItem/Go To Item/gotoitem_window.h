#pragma once

// The standalone search window: every item with a text filter, icon and name
// rows with Track / Untrack, the tracked list with its colour, and a source
// picker ("nearest" plus the other locations with their distance). Opened with a
// keybind from the config. Everything goes through the plugin's own API, the
// way another plugin's button would. Client build only.

struct IPluginSelf;

namespace GoToItemWindow
{
	void Init(IPluginSelf* self);
	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(IPluginSelf* self, bool onGameThread);
}