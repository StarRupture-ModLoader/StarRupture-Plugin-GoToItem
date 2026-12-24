// Unit test for GoToItemHandleIndex, outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I"GoToItem\Go To Item" tests\handle_index_test.cpp /Fe:handle_index_test.exe && handle_index_test.exe

#include "gotoitem_handle_index.h"

#include <cstdio>
#include <utility>
#include <vector>

using namespace GoToItemHandleIndex;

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

struct H
{
	int32_t i, s;
};

static int g_reads = 0;

static auto At(const std::vector<H>& v)
{
	return [&v](int32_t d, int32_t* i, int32_t* s)
	{
		++g_reads;
		*i = v[d].i;
		*s = v[d].s;
		return true;
	};
}

static void TestFindsFirst()
{
	std::vector<H> v = { { 1, 1 }, { 2, 1 }, { 3, 1 }, { 2, 1 } };
	Cache          c;
	c.Begin(4);
	CHECK(c.Find(2, 1, 4, At(v)) == 1);
	CHECK(c.Find(3, 1, 4, At(v)) == 2);
	CHECK(c.Find(2, 2, 4, At(v)) == -1); // serial differs
	CHECK(c.Find(9, 1, 4, At(v)) == -1);
}

static void TestRepeatIsCheap()
{
	std::vector<H> v;
	for (int i = 0; i < 500; ++i)
		v.push_back({ i, 7 });
	Cache c;
	c.Begin(500);
	CHECK(c.Find(400, 7, 500, At(v)) == 400);
	CHECK(c.Find(999, 7, 500, At(v)) == -1);
	g_reads = 0;
	c.Begin(500);
	CHECK(c.Find(400, 7, 500, At(v)) == 400);
	CHECK(c.Find(999, 7, 500, At(v)) == -1);
	CHECK(g_reads == 1); // one re-check of the hit, none for the miss
}

static void TestStaleHintIsNotTrusted()
{
	std::vector<H> v = { { 1, 1 }, { 2, 1 }, { 3, 1 } };
	Cache          c;
	c.Begin(3);
	CHECK(c.Find(3, 1, 3, At(v)) == 2);
	std::swap(v[0], v[2]); // same count, order changed
	c.Begin(3);
	CHECK(c.Find(3, 1, 3, At(v)) == 0);
	v = { { 1, 1 } }; // shrank
	c.Begin(1);
	CHECK(c.Find(3, 1, 1, At(v)) == -1);
}

static void TestCountChangeAndRefreshForgetMisses()
{
	std::vector<H> v = { { 1, 1 } };
	Cache          c;
	c.Begin(1);
	CHECK(c.Find(5, 1, 1, At(v)) == -1);
	v.push_back({ 5, 1 });
	c.Begin(2); // count changed
	CHECK(c.Find(5, 1, 2, At(v)) == 1);

	v = { { 1, 1 }, { 2, 1 } };
	c.Begin(2);
	CHECK(c.Find(5, 1, 2, At(v)) == -1);
	v[1] = { 5, 1 }; // same count, a miss becomes a hit
	for (int n = 0; n < kRefreshEvery; ++n)
		c.Begin(2);
	CHECK(c.Find(5, 1, 2, At(v)) == 1);
}

static void TestFoundPositionSurvivesCountChange()
{
	std::vector<H> v = { { 1, 1 }, { 2, 1 } };
	Cache          c;
	c.Begin(2);
	CHECK(c.Find(2, 1, 2, At(v)) == 1);
	v.push_back({ 3, 1 });
	g_reads = 0;
	c.Begin(3); // count changed, the found position stays
	CHECK(c.Find(2, 1, 3, At(v)) == 1);
	CHECK(g_reads == 1);
}

static void TestReset()
{
	std::vector<H> v = { { 1, 1 } };
	Cache          c;
	c.Begin(1);
	CHECK(c.Find(5, 1, 1, At(v)) == -1);
	v[0] = { 5, 1 };
	c.Reset();
	c.Begin(1);
	CHECK(c.Find(5, 1, 1, At(v)) == 0);
}

int main()
{
	TestFindsFirst();
	TestRepeatIsCheap();
	TestStaleHintIsNotTrusted();
	TestCountChangeAndRefreshForgetMisses();
	TestFoundPositionSurvivesCountChange();
	TestReset();
	std::printf(g_fail ? "FAILED: %d\n" : "OK\n", g_fail);
	return g_fail ? 1 : 0;
}
