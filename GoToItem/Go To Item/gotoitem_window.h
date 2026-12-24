#pragma once

/// @file
/// The standalone search window: every item with a text filter and icon and name rows with Track / Untrack, the tracked list with its
/// colour, and a source picker ("nearest" plus the other locations with their distance). A keybind from the config opens it. Track,
/// untrack and source selection go through the plugin's own API; picked locations and the lists it shows use the plugin's state
/// directly. This file is the plugin-facing part;
/// gotoitem_window_view.h draws the content. Client build only.

struct IPluginSelf;

/// The search window's lifetime: registers and removes its widget, keybind and tick.
namespace GoToItemWindow
{
	/// Registers the window (hidden), its toggle key and its tick, and reads the saved window size. Logs a warning and does nothing
	/// else when the loader offers no UI hooks.
	/// @param self Kept for the hooks until Shutdown.
	void Init(IPluginSelf* self);
	/// Removes the tick, keybinds and widget, and closes the window if it is open.
	/// @param self The plugin whose hooks Init registered with.
	/// @param onGameThread False at process exit or an off-thread unload, when no UObject may be touched. The window touches none, so
	///   the value is not used.
	void Shutdown(IPluginSelf* self, bool onGameThread);
}