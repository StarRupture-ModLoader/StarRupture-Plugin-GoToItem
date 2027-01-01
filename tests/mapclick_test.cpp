// Unit test for the click on the full map (GoToItemMapClick in gotoitem_mapmarks.h), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\mapclick_test.cpp "GoToItem\Go To Item\gotoitem_state.cpp" /Fe:mapclick_test.exe && mapclick_test.exe

#include "gotoitem_mapmarks.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace GoToItemMapClick;
using GoToItemState::ItemView;
using GoToItemState::PickView;
using GoToItemState::SourceView;
using Op = Action::Op;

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
static bool Near(double a, double b, double eps = 1e-6)
{
	return std::fabs(a - b) <= eps;
}

// pixel = origin + world * scale, the forward formula Render draws with.
static View MakeView(double scale = 0.02, float dpi = 1.0f)
{
	View v;
	v.originX = 500.0;
	v.originY = 300.0;
	v.scale   = scale;
	v.dpi     = dpi;
	return v;
}

static void Forward(const View& v, double wx, double wy, float* px, float* py)
{
	*px = static_cast<float>(v.originX + wx * v.scale);
	*py = static_cast<float>(v.originY + wy * v.scale);
}

static SourceView Src(uint64_t key, double x, double y, uint32_t flags = 0)
{
	SourceView s;
	s.key   = key;
	s.x     = x;
	s.y     = y;
	s.flags = flags;
	return s;
}

static ItemView Item(const char* key, std::vector<SourceView> sources, std::vector<PickView> picks = {}, uint32_t kind = GOTO_KIND_MAP)
{
	ItemView item;
	item.kind    = kind;
	item.itemKey = key;
	item.sources = std::move(sources);
	item.picks   = std::move(picks);
	return item;
}

static PickView Pick(uint64_t key, double x, double y)
{
	PickView p;
	p.key     = key;
	p.located = true;
	p.x       = x;
	p.y       = y;
	return p;
}

static Action ClickAt(const View& v, double wx, double wy, const std::vector<ItemView>& items,
                      const std::function<void(std::vector<Entry>&)>& entries = nullptr)
{
	float px, py;
	Forward(v, wx, wy, &px, &py);
	return Decide(v, px, py, items, entries).action;
}

static void TestToWorld()
{
	for (const double scale : { 0.005, 0.02, 0.4 })
	{
		const View v = MakeView(scale);
		float      px, py;
		Forward(v, 12345.0, -6789.0, &px, &py);
		double wx = 0.0, wy = 0.0;
		CHECK(ToWorld(v, px, py, &wx, &wy));
		// Float pixels, so the world point is exact to about half a pixel.
		CHECK(Near(wx, 12345.0, 0.5 / scale) && Near(wy, -6789.0, 0.5 / scale));
	}
	double wx, wy;
	CHECK(!ToWorld(MakeView(0.0), 10.0f, 10.0f, &wx, &wy));
	// The radius in world units shrinks as the map zooms in, grows with dpi and for an arrow.
	CHECK(Near(MarkRadiusWorld(MakeView(0.02, 1.0f), false), 15.0 / 0.02));
	CHECK(Near(MarkRadiusWorld(MakeView(0.02, 2.0f), false), 30.0 / 0.02));
	CHECK(Near(MarkRadiusWorld(MakeView(0.02, 1.0f), true), 15.0 * 1.3f / 0.02));
}

