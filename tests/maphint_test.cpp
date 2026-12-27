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
	// The widget shows the modifier beside the icon: the text is only the action.
	CHECK(Label(ParseCombo("Ctrl+LeftMouseButton"), true) == "Track / Untrack");

	// It cannot: the text names the modifier and the click.
	CHECK(Label(ParseCombo("Ctrl+LeftMouseButton"), false) == "Ctrl + click: Track / Untrack");
	CHECK(Label(ParseCombo("Alt+RightMouseButton"), false) == "Alt + right-click: Track / Untrack");
	CHECK(Label(ParseCombo("Shift+MiddleMouseButton"), false) == "Shift + middle-click: Track / Untrack");
	CHECK(Label(ParseCombo("Ctrl+Shift+F5"), false) == "Ctrl+Shift + F5: Track / Untrack");

	// Nothing to name without a modifier.
	CHECK(Label(ParseCombo("LeftMouseButton"), false) == "Track / Untrack");
}

static void TestPickHintPanel()
{
	CHECK(PickHintPanel({ "HorizontalBox" }) == 0);
	CHECK(PickHintPanel({ "Overlay", "VerticalBox", "HorizontalBox" }) == 1);
	CHECK(PickHintPanel({ "Overlay", "SizeBox", "HorizontalBox" }) == 2);
	// Too far up, or none.
	CHECK(PickHintPanel({ "Overlay", "SizeBox", "Border", "HorizontalBox" }) == -1);
	CHECK(PickHintPanel({ "Overlay", "CanvasPanel" }) == -1);
	CHECK(PickHintPanel({}) == -1);
}

static void TestMenuOnce()
{
	MenuOnce<int> once;

	// Nothing handled yet: due.
	CHECK(once.Due(1, false));
	once.Handled(1, true);

	// The same menu with its hint still there: not due again.
	CHECK(!once.Due(1, true));
	CHECK(!once.Due(1, true));

	// A new menu: due. A closed and reopened map is a new menu.
	CHECK(once.Due(2, true));

	// The hint was added to menu 1 and is gone while the menu stays: due.
	CHECK(once.Due(1, false));

	// A menu that could not take the hint is not retried every tick.
	once.Handled(2, false);
	CHECK(!once.Due(2, false));
	CHECK(once.Due(3, false));

	// Reset forgets the menu.
	once.Handled(3, true);
	CHECK(!once.Due(3, true));
	once.Reset();
	CHECK(once.Due(3, true));
}

int main()
{
	TestParse();
	TestLabel();
	TestPickHintPanel();
	TestMenuOnce();
	if (g_fail == 0) std::printf("maphint_test: all passed\n");
	return g_fail == 0 ? 0 : 1;
}
