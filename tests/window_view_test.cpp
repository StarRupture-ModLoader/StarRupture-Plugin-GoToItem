// Unit test for the search window's plain logic (gotoitem_window_view), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<sdk>\include /I"GoToItem\Go To Item" tests\window_view_test.cpp "GoToItem\Go To Item\gotoitem_window_view.cpp" /Fe:window_view_test.exe && window_view_test.exe

#include "gotoitem_window_view.h"
#include "gotoitem_browse_match.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace GoToItemWindowView;
using namespace GoToItemBrowseMatch;

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static void Add(Model& model, uint32_t kind, const char* key, const char* name)
{
	BrowseRow row;
	row.kind = kind;
	row.key = key;
	row.name = name;
	row.lowerName = name;
	for (char& c : row.lowerName)
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c - 'A' + 'a');
	row.hint = KindHint(kind, key);
	row.lowerHint = ToLower(row.hint);
	model.rows.push_back(row);
}

// A stand-in for the ImGui calls the "Tracking N" heading and its Untrack all popup make.
// It records every call and answers the clicks the test arms.
namespace
{
	std::vector<std::string> g_calls;
	bool g_popupOpen = false;
	bool g_clickSmall = false, g_clickYes = false, g_clickNo = false;

	void MockText(const char* t) { g_calls.push_back(std::string("Text:") + t); }
	void MockSeparatorText(const char* t) { g_calls.push_back(std::string("SeparatorText:") + t); }
	void MockSeparator() { g_calls.push_back("Separator"); }
	void MockSameLine(float, float) { g_calls.push_back("SameLine"); }
	bool MockSmallButton(const char* t) { g_calls.push_back(std::string("SmallButton:") + t); return g_clickSmall; }
	bool MockButton(const char* t)
	{
		g_calls.push_back(std::string("Button:") + t);
		return (std::strcmp(t, "Yes") == 0 && g_clickYes) || (std::strcmp(t, "No") == 0 && g_clickNo);
	}
	void MockOpenPopup(const char*, int) { g_calls.push_back("OpenPopup"); g_popupOpen = true; }
	bool MockBeginPopupModal(const char*, bool*, int) { return g_popupOpen; }
	void MockCloseCurrentPopup() { g_calls.push_back("ClosePopup"); g_popupOpen = false; }
	void MockEndPopup() {}

	bool Has(const char* call) { for (const std::string& c : g_calls) if (c == call) return true; return false; }

	// One frame of the heading; clicks are one-shot.
	void Frame(IModLoaderImGui& imgui, const Model& model, State& state)
	{
		g_calls.clear();
		DrawTrackingHeading(&imgui, model, state);
		g_clickSmall = g_clickYes = g_clickNo = false;
	}

	std::vector<std::string> g_untracked;
	int32_t MockUntrack(uint32_t kind, const char* key)
	{
		g_untracked.push_back(std::to_string(kind) + ":" + key);
		return std::strcmp(key, "poi.Fails") == 0 ? -1 : 0;
	}
}

