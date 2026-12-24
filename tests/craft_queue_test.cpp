// Unit test for the craft queue (gotoitem_craft_queue), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I"GoToItem\Go To Item" tests\craft_queue_test.cpp /Fe:craft_queue_test.exe && craft_queue_test.exe

#include "gotoitem_craft_queue.h"

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

using namespace GoToItemSources;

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

static std::vector<CraftEvent> DrainAll(CraftQueue& queue, size_t limit = 100000)
{
	std::vector<CraftEvent> out;
	queue.Drain(limit, [&](const CraftEvent& event) { out.push_back(event); });
	return out;
}

static void TestOrderAndEmpty()
{
	CraftQueue queue;
	CHECK(DrainAll(queue).empty());

	CHECK(queue.Push(5, 1, 0x1000));
	CHECK(queue.Push(6, 2, 0x1000));
	CHECK(queue.Push(7, 3, 0x1000));

	const std::vector<CraftEvent> got = DrainAll(queue);
	CHECK(got.size() == 3);
	CHECK(got[0].index == 5 && got[0].serial == 1 && got[0].worldKey == 0x1000);
	CHECK(got[1].index == 6 && got[2].index == 7);

	// Drained means gone.
	CHECK(DrainAll(queue).empty());
}

static void TestBounded()
{
	CraftQueue queue;
	for (uint32_t i = 0; i < CraftQueue::kCapacity; ++i)
		CHECK(queue.Push(i + 1, 1, 0x1000)); // nothing is dropped below the bound

	CHECK(!queue.Push(9999, 1, 0x1000)); // full: the newest is dropped
	CHECK(!queue.Push(10000, 1, 0x1000));

	const std::vector<CraftEvent> got = DrainAll(queue);
	CHECK(got.size() == CraftQueue::kCapacity);
	CHECK(got.front().index == 1 && got.back().index == CraftQueue::kCapacity);

	// Room again once drained, and the ring keeps its order after wrapping.
	for (int round = 0; round < 3; ++round)
	{
		for (uint32_t i = 0; i < 200; ++i)
			CHECK(queue.Push(i + 1, round + 1, 0x1000));
		const std::vector<CraftEvent> wrapped = DrainAll(queue);
		CHECK(wrapped.size() == 200);
		for (uint32_t i = 0; i < wrapped.size(); ++i)
			CHECK(wrapped[i].index == i + 1 && wrapped[i].serial == static_cast<uint32_t>(round + 1));
	}
}

static void TestDrainLimit()
{
	CraftQueue queue;
	for (uint32_t i = 0; i < 40; ++i)
		queue.Push(i + 1, 1, 0x1000);

	std::vector<CraftEvent> first;
	CHECK(queue.Drain(16, [&](const CraftEvent& event) { first.push_back(event); }) == 16);
	CHECK(first.size() == 16 && first.front().index == 1 && first.back().index == 16);

	// The rest stays queued, oldest first.
	const std::vector<CraftEvent> rest = DrainAll(queue);
	CHECK(rest.size() == 24 && rest.front().index == 17 && rest.back().index == 40);

	CHECK(queue.Drain(0, [](const CraftEvent&) {}) == 0);
}

static void TestDedupe()
{
	CraftQueue queue;
	CHECK(queue.Push(5, 1, 0x1000));
	CHECK(queue.Push(5, 1, 0x1000)); // the same crafter in the same world: kept once
	CHECK(queue.Push(5, 2, 0x1000)); // a reused slot is a different crafter
	CHECK(queue.Push(5, 1, 0x2000)); // another world is another entry
	CHECK(DrainAll(queue).size() == 3);

	// Once drained, the crafter can signal again.
	CHECK(queue.Push(5, 1, 0x1000));
	CHECK(DrainAll(queue).size() == 1);

	// A full queue still accepts a repeat of what it holds: nothing is lost.
	for (uint32_t i = 0; i < CraftQueue::kCapacity; ++i)
		queue.Push(i + 1, 1, 0x1000);
	CHECK(queue.Push(3, 1, 0x1000));
	CHECK(!queue.Push(9999, 1, 0x1000));
}

