// Unit test for "hide locations in fog": the cell math (gotoitem_fog.h) and the
// filter in the tracked-set logic (gotoitem_state), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\fog_test.cpp "GoToItem\Go To Item\gotoitem_state.cpp" /Fe:fog_test.exe && fog_test.exe

#include "gotoitem_fog.h"
#include "gotoitem_state.h"

#include <cmath>
#include <cstdio>
#include <limits>

using namespace GoToItemState;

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

// The fog the fake provider reports: every point with x below this (in metres) is
// fogged, as long as the fog is readable.
static bool                    g_readable          = true;
static double                  g_foggedBelowMeters = 0.0;
static std::vector<SourceData> g_sources;

static void GetSources(uint32_t, const std::string&, std::vector<SourceData>& out)
{
	out = g_sources;
}
static bool FakeFogReadable()
{
	return g_readable;
}
static bool FakeIsFogged(double x, double)
{
	return x < g_foggedBelowMeters * 100.0;
}

static SourceData Src(uint64_t key, double xMeters)
{
	SourceData s;
	s.key  = key;
	s.x    = xMeters * 100.0;
	s.name = "loc";
	return s;
}

static Camera Cam()
{
	Camera c;
	c.valid = true;
	return c;
}

static Command Cmd(CommandType type, uint64_t source = 0)
{
	Command c;
	c.type      = type;
	c.itemKey   = "A";
	c.sourceKey = source;
	return c;
}

static GoToItemFog::Grid MapGrid()
{
	GoToItemFog::Grid g;
	CHECK(GoToItemFog::MakeGrid(-480000.0, -380000.0, 6, 6, 128, 128, &g));
	return g;
}

