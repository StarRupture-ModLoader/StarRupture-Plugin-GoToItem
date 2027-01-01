/// @file
/// The key hint for the map click, on the full map: the click key, then "Track / Untrack", or over a machine what a
/// click on it would do ("Track" or "Untrack"). It is a row in the map's
/// key bar, built like the game's own rows. When that row cannot be shown, the map marks draw the same words over
/// the map instead (OverlayText). One log line per map open says which.
/// The combo parsing and the wording carry no game types and are unit-tested outside the game. The widget work is in
/// gotoitem_maphint.cpp.
/// @note Client build only. Tick, Off and OverlayText run on the game thread. Shutdown may also run off it, and
///   then only forgets its references.
#pragma once

#include "gotoitem_state.h"

#include <cctype>
#include <cstddef>
#include <cstring>
#include <string>

namespace GoToItemMapHint
{
	/// The hint's text, next to the key icon, while the cursor is on no machine.
	constexpr const char* kActionText  = "Track / Untrack";
	constexpr const char* kTrackText   = "Track";
	constexpr const char* kUntrackText = "Untrack";

	/// The hint's text for the cursor's spot: what a click there would do to a machine, else kActionText.
	inline const char* HoverText(bool overMachine, GoToItemState::ClickEffect effect)
	{
		if (!overMachine) return kActionText;
		using Effect = GoToItemState::ClickEffect;
		return effect == Effect::Track || effect == Effect::Tick ? kTrackText : kUntrackText;
	}

	/// What the hint's key cap shows for a key: a mouse picture, or the key's short name as text.
	enum class IconKind
	{
		MouseLeft,
		MouseRight,
		MouseMiddle,
		Text
	};

	/// @param key The game's key name, without modifiers.
	inline IconKind IconKindOf(const std::string& key)
	{
		if (key == "LeftMouseButton") return IconKind::MouseLeft;
		if (key == "RightMouseButton") return IconKind::MouseRight;
		if (key == "MiddleMouseButton") return IconKind::MouseMiddle;
		return IconKind::Text;
	}

	/// The key's name as short as a key cap takes it. The mouse buttons with pictures get a name too, for a game
	/// without the picture.
	/// @param key The game's key name, without modifiers.
	inline std::string KeyCapText(const std::string& key)
	{
		struct Short
		{
			const char* name;
			const char* cap;
		};
		// clang-format off
		constexpr Short kShort[] = {
			{ "LeftMouseButton", "LMB" }, { "RightMouseButton", "RMB" }, { "MiddleMouseButton", "MMB" },
			{ "ThumbMouseButton", "M4" }, { "ThumbMouseButton2", "M5" }, { "Escape", "Esc" }, { "SpaceBar", "Space" },
			{ "Zero", "0" }, { "One", "1" }, { "Two", "2" }, { "Three", "3" }, { "Four", "4" },
			{ "Five", "5" }, { "Six", "6" }, { "Seven", "7" }, { "Eight", "8" }, { "Nine", "9" },
		};
		// clang-format on
		for (const Short& s : kShort)
			if (key == s.name) return s.cap;
		return key;
	}

	/// A key combo in the loader's key name form ("Ctrl+LeftMouseButton"), split for the hint: the modifier words
	/// for the modifier slot, the key's game name for the icon.
	struct Combo
	{
		bool        valid = false; ///< true when the text parsed
		std::string modifier;      ///< "Ctrl", "Shift", "Alt" or several joined with "+"; empty for none
		std::string key;           ///< the game's key name, as written
	};

	namespace Detail
	{
		/// The text without leading and trailing white space.
		inline std::string Trim(const std::string& text)
		{
			size_t b = 0, e = text.size();
			while (b < e && std::isspace(static_cast<unsigned char>(text[b])))
				++b;
			while (e > b && std::isspace(static_cast<unsigned char>(text[e - 1])))
				--e;
			return text.substr(b, e - b);
		}

		/// True when the two texts are equal, ignoring case.
		inline bool EqualsNoCase(const std::string& a, const char* b)
		{
			const size_t n = std::strlen(b);
			if (a.size() != n) return false;
			for (size_t i = 0; i < n; ++i)
				if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
			return true;
		}

		/// The modifier as the game's hints write it ("control" gives "Ctrl"). Other words pass through unchanged.
		inline std::string ModifierWord(const std::string& token)
		{
			if (EqualsNoCase(token, "ctrl") || EqualsNoCase(token, "control")) return "Ctrl";
			if (EqualsNoCase(token, "shift")) return "Shift";
			if (EqualsNoCase(token, "alt")) return "Alt";
			return token;
		}
	}

	/// Splits "Mod+Mod+Key": the last token is the key and everything before it is a modifier. Tokens are trimmed.
	/// @return A combo with `valid` false for null or empty text, an empty token, or more than 8 tokens.
	inline Combo ParseCombo(const char* text)
	{
		Combo combo;
		if (!text) return combo;

		std::string       tokens[8];
		size_t            count = 0;
		const std::string all   = text;
		size_t            start = 0;
		for (;;)
		{
			const size_t      plus  = all.find('+', start);
			const std::string token = Detail::Trim(all.substr(start, plus == std::string::npos ? std::string::npos : plus - start));
			if (token.empty() || count == 8) return combo;
			tokens[count++] = token;
			if (plus == std::string::npos) break;
			start = plus + 1;
		}

		for (size_t i = 0; i + 1 < count; ++i)
			combo.modifier += (combo.modifier.empty() ? "" : "+") + Detail::ModifierWord(tokens[i]);
		combo.key   = tokens[count - 1];
		combo.valid = true;
		return combo;
	}