static void TestHitMark()
{
	const View            v     = MakeView(); // radius 750 world units, 975 with an arrow
	std::vector<ItemView> items = { Item("poi.Cave", { Src(1, 0, 0), Src(2, 5000, 0) }) };

	// Nothing tracked and nothing listed: nothing happens.
	CHECK(ClickAt(v, 0, 0, {}).op == Op::None);

	// Nearest is style Nearest: it has an arrow, so its mark is bigger and a click untracks the target.
	Action a = ClickAt(v, 900, 0, items);
	CHECK(a.op == Op::Untrack && a.kind == GOTO_KIND_MAP && a.itemKey == "poi.Cave");
	// Just outside the arrow radius: nothing.
	CHECK(ClickAt(v, 1000, 0, items).op == Op::None);

	// The second source is plain: a click adds it as a pick.
	a = ClickAt(v, 5000, 100, items);
	CHECK(a.op == Op::AddPick && a.itemKey == "poi.Cave" && a.sourceKey == 2);
	// Plain marks use the smaller radius.
	CHECK(ClickAt(v, 5000, 800, items).op == Op::None);

	// Two picks: a picked mark is removed as a pick.
	std::vector<ItemView> two = { Item("poi.Cave",
	                                   { Src(1, 0, 0, GOTO_SOURCE_SELECTED), Src(2, 5000, 0, GOTO_SOURCE_SELECTED), Src(3, 9000, 0) },
	                                   { Pick(1, 0, 0), Pick(2, 5000, 0) }) };
	a                         = ClickAt(v, 0, 0, two);
	CHECK(a.op == Op::RemovePick && a.sourceKey == 1);
	// The last pick untracks the target, not a fall back to nearest.
	std::vector<ItemView> one = { Item("poi.Cave", { Src(1, 0, 0, GOTO_SOURCE_SELECTED), Src(2, 5000, 0) }, { Pick(1, 0, 0) }) };
	a                         = ClickAt(v, 0, 0, one);
	CHECK(a.op == Op::Untrack && a.itemKey == "poi.Cave");
	// With a pick, the plain second source is an AddPick.
	CHECK(ClickAt(v, 5000, 0, one).op == Op::AddPick);

	// A place untracks through the places module, by its key.
	std::vector<ItemView> place = { Item("8589934593", { Src(77, 100, 100) }, {}, GOTO_KIND_PLACE) };
	a                           = ClickAt(v, 100, 100, place);
	CHECK(a.op == Op::UntrackPlace && a.itemKey == "8589934593");
}

static void TestOverlap()
{
	const View v = MakeView();
	// Two plain marks 400 apart; a click at 300 is closer to the second.
	std::vector<ItemView> items = {
		Item("a", { Src(1, 0, 0), Src(9, 90000, 0) }),
		Item("b", { Src(2, 400, 0), Src(8, 90000, 500) }),
	};
	// Item a's nearest is source 1 (Nearest style, arrow); give both a pick so both are plain/picked evenly.
	items[0].picks            = { Pick(9, 90000, 0) };
	items[0].sources[1].flags = GOTO_SOURCE_SELECTED;
	items[1].picks            = { Pick(8, 90000, 500) };
	items[1].sources[1].flags = GOTO_SOURCE_SELECTED;
	// Now sources 1 and 2 are both plain.
	Action a = ClickAt(v, 300, 0, items);
	CHECK(a.op == Op::AddPick && a.itemKey == "b" && a.sourceKey == 2);
	a = ClickAt(v, 100, 0, items);
	CHECK(a.itemKey == "a" && a.sourceKey == 1);

	// The mark drawn on top wins: a picked mark covers a plain one even when the cursor
	// is nearer the plain one's centre.
	std::vector<ItemView> mixed = {
		Item("plain", { Src(1, 500, 0) }, { Pick(99, 90000, 0) }),
		Item("picked", { Src(2, 0, 0, GOTO_SOURCE_SELECTED) }, { Pick(2, 0, 0) }),
	};
	mixed[1].picks.push_back(Pick(3, 70000, 0));
	a = ClickAt(v, 450, 0, mixed);
	CHECK(a.itemKey == "picked" && a.op == Op::RemovePick && a.sourceKey == 2);
}

static void TestEntries()
{
	const View         v = MakeView();
	std::vector<Entry> entries(3);
	entries[0].categoryName = "Cave";
	entries[0].source.x     = 2000;
	entries[0].source.y     = 0;
	entries[1].categoryName = "Base core";
	entries[1].source.name  = "Alpha base";
	entries[1].source.x     = 2300;
	entries[1].source.y     = 0;
	entries[1].source.z     = 55;
	entries[2].categoryName = "Pin";
	entries[2].source.x     = 90000;
	int        asked        = 0;
	const auto get          = [&](std::vector<Entry>& out)
	{
		++asked;
		out = entries;
	};

	// The nearest entry within reach, named by its own name else its category's.
	Action a = ClickAt(v, 2200, 0, {}, get);
	CHECK(a.op == Op::TrackPlace && a.name == "Alpha base" && Near(a.x, 2300) && Near(a.z, 55));
	a = ClickAt(v, 1500, 0, {}, get);
	CHECK(a.op == Op::TrackPlace && a.name == "Cave" && Near(a.x, 2000));
	// Outside everything's reach.
	CHECK(ClickAt(v, 20000, 0, {}, get).op == Op::None);

	// A mark under the cursor wins, and the entries are not even gathered.
	asked                       = 0;
	std::vector<ItemView> items = { Item("poi.Cave", { Src(1, 2000, 0) }) };
	a                           = ClickAt(v, 2000, 0, items, get);
	CHECK(a.op == Op::Untrack && asked == 0);
	// With no mark there, they are asked for once.
	ClickAt(v, 40000, 0, items, get);
	CHECK(asked == 1);
}