int main()
{
	using namespace GoToItemFog;

	// The grid: 768 cells over the map area, 781.25 world units each.
	{
		const GoToItemFog::Grid g = MapGrid();
		CHECK(g.cellX == 781.25 && g.cellY == 781.25);
		CHECK(g.segX == 6 && g.segW == 128);
		GoToItemFog::Grid bad;
		CHECK(!MakeGrid(0, 0, 0, 6, 128, 128, &bad) && !MakeGrid(0, 0, 6, 6, 128, 0, &bad) && !MakeGrid(0, 0, 6, -1, 128, 128, &bad));
		CHECK(!MakeGrid(std::numeric_limits<double>::quiet_NaN(), 0, 6, 6, 128, 128, &bad));
		CHECK(!MakeGrid(0, 0, 6, 6, 128, 128, nullptr));
	}

	// The cell under a point: segment and byte, the edges, outside, not a number.
	{
		const GoToItemFog::Grid g   = MapGrid();
		int                     seg = -1, idx = -1;
		// The origin is the first byte of the first segment.
		CHECK(LocateCell(g, -480000.0, -380000.0, &seg, &idx) && seg == 0 && idx == 0);
		// Anywhere inside the first cell is the same cell.
		CHECK(LocateCell(g, -480000.0 + 781.0, -380000.0 + 781.0, &seg, &idx) && seg == 0 && idx == 0);
		// One cell right and one down.
		CHECK(LocateCell(g, -480000.0 + 781.25, -380000.0 + 781.25, &seg, &idx) && seg == 0 && idx == 128 + 1);
		// Cell (128, 0) is the first byte of the second segment; (0, 128) of the seventh.
		CHECK(LocateCell(g, -480000.0 + 128 * 781.25, -380000.0, &seg, &idx) && seg == 1 && idx == 0);
		CHECK(LocateCell(g, -480000.0, -380000.0 + 128 * 781.25, &seg, &idx) && seg == 6 && idx == 0);
		// The last cell: segment 35, byte 128*128-1.
		CHECK(LocateCell(g, -480000.0 + 767 * 781.25 + 1.0, -380000.0 + 767 * 781.25 + 1.0, &seg, &idx) && seg == 35 &&
		      idx == 128 * 128 - 1);
		// Just inside and just outside each edge.
		CHECK(LocateCell(g, 119999.0, 219999.0, &seg, &idx) && seg == 35);
		CHECK(!LocateCell(g, 120000.0, 0.0, &seg, &idx));
		CHECK(!LocateCell(g, 0.0, 220000.0, &seg, &idx));
		CHECK(!LocateCell(g, -480000.1, -300000.0, &seg, &idx));
		CHECK(!LocateCell(g, -300000.0, -380000.1, &seg, &idx));
		// Negative and far outside; a point that is not a number.
		CHECK(!LocateCell(g, -1.0e9, -1.0e9, &seg, &idx));
		CHECK(!LocateCell(g, std::numeric_limits<double>::quiet_NaN(), 0.0, &seg, &idx));
		CHECK(!LocateCell(g, 0.0, std::numeric_limits<double>::infinity(), &seg, &idx));
		CHECK(!LocateCell(GoToItemFog::Grid(), 0.0, 0.0, &seg, &idx));
		// A pivot that is not at the origin moves the cells with it.
		GoToItemFog::Grid shifted;
		MakeGrid(1000.0, 2000.0, 6, 6, 128, 128, &shifted);
		CHECK(LocateCell(shifted, 1000.0, 2000.0, &seg, &idx) && seg == 0 && idx == 0);
		CHECK(!LocateCell(shifted, 999.0, 2000.0, &seg, &idx));
	}

	// Revealed: 128 and up.
	CHECK(!IsRevealedByte(0) && !IsRevealedByte(127) && IsRevealedByte(128) && IsRevealedByte(255));

	Provider provider;
	provider.GetSources  = &GetSources;
	provider.FogReadable = &FakeFogReadable;
	provider.IsFogged    = &FakeIsFogged;

	// Off: nothing is filtered, even where the fog is readable.
	{
		State s;
		g_readable          = true;
		g_foggedBelowMeters = 200.0;
		g_sources           = { Src(1, 100), Src(2, 300) };
		s.Submit(Cmd(CommandType::Track));
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked[0].sources.size() == 2 && !s.HideFogged());
	}

	// On: a location in fog is dropped, the nearest skips it.
	{
		State s;
		g_readable          = true;
		g_foggedBelowMeters = 200.0;
		g_sources           = { Src(1, 100), Src(2, 300), Src(3, 400) };
		s.Submit(Cmd(CommandType::Track));
		s.SetHideFogged(true);
		s.Tick(Cam(), provider);
		const ItemView& a = s.GetSnapshot()->tracked[0];
		CHECK(a.sources.size() == 2 && a.sources[0].key == 2 && (a.sources[0].flags & GOTO_SOURCE_NEAREST));
		CHECK(a.nearestMeters > 299.9f && a.nearestMeters < 300.1f);

		// Uncovered: it comes back.
		g_foggedBelowMeters = 0.0;
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked[0].sources.size() == 3 && s.GetSnapshot()->tracked[0].sources[0].key == 1);
	}

	// Every location in fog: no sources, the "no location yet" state.
	{
		State s;
		g_readable          = true;
		g_foggedBelowMeters = 1000.0;
		g_sources           = { Src(1, 100), Src(2, 300) };
		s.Submit(Cmd(CommandType::Track));
		s.SetHideFogged(true);
		s.Tick(Cam(), provider);
		const ItemView& a = s.GetSnapshot()->tracked[0];
		CHECK(a.sources.empty() && a.nearestMeters < 0.0f && a.selectedSourceKey == 0);
	}

	// A pick in fog is kept and shown as not located; it comes back when uncovered.
	{
		State s;
		g_readable          = true;
		g_foggedBelowMeters = 0.0;
		g_sources           = { Src(1, 100), Src(2, 300) };
		s.Submit(Cmd(CommandType::Track));
		s.Submit(Cmd(CommandType::AddPick, 2));
		s.SetHideFogged(true);
		s.Tick(Cam(), provider);
		const PickView* p = nullptr;
		for (const PickView& pv : s.GetSnapshot()->tracked[0].picks)
			if (pv.key == 2) p = &pv;
		CHECK(p && p->listed && p->located && p->distanceMeters > 299.9f);

		g_foggedBelowMeters = 400.0;
		s.Tick(Cam(), provider);
		const ItemView& a = s.GetSnapshot()->tracked[0];
		p                 = nullptr;
		for (const PickView& pv : a.picks)
			if (pv.key == 2) p = &pv;
		CHECK(a.picks.size() == 1);
		CHECK(p && !p->listed && !p->located && p->distanceMeters < 0.0f && p->name.empty());
		CHECK(a.selectedSourceKey != 2);

		g_foggedBelowMeters = 0.0;
		s.Tick(Cam(), provider);
		p = nullptr;
		for (const PickView& pv : s.GetSnapshot()->tracked[0].picks)
			if (pv.key == 2) p = &pv;
		CHECK(p && p->listed && p->located && p->distanceMeters > 299.9f);
	}

	// Fog not readable: nothing is filtered, even with the option on.
	{
		State s;
		g_readable          = false;
		g_foggedBelowMeters = 1000.0;
		g_sources           = { Src(1, 100), Src(2, 300) };
		s.Submit(Cmd(CommandType::Track));
		s.SetHideFogged(true);
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked[0].sources.size() == 2 && s.HideFogged());
		g_readable = true;
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked[0].sources.empty());
	}

	// A provider without the fog callbacks filters nothing.
	{
		State    s;
		Provider bare;
		bare.GetSources     = &GetSources;
		g_foggedBelowMeters = 1000.0;
		g_sources           = { Src(1, 100) };
		s.Submit(Cmd(CommandType::Track));
		s.SetHideFogged(true);
		s.Tick(Cam(), bare);
		CHECK(s.GetSnapshot()->tracked[0].sources.size() == 1);
	}

	// The option is a plain on/off: a change shows on the next Tick, Reset turns it off.
	{
		State s;
		g_readable          = true;
		g_foggedBelowMeters = 200.0;
		g_sources           = { Src(1, 100), Src(2, 300) };
		s.Submit(Cmd(CommandType::Track));
		s.SetHideFogged(true);
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked[0].sources.size() == 1);
		s.SetHideFogged(false);
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked[0].sources.size() == 2);
		s.SetHideFogged(true);
		s.Reset();
		CHECK(!s.HideFogged());
	}

	std::printf(g_fail ? "FAILED: %d check(s)\n" : "fog_test: all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
