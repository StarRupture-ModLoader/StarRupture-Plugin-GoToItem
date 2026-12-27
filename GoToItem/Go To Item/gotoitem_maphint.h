/// @file
/// The key hint for the map click, on the full map: the mouse key, then "Track / Untrack". It is a row in the map's
/// key bar, built like the game's own rows. When that row cannot be shown, the map marks draw the same words over
/// the map instead (OverlayText). One log line per map open says which.
/// The combo parsing and the wording carry no game types and are unit-tested outside the game. The widget work is in
/// gotoitem_maphint.cpp.
/// @note Client build only. Tick, Off and OverlayText run on the game thread. Shutdown may also run off it, and
///   then only forgets its references.
#pragma once

#include <cctype>
#include <cstring>
#include <string>

namespace GoToItemMapHint
{
	/// The hint's text, next to the key icon.
	constexpr const char* kActionText = "Track / Untrack";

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

	/// The hint as one line of text, for drawing over the map: "Right-click: Track / Untrack", with any modifier
	/// first ("Ctrl + click: Track / Untrack").
	inline std::string Label(const Combo& combo)
	{
		std::string key = combo.key;
		if (key == "LeftMouseButton")
			key = "click";
		else if (key == "RightMouseButton")
			key = "right-click";
		else if (key == "MiddleMouseButton")
			key = "middle-click";
		if (!combo.modifier.empty()) return combo.modifier + " + " + key + ": " + kActionText;
		if (!key.empty()) key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
		return key + ": " + kActionText;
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

	/// Whether this open shows the hint as text over the map because the row in the key bar cannot be shown.
	/// @param text Receives the words to draw when true.
	/// @note Game thread only.
	bool OverlayText(std::string* text);

	/// Removes the hint when it safely can, and forgets the menu and the logging state.
	/// @param onGameThread False at process exit or an off-thread unload, when no UObject may be touched.
	void Shutdown(bool onGameThread);
}
