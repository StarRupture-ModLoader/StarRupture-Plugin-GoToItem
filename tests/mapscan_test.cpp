// Unit test for the map scan logic (GoToItemMapScanLogic), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\mapscan_test.cpp /Fe:mapscan_test.exe && mapscan_test.exe

#include "gotoitem_mapscan.h"

#include <cstdio>
#include <string>

using namespace GoToItemMapScanLogic;

static int g_fail = 0;

#define CHECK(cond)                                                                                                                        \
	do                                                                                                                                     \
	{                                                                                                                                      \
		if (!(cond))                                                                                                                       \
		{                                                                                                                                  \
			std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                            \
			++g_fail;                                                                                                                      \
		}                                                                                                                                  \
	} while (0)

static void TestFnv()
{
	// Published FNV-1a 64-bit test vectors.
	CHECK(Fnv1a("", 0) == 14695981039346656037ull);
	CHECK(Fnv1a(std::string("a")) == 0xaf63dc4c8601ec8cull);
	CHECK(Fnv1a(std::string("foobar")) == 0x85944171f73967e8ull);
	CHECK(Fnv1a(std::string("a")) != Fnv1a(std::string("b")));
}

static void TestRounding()
{
	CHECK(RoundMeters(0.0) == 0);
	CHECK(RoundMeters(49.0) == 0);
	CHECK(RoundMeters(50.0) == 1);
	CHECK(RoundMeters(149.0) == 1);
	CHECK(RoundMeters(150.0) == 2);
	CHECK(RoundMeters(-49.0) == 0);
	CHECK(RoundMeters(-50.0) == -1);
	CHECK(RoundMeters(-151.0) == -2);

	// The same place within the rounding reads as one entry, another metre does not.
	CHECK(PositionKey("poi.Cave", 1000.0, 2000.0) == PositionKey("poi.Cave", 1010.0, 1990.0));
	CHECK(PositionKey("poi.Cave", 1000.0, 2000.0) != PositionKey("poi.Cave", 1100.0, 2000.0));
	CHECK(PositionKey("poi.Cave", 1000.0, 2000.0) != PositionKey("poi.Antenna", 1000.0, 2000.0));
	CHECK(PositionKey("poi.Cave", 1000.0, 2000.0) != PositionKey("poi.Cave", 2000.0, 1000.0));
}

static void TestPoi()
{
	CHECK(PoiTypeName(0) == nullptr);
	CHECK(std::string(PoiTypeName(1)) == "Antenna");
	CHECK(std::string(PoiTypeName(3)) == "Cave");
	CHECK(std::string(PoiTypeName(7)) == "EncounterExtraction");
	CHECK(PoiTypeName(8) == nullptr);
	CHECK(PoiTypeName(-1) == nullptr);

	CHECK(!PoiStateCounts(0));
	CHECK(PoiStateCounts(1));
	CHECK(PoiStateCounts(2));
	CHECK(!PoiStateCounts(3));
	CHECK(!PoiStateCounts(-1));
}

static void TestKeys()
{
	CHECK(WellFormed(1, "pin"));
	CHECK(WellFormed(1, "player"));
	CHECK(WellFormed(1, "building.BaseCore"));
	CHECK(WellFormed(1, "foundable.Drone") && WellFormed(1, "foundable.DeadBody"));
	CHECK(!WellFormed(1, "foundable.Chest") && !WellFormed(1, "poi.Nope"));
	CHECK(WellFormed(1, "poi.Cave"));
	CHECK(!WellFormed(1, "building."));
	CHECK(!WellFormed(1, "foundable."));
	CHECK(!WellFormed(1, "poi."));
	CHECK(!WellFormed(1, "ore.Iron"));
	CHECK(!WellFormed(1, ""));
	CHECK(!WellFormed(1, "pins"));
	CHECK(WellFormed(2, "ore.Iron"));
	CHECK(!WellFormed(2, "ore."));
	CHECK(!WellFormed(2, "poi.Cave"));
	CHECK(!WellFormed(0, "ore.Iron"));
	CHECK(!WellFormed(3, "pin"));

	CHECK(NeedsLists("building.BaseCore"));
	CHECK(NeedsLists("foundable.Chest"));
	CHECK(NeedsLists("pin"));
	CHECK(!NeedsLists("player"));
	CHECK(!NeedsLists("poi.Cave"));
	CHECK(!NeedsLists("ore.Iron"));
}

