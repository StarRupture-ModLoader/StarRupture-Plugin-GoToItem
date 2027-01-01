// Unit test for the tracked set and snapshot logic (gotoitem_state), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\state_test.cpp "GoToItem\Go To Item\gotoitem_state.cpp" /Fe:state_test.exe && state_test.exe

#include "gotoitem_state.h"

#include <atomic>
#include <cstdio>
#include <thread>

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

static std::vector<SourceData> g_sources[4];
static const char*             kNames[4] = { "A", "B", "C", "D" };

static void GetSources(uint32_t, const std::string& key, std::vector<SourceData>& out)
{
	for (int i = 0; i < 4; ++i)
		if (key == kNames[i]) out = g_sources[i];
}
static std::string DisplayName(uint32_t, const std::string& key)
{
	return key == "A" ? "Alpha" : std::string();
}
static uint32_t IconId(uint32_t kind, const std::string& key)
{
	return key == "A" ? 40u + kind : 0u;
}

static Command Cmd(CommandType type, const char* key, uint64_t source = 0, uint32_t color = 0, bool quiet = false)
{
	Command c;
	c.type      = type;
	c.itemKey   = key;
	c.sourceKey = source;
	c.colorRgba = color;
	c.quiet     = quiet;
	return c;
}

static SourceData Src(uint64_t key, double xMeters, bool remote = false)
{
	SourceData s;
	s.key    = key;
	s.x      = xMeters * 100.0;
	s.remote = remote;
	return s;
}

static Camera Cam(double xMeters = 0.0)
{
	Camera c;
	c.valid = true;
	c.x     = xMeters * 100.0;
	return c;
}

static const ItemView* Find(const Snapshot& s, const char* key)
{
	for (const ItemView& i : s.tracked)
		if (i.itemKey == key) return &i;
	return nullptr;
}

// Kind-aware stand-ins: what the provider gives depends on the kind it is asked for.
static void KindSources(uint32_t kind, const std::string&, std::vector<SourceData>& out)
{
	const uint64_t base   = (static_cast<uint64_t>(kind) + 1) * 1000;
	const double   meters = static_cast<double>(base) / 10.0;
	out                   = { Src(base + 1, meters), Src(base + 2, meters + 10.0) };
}
static std::string KindName(uint32_t kind, const std::string& key)
{
	return "k" + std::to_string(kind) + ":" + key;
}
static uint32_t KindIcon(uint32_t kind, const std::string&)
{
	return 100u + kind;
}

static Command KCmd(CommandType type, uint32_t kind, const char* key, uint64_t source = 0, uint32_t color = 0, bool quiet = false)
{
	Command c = Cmd(type, key, source, color, quiet);
	c.kind    = kind;
	return c;
}

static const ItemView* FindKind(const Snapshot& s, uint32_t kind, const char* key)
{
	for (const ItemView& i : s.tracked)
		if (i.kind == kind && i.itemKey == key) return &i;
	return nullptr;
}

static std::vector<BrowseRow> g_rows;
static int                    g_rowCalls = 0;
static void                   CopyRows(std::vector<BrowseRow>& out)
{
	++g_rowCalls;
	out = g_rows;
}
static BrowseRow Row(uint32_t kind, const char* key, const char* name, float meters)
{
	BrowseRow r;
	r.kind          = kind;
	r.key           = key;
	r.name          = name;
	r.nearestMeters = meters;
	return r;
}

