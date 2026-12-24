/// @file
/// What Go to Item keeps in its config, and the settings it reads from there. The tracked items and
/// the colour overrides are hidden entries so both survive a game restart. They are written only when
/// they change (never per frame, never while Go to Item is off):
/// - Tracked.Items: the item keys in tracking order, separated by ';'. Tracked.Item1..Item7 are the
///   older form: read when Tracked.Items is empty, then written empty.
/// - Tracked.Targets: the MAP and ORE targets as "kind:key" pairs separated by ';' (kind in decimal;
///   a place is never kept).
/// - Tracked.ColorOverrides: "ItemKey=AARRGGBB" pairs separated by ';'.
/// - Window.Width and Window.Height: the size the player gave the Go to Item window, in pixels at
///   the baseline font size (0 = none yet; no height means the window fits its content). Each is
///   written once, when a resize ends.
///
/// These three visible settings are read once at start and again whenever the settings page changes
/// them (RegisterLive()), so nothing reads the config file per frame:
/// - General.HideLocationsInFog (default on) leaves locations still in fog out of the list, the
///   locators and the map marks.
/// - General.TrackerSize (50 to 200, default 100) scales the on-screen locator.
/// - Window.AutoHeight (default on) keeps the window's height fitted to its content whatever height
///   the player gave it.
///
/// The Features settings, one switch per feature module (gotoitem_modules_pure.h), are declared here
/// and read by gotoitem_modules.h. The server build declares only the modules it has.

#pragma once

#include "plugin_interface.h"
#include "gotoitem_modules_pure.h"
#include "gotoitem_state.h"

namespace GoToItemConfig
{
	/// Every setting Go to Item declares to the loader, with its default. Hidden entries do not show on
	/// the settings page.
	static const ConfigEntry CONFIG_ENTRIES[] = {
		{ "General", "Enabled", ConfigValueType::Boolean, "true", "Enable or disable GoToItem" },
		{ "General", "HideLocationsInFog", ConfigValueType::Boolean, "true", "Hide locations that are still in fog" },
		{ "General", "TrackerSize", ConfigValueType::Integer, "100", "Size of the on-screen locator, in percent (50 to 200)", 50.0f,
		  200.0f },
		{ "Window", "AutoHeight", ConfigValueType::Boolean, "true",
		  "Auto height: the window's height follows its content. Turn it off to drag the bottom edge and keep the height you set" },
#if !defined(MODLOADER_SERVER_BUILD)
		{ GoToItemModules::kSection, GoToItemModules::KeyOf(GoToItemModules::Id::Locators), ConfigValueType::Boolean, "true",
		  "Show on-screen markers that point to what you are tracking." },
		{ GoToItemModules::kSection, GoToItemModules::KeyOf(GoToItemModules::Id::MapMarks), ConfigValueType::Boolean, "true",
		  "Show tracked targets on the map, and track or untrack with Ctrl+click." },
#endif
		{ GoToItemModules::kSection, GoToItemModules::KeyOf(GoToItemModules::Id::CargoReceivers), ConfigValueType::Boolean, "true",
		  "List Cargo Receivers set to receive an item. On a server, the server decides what you get: if it sends receivers, you see them even with this off." },
		{ GoToItemModules::kSection, GoToItemModules::KeyOf(GoToItemModules::Id::StandingMachines), ConfigValueType::Boolean, "true",
		  "List machines that are full, idle or stalled. On a server, the server decides what you get: if it sends these machines, you see them even with this off." },
#if !defined(MODLOADER_SERVER_BUILD)
		{ GoToItemModules::kSection, GoToItemModules::KeyOf(GoToItemModules::Id::MapEntries), ConfigValueType::Boolean, "true",
		  "List buildings, points of interest, dead bodies, drones, map pins and other players." },
		{ GoToItemModules::kSection, GoToItemModules::KeyOf(GoToItemModules::Id::OreDeposits), ConfigValueType::Boolean, "true",
		  "List ore deposits." },
#endif
		{ GoToItemModules::kSection, GoToItemModules::KeyOf(GoToItemModules::Id::PublicApi), ConfigValueType::Boolean, "true",
		  "Let other mods ask Go to Item to track things." },
		{ "Menu", "WindowKey", ConfigValueType::Keybind, "Shift+T", "Key to open (or close) the Go to Item window" },
		{ "Tracked", "Items", ConfigValueType::Hidden, "",
		  "The items tracked, as item keys separated by semicolons, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item1", ConfigValueType::Hidden, "", "The item tracked in slot 1, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item2", ConfigValueType::Hidden, "", "The item tracked in slot 2, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item3", ConfigValueType::Hidden, "", "The item tracked in slot 3, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item4", ConfigValueType::Hidden, "", "The item tracked in slot 4, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item5", ConfigValueType::Hidden, "", "The item tracked in slot 5, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item6", ConfigValueType::Hidden, "", "The item tracked in slot 6, tracked again at the next start (empty = none)" },
		{ "Tracked", "Item7", ConfigValueType::Hidden, "", "The item tracked in slot 7, tracked again at the next start (empty = none)" },
		{ "Tracked", "Targets", ConfigValueType::Hidden, "",
		  "Map and ore targets tracked, as kind:key pairs separated by semicolons (empty = none)" },
		{ "Tracked", "ColorOverrides", ConfigValueType::Hidden, "",
		  "Colours picked for items, as ItemKey=AARRGGBB pairs separated by semicolons (empty = none)" },
		{ "Window", "Width", ConfigValueType::Hidden, "0",
		  "Width of the Go to Item window after the player resized it (0 = the default width)" },
		{ "Window", "Height", ConfigValueType::Hidden, "0",
		  "Height of the Go to Item window after the player resized it (0 = fitted to its content)" },
	};

