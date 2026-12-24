// Unit test for the place list (PlaceBook in gotoitem_places.h), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\places_test.cpp /Fe:places_test.exe && places_test.exe

#include "gotoitem_places.h"

#include <cstdio>
#include <set>

using namespace GoToItemPlaces;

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

static GoToPlace MakePlace(const char* name, double x, double y, double z, int32_t actorIndex = -1, const char* icon = "")
{
	GoToPlace p = {};
	p.size      = sizeof(GoToPlace);
	std::snprintf(p.name, sizeof(p.name), "%s", name);
	std::snprintf(p.iconItemKey, sizeof(p.iconItemKey), "%s", icon);
	p.x           = x;
	p.y           = y;
	p.z           = z;
	p.actorIndex  = actorIndex;
	p.actorSerial = actorIndex >= 0 ? 0 : -1;
	return p;
}

int main()
{
	const ActorResolver none = [](const Place&, double&, double&, double&) { return false; };

	// Keys: never 0, never reused, even after the place is gone or the book cleared.
	{
		PlaceBook          book(7);
		std::set<uint64_t> seen;
		bool               allNonZero = true, allNew = true;
		for (int i = 0; i < 50; ++i)
		{
			const uint64_t key = book.Add(MakePlace("a", 0, 0, 0));
			allNonZero         = allNonZero && key != 0;
			allNew             = allNew && seen.insert(key).second;
			if (i % 3 == 0) book.Remove(key);
		}
		book.Clear();
		for (int i = 0; i < 10; ++i)
		{
			const uint64_t key = book.Add(MakePlace("b", 0, 0, 0));
			allNonZero         = allNonZero && key != 0;
			allNew             = allNew && seen.insert(key).second;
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

	// A place never closes by itself: many ticks, fixed point or followed actor, and it
	// is still open at the same spot (the player standing on it, at 0 m, included).
	{
		PlaceBook      book(5);
		const uint64_t key = book.Add(MakePlace("fab", 0, 0, 0));
		for (int i = 0; i < 100; ++i)
			book.Update(none);
		Place p;
		CHECK(book.Known(key) && book.Count() == 1);
		CHECK(book.Get(key, p) && p.x == 0 && p.y == 0 && p.z == 0);
	}

	// Prepare makes the key without opening the place; Insert opens it. A Track the
	// state refuses is never inserted, so the book holds nothing for it.
	{
		PlaceBook book(5);
		Place     p;
		CHECK(book.Prepare(MakePlace("fab", 0, 0, 0, 7, "Item_Iron"), p));
		CHECK(p.key != 0 && p.name == "fab" && p.iconItemKey == "Item_Iron" && p.actorIndex == 7);
		CHECK(!book.Known(p.key) && book.Count() == 0);
		book.Update(none); // nothing open yet
		CHECK(book.Count() == 0);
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
		PlaceBook           book(5);
		int                 asked    = 0;
		const ActorResolver counting = [&](const Place&, double&, double&, double&)
		{
			++asked;
			return false;
		};
		const uint64_t key = book.Add(MakePlace("fixed", 100, 200, 300));
		book.Update(counting);
		CHECK(asked == 0);
		Place p;
		CHECK(book.Get(key, p) && p.x == 100 && p.y == 200 && p.z == 300);
	}

	// An actor: its position is followed; gone keeps the last position and the place
	// stays open; it follows again when the actor resolves again; Untrack still closes it.
	{
		PlaceBook           book(5);
		double              ax = 5000, ay = 0, az = 0;
		bool                alive = true;
		const ActorResolver actor = [&](const Place& p, double& x, double& y, double& z)
		{
			if (!alive || p.actorIndex != 42) return false;
			x = ax;
			y = ay;
			z = az;
			return true;
		};
		const uint64_t key = book.Add(MakePlace("drone", 0, 0, 0, 42));
		book.Update(actor);
		Place p;
		CHECK(book.Get(key, p) && p.x == 5000);
		ax = 6000;
		book.Update(actor);
		CHECK(book.Get(key, p) && p.x == 6000);
		alive = false;
		ax    = 9000; // moves while unresolved: not seen
		for (int i = 0; i < 10; ++i)
			book.Update(actor);
		CHECK(book.Known(key));
		CHECK(book.Get(key, p) && p.x == 6000 && p.y == 0 && p.z == 0);
		alive = true; // the same object is back
		book.Update(actor);
		CHECK(book.Known(key) && book.Get(key, p) && p.x == 9000);
		alive = false;
		CHECK(book.Remove(key)); // untrack closes it, resolved or not
		CHECK(!book.Known(key) && book.Count() == 0);
	}

	// A place on a different index than the resolver knows (a recycled slot) is never
	// moved to that object's position.
	{
		PlaceBook           book(5);
		const ActorResolver other = [](const Place& p, double& x, double& y, double& z)
		{
			if (p.actorIndex != 42) return false;
			x = 1;
			y = 2;
			z = 3;
			return true;
		};
		const uint64_t key = book.Add(MakePlace("drone", 700, 800, 900, 43));
		book.Update(other);
		Place p;
		CHECK(book.Known(key) && book.Get(key, p) && p.x == 700 && p.y == 800 && p.z == 900);
	}

	// A session load clears every place, resolved or not, and hands back the keys.
	{
		PlaceBook      book(5);
		const uint64_t a = book.Add(MakePlace("a", 1, 1, 1));
		const uint64_t b = book.Add(MakePlace("b", 2, 2, 2, 42));
		book.Update(none);
		std::vector<uint64_t> closed;
		book.Clear(&closed);
		CHECK(closed.size() == 2 && book.Count() == 0 && !book.Known(a) && !book.Known(b));
	}

	// Sources, names and keys.
	{
		PlaceBook                              book(5);
		const uint64_t                         key = book.Add(MakePlace("Fabricator v.2", 1, 2, 3, -1, "Item_Iron"));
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
		PlaceBook             book(5);
		const uint64_t        a = book.Add(MakePlace("a", 0, 0, 0));
		const uint64_t        b = book.Add(MakePlace("b", 0, 0, 0));
		std::vector<uint64_t> closed;
		book.Clear(&closed);
		CHECK(closed.size() == 2);
		CHECK(book.Count() == 0 && !book.Known(a) && !book.Known(b));
	}

	if (g_fail == 0) std::printf("places_test: all checks passed\n");
	return g_fail == 0 ? 0 : 1;
}
