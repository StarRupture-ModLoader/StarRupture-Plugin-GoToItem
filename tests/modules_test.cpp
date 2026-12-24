// Unit test for GoToItemModules, outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I"GoToItem\Go To Item" tests\modules_test.cpp /Fe:modules_test.exe && modules_test.exe

#include "gotoitem_modules_pure.h"

#include <cstdio>
#include <set>
#include <string>

using namespace GoToItemModules;

/// Failed checks so far.
static int g_fail = 0;

/// Counts and prints a condition that does not hold.
#define CHECK(cond)                                                                                                                        \
	do                                                                                                                                     \
	{                                                                                                                                      \
		if (!(cond))                                                                                                                       \
		{                                                                                                                                  \
			std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                            \
			++g_fail;                                                                                                                      \
		}                                                                                                                                  \
	} while (0)

/// Every module is listed in Id order, on by default, under its own key.
static void TestTable()
{
	std::set<std::string> keys;
	for (size_t i = 0; i < kCount; ++i)
	{
		const Info& m = kModules[i];
		CHECK(static_cast<size_t>(m.id) == i);
		CHECK(m.byDefault);
		CHECK(On(m.id) == m.byDefault);
		CHECK(std::string(KeyOf(m.id)) == m.key);
		keys.insert(m.key);
	}
	CHECK(keys.size() == kCount);
	CHECK(std::string(kSection) == "Features");
}

/// The server build has the receiver, standing machine and public API modules only.
static void TestServerList()
{
	std::set<std::string> keys;
	for (const Info& m : kModules)
		if (m.onServer) keys.insert(m.key);
	CHECK((keys == std::set<std::string>{ "CargoReceivers", "StandingMachines", "PublicApi" }));
}

/// A switch goes off and on again, and leaves the others alone.
static void TestSwitches()
{
	for (const Info& m : kModules)
	{
		SetOn(m.id, false);
		CHECK(!On(m.id));
		for (const Info& other : kModules)
			if (other.id != m.id) CHECK(On(other.id));
		SetOn(m.id, true);
		CHECK(On(m.id));
	}
}

/// A part runs only with its switch on and the game version supporting it.
static void TestEffective()
{
	CHECK(EffectiveOn(Id::OreDeposits, true));
	CHECK(!EffectiveOn(Id::OreDeposits, false));
	SetOn(Id::OreDeposits, false);
	CHECK(!EffectiveOn(Id::OreDeposits, true));
	CHECK(!EffectiveOn(Id::OreDeposits, false));
	SetOn(Id::OreDeposits, true);
}

/// Every pair of wanted and current state.
static void TestEdges()
{
	CHECK(EdgeFor(true, false) == Edge::Enable);
	CHECK(EdgeFor(false, true) == Edge::Disable);
	CHECK(EdgeFor(true, true) == Edge::None);
	CHECK(EdgeFor(false, false) == Edge::None);
}

/// Runs every test; returns 1 when any check failed.
int main()
{
	TestTable();
	TestServerList();
	TestSwitches();
	TestEffective();
	TestEdges();
	std::printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
	return g_fail ? 1 : 0;
}