int main()
{
	Provider provider;
	provider.GetSources  = &GetSources;
	provider.DisplayName = &DisplayName;
	provider.IconId      = &IconId;

	// Kind and icon: a view carries both; a kind past PLACE is not a target.
	{
		State s;
		CHECK(s.Submit(Cmd(CommandType::Track, "A")) == GOTO_OK);
		Command other = Cmd(CommandType::Track, "poi.Cave");
		other.kind    = GOTO_KIND_PLACE + 1;
		CHECK(s.Submit(other) == GOTO_UNKNOWN_TARGET && !s.IsTracked(other.kind, "poi.Cave"));
		s.Tick(Cam(), provider);
		auto snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 1 && snap->tracked[0].kind == GOTO_KIND_ITEM && snap->tracked[0].iconId == 40u);
	}

	// Browse: never null, empty until built; the wanted flag is kept.
	{
		State s;
		CHECK(s.GetBrowse() && s.GetBrowse()->rows.empty());
		CHECK(!s.BrowseWanted());
		s.SetBrowseWanted(true);
		CHECK(s.BrowseWanted());
		s.SetBrowseWanted(false);
		CHECK(!s.BrowseWanted());
	}

	// Browse lease: an API caller that keeps asking holds the list for five seconds.
	{
		using Clock                = std::chrono::steady_clock;
		const Clock::time_point t0 = Clock::now();
		State                   s;
		CHECK(!s.BrowseWanted(t0));
		CHECK(!s.RenewBrowseLease(t0)); // false: it was not wanted until this call
		CHECK(s.BrowseWanted(t0));
		CHECK(s.BrowseWanted(t0 + std::chrono::seconds(4)));
		CHECK(!s.BrowseWanted(t0 + std::chrono::seconds(6)));
		CHECK(s.RenewBrowseLease(t0 + std::chrono::seconds(4))); // still held: true
		CHECK(s.BrowseWanted(t0 + std::chrono::seconds(8)));     // the renewal reached to 9 s
		CHECK(!s.BrowseWanted(t0 + std::chrono::seconds(10)));
		CHECK(!s.RenewBrowseLease(t0 + std::chrono::seconds(20))); // lapsed in between: false again
		CHECK(s.BrowseWanted(t0 + std::chrono::seconds(24)));
		// an earlier renewal never shortens the lease
		s.RenewBrowseLease(t0 + std::chrono::seconds(10));
		CHECK(s.BrowseWanted(t0 + std::chrono::seconds(24)));
		// the window's flag holds the list with or without a lease
		s.SetBrowseWanted(true);
		CHECK(s.BrowseWanted(t0 + std::chrono::seconds(60)));
		s.SetBrowseWanted(false);
		CHECK(!s.BrowseWanted(t0 + std::chrono::seconds(60)));
		// Reset drops the lease
		s.RenewBrowseLease(t0 + std::chrono::seconds(30));
		CHECK(s.BrowseWanted(t0 + std::chrono::seconds(31)));
		s.Reset();
		CHECK(!s.BrowseWanted(t0 + std::chrono::seconds(31)));
	}

	// Palette and the preferred slot.
	CHECK(PaletteColor(0) == 0xFFE69F00 && PaletteColor(6) == 0xFFCC79A7);
	CHECK(HashKey("") == 2166136261u);
	CHECK(HashKey("a") == 0xE40C292Cu); // FNV-1a 32 of "a"

	// A key that differs only in capitals is the same target, and the saved
	// spelling is what gets written back, resolved or not.
	{
		State s;
		CHECK(s.Submit(Cmd(CommandType::Track, "a")) == GOTO_OK);
		CHECK(s.Submit(Cmd(CommandType::Track, "NoSuchItem")) == GOTO_OK);
		CHECK(s.Submit(Cmd(CommandType::Track, "A")) == GOTO_ALREADY_TRACKED);
		CHECK(s.IsTracked("A") && s.IsTracked("nosuchitem"));
		CHECK(s.Submit(Cmd(CommandType::SetColor, "A", 0, 0xFF112233)) == GOTO_OK);
		s.Tick(Cam(), provider);
		auto snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 2 && snap->tracked[0].colorRgba == 0xFF112233);
		PersistData saved;
		CHECK(s.ConsumePersist(saved));
		CHECK(saved.tracked == (std::vector<std::string>{ "a", "NoSuchItem" }));
		CHECK(s.Submit(Cmd(CommandType::Untrack, "A")) == GOTO_OK);
		CHECK(!s.IsTracked("a"));
	}

	// Tracking: results, limit, order, colours.
	{
		State s;
		CHECK(s.Submit(Cmd(CommandType::Track, "")) == GOTO_BAD_ARGUMENT);
		CHECK(s.Submit(Cmd(CommandType::Untrack, "A")) == GOTO_NOT_TRACKED);
		CHECK(s.Submit(Cmd(CommandType::Track, "A")) == GOTO_OK);
		CHECK(s.Submit(Cmd(CommandType::Track, "A")) == GOTO_ALREADY_TRACKED);
		CHECK(s.IsTracked("A") && !s.IsTracked("B"));
		CHECK(s.Submit(Cmd(CommandType::Select, "B", 5)) == GOTO_NOT_TRACKED);

		s.Tick(Cam(), provider);
		auto snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 1 && snap->tracked[0].displayName == "Alpha");
		CHECK(snap->tracked[0].sources.empty() && snap->tracked[0].nearestMeters < 0.0f); // tracked with no source yet

		// Seven distinct colours however the hashes fall, and room well past seven.
		const char* keys[] = { "k1", "k2", "k3", "k4", "k5", "k6", "k7", "k8" };
		int         ok     = 0;
		for (const char* k : keys)
			ok += s.Submit(Cmd(CommandType::Track, k)) == GOTO_OK;
		CHECK(ok == 8); // A + 8 = 9 of 64
		s.Tick(Cam(), provider);
		snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 9);
		uint32_t seen = 0;
		for (const ItemView& i : snap->tracked)
			for (int c = 0; c < 7; ++c)
				if (i.colorRgba == PaletteColor(c)) seen |= 1u << c;
		CHECK(seen == 0x7F);
		CHECK(snap->tracked[0].itemKey == "A" && snap->tracked[6].itemKey == "k6");

		CHECK(s.Submit(Cmd(CommandType::ClearAll, "")) == GOTO_OK);
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked.empty());
	}

	// A colour override lives per item key, tracked or not.
	{
		State       s;
		PersistData persist;
		CHECK(s.Submit(Cmd(CommandType::SetColor, "A", 0, 0x00112233)) == GOTO_OK); // not tracked yet
		CHECK(s.Submit(Cmd(CommandType::SetColor, "", 0, 0x00112233)) == GOTO_BAD_ARGUMENT);
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->overrides.size() == 1 && s.GetSnapshot()->overrides[0].colorRgba == 0xFF112233);
		CHECK(s.ConsumePersist(persist) && persist.tracked.empty() && persist.overrides.size() == 1);
		CHECK(!s.ConsumePersist(persist));

		s.Submit(Cmd(CommandType::Track, "A"));
		s.Tick(Cam(), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->colorRgba == 0xFF112233);

		s.Submit(Cmd(CommandType::Untrack, "A"));
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->overrides.size() == 1); // kept on untrack
		s.Submit(Cmd(CommandType::Track, "A"));
		s.Tick(Cam(), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->colorRgba == 0xFF112233);

		s.Submit(Cmd(CommandType::SetColor, "A", 0, 0));
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->overrides.empty());
		CHECK(Find(*s.GetSnapshot(), "A")->colorRgba == PaletteColor(static_cast<int>(HashKey("A") % 7)));
	}

	// Restored entries are quiet: kept, but not written back.
	{
		State       s;
		PersistData persist;
		s.Submit(Cmd(CommandType::Track, "A", 0, 0, true));
		s.Submit(Cmd(CommandType::SetColor, "B", 0, 0x00445566, true));
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked.size() == 1 && s.GetSnapshot()->overrides.size() == 1);
		CHECK(!s.ConsumePersist(persist));
		s.Submit(Cmd(CommandType::Track, "C"));
		s.Tick(Cam(), provider);
		CHECK(s.ConsumePersist(persist) && persist.tracked.size() == 2 && persist.overrides.size() == 1);
	}

	// Sources: nearest first, flags, pick, cap, change counter.
	{
		State s;
		g_sources[0] = { Src(11, 500), Src(12, 100), Src(13, 300, true) };
		s.Submit(Cmd(CommandType::Track, "A"));
		s.Tick(Cam(0), provider);
		auto            snap = s.GetSnapshot();
		const ItemView* a    = Find(*snap, "A");
		CHECK(a && a->sources.size() == 3);
		CHECK(a->sources[0].key == 12 && a->sources[1].key == 13 && a->sources[2].key == 11);
		CHECK((a->sources[0].flags & GOTO_SOURCE_NEAREST) && (a->sources[1].flags & GOTO_SOURCE_REMOTE));
		CHECK(a->sources[0].distanceMeters > 99.9f && a->sources[0].distanceMeters < 100.1f);
		CHECK(a->nearestMeters == a->sources[0].distanceMeters);

		CHECK(s.Submit(Cmd(CommandType::Select, "A", 11)) == GOTO_OK);
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->selectedSourceKey == 11 && (a->sources[2].flags & GOTO_SOURCE_SELECTED));

		// Moving only changes distances: the counter stays put.
		const uint32_t counter = s.ChangeCounter();
		s.Tick(Cam(10), provider);
		CHECK(s.ChangeCounter() == counter);
		s.Tick(Cam(1000), provider); // order changes: the counter moves
		CHECK(s.ChangeCounter() == counter + 1);

		// A pick whose source is gone goes back to nearest.
		g_sources[0] = { Src(12, 100) };
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->selectedSourceKey == 0 && a->sources.size() == 1);

		// More than 16 sources: the nearest 16, the pick kept even when far.
		g_sources[0].clear();
		for (uint64_t k = 1; k <= 20; ++k)
			g_sources[0].push_back(Src(100 + k, static_cast<double>(k) * 10.0));
		s.Submit(Cmd(CommandType::Select, "A", 120));
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->sources.size() == GOTOITEM_MAX_SOURCES_PER_ITEM);
		CHECK(a->sources.back().key == 120 && (a->sources.back().flags & GOTO_SOURCE_SELECTED));

		s.ResetPicks();
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->selectedSourceKey == 0);

		// A pick whose source has not arrived yet (a client picks a base in the same
		// click that tracks the item): kept, with no position yet, and it takes effect
		// once the source shows up, whether the list was empty or just lacked it.
		g_sources[0].clear();
		s.Submit(Cmd(CommandType::Select, "A", 777));
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->selectedSourceKey == 0 && a->sources.empty());
		CHECK(a->picks.size() == 1 && a->picks[0].key == 777 && !a->picks[0].located && !a->picks[0].listed &&
		      a->picks[0].distanceMeters < 0.0f);
		g_sources[0] = { Src(12, 100), Src(13, 300) };
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->selectedSourceKey == 0 && a->picks.size() == 1 && !a->picks[0].listed && a->sources.size() == 2 &&
		      (a->sources[0].flags & GOTO_SOURCE_NEAREST));
		g_sources[0].push_back(Src(777, 900));
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->selectedSourceKey == 777 && (a->sources[2].flags & GOTO_SOURCE_SELECTED));
		CHECK(a->picks.size() == 1 && a->picks[0].listed && a->picks[0].located && a->picks[0].x == 90000.0);
		// Once listed and gone again, the pick stays, at the position it had, until unticked.
		g_sources[0].pop_back();
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->selectedSourceKey == 0 && a->picks.size() == 1 && a->picks[0].located && !a->picks[0].listed && a->picks[0].x == 90000.0 &&
		      a->picks[0].distanceMeters > 899.9f && a->picks[0].distanceMeters < 900.1f);
		g_sources[0].push_back(Src(777, 900));
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->selectedSourceKey == 777);
		// ResetPicks (a save loaded) drops every pick, listed or not.
		s.ResetPicks();
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->selectedSourceKey == 0 && Find(*s.GetSnapshot(), "A")->picks.empty());
		s.Submit(Cmd(CommandType::Select, "A", 888));
		s.ResetPicks();
		g_sources[0].push_back(Src(888, 50));
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->selectedSourceKey == 0);

		// An item that is not tracked, same rules.
		g_sources[0].clear();
		for (uint64_t k = 1; k <= 20; ++k)
			g_sources[0].push_back(Src(100 + k, static_cast<double>(k) * 10.0));
		std::vector<SourceView> views;
		BuildSourceViews(g_sources[0], Cam(0), {}, views);
		CHECK(views.size() == 16 && (views[0].flags & GOTO_SOURCE_NEAREST));
	}

	// The pick set: add, remove, convert from nearest, replace through Select.
	{
		State s;
		g_sources[0] = { Src(12, 100), Src(13, 300), Src(14, 500) };
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 13)) == GOTO_NOT_TRACKED);
		CHECK(s.Submit(Cmd(CommandType::RemovePick, "A", 13)) == GOTO_NOT_TRACKED);
		s.Submit(Cmd(CommandType::Track, "A"));
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 0)) == GOTO_BAD_ARGUMENT);
		s.Tick(Cam(0), provider);
		const ItemView* a = Find(*s.GetSnapshot(), "A");
		CHECK(a->picks.empty() && a->selectedSourceKey == 0); // nearest mode

		// The first pick on a target in nearest mode keeps the nearest as a pick too.
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 14)) == GOTO_OK);
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->picks.size() == 2 && a->picks[0].key == 12 && a->picks[1].key == 14); // nearest first
		CHECK(a->picks[0].listed && a->picks[0].located && a->picks[1].listed);
		CHECK(a->picks[0].distanceMeters > 99.9f && a->picks[0].distanceMeters < 100.1f);
		CHECK(a->selectedSourceKey == 12);
		CHECK((a->sources[0].flags & GOTO_SOURCE_SELECTED) && !(a->sources[1].flags & GOTO_SOURCE_SELECTED) &&
		      (a->sources[2].flags & GOTO_SOURCE_SELECTED));

		// Adding one already there changes nothing, and does not move the counter.
		const uint32_t counter = s.ChangeCounter();
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 14)) == GOTO_OK);
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->picks.size() == 2 && s.ChangeCounter() == counter);

		// Picks follow the player: the order is nearest first from where they stand.
		s.Tick(Cam(1000), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->picks[0].key == 14 && a->selectedSourceKey == 14);

		// Remove one; the last removal puts the target back in nearest mode, still tracked.
		CHECK(s.Submit(Cmd(CommandType::RemovePick, "A", 12)) == GOTO_OK);
		CHECK(s.Submit(Cmd(CommandType::RemovePick, "A", 99)) == GOTO_OK); // not a pick: nothing
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->picks.size() == 1 && a->picks[0].key == 14 && a->selectedSourceKey == 14);
		CHECK(s.Submit(Cmd(CommandType::RemovePick, "A", 14)) == GOTO_OK);
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(s.IsTracked("A") && a->picks.empty() && a->selectedSourceKey == 0);
		CHECK(!(a->sources[0].flags & GOTO_SOURCE_SELECTED) && !(a->sources[2].flags & GOTO_SOURCE_SELECTED));

		// Select replaces the whole set with one key; 0 empties it.
		s.Submit(Cmd(CommandType::AddPick, "A", 13));
		s.Submit(Cmd(CommandType::AddPick, "A", 14));
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->picks.size() == 3);
		CHECK(s.Submit(Cmd(CommandType::Select, "A", 13)) == GOTO_OK);
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->picks.size() == 1 && a->picks[0].key == 13 && a->selectedSourceKey == 13);
		CHECK(s.Submit(Cmd(CommandType::Select, "A", 0)) == GOTO_OK);
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->picks.empty());

		// With no source listed there is no nearest to convert: the pick stands alone.
		g_sources[0].clear();
		s.Tick(Cam(0), provider);
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 20)) == GOTO_OK);
		s.Tick(Cam(0), provider);
		a = Find(*s.GetSnapshot(), "A");
		CHECK(a->picks.size() == 1 && a->picks[0].key == 20 && !a->picks[0].located);

		// A pick on a place or map target lands on its own kind and counts the same.
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Cave")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::AddPick, GOTO_KIND_MAP, "poi.Cave", 5)) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::AddPick, GOTO_KIND_ITEM, "poi.Cave", 5)) == GOTO_NOT_TRACKED);
		g_sources[0].clear();
	}

	// Sources of an untracked item: every pick key stays in a full list and is flagged.
	{
		std::vector<SourceData> raw;
		for (uint64_t k = 1; k <= 20; ++k)
			raw.push_back(Src(100 + k, static_cast<double>(k) * 10.0));
		std::vector<SourceView> views;
		BuildSourceViews(raw, Cam(0), { 120, 119, 105 }, views);
		CHECK(views.size() == 16);
		int flagged = 0;
		for (const SourceView& v : views)
			flagged += (v.flags & GOTO_SOURCE_SELECTED) ? 1 : 0;
		CHECK(flagged == 3 && (views[0].flags & GOTO_SOURCE_NEAREST));
		CHECK(views[15].key == 120 && (views[15].flags & GOTO_SOURCE_SELECTED));
		// A key 0 or a key not in the list flags nothing.
		BuildSourceViews(raw, Cam(0), { 0, 999 }, views);
		flagged = 0;
		for (const SourceView& v : views)
			flagged += (v.flags & GOTO_SOURCE_SELECTED) ? 1 : 0;
		CHECK(flagged == 0);
		// More picks than the cap: the nearest 16 of them.
		std::vector<uint64_t> all;
		for (uint64_t k = 1; k <= 20; ++k)
			all.push_back(100 + k);
		BuildSourceViews(raw, Cam(0), all, views);
		CHECK(views.size() == 16 && views.back().key == 116);
	}

	// Commands from other threads while the game thread ticks.
	{
		State       s;
		std::thread t1(
			[&]
			{
				for (int i = 0; i < 2000; ++i)
				{
					s.Submit(Cmd(CommandType::Track, "A"));
					s.Submit(Cmd(CommandType::Untrack, "A"));
					s.GetSnapshot();
					s.IsTracked("A");
				}
			});
		std::thread t2(
			[&]
			{
				for (int i = 0; i < 2000; ++i)
				{
					s.Submit(Cmd(CommandType::SetColor, "B", 0, 0x00123456));
					s.Submit(Cmd(CommandType::SetColor, "B", 0, 0));
					s.ChangeCounter();
				}
			});
		for (int i = 0; i < 2000; ++i)
			s.Tick(Cam(), provider);
		t1.join();
		t2.join();
		s.Tick(Cam(), provider);
		CHECK(s.GetSnapshot()->tracked.size() <= 1);
	}

	// The header's promise: a snapshot taken after reading the counter is at least
	// as new as that counter, and a counter never goes back. The ticking thread
	// changes the set on every tick, so the counter moves constantly.
	{
		State s;
		s.Submit(Cmd(CommandType::Track, "A"));
		s.Tick(Cam(), provider);
		std::atomic<bool> stop{ false };
		std::atomic<int>  stale{ 0 }, backwards{ 0 }, reads{ 0 };
		auto              reader = [&]
		{
			uint32_t last = s.ChangeCounter();
			while (!stop.load())
			{
				const uint32_t counter  = s.ChangeCounter();
				const auto     snapshot = s.GetSnapshot();
				if (snapshot->changeCounter < counter) ++stale;
				if (counter < last) ++backwards;
				last = counter;
				++reads;
			}
		};
		std::thread r1(reader), r2(reader);
		for (int i = 0; i < 20000; ++i)
		{
			s.Submit(Cmd(CommandType::SetColor, "A", 0, 0xFF000000u | static_cast<uint32_t>(i + 1)));
			s.Tick(Cam(), provider);
		}
		stop = true;
		r1.join();
		r2.join();
		CHECK(reads.load() > 0);
		CHECK(stale.load() == 0);
		CHECK(backwards.load() == 0);
		// The last snapshot carries the counter that was published with it.
		CHECK(s.GetSnapshot()->changeCounter == s.ChangeCounter());
	}

	// A tick that changes nothing but a distance leaves the counter alone and
	// still publishes a fresh snapshot.
	{
		State s;
		g_sources[0] = { Src(1, 100) };
		s.Submit(Cmd(CommandType::Track, "A"));
		s.Tick(Cam(0), provider);
		const uint32_t counter = s.ChangeCounter();
		const auto     before  = s.GetSnapshot();
		s.Tick(Cam(500), provider);
		CHECK(s.ChangeCounter() == counter);
		CHECK(s.GetSnapshot() != before);
		CHECK(s.GetSnapshot()->changeCounter == counter);
	}

	// ---- every kind ----------------------------------------------------------

	Provider kindProvider;
	kindProvider.GetSources  = &KindSources;
	kindProvider.DisplayName = &KindName;
	kindProvider.IconId      = &KindIcon;

	// The cap is 64 across kinds together; a refused add changes nothing.
	{
		State s;
		CHECK(s.HasRoom());
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "i1")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "i2")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Cave")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "pin")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Iron")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_PLACE, "12")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Copper")) == GOTO_OK);
		// 7 so far: fill the rest with items up to 64.
		for (int i = 0; i < kMaxTrackers - 8; ++i)
		{
			CHECK(s.HasRoom());
			CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, ("f" + std::to_string(i)).c_str())) == GOTO_OK);
		}
		CHECK(s.HasRoom());
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_PLACE, "last")) == GOTO_OK); // the 64th
		CHECK(!s.HasRoom());
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "i3")) == GOTO_TRACKED_LIMIT);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "player")) == GOTO_TRACKED_LIMIT);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Sulfur")) == GOTO_TRACKED_LIMIT);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_PLACE, "13")) == GOTO_TRACKED_LIMIT);
		CHECK(!s.IsTracked(GOTO_KIND_PLACE, "13"));
		// Already tracked wins over the cap.
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_PLACE, "12")) == GOTO_ALREADY_TRACKED);

		s.Tick(Cam(), kindProvider);
		auto snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 64);
		uint32_t seen = 0;
		for (const ItemView& i : snap->tracked)
			for (int c = 0; c < 7; ++c)
				if (i.colorRgba == PaletteColor(c)) seen |= 1u << c;
		CHECK(seen == 0x7F);                                                                   // many entries, all seven colours in use
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "i3")) == GOTO_TRACKED_LIMIT); // still full after the tick

		// Room again after an untrack, whichever kind it was.
		CHECK(s.Submit(KCmd(CommandType::Untrack, GOTO_KIND_MAP, "pin")) == GOTO_OK);
		CHECK(s.HasRoom());
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_PLACE, "13")) == GOTO_OK);
		CHECK(!s.HasRoom());
	}

	// Picks count against the cap, one each; a target with none counts as one.
	{
		State s;
		g_sources[0] = { Src(12, 100), Src(13, 300), Src(14, 500), Src(15, 700) };
		CHECK(s.Submit(Cmd(CommandType::Track, "A")) == GOTO_OK);
		s.Tick(Cam(0), provider);
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 13)) == GOTO_OK); // the nearest (12) becomes a pick too: 2
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->picks.size() == 2);
		for (int i = 0; i < kMaxTrackers - 3; ++i)
			CHECK(s.Submit(Cmd(CommandType::Track, ("f" + std::to_string(i)).c_str())) == GOTO_OK); // 2 + 61 = 63
		CHECK(s.HasRoom());
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 14)) == GOTO_OK); // 64
		CHECK(!s.HasRoom());
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 15)) == GOTO_TRACKED_LIMIT);
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 14)) == GOTO_OK); // already picked: nothing to count
		CHECK(s.Submit(Cmd(CommandType::Track, "nope")) == GOTO_TRACKED_LIMIT);
		s.Tick(Cam(0), provider);
		CHECK(Find(*s.GetSnapshot(), "A")->picks.size() == 3 && s.GetSnapshot()->tracked.size() == 62);
		CHECK(s.Submit(Cmd(CommandType::AddPick, "A", 15)) == GOTO_TRACKED_LIMIT);
		// Taking a pick away makes room again; Select to one key leaves a single count.
		CHECK(s.Submit(Cmd(CommandType::RemovePick, "A", 14)) == GOTO_OK);
		CHECK(s.HasRoom());
		CHECK(s.Submit(Cmd(CommandType::Select, "A", 15)) == GOTO_OK);
		CHECK(s.Submit(Cmd(CommandType::Track, "again")) == GOTO_OK);
		CHECK(s.Submit(Cmd(CommandType::Track, "again2")) == GOTO_OK);
		CHECK(!s.HasRoom());
		CHECK(s.Submit(Cmd(CommandType::Track, "again4")) == GOTO_TRACKED_LIMIT);
		// Untracking a target with picks gives all its counts back.
		CHECK(s.Submit(Cmd(CommandType::Untrack, "A")) == GOTO_OK);
		CHECK(s.HasRoom());
		g_sources[0].clear();
	}

	// Kind-keyed track, untrack and pick: the same key under two kinds is two targets.
	{
		State s;
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "dup")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "dup")) == GOTO_ALREADY_TRACKED);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "dup")) == GOTO_OK);
		CHECK(s.IsTracked(GOTO_KIND_ITEM, "dup") && s.IsTracked("dup") && s.IsTracked(GOTO_KIND_MAP, "dup"));
		CHECK(!s.IsTracked(GOTO_KIND_ORE, "dup") && !s.IsTracked(GOTO_KIND_PLACE, "dup"));
		CHECK(s.Submit(KCmd(CommandType::Untrack, GOTO_KIND_ORE, "dup")) == GOTO_NOT_TRACKED);
		CHECK(s.Submit(KCmd(CommandType::Select, GOTO_KIND_ORE, "dup", 5)) == GOTO_NOT_TRACKED);

		s.Tick(Cam(0), kindProvider);
		auto snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 2);
		const ItemView* item = FindKind(*snap, GOTO_KIND_ITEM, "dup");
		const ItemView* map  = FindKind(*snap, GOTO_KIND_MAP, "dup");
		CHECK(item && map && item != map);
		// The provider is asked by kind: each view got its own kind's source, name, icon.
		CHECK(item && item->sources.size() == 2 && item->sources[0].key == 1001 && item->displayName == "k0:dup" && item->iconId == 100u);
		CHECK(map && map->sources.size() == 2 && map->sources[0].key == 2001 && map->displayName == "k1:dup" && map->iconId == 101u);
		CHECK(item && map && item->colorRgba != map->colorRgba);

		// A pick lands on its own kind only.
		CHECK(s.Submit(KCmd(CommandType::Select, GOTO_KIND_MAP, "dup", 2002)) == GOTO_OK);
		s.Tick(Cam(0), kindProvider);
		snap = s.GetSnapshot();
		item = FindKind(*snap, GOTO_KIND_ITEM, "dup");
		map  = FindKind(*snap, GOTO_KIND_MAP, "dup");
		CHECK(map->selectedSourceKey == 2002 && item->selectedSourceKey == 0);

		// Untrack takes one kind and leaves the other, its pick and colour.
		CHECK(s.Submit(KCmd(CommandType::Untrack, GOTO_KIND_ITEM, "dup")) == GOTO_OK);
		CHECK(!s.IsTracked(GOTO_KIND_ITEM, "dup") && s.IsTracked(GOTO_KIND_MAP, "dup"));
		s.Tick(Cam(0), kindProvider);
		snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 1 && snap->tracked[0].kind == GOTO_KIND_MAP && snap->tracked[0].selectedSourceKey == 2002);

		// Tracking order is kept across kinds.
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Iron"));
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "A"));
		s.Tick(Cam(0), kindProvider);
		snap = s.GetSnapshot();
		CHECK(snap->tracked.size() == 3 && snap->tracked[0].kind == GOTO_KIND_MAP && snap->tracked[1].kind == GOTO_KIND_ORE &&
		      snap->tracked[2].kind == GOTO_KIND_ITEM);
	}

	// Persist: items and MAP/ORE targets apart, PLACE never.
	{
		State       s;
		PersistData persist;
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "A"));
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Cave"));
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Iron"));
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_PLACE, "5"));
		s.Tick(Cam(), kindProvider);
		CHECK(s.ConsumePersist(persist));
		CHECK(persist.tracked.size() == 1 && persist.tracked[0] == "A");
		CHECK(persist.targets.size() == 2 && persist.targets[0].kind == GOTO_KIND_MAP && persist.targets[0].key == "poi.Cave" &&
		      persist.targets[1].kind == GOTO_KIND_ORE && persist.targets[1].key == "ore.Iron");
		CHECK(!s.ConsumePersist(persist));

		// A quiet (restored) MAP target is not written back; a later change is.
		State r;
		r.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Cave", 0, 0, true));
		r.Tick(Cam(), kindProvider);
		CHECK(!r.ConsumePersist(persist));
		r.Submit(KCmd(CommandType::Untrack, GOTO_KIND_MAP, "poi.Cave"));
		r.Tick(Cam(), kindProvider);
		CHECK(r.ConsumePersist(persist) && persist.targets.empty());
	}

	// ClearAll: one kind, or every kind.
	{
		State       s;
		PersistData persist;
		auto        fill = [&]
		{
			s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "A"));
			s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Cave"));
			s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "pin"));
			s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Iron"));
			s.Submit(KCmd(CommandType::Track, GOTO_KIND_PLACE, "5"));
		};
		fill();
		s.Tick(Cam(), kindProvider);
		s.ConsumePersist(persist);

		Command clear = KCmd(CommandType::ClearAll, GOTO_KIND_MAP, "");
		CHECK(s.Submit(clear) == GOTO_OK);
		CHECK(!s.IsTracked(GOTO_KIND_MAP, "pin") && s.IsTracked(GOTO_KIND_ITEM, "A") && s.IsTracked(GOTO_KIND_ORE, "ore.Iron") &&
		      s.IsTracked(GOTO_KIND_PLACE, "5"));
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.size() == 3);
		CHECK(s.ConsumePersist(persist));

		// A kind with nothing tracked: nothing changes, nothing to write.
		CHECK(s.Submit(clear) == GOTO_OK);
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.size() == 3 && !s.ConsumePersist(persist));

		// The v1 ClearTracked shape (kind ITEM) keeps the map target, ore and place.
		CHECK(s.Submit(KCmd(CommandType::ClearAll, GOTO_KIND_ITEM, "")) == GOTO_OK);
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.size() == 2 && !s.IsTracked(GOTO_KIND_ITEM, "A"));

		fill();
		for (uint32_t kind : { GOTO_KIND_ITEM, GOTO_KIND_MAP, GOTO_KIND_ORE, GOTO_KIND_PLACE })
			CHECK(s.Submit(KCmd(CommandType::ClearAll, kind, "")) == GOTO_OK);
		CHECK(s.HasRoom() && !s.IsTracked(GOTO_KIND_PLACE, "5"));
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.empty());

		// A write that was handed out and not made is handed out again.
		PersistData again;
		s.ConsumePersist(again);
		s.RestorePersist();
		CHECK(s.ConsumePersist(again) && !s.ConsumePersist(again));
	}

	// Browse: asked at most once a second, rows get their tracked flag, the version
	// moves only when the content does.
	{
		using Clock                     = std::chrono::steady_clock;
		const Clock::time_point t0      = Clock::now();
		auto                    at      = [&](int ms) { return t0 + std::chrono::milliseconds(ms); };
		Provider                browser = kindProvider;
		browser.CopyBrowseRows          = &CopyRows;

		State s;
		g_rows.clear();
		g_rows.push_back(Row(GOTO_KIND_ITEM, "A", "Alpha", 12.4f));
		g_rows.push_back(Row(GOTO_KIND_MAP, "poi.Cave", "Cave", -1.0f));
		g_rowCalls = 0;

		// Not wanted: the provider is not asked, the list stays empty at version 0.
		s.Tick(Cam(), browser, at(0));
		CHECK(g_rowCalls == 0 && s.GetBrowse()->rows.empty() && s.GetBrowse()->version == 0);

		// Wanted: built on the next tick.
		s.SetBrowseWanted(true);
		s.Tick(Cam(), browser, at(100));
		auto b = s.GetBrowse();
		CHECK(g_rowCalls == 1 && b->rows.size() == 2 && b->version == 1);
		CHECK(b->rows[0].nearestMeters == 12.0f && b->rows[1].nearestMeters < 0.0f); // whole metres
		CHECK(!b->rows[0].tracked && !b->rows[1].tracked);

		// Within the second: not asked again, even when the rows would differ.
		g_rows[1].name = "Cave 2";
		s.Tick(Cam(), browser, at(600));
		CHECK(g_rowCalls == 1 && s.GetBrowse()->version == 1 && s.GetBrowse()->rows[1].name == "Cave");

		// A second on: asked, content changed, version moves by one.
		s.Tick(Cam(), browser, at(1100));
		CHECK(g_rowCalls == 2 && s.GetBrowse()->version == 2 && s.GetBrowse()->rows[1].name == "Cave 2");

		// A second on, nothing changed: asked, but the version and the object stay.
		const auto held = s.GetBrowse();
		s.Tick(Cam(), browser, at(2200));
		CHECK(g_rowCalls == 3 && s.GetBrowse()->version == 2 && s.GetBrowse() == held);

		// A distance that rounds to the same metre is no change; a different metre is.
		g_rows[0].nearestMeters = 11.6f;
		s.Tick(Cam(), browser, at(3300));
		CHECK(s.GetBrowse()->version == 2);
		g_rows[0].nearestMeters = 15.0f;
		s.Tick(Cam(), browser, at(4400));
		CHECK(s.GetBrowse()->version == 3 && s.GetBrowse()->rows[0].nearestMeters == 15.0f);

		// Tracking a row flips its flag at once (no new provider call) and moves the version.
		const int calls = g_rowCalls;
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Cave")) == GOTO_OK);
		s.Tick(Cam(), browser, at(4500));
		CHECK(g_rowCalls == calls && s.GetBrowse()->version == 4);
		CHECK(!s.GetBrowse()->rows[0].tracked && s.GetBrowse()->rows[1].tracked);
		// Same key, other kind, does not count as tracked.
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "A")) == GOTO_OK);
		s.Tick(Cam(), browser, at(4600));
		CHECK(!s.GetBrowse()->rows[0].tracked);
		s.Submit(KCmd(CommandType::Untrack, GOTO_KIND_MAP, "poi.Cave"));
		s.Tick(Cam(), browser, at(4700));
		CHECK(!s.GetBrowse()->rows[1].tracked && s.GetBrowse()->version == 5);

		// Closing the window and opening it again asks at once.
		s.SetBrowseWanted(false);
		s.Tick(Cam(), browser, at(4800));
		const int closedCalls = g_rowCalls;
		s.SetBrowseWanted(true);
		s.Tick(Cam(), browser, at(4850));
		CHECK(g_rowCalls == closedCalls + 1);

		// A changed station text is a change too.
		const uint32_t before = s.GetBrowse()->version;
		g_rows[0].hint        = "Smelter";
		s.Tick(Cam(), browser, at(6000));
		CHECK(s.GetBrowse()->version == before + 1 && s.GetBrowse()->rows[0].hint == "Smelter");

		// A provider with no CopyBrowseRows: the list is empty and no call is made.
		State n;
		n.SetBrowseWanted(true);
		n.Tick(Cam(), kindProvider, at(0));
		n.Tick(Cam(), kindProvider, at(2000));
		CHECK(n.GetBrowse() && n.GetBrowse()->rows.empty() && n.GetBrowse()->version == 0);
	}

	// Target keys.
	{
		CHECK(TargetKeyWellFormed(GOTO_KIND_MAP, "building.BaseCore"));
		CHECK(TargetKeyWellFormed(GOTO_KIND_MAP, "poi.Cave"));
		CHECK(TargetKeyWellFormed(GOTO_KIND_MAP, "foundable.DeadBody"));
		CHECK(TargetKeyWellFormed(GOTO_KIND_MAP, "foundable.Drone"));
		CHECK(TargetKeyWellFormed(GOTO_KIND_MAP, "pin"));
		CHECK(TargetKeyWellFormed(GOTO_KIND_MAP, "player"));
		CHECK(TargetKeyWellFormed(GOTO_KIND_ORE, "ore.Iron"));

		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, ""));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "building."));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "poi."));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "foundable.Other"));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "pins"));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "Player"));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "ore.Iron")); // right shape, wrong kind
		CHECK(!TargetKeyWellFormed(GOTO_KIND_ORE, "poi.Cave"));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_ORE, "ore."));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "poi.Ca;ve")); // the config separator
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, std::string("poi.Ca\nve")));
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, std::string("poi.Ca\x7f")));
		CHECK(TargetKeyWellFormed(GOTO_KIND_MAP, "poi." + std::string(GOTOITEM_KEY_CHARS - 5, 'x')));  // 95 chars: fits
		CHECK(!TargetKeyWellFormed(GOTO_KIND_MAP, "poi." + std::string(GOTOITEM_KEY_CHARS - 4, 'x'))); // 96: no room for the NUL
		// ITEM and PLACE keys are not this function's business.
		CHECK(!TargetKeyWellFormed(GOTO_KIND_ITEM, "Iron") && !TargetKeyWellFormed(GOTO_KIND_PLACE, "12"));
	}

	// Tracked.Targets: format, parse, round trip, bad input.
	{
		const std::vector<TargetRef> targets = { { GOTO_KIND_MAP, "poi.Cave" }, { GOTO_KIND_ORE, "ore.Iron" }, { GOTO_KIND_MAP, "pin" } };
		const std::string            text    = FormatTargets(targets);
		CHECK(text == "1:poi.Cave;2:ore.Iron;1:pin");
		std::vector<TargetRef> back;
		ParseTargets(text.c_str(), back);
		CHECK(back.size() == 3 && back[0].kind == GOTO_KIND_MAP && back[0].key == "poi.Cave" && back[1].kind == GOTO_KIND_ORE &&
		      back[1].key == "ore.Iron" && back[2].key == "pin");
		CHECK(FormatTargets(back) == text);

		// Empty and missing input.
		ParseTargets(nullptr, back);
		CHECK(back.empty());
		ParseTargets("", back);
		CHECK(back.empty());
		CHECK(FormatTargets({}).empty());

		// Format leaves out what it cannot store.
		CHECK(FormatTargets({ { GOTO_KIND_ITEM, "A" }, { GOTO_KIND_PLACE, "5" }, { GOTO_KIND_MAP, "bad" }, { GOTO_KIND_MAP, "player" } }) ==
		      "1:player");

		// Parse skips each bad part and keeps the rest, in order.
		ParseTargets("junk;1:poi.Cave;;3:5;0:A;2:poi.Cave;x:pin;1:;:pin;1:pin;12:pin;1:po;i;2:ore.Gold;", back);
		CHECK(back.size() == 3);
		CHECK(back.size() == 3 && back[0].kind == GOTO_KIND_MAP && back[0].key == "poi.Cave" && back[1].kind == GOTO_KIND_MAP &&
		      back[1].key == "pin" && back[2].kind == GOTO_KIND_ORE && back[2].key == "ore.Gold");

		// A key holding ':' is read from the first colon, then judged by its shape.
		ParseTargets("1:poi.a:b", back);
		CHECK(back.size() == 1 && back[0].key == "poi.a:b");
		// An over-long key is skipped.
		const std::string longPart = "1:poi." + std::string(GOTOITEM_KEY_CHARS, 'x') + ";1:player";
		ParseTargets(longPart.c_str(), back);
		CHECK(back.size() == 1 && back[0].key == "player");
		// Parse clears what the vector held.
		back = { { GOTO_KIND_MAP, "pin" } };
		ParseTargets("garbage", back);
		CHECK(back.empty());
	}

	// World tag: round trip, drop on world load, nothing dropped before the identity is known.
	{
		const std::string a = WorldTag("Rel128Test"), b = WorldTag("Other");
		CHECK(a.size() == 16 && a != b && WorldTag("Rel128Test") == a && WorldTag("").empty());

		std::vector<TargetRef> back;
		const std::string      text = FormatTargets({ { GOTO_KIND_MAP, "poi.Cave", a },
		                                              { GOTO_KIND_ORE, "ore.Iron", "" },
		                                              { GOTO_KIND_MAP, "pin", b },
		                                              { GOTO_KIND_MAP, "player", "" } });
		CHECK(text == "W:" + a + ";1:poi.Cave;W:;2:ore.Iron;W:" + b + ";1:pin;W:;1:player");
		ParseTargets(text.c_str(), back);
		CHECK(back.size() == 4 && back[0].world == a && back[1].world.empty() && back[2].world == b && back[3].world.empty());
		// An older save (no marker) parses untagged.
		ParseTargets("1:poi.Cave;2:ore.Iron", back);
		CHECK(back.size() == 2 && back[0].world.empty());

		// Malformed markers parse safely. A bare "W" is skipped and the tag stays.
		ParseTargets(("W:" + a + ";W;1:poi.Cave").c_str(), back);
		CHECK(back.size() == 1 && back[0].world == a);
		// A tag holding ':' is kept whole; it matches no real tag, so SetWorld drops it.
		ParseTargets("W:ab:cd;1:poi.Cave", back);
		CHECK(back.size() == 1 && back[0].key == "poi.Cave" && back[0].world == "ab:cd");
		// A trailing marker with no targets adds nothing.
		ParseTargets(("1:poi.Cave;W:" + a + ";W:").c_str(), back);
		CHECK(back.size() == 1 && back[0].key == "poi.Cave" && back[0].world.empty());
		// A repeated marker: the last one counts for the targets after it.
		ParseTargets(("W:" + a + ";W:" + b + ";1:poi.Cave;W:;W:" + a + ";1:pin").c_str(), back);
		CHECK(back.size() == 2 && back[0].world == b && back[1].world == a);

		State       s;
		PersistData persist;
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "A")) == GOTO_OK);
		Command oldMap = KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Old", 0, 0, true);
		s.Submit(oldMap);
		Command otherMap = KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Other", 0, 0, true);
		otherMap.world   = b;
		s.Submit(otherMap);
		Command here = KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Here", 0, 0, true);
		here.world   = a;
		s.Submit(here);
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Iron"));
		s.Submit(KCmd(CommandType::SetColor, GOTO_KIND_MAP, "poi.Other", 0, 0xFF112233));
		s.Submit(KCmd(CommandType::SetColor, GOTO_KIND_MAP, "poi.Here", 0, 0xFF445566));
		s.Tick(Cam(), kindProvider);
		s.ConsumePersist(persist);

		// Identity not known yet: nothing is dropped.
		Command none;
		none.type = CommandType::SetWorld;
		s.Submit(none);
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.size() == 5 && !s.ConsumePersist(persist));

		// The world loads: the other and the untagged map targets go, with the other's colour.
		Command load = none;
		load.itemKey = a;
		s.Submit(load);
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.size() == 3);
		CHECK(s.IsTracked(GOTO_KIND_ITEM, "A") && s.IsTracked(GOTO_KIND_ORE, "ore.Iron") && s.IsTracked(GOTO_KIND_MAP, "poi.Here"));
		CHECK(!s.IsTracked(GOTO_KIND_MAP, "poi.Old") && !s.IsTracked(GOTO_KIND_MAP, "poi.Other"));
		CHECK(s.ConsumePersist(persist) && persist.overrides.size() == 1 && persist.overrides[0].itemKey == "poi.Here");

		// A target tracked now takes this world's tag; the persisted tag is kept.
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "pin"));
		s.Tick(Cam(), kindProvider);
		CHECK(s.ConsumePersist(persist) && persist.targets.size() == 3);
		for (const TargetRef& t : persist.targets)
			CHECK(t.kind == GOTO_KIND_ORE ? t.world.empty() : t.world == a);
	}

	// A client has no identity for the server's world: it is tagged with nothing, drops
	// nothing, and what it tracks is dropped by the next load of a known world.
	{
		const std::string a   = WorldTag("Rel128Test");
		std::string       tag = "x";
		CHECK(LoadedWorldTag(WorldRole::Client, "Rel128Test", tag) && tag.empty());
		CHECK(LoadedWorldTag(WorldRole::Client, "Nebie_Session", tag) && tag.empty());
		CHECK(LoadedWorldTag(WorldRole::Host, "Rel128Test", tag) && tag == a);
		// A host whose session name is not set yet waits too.
		tag = "keep";
		CHECK(!LoadedWorldTag(WorldRole::Host, "", tag) && tag == "keep");
		// Net mode not resolved yet: no answer, the caller waits and asks again.
		tag = "keep";
		CHECK(!LoadedWorldTag(WorldRole::Unresolved, "Rel128Test", tag) && tag == "keep");

		State       s;
		PersistData persist;
		Command     host;
		host.type    = CommandType::SetWorld;
		host.itemKey = a;
		s.Submit(host);
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Hosted"));
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Iron"));
		s.Tick(Cam(), kindProvider);
		s.ConsumePersist(persist);

		// Joining a server: the load reports an unknown world. Nothing is dropped.
		Command join = host;
		LoadedWorldTag(WorldRole::Client, "Rel128Test", join.itemKey);
		s.Submit(join);
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.size() == 2 && s.IsTracked(GOTO_KIND_MAP, "poi.Hosted"));

		// Tracked there: untagged, also in what the config keeps.
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Joined"));
		s.Tick(Cam(), kindProvider);
		CHECK(s.ConsumePersist(persist) && persist.targets.size() == 3);
		for (const TargetRef& t : persist.targets)
			if (t.key == "poi.Joined") CHECK(t.world.empty());

		// The next load with a known identity drops what was tracked there, and the
		// target of the first world too, which was tagged for another load of it.
		Command next = host;
		next.itemKey = WorldTag("Other");
		s.Submit(next);
		s.Tick(Cam(), kindProvider);
		CHECK(!s.IsTracked(GOTO_KIND_MAP, "poi.Joined") && !s.IsTracked(GOTO_KIND_MAP, "poi.Hosted"));
		CHECK(s.IsTracked(GOTO_KIND_ORE, "ore.Iron"));
	}

	// Untrack all is each row unticked in turn (one Untrack per row): every target goes and
	// every colour override is kept, as with a single untick.
	{
		State s;
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ITEM, "A"));
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Cave"));
		s.Submit(KCmd(CommandType::Track, GOTO_KIND_ORE, "ore.Iron"));
		s.Submit(KCmd(CommandType::SetColor, GOTO_KIND_ITEM, "A", 0, 0xFF112233));
		s.Submit(KCmd(CommandType::SetColor, GOTO_KIND_MAP, "poi.Cave", 0, 0xFF445566));
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.size() == 3);
		CHECK(s.Submit(KCmd(CommandType::Untrack, GOTO_KIND_ITEM, "A")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Untrack, GOTO_KIND_MAP, "poi.Cave")) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Untrack, GOTO_KIND_ORE, "ore.Iron")) == GOTO_OK);
		s.Tick(Cam(), kindProvider);
		CHECK(s.GetSnapshot()->tracked.empty() && s.GetSnapshot()->overrides.size() == 2);
	}

	// The cap still refuses; nothing older is dropped to make room.
	{
		State s;
		for (int i = 0; i < kMaxTrackers; ++i)
			CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, ("poi.T" + std::to_string(i)).c_str())) == GOTO_OK);
		CHECK(s.Submit(KCmd(CommandType::Track, GOTO_KIND_MAP, "poi.Extra")) == GOTO_TRACKED_LIMIT);
		CHECK(s.IsTracked(GOTO_KIND_MAP, "poi.T0"));
	}

	// What a click on a machine would do, and what it does.
	{
		CHECK(DecideClick(false, false, 0, false) == ClickEffect::Track);
		CHECK(DecideClick(true, false, 1, false) == ClickEffect::Tick);
		CHECK(DecideClick(true, true, 2, true) == ClickEffect::Untick);
		CHECK(DecideClick(true, true, 1, true) == ClickEffect::Remove);
		CHECK(DecideClick(true, true, 1, false) == ClickEffect::Untick);

		State       s;
		ClickEffect done = ClickEffect::Remove;
		CHECK(s.ClickMachine("A", 7, &done) == GOTO_OK && done == ClickEffect::Track);
		CHECK(s.PeekClick("A", 7) == ClickEffect::Remove && s.PeekClick("A", 8) == ClickEffect::Tick);
		CHECK(s.ClickMachine("A", 8, &done) == GOTO_OK && done == ClickEffect::Tick);
		CHECK(s.ClickMachine("A", 8, &done) == GOTO_OK && done == ClickEffect::Untick);
		CHECK(s.ClickMachine("A", 7, &done) == GOTO_OK && done == ClickEffect::Remove);
		CHECK(!s.IsTracked(GOTO_KIND_ITEM, "A"));

		// A window-tracked item is never removed by clicks, and goes back to nearest.
		CHECK(s.Submit(Cmd(CommandType::Track, "B")) == GOTO_OK);
		CHECK(s.ClickMachine("B", 7, &done) == GOTO_OK && done == ClickEffect::Tick);
		CHECK(s.ClickMachine("B", 7, &done) == GOTO_OK && done == ClickEffect::Untick);
		CHECK(s.IsTracked(GOTO_KIND_ITEM, "B"));

		// With another machine nearest, a click still ticks only the clicked one, and unticking it goes back to nearest.
		g_sources[1]       = { Src(1, 100), Src(7, 900) };
		const auto picksOf = [&]
		{
			s.Tick(Cam(), provider);
			std::vector<uint64_t> keys;
			for (const ItemView& item : s.GetSnapshot()->tracked)
				if (item.itemKey == "B")
					for (const PickView& pick : item.picks)
						keys.push_back(pick.key);
			return keys;
		};
		CHECK(picksOf().empty());
		CHECK(s.ClickMachine("B", 7, &done) == GOTO_OK && done == ClickEffect::Tick);
		CHECK(picksOf() == std::vector<uint64_t>{ 7 });
		CHECK(s.ClickMachine("B", 7, &done) == GOTO_OK && done == ClickEffect::Untick);
		CHECK(picksOf().empty() && s.IsTracked(GOTO_KIND_ITEM, "B"));

		// Asked only to tick, a ticked machine is left alone.
		CHECK(s.ClickMachine("B", 7) == GOTO_OK);
		CHECK(s.ClickMachine("B", 7, &done, true) == GOTO_OK && done == ClickEffect::Tick);
		CHECK(picksOf() == std::vector<uint64_t>{ 7 });
		CHECK(s.ClickMachine("", 7) == GOTO_BAD_ARGUMENT && s.ClickMachine("A", 0) == GOTO_BAD_ARGUMENT);

		ItemView view;
		CHECK(ClickEffectOn(nullptr, 7) == ClickEffect::Track && ClickEffectOn(&view, 7) == ClickEffect::Tick);
	}

	std::printf(g_fail ? "FAILED: %d check(s)\n" : "state_test: all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}