static void TestMachinesAndMisses()
{
	const View         v = MakeView(); // reach 750 world units
	std::vector<Entry> entries(2);
	entries[0].categoryName = "Machine";
	entries[0].source.name  = "Smelter";
	entries[0].source.x     = 4000;
	entries[1].categoryName = "Cave";
	entries[1].source.x     = 20000;
	entries[1].fogged       = true;
	const auto get          = [&](std::vector<Entry>& out) { out = entries; };
	const auto at           = [&](double wx, const std::vector<ItemView>& items)
	{
		float px, py;
		Forward(v, wx, 0, &px, &py);
		return Decide(v, px, py, items, get);
	};

	Hit hit = at(4100, {});
	CHECK(hit.miss == Miss::None && hit.action.op == Op::TrackPlace && hit.action.name == "Smelter");
	// A mark wins over the machine under it.
	hit = at(4000, { Item("poi.Cave", { Src(1, 4000, 0) }) });
	CHECK(hit.action.op == Op::Untrack && hit.action.name == "poi.Cave");
	hit = at(8000, {});
	CHECK(hit.miss == Miss::NothingNear && hit.action.op == Op::None && hit.nearName == "Smelter");
	CHECK(Near(hit.nearMeters, 40.0, 0.5) && Near(hit.reachMeters, 7.5));
	hit = at(20000, {});
	CHECK(hit.miss == Miss::Fogged && hit.nearName == "Cave");
	CHECK(Decide(MakeView(0.0), 1.0f, 1.0f, {}, get).miss == Miss::NoView);
}

static void TestDescribe()
{
	Hit hit;
	hit.action.name = "Furnace";
	const auto say  = [&](Op op, int32_t result)
	{
		hit.action.op = op;
		return Describe(10.0f, 20.0f, hit, result, "Full.");
	};
	CHECK(say(Op::TrackPlace, GOTO_OK).log == "Map click at (10, 20): tracked \"Furnace\"");
	CHECK(say(Op::TrackPlace, GOTO_OK).screen.empty());
	CHECK(say(Op::AddPick, GOTO_OK).log == "Map click at (10, 20): picked a location of \"Furnace\"");
	CHECK(say(Op::RemovePick, GOTO_OK).log == "Map click at (10, 20): unpicked a location of \"Furnace\"");
	CHECK(say(Op::Untrack, GOTO_OK).log == "Map click at (10, 20): untracked \"Furnace\"");
	CHECK(say(Op::UntrackPlace, GOTO_OK).log == "Map click at (10, 20): untracked \"Furnace\"");
	CHECK(say(Op::TrackPlace, GOTO_TRACKED_LIMIT).screen == "Full.");
	CHECK(say(Op::TrackPlace, GOTO_TRACKED_LIMIT).log == "Map click at (10, 20): tracker limit, nothing changed for \"Furnace\"");
	CHECK(say(Op::Untrack, GOTO_NOT_TRACKED).log.find("could not change \"Furnace\"") != std::string::npos);

	Hit miss;
	miss.miss        = Miss::NothingNear;
	miss.reachMeters = 12.0;
	Report report    = Describe(1.0f, 2.0f, miss, GOTO_OK, "Full.");
	CHECK(report.log == "Map click at (1, 2): nothing within 12 m" && report.screen == "Nothing to track here");
	miss.nearName   = "Smelter";
	miss.nearMeters = 40.0;
	CHECK(Describe(1.0f, 2.0f, miss, GOTO_OK, "Full.").log ==
	      "Map click at (1, 2): nothing within 12 m (nearest \"Smelter\" 40 m, size unknown)");
	miss.miss     = Miss::Fogged;
	miss.nearName = "Cave";
	report        = Describe(1.0f, 2.0f, miss, GOTO_OK, "Full.");
	CHECK(report.log == "Map click at (1, 2): \"Cave\" is in fog" && report.screen == "In fog");
	miss.miss = Miss::NoView;
	report    = Describe(1.0f, 2.0f, miss, GOTO_OK, "Full.");
	CHECK(report.log == "Map click at (1, 2): the map view could not be read" && report.screen.empty());
}