	/// CONFIG_ENTRIES as the loader takes them.
	static const ConfigSchema SCHEMA = { CONFIG_ENTRIES, sizeof(CONFIG_ENTRIES) / sizeof(ConfigEntry) };

	/// Keeps `self` for the other calls and declares SCHEMA to the loader. Call it before them.
	///
	/// @param self The plugin's handle. It must stay valid until the plugin shuts down.
	void Initialize(IPluginSelf* self);
	/// Whether the player has Go to Item turned on (General.Enabled).
	///
	/// @return The setting, or true before Initialize().
	bool IsEnabled();

	/// Copies the key combination that toggles the window, e.g. "Shift+T".
	///
	/// @param out  Receives the text. It gets "Shift+T" when the setting cannot be read or is empty.
	/// @param size Size of `out` in bytes. Nothing happens when `out` is null or `size` is not positive.
	void GetWindowKey(char* out, int size);

	/// @return The saved window width in pixels at the baseline font size, or 0 when there is none.
	int GetWindowWidth();
	/// Writes a new window width. The write is skipped when the value is the one last read or written,
	/// and for a negative value or before Initialize().
	void SaveWindowWidth(int width);

	/// Whether the window's height follows its content (Window.AutoHeight, default on), as last read or
	/// changed on the settings page. It reads no file, so it is safe to call every frame.
	bool GetAutoHeight();

	/// Reads Window.AutoHeight from the config again, for a loader that does not tell the plugin when the
	/// settings page changes it. Call it when the window opens.
	void RefreshAutoHeight();

	/// @return The saved window height in pixels at the baseline font size, or 0 when there is none (the
	///         window then fits its content).
	int GetWindowHeight();
	/// Writes a new window height, under the same rules as SaveWindowWidth().
	void SaveWindowHeight(int height);

	/// Hands the saved tracked items, targets and colour overrides to the state as quiet commands
	/// (restored, not written back), and applies the visible settings. Items stay even when the game has
	/// no source for them yet. Entries that do not parse are skipped.
	///
	/// @param state Receives the commands. They are applied on its next tick.
	/// @pre Initialize() has run; otherwise nothing happens.
	void Load(GoToItemState::State& state);

	/// Asks the loader to report settings page changes, so a change shows without a restart. A loader
	/// that cannot report them applies a change at the next start. Load() applies the current values.
	///
	/// @param self The plugin's handle. Nothing happens when it, its hooks or its UI hooks are null.
	void RegisterLive(IPluginSelf* self);
	/// Stops the reports RegisterLive() asked for. Call it before the plugin unloads.
	void UnregisterLive(IPluginSelf* self);

	/// Writes what the state asked to persist: only the values that differ from the last write. While Go
	/// to Item is off nothing is written; the state keeps the request and hands it out again.
	///
	/// @param data The tracked items, targets and colour overrides. A key holding '=' or ';' is left out,
	///             and so are items and overrides past the size limit of their setting.
	void Save(const GoToItemState::PersistData& data);
}