static void TestNames()
{
	CHECK(ReadableName("poi.Cave") == "Cave");
	CHECK(ReadableName("poi.AbandonedBase") == "Abandoned Base");
	CHECK(ReadableName("building.BaseCore") == "Base Core");
	CHECK(ReadableName("ore.iron_ore") == "Iron ore");
	CHECK(ReadableName("pin") == "Pin");
	CHECK(ReadableName("player") == "Player");
	CHECK(ReadableName("") == "");
}

static void TestNeedTimer()
{
	const unsigned L = FamilyBit(kLists), P = FamilyBit(kPois), O = FamilyBit(kOre);
	NeedTimer      timer;

	// Nothing needs a scan: never due.
	CHECK(!timer.Active());
	CHECK(timer.Advance(0.1) == 0);
	CHECK(timer.Advance(5.0) == 0);

	// A family's first need scans it at once; only tracked targets need it, so the next
	// scan is 5 s later, and only that family is due.
	timer.Touch(kOre);
	CHECK(timer.Needed(kOre) && !timer.Needed(kLists));
	CHECK(timer.Advance(0.016) == O);
	for (int i = 0; i < 4; ++i)
	{
		timer.Touch(kOre);
		CHECK(timer.Advance(1.0) == 0);
	}
	timer.Touch(kOre);
	CHECK(timer.Advance(1.0) == O);

	// The need lapses after 3 s without a touch; a touch again scans at once.
	timer.Advance(3.5);
	CHECK(!timer.Active());
	CHECK(timer.Advance(0.1) == 0);
	timer.Touch(kLists);
	CHECK(timer.Advance(0.016) == L);

	// Wanted (the window) needs every family: the lists and the POIs every 1.5 s, the
	// ore every 5 s.
	NeedTimer wanted;
	wanted.SetWanted(true);
	CHECK(wanted.Needed(kLists) && wanted.Needed(kPois) && wanted.Needed(kOre));
	CHECK(wanted.Advance(0.016) == (L | P | O));
	CHECK(wanted.Advance(1.0) == 0);
	CHECK(wanted.Advance(0.6) == (L | P));
	CHECK(wanted.Advance(1.6) == (L | P));
	CHECK(wanted.Advance(1.9) == (L | P | O));
	wanted.SetWanted(false);
	CHECK(wanted.Advance(5.0) == 0);

	// The map being open needs the lists and the POIs every 1.5 s, not the ore.
	NeedTimer mapOpen;
	mapOpen.SetMapOpen(true);
	CHECK(mapOpen.Needed(kLists) && mapOpen.Needed(kPois) && !mapOpen.Needed(kOre));
	CHECK(mapOpen.Advance(0.016) == (L | P));
	CHECK(mapOpen.Advance(1.0) == 0);
	CHECK(mapOpen.Advance(0.6) == (L | P));
	mapOpen.Touch(kOre);
	CHECK(mapOpen.Needed(kOre));
	CHECK(mapOpen.Advance(0.016) == O);
	CHECK(mapOpen.Advance(1.6) == (L | P)); // the ore, needed only by a tracked target, waits its 5 s
	mapOpen.SetMapOpen(false);
	mapOpen.Advance(3.5);
	CHECK(!mapOpen.Active());
	CHECK(mapOpen.Advance(5.0) == 0);

	// ScanSoon after a cache drop.
	NeedTimer soon;
	soon.Touch(kPois);
	CHECK(soon.Advance(0.016) == P);
	CHECK(soon.Advance(0.016) == 0);
	soon.ScanSoon();
	CHECK(soon.Advance(0.016) == P);
}

static void TestFamilies()
{
	CHECK(FamilyOf(1, "building.BaseCore") == kLists && FamilyOf(1, "pin") == kLists);
	CHECK(FamilyOf(1, "player") == kLists && FamilyOf(1, "foundable.Drone") == kLists);
	CHECK(FamilyOf(1, "poi.Cave") == kPois && FamilyOf(2, "ore.Iron") == kOre);
	CHECK(FamilyOf(1, "ore.Iron") == -1 && FamilyOf(3, "pin") == -1);

	// Nearest first by ground distance; z is ignored.
	std::vector<GoToItemState::SourceData> entries(3);
	entries[0].x = 9000;
	entries[0].y = 0;
	entries[1].x = 100;
	entries[1].y = 0;
	entries[1].z = 99999;
	entries[2].x = 0;
	entries[2].y = 3000;
	SortNearest(entries, 0, 0);
	CHECK(entries[0].x == 100 && entries[1].y == 3000 && entries[2].x == 9000);

	// A failed icon is retried at most kIconAttempts times; a found one never.
	CHECK(ShouldRetryIcon(0, 0) && ShouldRetryIcon(0, 2) && !ShouldRetryIcon(0, 3));
	CHECK(!ShouldRetryIcon(7, 0));
}

