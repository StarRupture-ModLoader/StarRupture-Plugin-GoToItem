/// @file
/// The key hint for the map click, in the game's own hint bar on the full map: the modifier and the mouse key, then
/// "Track / Untrack". The hint is one more of the game's own hint widgets, so it looks like them. It goes beside the
/// map's other hints, in the first horizontal or vertical box above them, or at the bottom of the screen when there
/// is no such box.
/// The combo parsing and the once-per-menu bookkeeping carry no game types and are unit-tested outside the game.
/// The widget work is in gotoitem_maphint.cpp.
/// @note Client build only. Tick and Off run on the game thread. Shutdown may also run off it, and then only
///   forgets its references.
#pragma once

#include <cctype>
#include <cstring>
#include <string>
#include <vector>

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

	/// The text of the hint. When the widget cannot show the modifier beside the icon, the label names it ("Ctrl +
	/// click: Track / Untrack") so it is not left out.
	/// @param modifierShown True when the widget shows the modifier itself.
	inline std::string Label(const Combo& combo, bool modifierShown)
	{
		if (modifierShown || combo.modifier.empty()) return kActionText;

		std::string key = combo.key;
		if (key == "LeftMouseButton")
			key = "click";
		else if (key == "RightMouseButton")
			key = "right-click";
		else if (key == "MiddleMouseButton")
			key = "middle-click";
		return combo.modifier + " + " + key + ": " + kActionText;
	}

	/// How far above a game hint the box for ours is looked for.
	constexpr int kMaxHintLevels = 3;

	/// Picks the panel our hint goes in.
	/// @param chain Class names of a game hint's parent, that parent's parent, and so on.
	/// @return The index of the first horizontal or vertical box within kMaxHintLevels, or -1 with none.
	inline int PickHintPanel(const std::vector<std::string>& chain)
	{
		for (int i = 0; i < kMaxHintLevels && i < static_cast<int>(chain.size()); ++i)
			if (chain[i] == "HorizontalBox" || chain[i] == "VerticalBox") return i;
		return -1;
	}

	/// Tracks the map menu last given its hint, so that each menu gets it only once.
	/// `Ref` is a weak menu reference, such as ObjectRef, that has == and a default value.
	/// @note Game thread only.
	template <class Ref>
	class MenuOnce
	{
	public:
		/// True when this menu still needs its hint: it is not the menu handled last, or the hint added to it is
		/// gone (the old menu's slot was reused by a new one).
		bool Due(const Ref& menu, bool hintAlive) const { return !m_has || !(m_menu == menu) || (m_added && !hintAlive); }

		/// Records that the menu has been looked at.
		/// @param added True when it now holds the hint.
		void Handled(const Ref& menu, bool added)
		{
			m_menu  = menu;
			m_has   = true;
			m_added = added;
		}

		/// Forgets the menu, so the next one seen is due.
		void Reset()
		{
			m_menu  = Ref();
			m_has   = false;
			m_added = false;
		}

	private:
		Ref  m_menu{};
		bool m_has   = false;
		bool m_added = false;
	};
}

namespace GoToItemMapHint
{
	/// While the full map is open: adds the hint to the map's hint bar, once per map menu. The caller calls it only
	/// while map click is on.
	/// @note Game thread only.
	void Tick();

	/// Map click is off or cannot work now: takes the hint out of its map menu and forgets it. With no map open it
	/// does nothing and keeps what it knows.
	/// @note Game thread only.
	void Off();

	/// Removes the hint when it safely can, and forgets the menu and the logging state.
	/// @param onGameThread False at process exit or an off-thread unload, when no UObject may be touched.
	void Shutdown(bool onGameThread);
}
