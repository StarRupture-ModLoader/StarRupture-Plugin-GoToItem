#pragma once

#include "plugin_interface.h"
#include "gotoitem_state.h"

// The config keeps the tracked items and the colour overrides so both survive a
// game restart. They are hidden entries, written only when they change (never
// per frame, never while GoToItem is off): Tracked.Items holds the item keys in
// tracking order, separated by ';' (Tracked.Item1..Item7 are the older form: read when
// Tracked.Items is empty, then written empty), Tracked.Targets holds the MAP and ORE targets as
// "kind:key" pairs separated by ';' (kind in decimal; a place is never kept), and
// Tracked.ColorOverrides holds "ItemKey=AARRGGBB" pairs separated by ';'. Window.Width
// is the width and Window.Height the height the player gave the Go to Item window, in
// pixels at the baseline font size (0 = none yet; no height means the window fits its
// content); each is written once, when a resize ends. Window.AutoHeight (default on) keeps
// the window's height fitted to its content whatever height the player gave it.
//
// The three visible settings are read once at start and again whenever the settings
// page changes them (RegisterLive), so nothing reads the config file per frame:
// General.HideLocationsInFog (default on) leaves locations still in fog out of the
// list, the locators and the map marks, and General.TrackerSize (50 to 200, default
// 100) scales the on-screen locator, as well as the Window.AutoHeight above.

namespace GoToItemConfig
{
	static const ConfigEntry CONFIG_ENTRIES[] = {
		{
			"General",
			"Enabled",
			ConfigValueType::Boolean,
			"true",
			"Enable or disable GoToItem"
		},
		{
			"General",
			"HideLocationsInFog",
			ConfigValueType::Boolean,
			"true",
			"Hide locations that are still in fog"
		},
		{
			"General",
			"TrackerSize",
			ConfigValueType::Integer,
			"100",
			"Size of the on-screen locator, in percent (50 to 200)",
			50.0f,
			200.0f
		},
		{
			"Window",
			"AutoHeight",
			ConfigValueType::Boolean,
			"true",
			"Auto height: the window's height follows its content. Turn it off to drag the bottom edge and keep the height you set"
		},
		{
			"Menu",
			"WindowKey",
			ConfigValueType::Keybind,
			"Shift+T",
			"Key to open (or close) the Go to Item window"
		},
		{ "Tracked", "Items", ConfigValueType::Hidden, "", "The items tracked, as item keys separated by semicolons, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item1", ConfigValueType::Hidden, "", "The item tracked in slot 1, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item2", ConfigValueType::Hidden, "", "The item tracked in slot 2, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item3", ConfigValueType::Hidden, "", "The item tracked in slot 3, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item4", ConfigValueType::Hidden, "", "The item tracked in slot 4, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item5", ConfigValueType::Hidden, "", "The item tracked in slot 5, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item6", ConfigValueType::Hidden, "", "The item tracked in slot 6, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item7", ConfigValueType::Hidden, "", "The item tracked in slot 7, tracked again at the next start (empty = none)" },
		{
			"Tracked",
			"Targets",
			ConfigValueType::Hidden,
			"",
			"Map and ore targets tracked, as kind:key pairs separated by semicolons (empty = none)"
		},
		{
			"Tracked",
			"ColorOverrides",
			ConfigValueType::Hidden,
			"",
			"Colours picked for items, as ItemKey=AARRGGBB pairs separated by semicolons (empty = none)"
		},
		{ "Window", "Width", ConfigValueType::Hidden, "0", "Width of the Go to Item window after the player resized it (0 = the default width)" },
		{ "Window", "Height", ConfigValueType::Hidden, "0", "Height of the Go to Item window after the player resized it (0 = fitted to its content)" },
	};

	static const ConfigSchema SCHEMA = {
		CONFIG_ENTRIES,
		sizeof(CONFIG_ENTRIES) / sizeof(ConfigEntry)
	};

	void Initialize(IPluginSelf* self);
	bool IsEnabled();

	// The key combination that toggles the window, e.g. "Shift+T".
	void GetWindowKey(char* out, int size);

	// The saved window width (0 = none), and writing a new one. The write is skipped
	// when the value is the one last written.
	int GetWindowWidth();
	void SaveWindowWidth(int width);

	// Whether the window's height follows its content (Window.AutoHeight, default on),
	// as last read or changed on the settings page; safe to call every frame.
	bool GetAutoHeight();

	// Reads Window.AutoHeight from the config again, for a loader that does not tell
	// the plugin when the settings page changes it: called when the window opens.
	void RefreshAutoHeight();

	// The same for the window's height (0 = none: the window fits its content).
	int GetWindowHeight();
	void SaveWindowHeight(int height);

	// Hands the saved tracked items, targets and colour overrides to the state as
	// quiet commands (restored, not written back). Items stay even when the game has
	// no source for them yet.
	void Load(GoToItemState::State& state);

	// Applies the visible settings as they are now and, where the loader can tell
	// (RegisterOnConfigChanged), again whenever the settings page changes one, so a
	// change shows without a restart. An older loader applies it at the next start.
	void RegisterLive(IPluginSelf* self);
	void UnregisterLive(IPluginSelf* self);

	// Writes what the state asked to persist: only the values that differ from the
	// last write, and nothing while GoToItem is off (the state is not ticked then, so
	// nothing is lost; the next change writes the whole set).
	void Save(const GoToItemState::PersistData& data);
}