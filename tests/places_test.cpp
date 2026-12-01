// Unit test for the place list (PlaceBook in gotoitem_places.h), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\places_test.cpp /Fe:places_test.exe && places_test.exe

#include "gotoitem_places.h"

#include <cstdio>
#include <set>

using namespace GoToItemPlaces;

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static GoToPlace MakePlace(const char* name, double x, double y, double z, int32_t actorIndex = -1, const char* icon = "")
{
	GoToPlace p = {};
	p.size = sizeof(GoToPlace);
	std::snprintf(p.name, sizeof(p.name), "%s", name);
	std::snprintf(p.iconItemKey, sizeof(p.iconItemKey), "%s", icon);
	p.x = x;
	p.y = y;
	p.z = z;
	p.actorIndex = actorIndex;
	p.actorSerial = actorIndex >= 0 ? 0 : -1;
	return p;
}

static PlayerPos At(double x, double y, double z)
{
	PlayerPos p;
	p.valid = true;
	p.x = x;
	p.y = y;
	p.z = z;
	return p;
}

int main()
{
	const ActorResolver none = [](const Place&, double&, double&, double&) { return false; };

	// Keys: never 0, never reused, even after the place is gone or the book cleared.
	{
		PlaceBook book(7);
		std::set<uint64_t> seen;
		bool allNonZero = true, allNew = true;
		for (int i = 0; i < 50; ++i)
		{
			const uint64_t key = book.Add(MakePlace("a", 0, 0, 0));
			allNonZero = allNonZero && key != 0;
			allNew = allNew && seen.insert(key).second;
			if (i % 3 == 0)
				book.Remove(key);
		}
		book.Clear();
		for (int i = 0; i < 10; ++i)
		{
			const uint64_t key = book.Add(MakePlace("b", 0, 0, 0));
			allNonZero = allNonZero && key != 0;
			allNew = allNew && seen.insert(key).second;
		}
		CHECK(allNonZero);
		CHECK(allNew);
		PlaceBook zeroSeed(0);
		CHECK(zeroSeed.Add(MakePlace("z", 0, 0, 0)) != 0);
	}

	// Two loads (two seeds) do not start on the same key.
	{
		PlaceBook first(1111), second(2222);
		CHECK(first.Add(MakePlace("a", 0, 0, 0)) != second.Add(MakePlace("a", 0, 0, 0)));
	}

	// Untrack of an unknown key.
	{
		PlaceBook book(5);
		CHECK(!book.Remove(12345));
		const uint64_t key = book.Add(MakePlace("a", 0, 0, 0));
		CHECK(book.Remove(key));
		CHECK(!book.Remove(key));
		CHECK(!book.Known(key));
	}

	// Arrival: 9.9 m closes, 10.1 m does not (cm in, metres out).
	{
		PlaceBook book(5);
		const uint64_t key = book.Add(MakePlace("fab", 10000, 0, 0));
		CHECK(book.Update(none, At(10000 + 1010, 0, 0)).empty());
		CHECK(book.Known(key));
		const std::vector<uint64_t> closed = book.Update(none, At(10000 + 990, 0, 0));
		CHECK(closed.size() == 1 && closed[0] == key);
		CHECK(!book.Known(key));
	}

	// Arrival is on the ground plane: height never keeps a place open (a place at z = 0
	// is reached from any height) nor closes one the pawn is far from; an absent pawn
	// never closes a place.
	{
		PlaceBook book(5);
		const uint64_t key = book.Add(MakePlace("fab", 0, 0, 0));
		CHECK(book.Update(none, At(1100, 0, 0)).empty());
		CHECK(book.Update(none, PlayerPos()).empty());
		CHECK(book.Known(key));
		const std::vector<uint64_t> closed = book.Update(none, At(0, 0, 90000));
		CHECK(closed.size() == 1 && closed[0] == key);
	}

	// Prepare makes the key without opening the place; Insert opens it. The state holds
	// the key between the two, so an arrival cannot close a key the state lacks.
	{
		PlaceBook book(5);
		Place p;
		CHECK(book.Prepare(MakePlace("fab", 0, 0, 0, 7, "Item_Iron"), p));
		CHECK(p.key != 0 && p.name == "fab" && p.iconItemKey == "Item_Iron" && p.actorIndex == 7);
		CHECK(!book.Known(p.key) && book.Count() == 0);
		CHECK(book.Update(none, At(0, 0, 0)).empty());   // nothing to close yet
		book.Insert(p);
		CHECK(book.Known(p.key) && book.Count() == 1);
		Place q;
		CHECK(book.Prepare(MakePlace("b", 0, 0, 0), q) && q.key != p.key);
		CHECK(book.Add(MakePlace("c", 0, 0, 0)) != p.key);
	}

	// The seed for the next load: one more than the process kept, never 0.
	{
		CHECK(NextSeed(nullptr) == 1u);
		CHECK(NextSeed("") == 1u);
		CHECK(NextSeed("abc") == 1u);
		CHECK(NextSeed("0") == 1u);
		CHECK(NextSeed("1") == 2u);
		CHECK(NextSeed("41") == 42u);
		CHECK(NextSeed("4294967294") == 4294967295u);
		CHECK(NextSeed("4294967295") == 1u);
		CHECK(NextSeed("99999999999999999999") == 1u);
	}

	// A fixed point stays put and never asks the resolver.
	{
		PlaceBook book(5);
		int asked = 0;
		const ActorResolver counting = [&](const Place&, double&, double&, double&) { ++asked; return false; };
		const uint64_t key = book.Add(MakePlace("fixed", 100, 200, 300));
		CHECK(book.Update(counting, At(50000, 0, 0)).empty());
		CHECK(asked == 0);
		Place p;
		CHECK(book.Get(key, p) && p.x == 100 && p.y == 200 && p.z == 300);
	}

	// An actor: its position is followed; gone closes the place.
	{
		PlaceBook book(5);
		double ax = 5000, ay = 0, az = 0;
		bool alive = true;
		const ActorResolver actor = [&](const Place& p, double& x, double& y, double& z)
		{
			if (!alive || p.actorIndex != 42)
				return false;
			x = ax;
			y = ay;
			z = az;
			return true;
		};
		const uint64_t key = book.Add(MakePlace("drone", 0, 0, 0, 42));
		CHECK(book.Update(actor, At(-50000, 0, 0)).empty());
		Place p;
		CHECK(book.Get(key, p) && p.x == 5000);
		ax = 6000;
		CHECK(book.Update(actor, At(-50000, 0, 0)).empty());
		CHECK(book.Get(key, p) && p.x == 6000);
		alive = false;
		const std::vector<uint64_t> closed = book.Update(actor, At(-50000, 0, 0));
		CHECK(closed.size() == 1 && closed[0] == key);
		CHECK(!book.Known(key));
	}

	// Sources, names and keys.
	{
		PlaceBook book(5);
		const uint64_t key = book.Add(MakePlace("Fabricator v.2", 1, 2, 3, -1, "Item_Iron"));
		std::vector<GoToItemState::SourceData> sources;
		book.CopySources(key, sources);
		CHECK(sources.size() == 1 && sources[0].name == "Fabricator v.2" && sources[0].x == 1 && sources[0].z == 3);
		Place p;
		CHECK(book.Get(key, p) && p.iconItemKey == "Item_Iron");
		book.CopySources(key + 1000, sources);
		CHECK(sources.empty());

		uint64_t parsed = 0;
		CHECK(ParseKey(std::to_string(key), parsed) && parsed == key);
		CHECK(!ParseKey("", parsed) && !ParseKey("12a", parsed) && !ParseKey("-1", parsed));
		CHECK(!ParseKey("99999999999999999999", parsed));
		CHECK(ParseKey("18446744073709551615", parsed) && parsed == UINT64_MAX);
	}

	// Clear hands back the keys it closed.
	{
		PlaceBook book(5);
		const uint64_t a = book.Add(MakePlace("a", 0, 0, 0));
		const uint64_t b = book.Add(MakePlace("b", 0, 0, 0));
		std::vector<uint64_t> closed;
		book.Clear(&closed);
		CHECK(closed.size() == 2);
		CHECK(book.Count() == 0 && !book.Known(a) && !book.Known(b));
	}

	if (g_fail == 0)
		std::printf("places_test: all checks passed\n");
	return g_fail == 0 ? 0 : 1;
}