static void TestApplyToState()
{
	GoToItemState::State   state;
	GoToItemState::Command track;
	track.type    = GoToItemState::CommandType::Track;
	track.kind    = GOTO_KIND_MAP;
	track.itemKey = "poi.Cave";
	CHECK(state.Submit(track) == GOTO_OK);
	CHECK(state.IsTracked(GOTO_KIND_MAP, "poi.Cave"));

	Action a;
	a.op        = Op::AddPick;
	a.kind      = GOTO_KIND_MAP;
	a.itemKey   = "poi.Cave";
	a.sourceKey = 5;
	CHECK(ApplyToState(state, a) == GOTO_OK);
	a.op = Op::RemovePick;
	CHECK(ApplyToState(state, a) == GOTO_OK);
	// Untrack twice: the second click finds nothing to remove.
	a.op = Op::Untrack;
	CHECK(ApplyToState(state, a) == GOTO_OK);
	CHECK(!state.IsTracked(GOTO_KIND_MAP, "poi.Cave"));
	CHECK(ApplyToState(state, a) == GOTO_NOT_TRACKED);
	// A place or an entry is not the state's to do.
	a.op = Op::UntrackPlace;
	CHECK(ApplyToState(state, a) == GOTO_BAD_ARGUMENT);
	a.op = Op::None;
	CHECK(ApplyToState(state, a) == GOTO_BAD_ARGUMENT);

	// At the cap the state refuses a new pick with GOTO_TRACKED_LIMIT.
	GoToItemState::State full;
	for (int i = 0; i < GoToItemState::kMaxTrackers; ++i)
	{
		GoToItemState::Command c;
		c.type    = GoToItemState::CommandType::Track;
		c.kind    = GOTO_KIND_PLACE;
		c.itemKey = std::to_string(1000 + i);
		CHECK(full.Submit(c) == GOTO_OK);
	}
	track.itemKey = "poi.Cave";
	CHECK(full.Submit(track) == GOTO_TRACKED_LIMIT);

	// A click on a plain mark is an AddPick: it hits the same cap.
	GoToItemState::State nearCap;
	for (int i = 0; i < GoToItemState::kMaxTrackers - 2; ++i)
	{
		GoToItemState::Command c;
		c.type    = GoToItemState::CommandType::Track;
		c.kind    = GOTO_KIND_PLACE;
		c.itemKey = std::to_string(2000 + i);
		CHECK(nearCap.Submit(c) == GOTO_OK);
	}
	CHECK(nearCap.Submit(track) == GOTO_OK);
	Action pick;
	pick.op        = Op::AddPick;
	pick.kind      = GOTO_KIND_MAP;
	pick.itemKey   = "poi.Cave";
	pick.sourceKey = 5;
	CHECK(ApplyToState(nearCap, pick) == GOTO_OK);
	pick.sourceKey = 6;
	CHECK(ApplyToState(nearCap, pick) == GOTO_TRACKED_LIMIT);
}

// The map's right click on a machine, from the hit test to the state.
static void TestClickMachine()
{
	const View         v = MakeView();
	std::vector<Entry> entries(1);
	entries[0].categoryName = "Machine";
	entries[0].source.name  = "Smelter";
	entries[0].source.key   = 7;
	entries[0].source.x     = 4000;
	entries[0].machine      = true;
	entries[0].itemKey      = "Iron";
	const auto get          = [&](std::vector<Entry>& out) { out = entries; };
	const auto at           = [&](const std::vector<ItemView>& items)
	{
		float px, py;
		Forward(v, 4000, 0, &px, &py);
		return Decide(v, px, py, items, get);
	};

	Hit hit = at({});
	CHECK(hit.action.op == Op::ClickMachine && hit.action.itemKey == "Iron" && hit.action.sourceKey == 7);
	GoToItemState::State state;
	CHECK(ApplyToState(state, hit.action, &hit.action.effect) == GOTO_OK);
	CHECK(hit.action.effect == GoToItemState::ClickEffect::Track);
	CHECK(Describe(0, 0, hit, GOTO_OK, "").log.find("tracked \"Iron\" from \"Smelter\"") != std::string::npos);
	CHECK(state.PeekClick("Iron", 7) == GoToItemState::ClickEffect::Remove);

	// An item's mark on the machine follows the same rule: a window item is ticked, not removed.
	hit = at({ Item("Iron", { Src(7, 4000, 0) }, {}, GOTO_KIND_ITEM) });
	CHECK(hit.action.op == Op::ClickMachine && hit.action.sourceKey == 7 && hit.action.name == "Smelter");
	GoToItemState::State   window;
	GoToItemState::Command track;
	track.type    = GoToItemState::CommandType::Track;
	track.itemKey = "Iron";
	CHECK(window.Submit(track) == GOTO_OK);
	CHECK(ApplyToState(window, hit.action, &hit.action.effect) == GOTO_OK);
	CHECK(hit.action.effect == GoToItemState::ClickEffect::Tick && window.IsTracked(GOTO_KIND_ITEM, "Iron"));

	// An item's mark unticks that item where it is ticked, even when the machine now makes another.
	entries[0].itemKey = "Copper";
	hit                = at({ Item("Iron", { Src(7, 4000, 0) }, { Pick(7, 4000, 0) }, GOTO_KIND_ITEM) });
	CHECK(hit.action.op == Op::ClickMachine && hit.action.itemKey == "Iron");
	hit = at({ Item("Iron", { Src(7, 4000, 0) }, {}, GOTO_KIND_ITEM) });
	CHECK(hit.action.op == Op::ClickMachine && hit.action.itemKey == "Copper");

	// A machine that makes nothing known is a place, as before.
	entries[0].itemKey.clear();
	CHECK(at({}).action.op == Op::TrackPlace);
}

