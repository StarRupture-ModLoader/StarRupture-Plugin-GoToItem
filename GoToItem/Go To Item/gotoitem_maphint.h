#pragma once

// The key hint for the map click, in the game's own hint bar on the full map: the
// modifier and the mouse key, then "Track / Untrack". The hint is one more of the
// game's own hint widgets in the panel the map's other hints sit in, so it looks like
// them. The parts below carry no game types and are unit-tested outside the game.
// Client build only; Tick, Off and Shutdown run on the game thread.

#include <cctype>
#include <cstring>
#include <string>

namespace GoToItemMapHint
{
	// The hint's text, next to the key icon.
	constexpr const char* kActionText = "Track / Untrack";

	// A key combo in the loader's key name form ("Ctrl+LeftMouseButton"), split for the
	// hint: the modifier words for the modifier slot, the key's game name for the icon.
	struct Combo
	{
		bool        valid = false;
		std::string modifier;   // "Ctrl", "Shift", "Alt" or several joined with "+"; empty for none
		std::string key;        // the game's key name, as written
	};

	namespace Detail
	{
		inline std::string Trim(const std::string& text)
		{
			size_t b = 0, e = text.size();
			while (b < e && std::isspace(static_cast<unsigned char>(text[b])))
				++b;
			while (e > b && std::isspace(static_cast<unsigned char>(text[e - 1])))
				--e;
			return text.substr(b, e - b);
		}

		inline bool EqualsNoCase(const std::string& a, const char* b)
		{
			const size_t n = std::strlen(b);
			if (a.size() != n)
				return false;
			for (size_t i = 0; i < n; ++i)
				if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
					return false;
			return true;
		}

		// The modifier as the game's hints write it.
		inline std::string ModifierWord(const std::string& token)
		{
			if (EqualsNoCase(token, "ctrl") || EqualsNoCase(token, "control"))
				return "Ctrl";
			if (EqualsNoCase(token, "shift"))
				return "Shift";
			if (EqualsNoCase(token, "alt"))
				return "Alt";
			return token;
		}
	}

	// Splits "Mod+Mod+Key": everything before the last '+' is a modifier, the last
	// token is the key. Not valid for an empty string, an empty token or no key.
	inline Combo ParseCombo(const char* text)
	{
		Combo combo;
		if (!text)
			return combo;

		std::string tokens[8];
		size_t count = 0;
		const std::string all = text;
		size_t start = 0;
		for (;;)
		{
			const size_t plus = all.find('+', start);
			const std::string token = Detail::Trim(all.substr(start, plus == std::string::npos ? std::string::npos : plus - start));
			if (token.empty() || count == 8)
				return combo;
			tokens[count++] = token;
			if (plus == std::string::npos)
				break;
			start = plus + 1;
		}

		for (size_t i = 0; i + 1 < count; ++i)
			combo.modifier += (combo.modifier.empty() ? "" : "+") + Detail::ModifierWord(tokens[i]);
		combo.key = tokens[count - 1];
		combo.valid = true;
		return combo;
	}

	// The label. When the widget cannot show the modifier beside the icon, the label
	// names it ("Ctrl + click: Track / Untrack") so the modifier is not left out.
	inline std::string Label(const Combo& combo, bool modifierShown)
	{
		if (modifierShown || combo.modifier.empty())
			return kActionText;

		std::string key = combo.key;
		if (key == "LeftMouseButton")
			key = "click";
		else if (key == "RightMouseButton")
			key = "right-click";
		else if (key == "MiddleMouseButton")
			key = "middle-click";
		return combo.modifier + " + " + key + ": " + kActionText;
	}

	// Add the hint once per menu instance. `Ref` is a weak reference (ObjectRef) with
	// default construction and ==. Due says whether the menu in front of us still needs
	// its hint: it is not the one handled, or the hint added to it is gone (the old
	// menu's slot was reused by a new one). Game thread only.
	template <class Ref>
	class MenuOnce
	{
	public:
		bool Due(const Ref& menu, bool hintAlive) const
		{
			return !m_has || !(m_menu == menu) || (m_added && !hintAlive);
		}

		// The menu has been looked at; `added` is true when it now holds the hint.
		void Handled(const Ref& menu, bool added)
		{
			m_menu = menu;
			m_has = true;
			m_added = added;
		}

		void Reset()
		{
			m_menu = Ref();
			m_has = false;
			m_added = false;
		}

	private:
		Ref  m_menu{};
		bool m_has = false;
		bool m_added = false;
	};
}

namespace GoToItemMapHint
{
	// Game thread. While the full map is open and map click is on: adds the hint to the
	// map's hint bar, once per map menu.
	void Tick();

	// Game thread. Map click is off or cannot work now: takes the hint out of its map
	// menu, if it is there, and forgets it. Nothing when no hint was added.
	void Off();

	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(bool onGameThread);
}