static void TestOreMerge()
{
	// The ore actors and the Mass entities report the same deposit, not always at the
	// same centimetre: entries within kSameSpotCm are one, the first kept, order
	// unchanged, deposits further apart kept.
	std::vector<GoToItemState::SourceData> entries(7);
	entries[0].x    = 1000;
	entries[0].y    = 2000;
	entries[0].name = "actor";
	entries[1].x    = 5000;
	entries[2].x    = 1000;
	entries[2].y    = 2000;
	entries[2].name = "mass"; // same spot
	entries[3].x    = 9000;
	entries[4].x    = 5000; // same spot as [1]
	entries[5].x    = 1000 + 149;
	entries[5].y    = 2000;
	entries[5].name = "near"; // just inside
	entries[6].x    = 1000 + 151;
	entries[6].y    = 2000;
	entries[6].name = "apart"; // just outside, across a cell edge
	DedupeNear(entries);
	CHECK(entries.size() == 4);
	CHECK(entries[0].name == "actor" && entries[1].x == 5000 && entries[2].x == 9000 && entries[3].name == "apart");

	// Negative coordinates and a spot straddling the origin cell edge.
	std::vector<GoToItemState::SourceData> edge(3);
	edge[0].x = -10;
	edge[1].x = 10;
	edge[2].x = -400;
	DedupeNear(edge);
	CHECK(edge.size() == 2 && edge[0].x == -10 && edge[1].x == -400);

	// Exactly kSameSpotCm apart is one deposit, on the diagonal the distance counts, and
	// an entry is compared with the kept ones only: 0, 100, 200 keep 0 and 200.
	std::vector<GoToItemState::SourceData> reach(6);
	reach[0].x = 0;
	reach[1].x = 150; // exactly on the limit: dropped
	reach[2].x = 5000;
	reach[2].y = 5000;
	reach[3].x = 5100;
	reach[3].y = 5100; // 141 cm: dropped
	reach[4].x = 9000;
	reach[5].x = 9000;
	reach[5].y = 110; // 110 cm: dropped
	DedupeNear(reach);
	CHECK(reach.size() == 3 && reach[0].x == 0 && reach[1].x == 5000 && reach[2].x == 9000);
	std::vector<GoToItemState::SourceData> chain(3);
	chain[0].x = 0;
	chain[1].x = 100;
	chain[2].x = 200;
	DedupeNear(chain);
	CHECK(chain.size() == 2 && chain[0].x == 0 && chain[1].x == 200);

	// The same spot under another resource is another deposit.
	CHECK(PositionKey("ore.Iron", 1000.0, 2000.0) != PositionKey("ore.Copper", 1000.0, 2000.0));

	std::vector<GoToItemState::SourceData> none;
	DedupeNear(none);
	CHECK(none.empty());
}

static void TestOreStore()
{
	// A query copies out the 256 nearest of a category (CopySources); the first kMaxSources after
	// SortNearest are the nearest, whatever order the scan found them in.
	CHECK(kMaxSources == 256);
	const int                              total = 300;
	std::vector<GoToItemState::SourceData> entries(total);
	for (int i = 0; i < total; ++i)
	{
		// Distance (i * 37) % 300 * 100 along x: a shuffled set of 300 distinct distances.
		entries[i].x   = static_cast<double>((i * 37) % total) * 100.0;
		entries[i].key = static_cast<uint64_t>(i);
	}
	SortNearest(entries, 0, 0);
	bool sorted = true;
	for (size_t i = 1; i < entries.size(); ++i)
		sorted = sorted && entries[i - 1].x <= entries[i].x;
	CHECK(sorted);
	CHECK(entries[kMaxSources - 1].x == 255 * 100.0);
	CHECK(entries[kMaxSources].x == 256 * 100.0);
}