int main()
{
	CHECK(ScrollHeight(0.0f, 300.0f) == 300.0f);          // not measured yet: the most
	CHECK(ScrollHeight(120.0f, 300.0f) == 120.0f);        // short list: no scrolling
	CHECK(ScrollHeight(900.0f, 300.0f) == 300.0f);        // long list: capped, it scrolls

	CHECK(KindHint(kKindItem, "Item_Fuel").empty());
	CHECK(KindHint(kKindMap, "poi.Cave") == "Point of interest");
	CHECK(KindHint(kKindMap, "building.BaseCore") == "Building");
	CHECK(KindHint(kKindMap, "player") == "Player");
	CHECK(KindHint(kKindOre, "ore.Titanium") == "Ore");

	// The dim text: an item's stations win, a map entry or ore with none keeps its kind's word.
	CHECK(RowHint(kKindItem, "Item_Fuel", "Furnace (Tier 1), Smelter") == "Furnace (Tier 1), Smelter");
	CHECK(RowHint(kKindItem, "Item_Fuel", "").empty());
	CHECK(RowHint(kKindMap, "poi.Cave", "") == "Point of interest");
	CHECK(RowHint(kKindOre, "ore.Titanium", "") == "Ore");

	// A source is a pick when the API flags it SELECTED (bit 1); NEAREST (bit 0) alone is not.
	CHECK(IsPicked(2u));
	CHECK(IsPicked(3u));
	CHECK(!IsPicked(0u));
	CHECK(!IsPicked(1u));

	Model model;
	model.rowsVersion = 1;
	Add(model, kKindItem, "Item_Fuel", "Fuel Canister");
	Add(model, kKindItem, "Item_Wire", "Copper Wire");
	Add(model, kKindMap, "poi.Cave", "Cave");
	Add(model, kKindOre, "ore.Titanium", "Titanium Ore");

	State state;
	CHECK(UpdateMatches(model, state, ""));
	CHECK(state.matches.size() == 4);
	CHECK(!UpdateMatches(model, state, ""));            // unchanged: nothing rebuilt

	CHECK(UpdateMatches(model, state, "WIRE"));         // case-insensitive, on a new text
	CHECK(state.matches.size() == 1 && state.matches[0] == 1);

	// The cap: the list is full once it holds maxTracked trackers.
	model.maxTracked = 2;
	CHECK(!Full(model));
	model.tracked.resize(2);
	CHECK(Full(model));
	model.tracked.clear();

	// What the cap counts: a target with no picks is 1, each pick is 1, a place (no picks) is 1.
	{
		Model m;
		m.maxTracked = 4;
		CHECK(TrackingCount(m) == 0);
		auto source = [](uint64_t key, bool picked) { SourceRow s; s.key = key; s.picked = picked; return s; };

		TrackedRow nearest;                              // no picks: nearest mode
		nearest.sources = { source(1, false), source(2, false) };
		TrackedRow two;                                  // two picks, one source not picked
		two.sources = { source(3, true), source(4, false), source(5, true) };
		TrackedRow place;                                // a place has no sources and no picks
		place.kind = 3;
		CHECK(PickCount(nearest) == 0 && PickCount(two) == 2 && PickCount(place) == 0);

		m.tracked = { nearest };
		CHECK(TrackingCount(m) == 1);
		m.tracked = { nearest, two };
		CHECK(TrackingCount(m) == 3);
		m.tracked = { nearest, two, place };
		CHECK(TrackingCount(m) == 4);                    // at the cap of 4

		CHECK(Full(m));

		// Below the cap the list is not full.
		m.tracked = { nearest, two };
		CHECK(!Full(m));

		// The cap of 64 is the default.
		CHECK(Model().maxTracked == 64);
	}

	// A message about the last click goes when the filter text changes, not before.
	state.status = "You're tracking 7 already. Untrack one first.";
	CHECK(!UpdateMatches(model, state, "WIRE"));
	CHECK(!state.status.empty());
	CHECK(UpdateMatches(model, state, "WIRE x"));
	CHECK(state.status.empty());
	CHECK(UpdateMatches(model, state, "WIRE"));

	CHECK(UpdateMatches(model, state, "point"));        // the kind hint matches too
	CHECK(state.matches.size() == 1 && state.matches[0] == 2);

	CHECK(UpdateMatches(model, state, "zzz"));
	CHECK(state.matches.empty());

	model.rowsVersion = 2;                              // new rows: rebuilt for the same text
	CHECK(UpdateMatches(model, state, "zzz"));

	// The order the window lists: map entries, then ore, then items, each by name; a
	// search keeps that order among its matches.
	{
		Model m;
		m.rowsVersion = 1;
		Add(m, kKindItem, "Item_Wire", "Copper Wire");
		Add(m, kKindOre, "ore.Titanium", "Titanium Ore");
		Add(m, kKindItem, "Item_Fuel", "Fuel Canister");
		Add(m, kKindMap, "poi.Cave", "Cave");
		Add(m, kKindMap, "building.BaseCore", "Base Core");
		Add(m, kKindOre, "ore.Copper", "Copper Ore");
		SortRows(m.rows);
		const char* want[] = { "building.BaseCore", "poi.Cave", "ore.Copper", "ore.Titanium", "Item_Wire", "Item_Fuel" };
		CHECK(m.rows.size() == 6);
		for (size_t i = 0; i < m.rows.size() && i < 6; ++i)
			CHECK(m.rows[i].key == want[i]);

		State s;
		CHECK(UpdateMatches(m, s, ""));                  // empty search: places and ore first, then the items
		CHECK(s.matches.size() == 6 && m.rows[s.matches[0]].kind == kKindMap && m.rows[s.matches[5]].kind == kKindItem);
		CHECK(UpdateMatches(m, s, "copper"));            // search: ore before the item
		CHECK(s.matches.size() == 2 && m.rows[s.matches[0]].key == "ore.Copper" && m.rows[s.matches[1]].key == "Item_Wire");
		CHECK(UpdateMatches(m, s, "ca"));                // "Cave" and "Fuel Canister": place before item
		CHECK(s.matches.size() == 2 && m.rows[s.matches[0]].key == "poi.Cave" && m.rows[s.matches[1]].key == "Item_Fuel");
	}

	// The search order: by how well the name fits, then the list's own order. The rows and
	// the answers are the same as api_test's SearchRows test, so the window and the API agree.
	{
		Model m;
		m.rowsVersion = 1;
		Add(m, kKindItem, "Battery", "Battery");
		Add(m, kKindItem, "Blueprint", "Blueprint - Pressure Power Generator");
		Add(m, kKindItem, "Pressure", "Pressure Tank");
		Add(m, kKindItem, "Titanium", "Titanium Bar");
		Add(m, kKindItem, "Standard", "Standard Ammo");
		Add(m, kKindItem, "Heat", "Heat Resistant Sheet");
		Add(m, kKindItem, "Ion", "Ion Stabilizer");
		Add(m, kKindItem, "Anti", "Anti-Radiation Covers");
		Add(m, kKindItem, "Antidote", "Antidote Fluid");
		Add(m, kKindItem, "Ion2", "Ion");
		// the stations, as the hint of the rows that name no match themselves
		auto hint = [&m](const char* key, const char* text) {
			for (BrowseRow& r : m.rows)
				if (r.key == key) { r.hint = text; r.lowerHint = ToLower(text); }
		};
		hint("Battery", "Mega Press");
		hint("Antidote", "Food Station");
		hint("Heat", "Mega Press");
		hint("Titanium", "Smelter");
		hint("Pressure", "Fabricator");
		SortRows(m.rows);

		State s;
		auto order = [&](const char* filter) {
			UpdateMatches(m, s, filter);
			std::string keys;
			for (uint32_t i : s.matches)
				keys += m.rows[i].key + " ";
			return keys;
		};
		CHECK(order("pre") == "Pressure Blueprint Battery Heat ");            // name first, then a name word; Battery and Heat only by their station
		CHECK(order("ion") == "Ion2 Ion Anti Antidote ");                     // exact, starts, inside a word, station only
		CHECK(order("tan") == "Pressure Heat Standard Titanium ");            // a word start before the inside-a-word names, each by name
		CHECK(order("TAN") == order("tan"));
		CHECK(order("ti bar") == "Titanium ");                                // every word must match
		CHECK(order("bar ti") == "Titanium ");
		CHECK(order("ti smelt") == "Titanium ");                              // a word may match the station
		CHECK(order("ti zzz").empty());
		CHECK(order("  ti   bar ") == "Titanium ");                           // extra spaces do not matter
		CHECK(order("titanium bar") == "Titanium ");
		CHECK(order("blueprint - pre") == "Blueprint ");                      // punctuation inside the text
		CHECK(order("mega press") == "Battery Heat ");                        // a hint of two words
		CHECK(order("pressure t") == "Pressure Blueprint ");
		CHECK(order("ion ") == "Ion2 Ion Anti Antidote ");                    // a trailing space finds "Ion" and "Ion Stabilizer" as before
		CHECK(order("-") == "Blueprint Anti ");                               // "-" is in the name: a plain substring still matches
	}

	// What matched before still matches: the text as one string in the name or the hint.
	{
		CHECK(TierOf("iron plate", "smelter", Query("n pla")) != kNoMatch);
		CHECK(TierOf("iron plate", "smelter", Query("smelt")) != kNoMatch);
		CHECK(TierOf("iron plate", "point of interest", Query("of int")) != kNoMatch);
		CHECK(TierOf("iron plate", "", Query(" ")) != kNoMatch);                               // a lone space is in the name
		CHECK(TierOf("ironplate", "", Query(" ")) == kNoMatch);
		CHECK(TierOf("a", "", Query("")) != kNoMatch);
		CHECK(TierOf("iron plate", "smelter", Query("plate smelt x")) == kNoMatch);
		// the weakest word sets the tier
		const Query q("ti bar");
		CHECK(TierOf("titanium bar", "", q) == kWordStarts);
		CHECK(TierOf("a utitanium bar", "", q) == kInsideWord);
		CHECK(TierOf("tin", "foo", q) == kNoMatch);
		CHECK(TierOf("titanium", "bar", q) == kHintOnly);
		CHECK(TierOf("titanium bar", "", Query("titanium bar")) == kNameIs);
		CHECK(TierOf("blueprint - pressure", "", Query("pre")) == kWordStarts);
		CHECK(TierOf("p#re", "", Query("re")) == kWordStarts);
		CHECK(TierOf("a(re", "", Query("re")) == kWordStarts);
		CHECK(TierOf("a/re", "", Query("re")) == kWordStarts);
		CHECK(TierOf("a,re", "", Query("re")) == kWordStarts);
		CHECK(TierOf("a.re", "", Query("re")) == kWordStarts);
		CHECK(TierOf("are", "", Query("re")) == kInsideWord);
		CHECK(TierOf("caf\xC3\xA9re", "", Query("re")) == kInsideWord);   // a multi-byte letter does not end a word
	}

	// The window width: the default, a saved one, the clamps and the font scale.
	{
		CHECK(WindowWidth(0.0f, 1.0f, 1920.0f) == kDefaultWidth);
		CHECK(WindowWidth(600.0f, 1.0f, 1920.0f) == 600.0f);
		CHECK(WindowWidth(100.0f, 1.0f, 1920.0f) == kMinWidth);        // never narrower than the minimum
		CHECK(WindowWidth(5000.0f, 1.0f, 1280.0f) == 1280.0f);         // never wider than the display
		CHECK(WindowWidth(0.0f, 2.0f, 1920.0f) == kDefaultWidth * 2.0f);
		CHECK(WindowWidth(600.0f, 1.5f, 1920.0f) == 900.0f);
		CHECK(WindowWidth(100.0f, 2.0f, 1920.0f) == kMinWidth * 2.0f);
		CHECK(WindowWidth(0.0f, 2.0f, 500.0f) == kMinWidth * 2.0f);    // a tiny display never goes under the minimum
		CHECK(WidthToSave(600.0f, 1.0f) == 600);
		CHECK(WidthToSave(900.0f, 1.5f) == 600);
		CHECK(WidthToSave(WindowWidth(600.0f, 2.0f, 1920.0f), 2.0f) == 600);   // the round trip
	}

	// The window's height: asks ImGui for a fit (0) only while the content changes, so a drag
	// on the edge is never blocked by a fit that is running every frame.
	{
		HeightFit fit;
		CHECK(fit.Hint(1.0f, 1080.0f) == 0.0f);                       // the first frames fit
		fit.EndFrame(300.0f, 340.0f);
		CHECK(fit.Hint(1.0f, 1080.0f) == 0.0f);
		fit.EndFrame(300.0f, 352.0f);
		CHECK(fit.Hint(1.0f, 1080.0f) == 0.0f);
		fit.EndFrame(300.0f, 352.0f);                    // the fit has settled at 352
		CHECK(fit.Hint(1.0f, 1080.0f) == 352.0f);
		for (int i = 0; i < 100; ++i)                    // a steady window keeps its height
		{
			fit.EndFrame(300.0f, 352.0f);
			CHECK(fit.Hint(1.0f, 1080.0f) == 352.0f);
		}
		fit.EndFrame(300.0f, 120.0f);                    // a height the player dragged to is not kept
		CHECK(fit.Hint(1.0f, 1080.0f) == 352.0f);
		fit.EndFrame(380.0f, 352.0f);                    // the list grew: fit again
		CHECK(fit.Hint(1.0f, 1080.0f) == 0.0f);
		fit.EndFrame(380.0f, 420.0f);
		CHECK(fit.Hint(1.0f, 1080.0f) == 0.0f);
		fit.EndFrame(380.0f, 432.0f);
		CHECK(fit.Hint(1.0f, 1080.0f) == 432.0f);
		fit.EndFrame(380.4f, 432.0f);                    // under half a pixel is no change
		CHECK(fit.Hint(1.0f, 1080.0f) == 432.0f);
	}

	// The user-height rule: a drag on the bottom edge sets the height for good, and the window
	// stops fitting its content.
	{
		HeightFit fit;
		for (int i = 0; i < 3; ++i)
			fit.EndFrame(300.0f, 352.0f);                // fitted at 352
		CHECK(fit.Hint(1.0f, 1080.0f) == 352.0f);
		CHECK(!fit.Drag(352.0f, 500.0f, false, 1.0f));   // a height with the button up is not a drag
		CHECK(!fit.Drag(0.0f, 500.0f, true, 1.0f));      // nor is one while a fit runs (hint 0)
		CHECK(!fit.Drag(352.0f, 352.4f, true, 1.0f));    // nor a pixel's fraction
		CHECK(fit.userBase == 0.0f);
		CHECK(fit.Drag(352.0f, 500.0f, true, 1.0f));     // dragged taller
		CHECK(fit.Hint(1.0f, 1080.0f) == 500.0f);
		fit.EndFrame(300.0f, 500.0f);
		fit.EndFrame(900.0f, 500.0f);                    // the content grew: the height is still the player's
		CHECK(fit.Hint(1.0f, 1080.0f) == 500.0f);
		fit.EndFrame(100.0f, 500.0f);                    // and the content shrank
		CHECK(fit.Hint(1.0f, 1080.0f) == 500.0f);
		CHECK(fit.Drag(500.0f, 240.0f, true, 1.0f));     // dragged shorter
		CHECK(fit.Hint(1.0f, 1080.0f) == 240.0f);
		CHECK(fit.Hint(2.0f, 1080.0f) == 480.0f);        // scales with the font
		CHECK(HeightToSave(fit.Hint(2.0f, 1080.0f), 2.0f) == 240.0f);   // the saved height is at the baseline font

		// A saved height (read at start) is the hint from the first frame; none means a fit.
		HeightFit saved;
		saved.userBase = 420.0f;
		CHECK(saved.Hint(1.0f, 1080.0f) == 420.0f);
		HeightFit none;
		CHECK(none.Hint(1.0f, 1080.0f) == 0.0f);

		// On open the window's top is at kPlaceY of the display, so a saved height has to fit
		// in what is left below it: one that fits is kept, a taller one is cut to the room.
		const float room = 1080.0f * (1.0f - kPlaceY);                  // 810
		HeightFit fits;
		fits.userBase = 700.0f;
		fits.LimitTo(room, 1.0f);
		CHECK(fits.userBase == 700.0f && fits.Hint(1.0f, 1080.0f) == 700.0f);
		HeightFit tall;
		tall.userBase = 958.0f;
		tall.LimitTo(room, 1.0f);
		CHECK(tall.userBase == room && tall.Hint(1.0f, 1080.0f) == room);
		HeightFit tallScaled;                                            // the room is in pixels, the base at the baseline font
		tallScaled.userBase = 700.0f;
		tallScaled.LimitTo(room, 1.5f);
		CHECK(tallScaled.userBase == room / 1.5f && tallScaled.Hint(1.5f, 1080.0f) == room);
		HeightFit tiny;                                                  // never under the minimum
		tiny.userBase = 958.0f;
		tiny.LimitTo(100.0f, 1.0f);
		CHECK(tiny.userBase == kMinHeight);
		HeightFit fitting;                                               // no player height: nothing to limit
		fitting.LimitTo(room, 1.0f);
		CHECK(fitting.userBase == 0.0f);

		CHECK(WindowHeight(50.0f, 1.0f, 1080.0f) == kMinHeight);     // never shorter than the minimum
		CHECK(WindowHeight(5000.0f, 1.0f, 900.0f) == 900.0f);        // never taller than the display
		CHECK(WindowHeight(300.0f, 1.5f, 1080.0f) == 450.0f);
		CHECK(WindowHeight(50.0f, 2.0f, 1080.0f) == kMinHeight * 2.0f);
		CHECK(WindowHeight(50.0f, 2.0f, 200.0f) == kMinHeight * 2.0f);   // a tiny display never goes under the minimum
	}

	// Auto height (Window.AutoHeight): the window fits its content whatever height the player
	// gave it, within the room below its top, and a drag on its bottom edge changes nothing.
	{
		const float room = 810.0f;
		HeightFit fit;
		fit.SetAutoHeight(true);
		fit.userBase = 500.0f;                                         // a saved player height is kept, not used
		CHECK(fit.Hint(1.0f, 1080.0f) == 0.0f);                       // the first frames fit
		fit.EndFrame(300.0f, 340.0f, room);
		fit.EndFrame(300.0f, 352.0f, room);
		fit.EndFrame(300.0f, 352.0f, room);
		CHECK(fit.Hint(1.0f, 1080.0f) == 352.0f);                     // fitted, not the saved 500
		CHECK(fit.userBase == 500.0f);

		// A drag does nothing: the height is not taken and the saved one is not touched.
		CHECK(!fit.Drag(352.0f, 600.0f, true, 1.0f));
		CHECK(fit.userBase == 500.0f && fit.Hint(1.0f, 1080.0f) == 352.0f);
		fit.EndFrame(300.0f, 600.0f, room);                           // a window that came out taller: still the fit
		CHECK(fit.Hint(1.0f, 1080.0f) == 352.0f);

		// The content changes: the window fits again, taller and then shorter.
		fit.EndFrame(380.0f, 352.0f, room);
		CHECK(fit.Hint(1.0f, 1080.0f) == 0.0f);
		fit.EndFrame(380.0f, 420.0f, room);
		fit.EndFrame(380.0f, 432.0f, room);
		CHECK(fit.Hint(1.0f, 1080.0f) == 432.0f);
		fit.EndFrame(200.0f, 432.0f, room);
		fit.EndFrame(200.0f, 252.0f, room);
		fit.EndFrame(200.0f, 252.0f, room);
		CHECK(fit.Hint(1.0f, 1080.0f) == 252.0f);

		// Content taller than the room: the window stops at the room and the list scrolls.
		fit.EndFrame(1200.0f, 252.0f, room);
		fit.EndFrame(1200.0f, 1250.0f, room);
		fit.EndFrame(1200.0f, 1250.0f, room);
		CHECK(fit.Hint(1.0f, 1080.0f) == room);
		fit.EndFrame(1200.0f, room, room);                            // at the cap the content no longer changes: stays
		CHECK(fit.Hint(1.0f, 1080.0f) == room);
		fit.room = 100.0f;                                            // never under the minimum height
		fit.EndFrame(1200.0f, room, 100.0f);
		CHECK(fit.Hint(1.0f, 1080.0f) == kMinHeight);

		// Switching modes while the window is open.
		HeightFit sw;
		sw.userBase = 420.0f;                                         // a height the player set (auto off)
		CHECK(sw.Hint(1.0f, 1080.0f) == 420.0f);
		sw.SetAutoHeight(true);                                       // on: fit again at once, the saved height is ignored
		CHECK(sw.Hint(1.0f, 1080.0f) == 0.0f);
		sw.EndFrame(300.0f, 420.0f, room);
		sw.EndFrame(300.0f, 352.0f, room);
		sw.EndFrame(300.0f, 352.0f, room);
		CHECK(sw.Hint(1.0f, 1080.0f) == 352.0f && sw.userBase == 420.0f);
		sw.SetAutoHeight(true);                                       // the same mode again changes nothing
		CHECK(sw.Hint(1.0f, 1080.0f) == 352.0f);
		sw.SetAutoHeight(false);                                      // off: the player's saved height comes back
		CHECK(sw.Hint(1.0f, 1080.0f) == 420.0f);
		CHECK(sw.Drag(420.0f, 500.0f, true, 1.0f));                   // and a drag takes the height again
		CHECK(sw.Hint(1.0f, 1080.0f) == 500.0f);
		HeightFit noSaved;                                            // off with no saved height: the 0.1.1 fit
		noSaved.SetAutoHeight(true);
		noSaved.SetAutoHeight(false);
		CHECK(noSaved.Hint(1.0f, 1080.0f) == 0.0f);
	}

	// The width handle: a press records the window's width, a drag asks for that plus how far
	// the mouse moved, a release ends it, and the next press starts from the then current width.
	{
		WidthGrip grip;
		CHECK(grip.Update(false, 0.0f, 400.0f) == 0.0f);              // not held: no drag
		CHECK(grip.Update(true, 0.0f, 400.0f) == 400.0f);             // pressed
		CHECK(grip.Update(true, 60.0f, 400.0f) == 460.0f);            // dragged wider
		CHECK(grip.Update(true, -30.0f, 460.0f) == 370.0f);           // and narrower than the start
		CHECK(grip.Update(false, 0.0f, 370.0f) == 0.0f);              // released
		CHECK(grip.Update(true, 10.0f, 370.0f) == 380.0f);            // the next drag starts from 370

		// The handle sits on the window's edge, or left of a scrollbar when there is one.
		CHECK(GripLeft(400.0f, 392.0f, false, 6.0f) == 394.0f);
		CHECK(GripLeft(400.0f, 378.0f, true, 6.0f) == 378.0f);
	}

	// The Untrack all button: only with something tracked; it opens a Yes/No popup, and only
	// Yes asks the window to untrack.
	{
		IModLoaderImGui imgui = {};
		imgui.Text = &MockText;
		imgui.SeparatorText = &MockSeparatorText;
		imgui.Separator = &MockSeparator;
		imgui.SameLine = &MockSameLine;
		imgui.SmallButton = &MockSmallButton;
		imgui.Button = &MockButton;
		imgui.OpenPopup = &MockOpenPopup;
		imgui.BeginPopupModal = &MockBeginPopupModal;
		imgui.CloseCurrentPopup = &MockCloseCurrentPopup;
		imgui.EndPopup = &MockEndPopup;

		Model m;
		State s;
		g_popupOpen = false;

		// Nothing tracked: the plain heading, no button.
		Frame(imgui, m, s);
		CHECK(Has("SeparatorText:Tracking 0") && !Has("SmallButton:Untrack all"));

		// Tracked: the heading and the button; the popup stays closed until the click.
		m.tracked.resize(2);
		Frame(imgui, m, s);
		CHECK(Has("Text:Tracking 2") && Has("SmallButton:Untrack all") && !Has("SeparatorText:Tracking 2"));
		CHECK(!Has("Button:Yes") && !g_popupOpen && !s.untrackAll);

		// The click opens the popup, which asks for the count.
		g_clickSmall = true;
		Frame(imgui, m, s);
		CHECK(g_popupOpen && !s.untrackAll);
		Frame(imgui, m, s);
		CHECK(Has("Text:Untrack all 2?") && Has("Button:Yes") && Has("Button:No") && !s.untrackAll);

		// No changes nothing and closes it.
		g_clickNo = true;
		Frame(imgui, m, s);
		CHECK(!g_popupOpen && !s.untrackAll && m.tracked.size() == 2);

		// Yes raises the request and closes it.
		g_popupOpen = true;
		g_clickYes = true;
		Frame(imgui, m, s);
		CHECK(!g_popupOpen && s.untrackAll);

		// The count is what the cap counts: a row with two picks is two.
		Model picks;
		picks.tracked.resize(1);
		picks.tracked[0].sources.resize(2);
		picks.tracked[0].sources[0].picked = picks.tracked[0].sources[1].picked = true;
		g_popupOpen = true;
		State s2;
		Frame(imgui, picks, s2);
		CHECK(Has("Text:Untrack all 2?"));

		// The list emptied under an open popup: it closes without asking.
		g_popupOpen = true;
		Frame(imgui, Model(), s2);
		CHECK(!g_popupOpen && !Has("Text:Untrack all 0?") && !Has("Button:Yes") && !Has("Button:No"));

		// The window was closed while the popup was up: it closes on the next draw
		// without asking, and the flag is spent.
		Model two;
		two.tracked.resize(2);
		State s3;
		g_popupOpen = true;
		s3.closeConfirm = true;
		Frame(imgui, two, s3);
		CHECK(!g_popupOpen && !s3.closeConfirm && !Has("Button:Yes") && !s3.untrackAll);

		// With no popup up the flag is spent too, so it cannot close a later one.
		g_popupOpen = false;
		s3.closeConfirm = true;
		Frame(imgui, two, s3);
		CHECK(!s3.closeConfirm);
		g_clickSmall = true;
		Frame(imgui, two, s3);
		Frame(imgui, two, s3);
		CHECK(g_popupOpen && Has("Button:Yes"));
	}

	// Yes untracks every row through the call a single untick makes, in the list's order,
	// and shows the browse rows unticked.
	{
		Model m;
		Add(m, kKindItem, "Item_Fuel", "Fuel Canister");
		Add(m, kKindMap, "poi.Cave", "Cave");
		m.rows[0].tracked = m.rows[1].tracked = true;
		TrackedRow a, b, c;
		a.kind = kKindItem; a.key = "Item_Fuel";
		b.kind = kKindMap;  b.key = "poi.Cave";
		c.kind = kKindOre;  c.key = "ore.Iron";
		m.tracked = { a, b, c };
		State s;
		s.untrackAll = true;
		s.status = "old";
		g_untracked.clear();
		UntrackAll(m, s, &MockUntrack);
		CHECK(g_untracked.size() == 3 && g_untracked[0] == "0:Item_Fuel" && g_untracked[1] == "1:poi.Cave" && g_untracked[2] == "2:ore.Iron");
		CHECK(!s.untrackAll && s.status.empty() && !m.rows[0].tracked && !m.rows[1].tracked);
	}

	// A row that cannot be untracked keeps its tick, and when nothing is untracked the
	// status line stays, as with a single untick.
	{
		Model m;
		Add(m, kKindMap, "poi.Fails", "Fails");
		m.rows[0].tracked = true;
		TrackedRow a;
		a.kind = kKindMap; a.key = "poi.Fails";
		m.tracked = { a };
		State s;
		s.status = "old";
		g_untracked.clear();
		UntrackAll(m, s, &MockUntrack);
		CHECK(g_untracked.size() == 1 && s.status == "old" && m.rows[0].tracked);
	}

	// "Server needs Go to Item": only a tracked item with no location, only while the flag is on.
	{
		Model m;
		CHECK(!ServerNeedsNote(m, kKindItem, true, false));        // flag off: the drawer's own text
		m.serverNeedsGti = true;
		CHECK(ServerNeedsNote(m, kKindItem, true, false));         // a tracked item with no location
		CHECK(!ServerNeedsNote(m, kKindItem, true, true));         // an item with a location keeps it
		CHECK(!ServerNeedsNote(m, kKindItem, false, false));       // an untracked browse row keeps its station hint
		CHECK(!ServerNeedsNote(m, kKindMap, true, false));         // map targets and ore are read on the client
		CHECK(!ServerNeedsNote(m, kKindOre, true, false));
		CHECK(std::strcmp(kServerNeedsText, "Server needs Go to Item") == 0);
	}

	if (g_fail == 0)
		std::printf("all checks passed\n");
	return g_fail == 0 ? 0 : 1;
}
