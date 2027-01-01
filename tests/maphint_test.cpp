// Unit test for the map hint's pure parts (GoToItemMapHint in gotoitem_maphint.h), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\maphint_test.cpp /Fe:maphint_test.exe && maphint_test.exe

#include "gotoitem_maphint.h"

#include <cstdio>
#include <string>

using namespace GoToItemMapHint;

static int g_fail = 0;
#define CHECK(cond)                                                                                                                        \
	do                                                                                                                                     \
	{                                                                                                                                      \
		if (!(cond))                                                                                                                       \
		{                                                                                                                                  \
			++g_fail;                                                                                                                      \
			std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                            \
		}                                                                                                                                  \
	} while (0)

static void TestParse()
{
	Combo c = ParseCombo("Ctrl+LeftMouseButton");
	CHECK(c.valid && c.modifier == "Ctrl" && c.key == "LeftMouseButton");

	c = ParseCombo("Alt+LeftMouseButton");
	CHECK(c.valid && c.modifier == "Alt" && c.key == "LeftMouseButton");

	// The words are written the way the game's hints write them, whatever the case.
	c = ParseCombo("control+RightMouseButton");
	CHECK(c.valid && c.modifier == "Ctrl" && c.key == "RightMouseButton");
	c = ParseCombo("SHIFT+X");
	CHECK(c.valid && c.modifier == "Shift" && c.key == "X");

	// Several modifiers are joined; the last token is the key.
	c = ParseCombo("Ctrl+Shift+F5");
	CHECK(c.valid && c.modifier == "Ctrl+Shift" && c.key == "F5");

	// No modifier.
	c = ParseCombo("MiddleMouseButton");
	CHECK(c.valid && c.modifier.empty() && c.key == "MiddleMouseButton");

	// Spaces around a token are dropped.
	c = ParseCombo(" Ctrl + LeftMouseButton ");
	CHECK(c.valid && c.modifier == "Ctrl" && c.key == "LeftMouseButton");

	// Not a combo.
	CHECK(!ParseCombo(nullptr).valid);
	CHECK(!ParseCombo("").valid);
	CHECK(!ParseCombo("+").valid);
	CHECK(!ParseCombo("Ctrl+").valid);
	CHECK(!ParseCombo("+X").valid);
	CHECK(!ParseCombo("Ctrl++X").valid);
	CHECK(!ParseCombo("   ").valid);
	CHECK(!ParseCombo("A+B+C+D+E+F+G+H+I").valid); // more modifiers than any key has
}

static void TestLabel()
{
	// The click as it is: no modifier.
	const Combo right = ParseCombo("RightMouseButton");
	CHECK(right.valid && right.modifier.empty() && right.key == "RightMouseButton");
	CHECK(Label(right) == "Right-click: Track / Untrack");

	// A modifier comes first, and a mouse button is named as the click.
	CHECK(Label(ParseCombo("Ctrl+LeftMouseButton")) == "Ctrl + click: Track / Untrack");
	CHECK(Label(ParseCombo("Alt+RightMouseButton")) == "Alt + right-click: Track / Untrack");
	CHECK(Label(ParseCombo("Shift+MiddleMouseButton")) == "Shift + middle-click: Track / Untrack");
	CHECK(Label(ParseCombo("Ctrl+Shift+F5")) == "Ctrl+Shift + F5: Track / Untrack");
	CHECK(Label(ParseCombo("LeftMouseButton")) == "Click: Track / Untrack");
}

static void TestClickKey()
{
	bool     fellBack = true;
	ClickKey key      = ResolveClickKey(kDefaultClickKey, &fellBack);
	CHECK(!fellBack && key.name == "RightMouseButton" && key.combo.key == "RightMouseButton" && key.combo.modifier.empty());
	CHECK(Label(key.combo) == "Right-click: Track / Untrack");

	key = ResolveClickKey("MiddleMouseButton", &fellBack);
	CHECK(!fellBack && key.name == "MiddleMouseButton");
	CHECK(Label(key.combo) == "Middle-click: Track / Untrack");

	// The names come out in the game's casing, whatever the setting holds.
	key = ResolveClickKey(" control + rightmousebutton ", &fellBack);
	CHECK(!fellBack && key.name == "Ctrl+RightMouseButton" && key.combo.modifier == "Ctrl");
	CHECK(Label(key.combo) == "Ctrl + right-click: Track / Untrack");

	key = ResolveClickKey("t", &fellBack);
	CHECK(!fellBack && key.name == "T" && key.combo.key == "T");
	CHECK(Label(key.combo) == "T: Track / Untrack");

	key = ResolveClickKey("ThumbMouseButton", &fellBack);
	CHECK(!fellBack && Label(key.combo) == "Mouse 4: Track / Untrack");
	key = ResolveClickKey("Shift+ThumbMouseButton2", &fellBack);
	CHECK(!fellBack && Label(key.combo) == "Shift + mouse 5: Track / Untrack");

	// Empty, not a combo, an unknown key or an unknown modifier: the right mouse button.
	const char* bad[] = { "", "Ctrl+", "Banana", "Win+RightMouseButton", "Unknown", nullptr };
	for (const char* text : bad)
	{
		fellBack = false;
		key      = ResolveClickKey(text, &fellBack);
		CHECK(fellBack && key.name == "RightMouseButton" && key.combo.valid && key.combo.modifier.empty());
		CHECK(Label(key.combo) == "Right-click: Track / Untrack");
	}
}

static void TestKeyCap()
{
	CHECK(IconKindOf("LeftMouseButton") == IconKind::MouseLeft);
	CHECK(IconKindOf("RightMouseButton") == IconKind::MouseRight);
	CHECK(IconKindOf("MiddleMouseButton") == IconKind::MouseMiddle);
	CHECK(IconKindOf("F") == IconKind::Text);
	CHECK(IconKindOf("ThumbMouseButton") == IconKind::Text);

	// The cap shows the key alone; the modifier has its own slot.
	CHECK(KeyCapText(ParseCombo("F").key) == "F");
	CHECK(KeyCapText(ParseCombo("Ctrl+F").key) == "F");
	CHECK(KeyCapText("ThumbMouseButton") == "M4");
	CHECK(KeyCapText("ThumbMouseButton2") == "M5");
	CHECK(KeyCapText("Seven") == "7");
	CHECK(KeyCapText("RightMouseButton") == "RMB");
}

static void TestHoverText()
{
	using Effect = GoToItemState::ClickEffect;
	CHECK(std::string(HoverText(true, Effect::Track)) == "Track");
	CHECK(std::string(HoverText(true, Effect::Tick)) == "Track");
	CHECK(std::string(HoverText(true, Effect::Untick)) == "Untrack");
	CHECK(std::string(HoverText(true, Effect::Remove)) == "Untrack");
	CHECK(std::string(HoverText(false, Effect::Track)) == "Track / Untrack");
	CHECK(Label(ParseCombo("RightMouseButton"), kUntrackText) == "Right-click: Untrack");
}

int main()
{
	TestKeyCap();
	TestHoverText();
	TestParse();
	TestLabel();
	TestClickKey();
	if (g_fail == 0) std::printf("maphint_test: all passed\n");
	return g_fail == 0 ? 0 : 1;
}