	/// The map click key when the setting is not usable, and the setting's default.
	constexpr const char* kDefaultClickKey = "RightMouseButton";

	/// The map click key in use.
	struct ClickKey
	{
		unsigned    generation = 0; ///< counts changes of the setting, so a cached copy knows it is old
		Combo       combo;          ///< the key and its modifiers, in the game's casing
		std::string name;           ///< the same as one combo string, as the loader's input calls take it
	};

	namespace Detail
	{
		/// The key names the loader takes, one for each EModKey.
		// clang-format off
		constexpr const char* kKeyNames[] = {
			"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
			"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
			"N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
			"Zero", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine",
			"Escape", "Tab", "CapsLock", "SpaceBar", "Enter", "BackSpace", "Delete", "Insert",
			"LeftShift", "RightShift", "LeftControl", "RightControl", "LeftAlt", "RightAlt",
			"Up", "Down", "Left", "Right", "Home", "End", "PageUp", "PageDown",
			"Tilde", "Hyphen", "Equals", "LeftBracket", "RightBracket", "Backslash",
			"Semicolon", "Apostrophe", "Comma", "Period", "Slash",
			"NumPadZero", "NumPadOne", "NumPadTwo", "NumPadThree", "NumPadFour",
			"NumPadFive", "NumPadSix", "NumPadSeven", "NumPadEight", "NumPadNine",
			"Add", "Subtract", "Multiply", "Divide", "Decimal",
			"LeftMouseButton", "RightMouseButton", "MiddleMouseButton",
			"ThumbMouseButton", "ThumbMouseButton2",
		};
		// clang-format on

		/// True when every "+" separated word is Ctrl, Shift or Alt.
		inline bool KnownModifiers(const std::string& modifier)
		{
			for (size_t start = 0; start < modifier.size();)
			{
				size_t plus = modifier.find('+', start);
				if (plus == std::string::npos) plus = modifier.size();
				const std::string word = modifier.substr(start, plus - start);
				if (word != "Ctrl" && word != "Shift" && word != "Alt") return false;
				start = plus + 1;
			}
			return true;
		}
	}

	/// Turns the setting's text into a key the loader knows, in any case. Text that is empty, does not parse, or
	/// names a key or a modifier the loader does not have gives kDefaultClickKey.
	/// @param fellBack Set to true when the default was used instead of the text.
	inline ClickKey ResolveClickKey(const char* text, bool* fellBack)
	{
		ClickKey key;
		key.combo = ParseCombo(text);
		if (key.combo.valid && Detail::KnownModifiers(key.combo.modifier))
		{
			for (const char* name : Detail::kKeyNames)
			{
				if (!Detail::EqualsNoCase(key.combo.key, name)) continue;
				key.combo.key = name;
				key.name      = key.combo.modifier.empty() ? key.combo.key : key.combo.modifier + "+" + key.combo.key;
				*fellBack     = false;
				return key;
			}
		}
		key.combo = ParseCombo(kDefaultClickKey);
		key.name  = kDefaultClickKey;
		*fellBack = true;
		return key;
	}

	/// The hint as one line of text, for drawing over the map: "Right-click: Track / Untrack", with any modifier
	/// first ("Ctrl + click: Track / Untrack").
	/// @param action The words after the key.
	inline std::string Label(const Combo& combo, const char* action = kActionText)
	{
		std::string key = combo.key;
		if (key == "LeftMouseButton")
			key = "click";
		else if (key == "RightMouseButton")
			key = "right-click";
		else if (key == "MiddleMouseButton")
			key = "middle-click";
		else if (key == "ThumbMouseButton")
			key = "mouse 4";
		else if (key == "ThumbMouseButton2")
			key = "mouse 5";
		if (!combo.modifier.empty()) return combo.modifier + " + " + key + ": " + action;
		if (!key.empty()) key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
		return key + ": " + action;
	}
}

namespace GoToItemMapHint
{
	/// While the full map is open: shows the hint, checking on each open that it is really on screen. With no map
	/// open it notes that the map closed. The caller calls it only while map click is on.
	/// @note Game thread only.
	void Tick();

	/// Map click is off or cannot work now: takes the hint out of its map menu and forgets it. With no map open it
	/// only notes that the map closed.
	/// @note Game thread only.
	void Off();

	/// Sets the hint's words: one of kActionText, kTrackText or kUntrackText. The row is written only on a change.
	/// @note Game thread only.
	void SetAction(const char* text);

	/// Whether this open shows the hint as text over the map because the row in the key bar cannot be shown.
	/// @param text Receives the words to draw when true.
	/// @note Game thread only.
	bool OverlayText(std::string* text);

	/// Removes the hint when it safely can, and forgets the menu and the logging state.
	/// @param onGameThread False at process exit or an off-thread unload, when no UObject may be touched.
	void Shutdown(bool onGameThread);
}