static void TestStaleSkippedByCaller()
{
	CraftQueue queue;
	queue.Push(1, 1, 0x1000); // current world, alive
	queue.Push(2, 1, 0x2000); // another world
	queue.Push(3, 7, 0x1000); // demolished

	// The caller decides what is stale; every event still comes out once.
	std::vector<CraftEvent> kept;
	size_t                  seen = 0;
	queue.Drain(16,
	            [&](const CraftEvent& event)
	            {
					++seen;
					if (event.worldKey != 0x1000 || event.serial == 7) return;
					kept.push_back(event);
				});
	CHECK(seen == 3);
	CHECK(kept.size() == 1 && kept[0].index == 1);
	CHECK(DrainAll(queue).empty());
}

static void TestClear()
{
	CraftQueue queue;
	for (uint32_t i = 0; i < 10; ++i)
		queue.Push(i + 1, 1, 0x1000);
	queue.Clear();
	CHECK(DrainAll(queue).empty());
	CHECK(queue.Push(1, 1, 0x1000));
	CHECK(DrainAll(queue).size() == 1);
}

static void TestThreads()
{
	// Pushing from several threads while the tick drains: nothing duplicated, no
	// more than was pushed, and what was accepted is either drained or still queued.
	CraftQueue               queue;
	std::atomic<uint32_t>    accepted{ 0 };
	std::vector<std::thread> pushers;
	for (uint32_t t = 0; t < 4; ++t)
	{
		pushers.emplace_back(
			[&, t]
			{
				for (uint32_t i = 0; i < 2000; ++i)
				{
					if (queue.Push(t * 100000 + i + 1, 1, 0x1000)) accepted.fetch_add(1);
				}
			});
	}

	size_t drained = 0;
	for (int i = 0; i < 200; ++i)
		drained += queue.Drain(16, [](const CraftEvent&) {});
	for (std::thread& pusher : pushers)
		pusher.join();
	drained += DrainAll(queue).size();

	CHECK(drained == accepted.load());
}

static void TestSignalNameFilter()
{
	SignalNameFilter filter;
	int              textCalls  = 0;
	auto             wantedText = [&]
	{
		++textCalls;
		return true;
	};
	auto otherText = [&]
	{
		++textCalls;
		return false;
	};

	// A name not met before asks for its text once, then is answered by number.
	CHECK(!filter.Matches(11, otherText));
	CHECK(!filter.Matches(11, otherText));
	CHECK(!filter.Matches(12, otherText));
	CHECK(textCalls == 2);
	CHECK(filter.Matches(99, wantedText));
	CHECK(filter.Matches(99, wantedText));
	CHECK(filter.Matches(99, otherText));
	CHECK(!filter.Matches(11, wantedText));
	CHECK(textCalls == 3);

	// None is never wanted and never asks.
	CHECK(!filter.Matches(0, wantedText));
	CHECK(textCalls == 3);

	// Past the remembered names, a new name still gets the right answer from its text.
	SignalNameFilter full;
	for (uint64_t n = 1; n <= SignalNameFilter::kMaxRejected + 10; ++n)
		CHECK(!full.Matches(n, otherText));
	textCalls = 0;
	CHECK(!full.Matches(SignalNameFilter::kMaxRejected + 5, otherText));
	CHECK(full.Matches(5000, wantedText));
	CHECK(full.Matches(5000, otherText));
	CHECK(textCalls == 2); // the unseen name and the first 5000 asked; the second 5000 was remembered
}

int main()
{
	TestOrderAndEmpty();
	TestBounded();
	TestDrainLimit();
	TestDedupe();
	TestStaleSkippedByCaller();
	TestClear();
	TestThreads();
	TestSignalNameFilter();

	std::printf(g_fail ? "FAILED: %d check(s)\n" : "craft_queue_test: all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