static void TestClickGesture()
{
	CHECK(MouseButtonOf("LeftMouseButton") == 0);
	CHECK(MouseButtonOf("RightMouseButton") == 1);
	CHECK(MouseButtonOf("MiddleMouseButton") == 2);
	CHECK(MouseButtonOf("F5") == -1);
	CHECK(MouseButtonOf("") == -1);

	ClickGesture g;
	// A quick, still click counts, at the press point, once.
	g.Press(100.0f, 200.0f, 10.0, true);
	CHECK(g.Release(103.0f, 204.0f, 10.2, 1.0f));
	CHECK(g.PressX() == 100.0f && g.PressY() == 200.0f);
	CHECK(!g.Release(100.0f, 200.0f, 10.3, 1.0f));
	// A drag, and a hold.
	g.Press(100.0f, 200.0f, 10.0, true);
	CHECK(!g.Release(107.0f, 200.0f, 10.1, 1.0f));
	g.Press(100.0f, 200.0f, 10.0, true);
	CHECK(!g.Release(100.0f, 200.0f, 10.4, 1.0f));
	// The move limit grows with dpi.
	g.Press(100.0f, 200.0f, 10.0, true);
	CHECK(g.Release(111.0f, 200.0f, 10.1, 2.0f));
	// No press, a forgotten press, and a press outside the map.
	CHECK(!ClickGesture{}.Release(0.0f, 0.0f, 0.0, 1.0f));
	g.Press(100.0f, 200.0f, 10.0, true);
	g.Reset();
	CHECK(!g.Release(100.0f, 200.0f, 10.1, 1.0f));
	g.Press(100.0f, 200.0f, 10.0, false);
	CHECK(!g.Release(100.0f, 200.0f, 10.1, 1.0f));
}

static void TestHeldEdge()
{
	HeldEdge       edge;
	HeldEdge::Edge e = edge.Update(false, 10.0);
	CHECK(!e.pressed && !e.released);
	e = edge.Update(true, 10.02);
	CHECK(e.pressed && !e.released);
	e = edge.Update(true, 10.04);
	CHECK(!e.pressed && !e.released);
	e = edge.Update(false, 10.06);
	CHECK(!e.pressed && e.released);

	// Already down on the first call, or after a wait: not a press.
	HeldEdge first;
	CHECK(!first.Update(true, 0.0).pressed);
	CHECK(!edge.Update(true, 11.0).pressed);
	CHECK(edge.Update(false, 11.02).released);

	// After a reset the state is forgotten.
	edge.Reset();
	CHECK(!edge.Update(true, 11.04).pressed);
}

static void TestModifiersMatch()
{
	CHECK(ModifiersMatch("Ctrl", true, false, false));
	CHECK(!ModifiersMatch("Ctrl", false, false, false));
	CHECK(!ModifiersMatch("Ctrl", true, true, false));
	CHECK(ModifiersMatch("Ctrl+Shift", true, true, false));
	CHECK(!ModifiersMatch("Ctrl+Shift", false, true, false));
	CHECK(ModifiersMatch("Alt", false, false, true));
}

static void TestNotice()
{
	CHECK(!Notice{}.Visible(0.0));
	const Notice notice{ "In fog", 1.0f, 2.0f, 10.0 };
	CHECK(notice.Visible(10.0) && notice.Visible(11.9));
	CHECK(!notice.Visible(12.0));
	// A clock that went backwards shows nothing, and neither do no words.
	CHECK(!notice.Visible(5.0));
	CHECK(!(Notice{ "", 1.0f, 2.0f, 10.0 }.Visible(10.0)));
}

int main()
{
	TestToWorld();
	TestHitMark();
	TestOverlap();
	TestEntries();
	TestMachinesAndMisses();
	TestDescribe();
	TestApplyToState();
	TestClickMachine();
	TestClickGesture();
	TestHeldEdge();
	TestModifiersMatch();
	TestNotice();
	if (g_fail == 0) std::printf("mapclick_test: all passed\n");
	return g_fail == 0 ? 0 : 1;
}