// What at the main menu reaches the map menu flag: a tracked foundable.* target or the
// window needs the lists family, an ore target does not. This is why the flag was written
// on the menu's controller with a saved foundable target, and not with ore only.
static void TestListsNeed()
{
	const unsigned L = FamilyBit(kLists);

	NeedTimer ore;
	ore.Touch(FamilyOf(2, "ore.Iron"));
	CHECK(ore.Needed(kOre) && !ore.Needed(kLists));
	for (int i = 0; i < 12; ++i)
		CHECK((ore.Advance(1.0) & L) == 0);

	NeedTimer foundable;
	foundable.Touch(FamilyOf(1, "foundable.Drone"));
	CHECK(foundable.Needed(kLists) && !foundable.Needed(kOre));
	CHECK(foundable.Advance(0.016) == L);
	for (int i = 0; i < 4; ++i)
	{
		foundable.Touch(FamilyOf(1, "foundable.Drone"));
		CHECK(foundable.Advance(1.0) == 0);
	}
	foundable.Touch(FamilyOf(1, "foundable.Drone"));
	CHECK(foundable.Advance(1.0) == L);

	NeedTimer wanted;
	CHECK(!wanted.Needed(kLists));
	wanted.SetWanted(true);
	CHECK(wanted.Needed(kLists));
	CHECK((wanted.Advance(0.016) & L) == L);
}

// Only the game's own world is scanned; the main menu's world and the load screen's
// empty name are not.
static void TestGameWorld()
{
	CHECK(IsGameWorldName("ChimeraMain"));
	CHECK(!IsGameWorldName("Map_MainMenu"));
	CHECK(!IsGameWorldName("Untitled"));
	CHECK(!IsGameWorldName(""));
	CHECK(IsGameWorldName("chimeramain"));
}

static void TestMapFlag()
{
	using A = MapFlagAction;
	// MapFlagStep(hasFlag, needed, raised, mayWrite, scanDue, flag, mapClosedKnown)

	// A controller without the flag (the main menu's) never gets any action, whatever the
	// need says, so nothing is written past the end of its object.
	for (int bits = 0; bits < 64; ++bits)
		CHECK(MapFlagStep(false, bits & 1, bits & 2, bits & 4, bits & 8, static_cast<uint8_t>((bits & 16) ? 1 : 0), bits & 32) == A::None);

	// Needed: raise only when allowed to write, a scan is due and the flag is clear.
	CHECK(MapFlagStep(true, true, false, true, true, 0, true) == A::Raise);
	CHECK(MapFlagStep(true, true, false, false, true, 0, true) == A::None); // client: never writes
	CHECK(MapFlagStep(true, true, false, true, false, 0, true) == A::None); // not due yet
	CHECK(MapFlagStep(true, true, false, true, true, 1, true) == A::None);  // already set: not ours to claim
	CHECK(MapFlagStep(true, true, true, true, true, 1, true) == A::None);   // still raised, kept
	CHECK(MapFlagStep(true, true, true, true, true, 0, true) == A::Raise);  // the game cleared it: raise again

	// Need ended: lower only a flag that is set and a map known to be closed, and only
	// when something was raised.
	CHECK(MapFlagStep(true, false, true, true, true, 1, true) == A::Lower);
	CHECK(MapFlagStep(true, false, true, true, true, 1, false) == A::None); // map open or not watched
	CHECK(MapFlagStep(true, false, true, true, true, 0, true) == A::None);  // already clear
	CHECK(MapFlagStep(true, false, false, true, true, 1, true) == A::None); // never raised by us
}

/// Each scanned kind follows its own module switch.
static void TestKindSwitches()
{
	using GoToItemModules::Id;
	using GoToItemModules::SetOn;
	CHECK(KindSwitchedOn(1));
	CHECK(KindSwitchedOn(2));
	SetOn(Id::MapEntries, false);
	CHECK(!KindSwitchedOn(1));
	CHECK(KindSwitchedOn(2));
	SetOn(Id::MapEntries, true);
	SetOn(Id::OreDeposits, false);
	CHECK(KindSwitchedOn(1));
	CHECK(!KindSwitchedOn(2));
	SetOn(Id::OreDeposits, true);
}

int main()
{
	TestFnv();
	TestRounding();
	TestPoi();
	TestKeys();
	TestNames();
	TestNeedTimer();
	TestFamilies();
	TestOreMerge();
	TestOreStore();
	TestListsNeed();
	TestGameWorld();
	TestMapFlag();
	TestKindSwitches();
	if (g_fail == 0) std::printf("mapscan_test: all passed\n");
	return g_fail == 0 ? 0 : 1;
}
