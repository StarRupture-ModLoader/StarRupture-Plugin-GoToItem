/// @file
/// Reads and writes the settings declared in gotoitem_config.h. It remembers what was last written so
/// a save touches only the values that changed, and applies the visible settings to the state and the
/// screen locators, at start and when the settings page changes one.

#include "gotoitem_config.h"
#include "gotoitem_fields.h"
#include "gotoitem_pins.h"
#include "gotoitem_pins_math.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace GoToItemConfig
{
	static IPluginSelf* s_self = nullptr;

	// What was last written, so a save writes only the values that changed.
	struct Written
	{
		bool        known = false;
		std::string value;
	};
	static Written s_itemsWritten[GOTOITEM_MAX_TRACKED_ITEMS]; // Tracked.Item1..7, the older form
	static Written s_itemListWritten;
	static Written s_targetsWritten;
	static Written s_overridesWritten;

	// The window width as last read or written (-1 = not yet).
	static int s_widthWritten  = -1;
	static int s_heightWritten = -1;

	// Window.AutoHeight, set at start and by the settings page, read by the window each frame.
	static std::atomic<bool> s_autoHeight{ true };

	// The map click key, set at start and by the settings page, read by the game and render threads.
	static std::mutex                s_clickLock;
	static GoToItemMapHint::ClickKey s_clickKey;          // under s_clickLock
	static std::string               s_clickText;         // under s_clickLock: the setting s_clickKey came from
	static std::atomic<unsigned>     s_clickChanges{ 0 }; // s_clickKey.generation, readable without the lock

	/// Takes a new value of Menu.MapClickKey, and logs one warning when it is not usable. The same text again
	/// does nothing.
	static void SetMapClickKey(const char* text)
	{
		bool        fellBack = false;
		std::string name;
		{
			std::lock_guard<std::mutex> guard(s_clickLock);
			if (s_clickKey.generation != 0 && s_clickText == text) return;
			GoToItemMapHint::ClickKey key = GoToItemMapHint::ResolveClickKey(text, &fellBack);
			key.generation                = s_clickKey.generation + 1;
			name                          = key.name;
			s_clickKey                    = std::move(key);
			s_clickText                   = text;
			s_clickChanges                = s_clickKey.generation;
		}
		if (fellBack) LOG_WARN("Map click key \"%s\" is not a key the loader knows; using %s", text, name.c_str());
	}

	/// See gotoitem_config.h.
	bool RefreshMapClickKey(GoToItemMapHint::ClickKey& key)
	{
		if (key.generation != 0 && key.generation == s_clickChanges) return false;
		std::lock_guard<std::mutex> guard(s_clickLock);
		if (s_clickKey.generation == 0) return false;
		key = s_clickKey;
		return true;
	}

	/// @return True for "true" or "yes" in any case, or "1".
	static bool ParseBool(const char* text)
	{
		return _stricmp(text, "true") == 0 || _stricmp(text, "yes") == 0 || strcmp(text, "1") == 0;
	}

	/// Writes one Tracked value unless it is the one already written.
	///
	/// @pre Initialize() has run with a handle.
	static void WriteIfChanged(Written& last, const char* name, const std::string& value)
	{
		if (last.known && last.value == value) return;
		s_self->config->WriteString(s_self, "Tracked", name, value.c_str());
		last.known = true;
		last.value = value;
	}

	/// Item keys are game asset names; one holding a separator could not be read back.
	///
	/// @return True when `key` is not empty and holds neither '=' nor ';'.
	static bool Storable(const std::string& key)
	{
		return !key.empty() && key.find_first_of("=;") == std::string::npos;
	}

	/// Applies the visible settings from the config: fog hiding to `state`, the locator size, the
	/// window's auto height and the map click key. A few lookups, so never call it per frame. Nothing happens before
	/// Initialize().
	static void ApplySettings(GoToItemState::State& state)
	{
		if (!s_self) return;
		state.SetHideFogged(s_self->config->ReadBool(s_self, "General", "HideLocationsInFog", true));
		GoToItemPins::SetTrackerPercent(
			s_self->config->ReadInt(s_self, "General", "TrackerSize", GoToItemPinsMath::kTrackerPercentDefault));
		s_autoHeight = s_self->config->ReadBool(s_self, "Window", "AutoHeight", true);

		char clickKey[64] = "";
		if (!s_self->config->ReadString(s_self, "Menu", "MapClickKey", clickKey, sizeof(clickKey), GoToItemMapHint::kDefaultClickKey))
			clickKey[0] = '\0';
		SetMapClickKey(clickKey);
	}

	/// The loader's callback for a settings page change. It takes the value from the callback's text, not
	/// the file, and ignores sections and keys it does not apply live.
	static void OnConfigChanged(const char* section, const char* key, const char* newValue)
	{
		if (!section || !key || !newValue) return;
		if (_stricmp(section, "Window") == 0)
		{
			if (_stricmp(key, "AutoHeight") == 0) s_autoHeight = ParseBool(newValue);
			return;
		}
		if (_stricmp(section, "Menu") == 0)
		{
			if (_stricmp(key, "MapClickKey") == 0) SetMapClickKey(newValue);
			return;
		}
		if (_stricmp(section, "General") != 0) return;
		if (_stricmp(key, "HideLocationsInFog") == 0)
		{
			GoToItemState::Instance().SetHideFogged(ParseBool(newValue));
		}
		else if (_stricmp(key, "TrackerSize") == 0)
		{
			GoToItemPins::SetTrackerPercent(atoi(newValue));
		}
	}

	/// Registers OnConfigChanged() with the loader, where the loader has UI hooks.
	void RegisterLive(IPluginSelf* self)
	{
		if (self && self->hooks && self->hooks->UI) self->hooks->UI->RegisterOnConfigChanged(self, &OnConfigChanged);
	}

	/// Unregisters OnConfigChanged(), where the loader has UI hooks.
	void UnregisterLive(IPluginSelf* self)
	{
		if (self && self->hooks && self->hooks->UI) self->hooks->UI->UnregisterOnConfigChanged(self, &OnConfigChanged);
	}

	/// Stores the handle and registers the schema.
	void Initialize(IPluginSelf* self)
	{
		s_self = self;
		if (s_self) s_self->config->InitializeFromSchema(s_self, &SCHEMA);
	}

	/// Reads General.Enabled; true when there is no handle yet.
	bool IsEnabled()
	{
		return s_self ? s_self->config->ReadBool(s_self, "General", "Enabled", true) : true;
	}

	/// Reads Menu.WindowKey, falling back to "Shift+T".
	void GetWindowKey(char* out, int size)
	{
		if (!out || size <= 0) return;
		out[0] = '\0';
		if (!s_self || !s_self->config->ReadString(s_self, "Menu", "WindowKey", out, size, "Shift+T") || !out[0])
			snprintf(out, static_cast<size_t>(size), "Shift+T");
	}

	/// Reads Window.Width and remembers it, so saving the same value writes nothing. A negative value
	/// comes back as 0.
	int GetWindowWidth()
	{
		if (!s_self) return 0;
		const int width = s_self->config->ReadInt(s_self, "Window", "Width", 0);
		s_widthWritten  = width;
		return width > 0 ? width : 0;
	}

	/// Writes Window.Width when it differs from the value last read or written.
	void SaveWindowWidth(int width)
	{
		if (!s_self || width < 0 || width == s_widthWritten) return;
		s_self->config->WriteInt(s_self, "Window", "Width", width);
		s_widthWritten = width;
	}

	/// Returns the cached Window.AutoHeight.
	bool GetAutoHeight()
	{
		return s_autoHeight;
	}

	/// Refreshes the cached Window.AutoHeight from the config.
	void RefreshAutoHeight()
	{
		if (s_self) s_autoHeight = s_self->config->ReadBool(s_self, "Window", "AutoHeight", true);
	}

	/// Reads Window.Height and remembers it, so saving the same value writes nothing. A negative value
	/// comes back as 0.
	int GetWindowHeight()
	{
		if (!s_self) return 0;
		const int height = s_self->config->ReadInt(s_self, "Window", "Height", 0);
		s_heightWritten  = height;
		return height > 0 ? height : 0;
	}

	/// Writes Window.Height when it differs from the value last read or written.
	void SaveWindowHeight(int height)
	{
		if (!s_self || height < 0 || height == s_heightWritten) return;
		s_self->config->WriteInt(s_self, "Window", "Height", height);
		s_heightWritten = height;
	}

	/// Submits the saved items, then the MAP and ORE targets, then (after the visible settings) the
	/// colour overrides. It reads into static buffers, so two calls must not overlap.
	void Load(GoToItemState::State& state)
	{
		if (!s_self) return;

		// The items: Tracked.Items, or the older Tracked.Item1..7 when that is empty.
		std::vector<std::string> items;
		static char              list[16384];
		list[0] = '\0';
		if (s_self->config->ReadString(s_self, "Tracked", "Items", list, sizeof(list), "") && list[0])
		{
			const char* p = list;
			while (*p)
			{
				const char* end = p;
				while (*end && *end != ';')
					++end;
				if (end > p) items.emplace_back(p, end);
				p = *end ? end + 1 : end;
			}
		}
		else
		{
			for (int slot = 1; slot <= GOTOITEM_MAX_TRACKED_ITEMS; ++slot)
			{
				char name[16];
				snprintf(name, sizeof(name), "Item%d", slot);
				char key[GOTOITEM_KEY_CHARS] = {};
				if (s_self->config->ReadString(s_self, "Tracked", name, key, sizeof(key), "") && key[0]) items.push_back(key);
			}
		}
		for (const std::string& item : items)
		{
			GoToItemState::Command command;
			command.type    = GoToItemState::CommandType::Track;
			command.itemKey = item;
			command.quiet   = true;
			state.Submit(command);
		}

		// MAP and ORE targets, after the items. A part that is not valid is skipped.
		static char targets[8192];
		targets[0] = '\0';
		if (s_self->config->ReadString(s_self, "Tracked", "Targets", targets, sizeof(targets), ""))
		{
			std::vector<GoToItemState::TargetRef> parsed;
			GoToItemState::ParseTargets(targets, parsed);
			for (const GoToItemState::TargetRef& target : parsed)
			{
				GoToItemState::Command command;
				command.type    = GoToItemState::CommandType::Track;
				command.kind    = target.kind;
				command.itemKey = target.key;
				command.world   = target.world;
				command.quiet   = true;
				state.Submit(command);
			}
		}

		ApplySettings(state);

		static char overrides[8192];
		overrides[0] = '\0';
		if (!s_self->config->ReadString(s_self, "Tracked", "ColorOverrides", overrides, sizeof(overrides), "")) return;

		const char* p = overrides;
		while (*p)
		{
			const char* end = p;
			while (*end && *end != ';')
				++end;
			const std::string pair(p, end);
			p = *end ? end + 1 : end;

			const size_t eq = pair.rfind('=');
			if (eq == std::string::npos || eq == 0 || eq + 1 >= pair.size()) continue;

			char*               parsedEnd = nullptr;
			const unsigned long rgba      = strtoul(pair.c_str() + eq + 1, &parsedEnd, 16);
			if (!parsedEnd || *parsedEnd || rgba == 0) continue;

			GoToItemState::Command command;
			command.type      = GoToItemState::CommandType::SetColor;
			command.itemKey   = pair.substr(0, eq);
			command.colorRgba = static_cast<uint32_t>(rgba);
			command.quiet     = true;
			state.Submit(command);
		}
	}

	/// Builds the three Tracked strings and writes the ones that changed. Items are capped at 16000
	/// characters and overrides at 8000; an entry that would pass the cap is left out.
	void Save(const GoToItemState::PersistData& data)
	{
		// Nothing is written while GoToItem is off, and only values that changed are.
		// A write skipped because it went off meanwhile is kept for when it is on again.
		if (!s_self) return;
		if (!GoToItemFields::AnyFeatureOn())
		{
			GoToItemState::Instance().RestorePersist();
			return;
		}

		std::string items;
		for (const std::string& item : data.tracked)
		{
			if (!Storable(item) || items.size() + item.size() + 1 > 16000) continue;
			if (!items.empty()) items += ';';
			items += item;
		}
		WriteIfChanged(s_itemListWritten, "Items", items);
		// The older per-slot values are read once and then kept empty.
		for (int slot = 1; slot <= GOTOITEM_MAX_TRACKED_ITEMS; ++slot)
		{
			char name[16];
			snprintf(name, sizeof(name), "Item%d", slot);
			WriteIfChanged(s_itemsWritten[slot - 1], name, std::string());
		}
		WriteIfChanged(s_targetsWritten, "Targets", GoToItemState::FormatTargets(data.targets));

		std::string overrides;
		for (const GoToItemState::ColorOverride& o : data.overrides)
		{
			if (!Storable(o.itemKey) || overrides.size() + o.itemKey.size() + 11 > 8000) continue;
			char hex[16];
			snprintf(hex, sizeof(hex), "=%08X", o.colorRgba);
			if (!overrides.empty()) overrides += ';';
			overrides += o.itemKey;
			overrides += hex;
		}
		WriteIfChanged(s_overridesWritten, "ColorOverrides", overrides);
	}
}