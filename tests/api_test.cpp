// Unit test for the API table (gotoitem_api), outside the game, with small
// stand-ins for the source, catalog and net parts.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\api_test.cpp "GoToItem\Go To Item\gotoitem_api.cpp" "GoToItem\Go To Item\gotoitem_state.cpp" /Fe:api_test.exe && api_test.exe

#include "gotoitem_api.h"
#include "gotoitem_catalog.h"
#include "gotoitem_modules_pure.h"
#include "gotoitem_pins_plan.h"
#include "gotoitem_state.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <thread>
#include <vector>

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

// ---- stand-ins -------------------------------------------------------------

static bool                    g_featureOn     = true;
static bool                    g_worldReady    = true;
static bool                    g_catalogLoaded = true;
static bool                    g_remote        = false;
static std::vector<SourceData> g_sources;            // what every item has
static std::atomic<bool>       g_blockCopy{ false }; // CopySources waits while set
static std::atomic<int>        g_insideCopy{ 0 };

static bool g_mapGroupOn = true; // the group behind MAP and ORE targets
namespace GoToItemSources
{
	bool FeatureOn()
	{
		return g_featureOn;
	}
	bool WorldReady()
	{
		return g_worldReady;
	}
	bool TargetGroupOn(uint32_t)
	{
		return g_mapGroupOn;
	}
	void CopySources(const std::string&, std::vector<SourceData>& out)
	{
		++g_insideCopy;
		while (g_blockCopy.load())
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		out = g_sources;
		--g_insideCopy;
	}
	bool HasSource(const std::string& key)
	{
		std::vector<SourceData> sources;
		CopySources(key, sources);
		return !sources.empty();
	}
}
static GoToItemCatalog::State g_catalogState = GoToItemCatalog::State::Ready;
namespace GoToItemCatalog
{
	bool Loaded()
	{
		return g_catalogLoaded;
	}
	bool Known(const std::string& key)
	{
		return key != "Nope";
	}
	State GetState()
	{
		return g_catalogState;
	}
}
namespace GoToItemNet
{
	bool IsRemoteClient()
	{
		return g_remote;
	}
}
static std::vector<SourceData> g_mapSources; // what every MAP, ORE and PLACE key has
static bool                    StartsWith(const std::string& text, const char* prefix)
{
	return text.rfind(prefix, 0) == 0;
}
namespace GoToItemMapScan
{
	// The scan's rule: the shape of the key and nothing from the cache.
	bool Known(uint32_t kind, const std::string& key)
	{
		if (kind == GOTO_KIND_MAP)
			return key == "pin" || key == "player" || key == "foundable.DeadBody" || key == "foundable.Drone" || key == "poi.Cave" ||
			       key == "poi.Antenna" || (StartsWith(key, "building.") && key.size() > 9);
		return kind == GOTO_KIND_ORE && StartsWith(key, "ore.") && key.size() > 4;
	}
	void CopySources(uint32_t, const std::string&, std::vector<SourceData>& out)
	{
		out = g_mapSources;
	}
}
static int                      g_placeTracks = 0;
static GoToPlace                g_lastPlace;
static std::vector<std::string> g_openPlaces; // the decimal keys the places module has open
namespace GoToItemPlaces
{
	int32_t Track(const GoToPlace& place, uint64_t*)
	{
		++g_placeTracks;
		g_lastPlace = place;
		return GOTO_UNKNOWN_TARGET;
	}
	int32_t Untrack(uint64_t key)
	{
		const auto it = std::find(g_openPlaces.begin(), g_openPlaces.end(), std::to_string(key));
		if (it == g_openPlaces.end()) return GOTO_UNKNOWN_TARGET;
		g_openPlaces.erase(it);
		Command command;
		command.type    = CommandType::Untrack;
		command.kind    = GOTO_KIND_PLACE;
		command.itemKey = std::to_string(key);
		return Instance().Submit(command);
	}
	bool Known(const std::string& key)
	{
		return std::find(g_openPlaces.begin(), g_openPlaces.end(), key) != g_openPlaces.end();
	}
	void CopySources(const std::string&, std::vector<SourceData>& out)
	{
		out = g_mapSources;
	}
}
static bool g_probeOn = true;
static bool Probe()
{
	return g_probeOn;
}

static void GetSources(uint32_t kind, const std::string& key, std::vector<SourceData>& out)
{
	if (kind == GOTO_KIND_ITEM)
		GoToItemSources::CopySources(key, out);
	else
		GoToItemMapScan::CopySources(kind, key, out);
}
static std::string DisplayName(uint32_t, const std::string&)
{
	return "Name";
}

static SourceData Src(uint64_t key, double xMeters)
{
	SourceData s;
	s.key  = key;
	s.x    = xMeters * 100.0;
	s.name = "Base";
	return s;
}

static void Tick()
{
	Provider provider;
	provider.GetSources  = &GetSources;
	provider.DisplayName = &DisplayName;
	Camera camera;
	camera.valid = true;
	Instance().Tick(camera, provider);
}

// The browse rows the provider hands out, and a tick that builds the list: each call
// moves a private clock on by more than the one-second rebuild interval.
static std::vector<BrowseRow> g_browseRows;
static void                   CopyBrowse(std::vector<BrowseRow>& out)
{
	out = g_browseRows;
}
static BrowseRow BRow(uint32_t kind, const std::string& key, const std::string& name, const std::string& hint, uint32_t iconId,
                      float nearestMeters)
{
	BrowseRow row;
	row.kind          = kind;
	row.key           = key;
	row.name          = name;
	row.hint          = hint;
	row.iconId        = iconId;
	row.nearestMeters = nearestMeters;
	return row;
}
static void TickBrowse()
{
	static auto clock = std::chrono::steady_clock::now();
	clock += std::chrono::milliseconds(1100);
	Provider provider;
	provider.GetSources     = &GetSources;
	provider.DisplayName    = &DisplayName;
	provider.CopyBrowseRows = &CopyBrowse;
	Camera camera;
	camera.valid = true;
	Instance().SetBrowseWanted(true);
	Instance().Tick(camera, provider, clock);
	Instance().SetBrowseWanted(false);
}

// The fog the tests move: a location with x at or past g_fogFromX is in fog.
static double g_fogFromX = 1e30;
static bool   IsFoggedAt(double x, double)
{
	return x >= g_fogFromX;
}
static bool g_fogReadable = true;
static int  g_fogBegins   = 0;
static int  g_fogEnds     = 0;
static bool FogReadable()
{
	return g_fogReadable;
}
static void FogBegin()
{
	++g_fogBegins;
}
static void FogEnd()
{
	++g_fogEnds;
}
// The map entries switch, off when set.
static bool g_mapKindOff = false;
static bool MapSwitchedOff(uint32_t kind)
{
	return g_mapKindOff && kind == GOTO_KIND_MAP;
}
static void TickFog()
{
	Provider provider;
	provider.GetSources    = &GetSources;
	provider.DisplayName   = &DisplayName;
	provider.IsFogged      = &IsFoggedAt;
	provider.FogReadable   = &FogReadable;
	provider.FogBegin      = &FogBegin;
	provider.FogEnd        = &FogEnd;
	provider.IsSwitchedOff = &MapSwitchedOff;
	Camera camera;
	camera.valid = true;
	Instance().Tick(camera, provider);
}

// A named group of checks: one PASS or FAIL line per group in the output.
#define TEST_BEGIN(name)                                                                                                                   \
	{                                                                                                                                      \
		const int         testFailBefore = g_fail;                                                                                         \
		const char* const testName       = name;
#define TEST_END                                                                                                                           \
	std::printf(g_fail == testFailBefore ? "PASS %s\n" : "FAIL %s\n", testName);                                                           \
	}

int main()
{
	GoToItemApiImpl::SetActive(true);
	const GoToItemApi* api = GoToItem_GetApi(GOTOITEM_API_VERSION);

	// ---- the version check ----
	CHECK(api != nullptr);
	CHECK(GoToItem_GetApi(0) == nullptr);
	CHECK(GoToItem_GetApi(GOTOITEM_API_VERSION + 1) == nullptr);
	if (!api) return 1;
	CHECK(api->size == sizeof(GoToItemApi) && api->version == GOTOITEM_API_VERSION);
	CHECK(api->maxTrackedItems == 64 && api->maxTrackedItems == GoToItemState::kMaxTrackers);

	// ---- the key length limit ----
	const std::string longest(GOTOITEM_KEY_CHARS - 1, 'k');
	const std::string tooLong(GOTOITEM_KEY_CHARS, 'k');
	CHECK(api->TrackItem(nullptr) == GOTO_BAD_ARGUMENT);
	CHECK(api->TrackItem("") == GOTO_UNKNOWN_ITEM);
	CHECK(api->TrackItem(tooLong.c_str()) == GOTO_UNKNOWN_ITEM);
	CHECK(api->TrackItem("Nope") == GOTO_UNKNOWN_ITEM);
	CHECK(api->TrackItem(longest.c_str()) == GOTO_OK);
	CHECK(api->IsTracked(longest.c_str()) == 1);
	api->ClearTracked();
	Tick();

	// ---- CanTrack, solo ----
	g_sources.clear();
	CHECK(api->CanTrack("Iron") == GOTO_NO_LOCATION_YET);
	g_sources = { Src(1, 100) };
	CHECK(api->CanTrack("Iron") == GOTO_OK);
	g_worldReady = false;
	CHECK(api->CanTrack("Iron") == GOTO_NOT_READY);
	g_worldReady = true;
	g_featureOn  = false;
	CHECK(api->CanTrack("Iron") == GOTO_FEATURE_OFF);
	g_featureOn = true;

	// ---- the PublicApi switch ----
	{
		GoToItemModules::SetOn(GoToItemModules::Id::PublicApi, false);
		CHECK(GoToItem_GetApi(GOTOITEM_API_VERSION) == api);
		CHECK(api->CanTrack("Iron") == GOTO_OFF);
		CHECK(api->TrackTarget(GOTO_KIND_ITEM, "Iron") == GOTO_OFF);
		CHECK(api->UntrackTarget(GOTO_KIND_ITEM, "Iron") == GOTO_OFF);
		CHECK(api->SelectTargetSource(GOTO_KIND_ITEM, "Iron", 1) == GOTO_OFF);
		CHECK(api->IsTrackedTarget(GOTO_KIND_ITEM, "-") == GOTO_OFF);
		CHECK(api->GetChangeCounter() == 0);
		CHECK(api->ListSources("Iron", nullptr, 0, 0) == 0);
		{
			const GoToItemApiImpl::InternalScope outer;
			{
				const GoToItemApiImpl::InternalScope inner;
				CHECK(api->TrackTarget(GOTO_KIND_ITEM, "Iron") == GOTO_OK);
			}
			// still inside the outer scope
			CHECK(api->SelectTargetSource(GOTO_KIND_ITEM, "Iron", 1) == GOTO_OK);
			// another thread is an outside caller
			std::thread other([&] { CHECK(api->CanTrack("Iron") == GOTO_OFF); });
			other.join();
			CHECK(api->UntrackTarget(GOTO_KIND_ITEM, "Iron") == GOTO_OK);
		}
		CHECK(api->CanTrack("Iron") == GOTO_OFF);
		GoToItemModules::SetOn(GoToItemModules::Id::PublicApi, true);
		CHECK(api->CanTrack("Iron") == GOTO_OK);
		Tick();
	}

	// ---- CanTrack and SelectSource on a joined client ----
	g_sources.clear();
	g_remote = true;
	CHECK(api->CanTrack("Iron") == GOTO_OK); // the server may know sources; tracking asks for them
	CHECK(api->CanTrack("Nope") == GOTO_UNKNOWN_ITEM);
	CHECK(api->SelectSource("Iron", 5) == GOTO_NOT_TRACKED);
	CHECK(api->TrackItem("Iron") == GOTO_OK);
	CHECK(api->SelectSource("Iron", 5) == GOTO_OK); // the list has not arrived: pending pick
	g_remote = false;

	// ---- a pending pick, solo or host: kept, nearest stands in, applied when listed ----
	api->ClearTracked();
	Tick();
	g_sources = { Src(1, 100), Src(2, 200) };
	CHECK(api->TrackItem("Iron") == GOTO_OK);
	CHECK(api->SelectSource("Iron", 5) == GOTO_OK); // not listed yet
	Tick();
	{
		GoToTrackedItem item = {};
		CHECK(api->ListTracked(&item, sizeof(item), 1) == 1);
		CHECK(item.selectedSourceKey == 0 && !(item.flags & GOTO_ITEM_HAS_PICK));
	}
	g_sources.push_back(Src(5, 300));
	Tick();
	{
		GoToTrackedItem item = {};
		CHECK(api->ListTracked(&item, sizeof(item), 1) == 1);
		CHECK(item.selectedSourceKey == 5 && (item.flags & GOTO_ITEM_HAS_PICK));
	}
	CHECK(api->SelectSource("Iron", 0) == GOTO_OK);
	api->ClearTracked();
	Tick();
	g_sources.clear();

	// ---- Select replaces the pick; the list stays nearest first, the pick is flagged ----
	for (uint64_t k = 1; k <= 20; ++k)
		g_sources.push_back(Src(k, static_cast<double>(k) * 10.0));
	CHECK(api->TrackItem("Iron") == GOTO_OK);
	CHECK(api->SelectSource("Iron", 20) == GOTO_OK); // far: kept in the capped list
	Tick();
	{
		GoToSource list[16];
		CHECK(api->ListSources("Iron", list, sizeof(GoToSource), 16) == 16);
		CHECK(list[0].sourceKey == 1 && !(list[0].flags & GOTO_SOURCE_SELECTED));
		bool pickListed = false;
		for (const GoToSource& source : list)
			pickListed = pickListed || (source.sourceKey == 20 && (source.flags & GOTO_SOURCE_SELECTED));
		CHECK(pickListed);
	}
	CHECK(api->SelectSource("Iron", 19) == GOTO_OK); // replaces, does not add
	Tick();
	{
		GoToSource list[16];
		CHECK(api->ListSources("Iron", list, sizeof(GoToSource), 16) == 16);
		int flagged = 0;
		for (const GoToSource& source : list)
			flagged += (source.flags & GOTO_SOURCE_SELECTED) ? 1 : 0;
		CHECK(flagged == 1 && list[0].sourceKey == 1);
	}
	CHECK(api->SelectSource("Iron", 0) == GOTO_OK);
	Tick();
	{
		GoToSource list[1];
		CHECK(api->ListSources("Iron", list, sizeof(GoToSource), 1) == 16);
		CHECK(list[0].sourceKey == 1 && !(list[0].flags & GOTO_SOURCE_SELECTED));
	}
	api->ClearTracked();
	Tick();
	g_sources.clear();

	// ---- copying records for older and newer callers ----
	g_sources = { Src(1, 300), Src(2, 100), Src(3, 200) };
	CHECK(api->TrackItem("Iron") == GOTO_OK);
	CHECK(api->TrackItem("Copper") == GOTO_OK);
	Tick();
	CHECK(api->IsTracked("Iron") == 1);

	// the count-only call
	CHECK(api->ListTracked(nullptr, 0, 0) == 2);
	CHECK(api->ListTracked(nullptr, sizeof(GoToTrackedItem), 5) == 2);
	CHECK(api->ListSources("Iron", nullptr, 0, 0) == 3);

	// same size
	{
		GoToTrackedItem items[3];
		std::memset(items, 0xCD, sizeof(items));
		CHECK(api->ListTracked(items, sizeof(GoToTrackedItem), 3) == 2);
		CHECK(items[0].size == sizeof(GoToTrackedItem) && std::strcmp(items[0].itemKey, "Iron") == 0);
		CHECK(items[1].size == sizeof(GoToTrackedItem) && std::strcmp(items[1].itemKey, "Copper") == 0);
		CHECK(items[0].sourceCount == 3);
		CHECK(reinterpret_cast<unsigned char*>(&items[2])[4] == 0xCD); // the third slot is untouched
	}
	// an older caller, whose record is shorter: its stride is used and nothing past it is written
	{
		const uint32_t             oldSize = static_cast<uint32_t>(offsetof(GoToTrackedItem, itemKey));
		std::vector<unsigned char> buffer(oldSize * 3 + 8, 0xCD);
		CHECK(api->ListTracked(reinterpret_cast<GoToTrackedItem*>(buffer.data()), oldSize, 2) == 2);
		const GoToTrackedItem* second = reinterpret_cast<const GoToTrackedItem*>(buffer.data() + oldSize);
		CHECK(second->size == sizeof(GoToTrackedItem));
		for (size_t i = oldSize * 2; i < buffer.size(); ++i)
			CHECK(buffer[i] == 0xCD);
	}
	// a newer caller, whose record is longer: the tail is zero
	{
		const uint32_t             newSize = sizeof(GoToTrackedItem) + 24;
		std::vector<unsigned char> buffer(newSize * 2, 0xCD);
		CHECK(api->ListTracked(reinterpret_cast<GoToTrackedItem*>(buffer.data()), newSize, 2) == 2);
		for (int record = 0; record < 2; ++record)
			for (uint32_t i = sizeof(GoToTrackedItem); i < newSize; ++i)
				CHECK(buffer[record * newSize + i] == 0);
		const GoToTrackedItem* second = reinterpret_cast<const GoToTrackedItem*>(buffer.data() + newSize);
		CHECK(std::strcmp(second->itemKey, "Copper") == 0);
	}
	// fewer slots than records: the total still comes back
	{
		GoToTrackedItem one[1];
		CHECK(api->ListTracked(one, sizeof(GoToTrackedItem), 1) == 2);
		CHECK(std::strcmp(one[0].itemKey, "Iron") == 0);
	}
	// sources: nearest first
	{
		GoToSource list[3];
		CHECK(api->ListSources("Iron", list, sizeof(GoToSource), 3) == 3);
		CHECK(list[0].sourceKey == 2 && (list[0].flags & GOTO_SOURCE_NEAREST));
		CHECK(std::strcmp(list[0].name, "Base") == 0);
	}
	// an item that is not tracked is listed too, solo
	CHECK(api->ListSources("Lead", nullptr, 0, 0) == 3);
	CHECK(api->ListSources(tooLong.c_str(), nullptr, 0, 0) == 0);
	api->ClearTracked();
	Tick();

	// ---- version 2: kind ITEM through the target calls equals the v1 calls ----
	{
		const uint32_t kItem = GOTO_KIND_ITEM;
		CHECK(api->TrackTarget(kItem, "Iron") == GOTO_OK);
		CHECK(api->TrackTarget(kItem, "Iron") == GOTO_ALREADY_TRACKED);
		CHECK(api->TrackTarget(kItem, "Nope") == api->TrackItem("Nope"));
		CHECK(api->TrackTarget(kItem, nullptr) == api->TrackItem(nullptr));
		CHECK(api->TrackTarget(kItem, "") == api->TrackItem(""));
		CHECK(api->TrackTarget(kItem, tooLong.c_str()) == api->TrackItem(tooLong.c_str()));
		Tick();
		CHECK(api->IsTrackedTarget(kItem, "Iron") == 1 && api->IsTracked("Iron") == 1);
		CHECK(api->IsTrackedTarget(kItem, "Lead") == 0);

		uint32_t        count  = 0;
		GoToTarget      target = {};
		GoToTrackedItem old    = {};
		CHECK(api->ListTargets(&target, sizeof(target), 1, &count) == GOTO_OK && count == 1);
		CHECK(api->ListTracked(&old, sizeof(old), 1) == 1);
		CHECK(target.size == sizeof(GoToTarget) && target.kind == kItem);
		CHECK(std::strcmp(target.key, old.itemKey) == 0 && std::strcmp(target.displayName, old.displayName) == 0);
		CHECK(target.colorRgba == old.colorRgba && target.sourceCount == old.sourceCount);
		CHECK(target.selectedSourceKey == old.selectedSourceKey && target.nearestMeters == old.nearestMeters);
		CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 1);

		GoToSource viaTarget[3] = {};
		GoToSource viaItem[3]   = {};
		count                   = 0;
		CHECK(api->ListTargetSources(kItem, "Iron", viaTarget, sizeof(GoToSource), 3, &count) == GOTO_OK);
		CHECK(count == api->ListSources("Iron", viaItem, sizeof(GoToSource), 3));
		CHECK(std::memcmp(viaTarget, viaItem, sizeof(viaItem)) == 0);

		CHECK(api->SelectTargetSource(kItem, "Iron", 5) == GOTO_OK);
		CHECK(api->SelectTargetSource(kItem, "Lead", 5) == GOTO_NOT_TRACKED);
		CHECK(api->UntrackTarget(kItem, "Iron") == GOTO_OK);
		CHECK(api->UntrackTarget(kItem, "Iron") == GOTO_NOT_TRACKED);
		Tick();

		// PLACE is made only by TrackPlace. A place that is not open is an unknown target
		// for every call, and a kind past PLACE is nothing
		CHECK(api->TrackTarget(GOTO_KIND_PLACE, "1") == GOTO_UNKNOWN_TARGET);
		CHECK(api->UntrackTarget(GOTO_KIND_PLACE, "1") == GOTO_UNKNOWN_TARGET);
		CHECK(api->UntrackTarget(GOTO_KIND_PLACE, "not a key") == GOTO_UNKNOWN_TARGET);
		CHECK(api->IsTrackedTarget(GOTO_KIND_PLACE, "1") == 0);
		CHECK(api->SelectTargetSource(GOTO_KIND_PLACE, "1", 1) == GOTO_UNKNOWN_TARGET);
		CHECK(api->ListTargetSources(GOTO_KIND_PLACE, "1", nullptr, 0, 0, &count) == GOTO_UNKNOWN_TARGET);
		CHECK(api->TrackTarget(GOTO_KIND_PLACE + 1, "x") == GOTO_UNKNOWN_TARGET);
		CHECK(api->UntrackTarget(GOTO_KIND_PLACE + 1, "x") == GOTO_UNKNOWN_TARGET);
		CHECK(api->IsTrackedTarget(GOTO_KIND_PLACE + 1, "x") == GOTO_UNKNOWN_TARGET);
		CHECK(api->SelectTargetSource(GOTO_KIND_PLACE + 1, "x", 1) == GOTO_UNKNOWN_TARGET);
		CHECK(api->ListTargetSources(GOTO_KIND_PLACE + 1, "x", nullptr, 0, 0, &count) == GOTO_UNKNOWN_TARGET);

		// MAP and ORE keys: the shape is checked, never the last scan's cache
		g_mapSources = { Src(1, 100), Src(2, 50) };
		CHECK(api->TrackTarget(GOTO_KIND_MAP, nullptr) == GOTO_BAD_ARGUMENT);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "") == GOTO_UNKNOWN_TARGET);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, tooLong.c_str()) == GOTO_UNKNOWN_TARGET);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.") == GOTO_UNKNOWN_TARGET);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "bogus") == GOTO_UNKNOWN_TARGET);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "ore.Iron") == GOTO_UNKNOWN_TARGET); // an ORE key under MAP
		CHECK(api->TrackTarget(GOTO_KIND_ORE, "poi.Cave") == GOTO_UNKNOWN_TARGET); // a MAP key under ORE
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Ca;ve") == GOTO_UNKNOWN_TARGET);
		CHECK(api->IsTrackedTarget(GOTO_KIND_MAP, "bogus") == 0);
		for (const char* key : { "building.BaseCore", "poi.Cave", "foundable.DeadBody", "foundable.Drone", "pin", "player" })
		{
			CHECK(api->TrackTarget(GOTO_KIND_MAP, key) == GOTO_OK);
			CHECK(api->IsTrackedTarget(GOTO_KIND_MAP, key) == 1);
			CHECK(api->UntrackTarget(GOTO_KIND_MAP, key) == GOTO_OK);
		}
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_ALREADY_TRACKED);
		CHECK(api->TrackTarget(GOTO_KIND_ORE, "ore.Iron") == GOTO_OK);
		CHECK(api->TrackItem("Iron") == GOTO_OK);
		// the kinds do not share keys: an item is not a map target
		CHECK(api->IsTrackedTarget(GOTO_KIND_MAP, "Iron") == 0 && api->IsTracked("poi.Cave") == 0);
		CHECK(api->IsTrackedTarget(GOTO_KIND_ORE, "poi.Cave") == 0 && api->IsTrackedTarget(GOTO_KIND_MAP, "ore.Iron") == 0);
		Tick();

		// ListTargets: every kind, in tracking order; ListTracked: the items only
		count                 = 0;
		GoToTarget targets[4] = {};
		CHECK(api->ListTargets(targets, sizeof(GoToTarget), 4, &count) == GOTO_OK && count == 3);
		CHECK(targets[0].kind == GOTO_KIND_MAP && std::strcmp(targets[0].key, "poi.Cave") == 0);
		CHECK(targets[1].kind == GOTO_KIND_ORE && std::strcmp(targets[1].key, "ore.Iron") == 0);
		CHECK(targets[2].kind == GOTO_KIND_ITEM && std::strcmp(targets[2].key, "Iron") == 0);
		CHECK(targets[0].sourceCount == 2 && targets[0].nearestMeters > 49.9f && targets[0].nearestMeters < 50.1f);
		CHECK(targets[0].colorRgba != targets[1].colorRgba && targets[1].colorRgba != targets[2].colorRgba);
		{
			GoToTrackedItem items[2] = {};
			CHECK(api->ListTracked(items, sizeof(GoToTrackedItem), 2) == 1 && std::strcmp(items[0].itemKey, "Iron") == 0);
			CHECK(api->IsTracked("Iron") == 1);
		}

		// the sources of a tracked and of an untracked MAP or ORE target, nearest first
		{
			GoToSource list[3] = {};
			count              = 0;
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", list, sizeof(GoToSource), 3, &count) == GOTO_OK && count == 2);
			CHECK(list[0].sourceKey == 2 && (list[0].flags & GOTO_SOURCE_NEAREST));
			count = 0;
			CHECK(api->ListTargetSources(GOTO_KIND_ORE, "ore.Copper", list, sizeof(GoToSource), 3, &count) == GOTO_OK && count == 2);
			CHECK(list[0].sourceKey == 2 && list[1].sourceKey == 1);
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "bogus", nullptr, 0, 0, &count) == GOTO_UNKNOWN_TARGET);
		}

		// a pick lands on its own kind
		CHECK(api->SelectTargetSource(GOTO_KIND_MAP, "poi.Cave", 1) == GOTO_OK);
		CHECK(api->SelectTargetSource(GOTO_KIND_ORE, "ore.Copper", 1) == GOTO_NOT_TRACKED);
		CHECK(api->SelectTargetSource(GOTO_KIND_MAP, "bogus", 1) == GOTO_UNKNOWN_TARGET);
		CHECK(api->SelectTargetSource(GOTO_KIND_MAP, nullptr, 1) == GOTO_BAD_ARGUMENT);
		Tick();
		CHECK(api->ListTargets(targets, sizeof(GoToTarget), 4, &count) == GOTO_OK);
		CHECK(targets[0].selectedSourceKey == 1 && targets[1].selectedSourceKey == 0 && targets[2].selectedSourceKey == 0);

		// the v1 ClearTracked clears the items and leaves the other kinds
		api->ClearTracked();
		Tick();
		CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 2);
		CHECK(api->IsTracked("Iron") == 0 && api->IsTrackedTarget(GOTO_KIND_MAP, "poi.Cave") == 1);

		// a well formed key is accepted whatever the last scan found; a shape the scan
		// does not make is refused
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cathedral") == GOTO_UNKNOWN_TARGET);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "pin") == GOTO_OK);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_ALREADY_TRACKED);
		CHECK(api->TrackTarget(GOTO_KIND_ORE, "ore.Gold") == GOTO_OK);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "ore.Copper") == GOTO_UNKNOWN_TARGET);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "bogus") == GOTO_UNKNOWN_TARGET);
		CHECK(api->ListTargetSources(GOTO_KIND_ORE, "ore.Copper", nullptr, 0, 0, &count) == GOTO_OK && count == 2);
		CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cathedral") == GOTO_UNKNOWN_TARGET);
		CHECK(api->UntrackTarget(GOTO_KIND_ORE, "ore.Gold") == GOTO_OK);

		// the group behind the kind is off: GOTO_FEATURE_OFF before the key is looked at,
		// and a target already tracked can still be listed, picked and untracked
		g_mapGroupOn = false;
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "player") == GOTO_FEATURE_OFF);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "bogus") == GOTO_FEATURE_OFF);
		CHECK(api->TrackTarget(GOTO_KIND_ORE, "ore.Copper") == GOTO_FEATURE_OFF);
		CHECK(api->ListTargetSources(GOTO_KIND_ORE, "ore.Copper", nullptr, 0, 0, &count) == GOTO_FEATURE_OFF && count == 0);
		CHECK(api->SelectTargetSource(GOTO_KIND_MAP, "poi.Cave", 2) == GOTO_OK);
		CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", nullptr, 0, 0, &count) == GOTO_OK);
		g_mapGroupOn = true;
		CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
		CHECK(api->UntrackTarget(GOTO_KIND_MAP, "pin") == GOTO_OK);
		CHECK(api->UntrackTarget(GOTO_KIND_ORE, "ore.Iron") == GOTO_OK);
		CHECK(api->UntrackTarget(GOTO_KIND_ORE, "ore.Iron") == GOTO_NOT_TRACKED);
		Tick();
		CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 0);

		// a place the places module has open: listed, picked and removed through the
		// target calls, and still removable when the module no longer knows it
		{
			Command track;
			track.type    = CommandType::Track;
			track.kind    = GOTO_KIND_PLACE;
			track.itemKey = "9";
			g_openPlaces  = { "9" };
			CHECK(Instance().Submit(track) == GOTO_OK);
			Tick();
			GoToSource list[3] = {};
			count              = 0;
			CHECK(api->IsTrackedTarget(GOTO_KIND_PLACE, "9") == 1);
			CHECK(api->ListTargetSources(GOTO_KIND_PLACE, "9", list, sizeof(GoToSource), 3, &count) == GOTO_OK && count == 2);
			CHECK(api->ListTargetSources(GOTO_KIND_PLACE, "8", nullptr, 0, 0, &count) == GOTO_UNKNOWN_TARGET && count == 0);
			CHECK(api->SelectTargetSource(GOTO_KIND_PLACE, "9", 1) == GOTO_OK);
			CHECK(api->TrackTarget(GOTO_KIND_PLACE, "9") == GOTO_UNKNOWN_TARGET); // TrackPlace only
			CHECK(api->UntrackTarget(GOTO_KIND_PLACE, "9") == GOTO_OK);
			CHECK(api->UntrackTarget(GOTO_KIND_PLACE, "9") == GOTO_UNKNOWN_TARGET);
			Tick();
			CHECK(api->IsTrackedTarget(GOTO_KIND_PLACE, "9") == 0);
			// tracked in the state but closed in the module: it still lists and goes
			track.itemKey = "10";
			CHECK(Instance().Submit(track) == GOTO_OK);
			Tick();
			CHECK(api->ListTargetSources(GOTO_KIND_PLACE, "10", nullptr, 0, 0, &count) == GOTO_OK && count == 2);
			CHECK(api->SelectTargetSource(GOTO_KIND_PLACE, "10", 1) == GOTO_OK);
			Command untrack = track;
			untrack.type    = CommandType::Untrack;
			CHECK(Instance().Submit(untrack) == GOTO_OK);
			Tick();
		}

		// the limit is shared by every kind, a place included (the places module adds
		// it through Submit, which answers the cap itself)
		{
			CHECK(api->TrackItem("Iron") == GOTO_OK && api->TrackItem("Lead") == GOTO_OK);
			CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			CHECK(api->TrackTarget(GOTO_KIND_MAP, "pin") == GOTO_OK);
			CHECK(api->TrackTarget(GOTO_KIND_ORE, "ore.Iron") == GOTO_OK);
			Command place;
			place.type    = CommandType::Track;
			place.kind    = GOTO_KIND_PLACE;
			place.itemKey = "42";
			CHECK(Instance().HasRoom());
			CHECK(Instance().Submit(place) == GOTO_OK);
			CHECK(api->TrackTarget(GOTO_KIND_ORE, "ore.Copper") == GOTO_OK);
			for (int i = 0; i < 57; ++i) // 7 so far, up to 64
			{
				Command fill;
				fill.type    = CommandType::Track;
				fill.kind    = GOTO_KIND_MAP;
				fill.itemKey = "poi.fill" + std::to_string(i);
				CHECK(Instance().Submit(fill) == GOTO_OK);
			}
			CHECK(!Instance().HasRoom());
			CHECK(api->TrackItem("Copper") == GOTO_TRACKED_LIMIT);
			CHECK(api->TrackTarget(GOTO_KIND_MAP, "player") == GOTO_TRACKED_LIMIT);
			CHECK(api->TrackTarget(GOTO_KIND_ORE, "ore.Sulfur") == GOTO_TRACKED_LIMIT);
			Tick();
			CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 64);
			CHECK(api->IsTrackedTarget(GOTO_KIND_PLACE, "42") == 1);

			// a caller sized for 7 (the old cap) with 64 tracked: 7 records written, the
			// total reported, nothing written past its buffer
			{
				const size_t               bytes = 7 * sizeof(GoToTarget);
				std::vector<unsigned char> buffer(bytes + 64, 0xCD);
				count = 0;
				CHECK(api->ListTargets(reinterpret_cast<GoToTarget*>(buffer.data()), sizeof(GoToTarget), 7, &count) == GOTO_OK &&
				      count == 64);
				for (size_t i = bytes; i < buffer.size(); ++i)
					CHECK(buffer[i] == 0xCD);
				CHECK(reinterpret_cast<const GoToTarget*>(buffer.data())[6].size == sizeof(GoToTarget));
			}

			// the v1 clear keeps the place and the other kinds
			api->ClearTracked();
			Tick();
			CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 62);
			for (int i = 0; i < 57; ++i)
				CHECK(api->UntrackTarget(GOTO_KIND_MAP, ("poi.fill" + std::to_string(i)).c_str()) == GOTO_OK);
			Tick();
			CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 5);
			// the rest goes one by one
			CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			CHECK(api->UntrackTarget(GOTO_KIND_MAP, "pin") == GOTO_OK);
			CHECK(api->UntrackTarget(GOTO_KIND_ORE, "ore.Iron") == GOTO_OK);
			CHECK(api->UntrackTarget(GOTO_KIND_ORE, "ore.Copper") == GOTO_OK);
			Command closePlace;
			closePlace.type    = CommandType::Untrack;
			closePlace.kind    = GOTO_KIND_PLACE;
			closePlace.itemKey = "42";
			CHECK(Instance().Submit(closePlace) == GOTO_OK);
			Tick();
			CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 0);
		}

		// TrackPlace reads the caller's struct up to its own size
		GoToPlace place   = {};
		place.size        = sizeof(GoToPlace);
		uint64_t placeKey = 7;
		CHECK(api->TrackPlace(&place, &placeKey) == GOTO_UNKNOWN_TARGET && placeKey == 0 && g_placeTracks == 1);
		CHECK(api->TrackPlace(nullptr, &placeKey) == GOTO_BAD_ARGUMENT);
		CHECK(api->TrackPlace(&place, nullptr) == GOTO_BAD_ARGUMENT);
		place.size = offsetof(GoToPlace, actorSerial);
		CHECK(api->TrackPlace(&place, &placeKey) == GOTO_BAD_ARGUMENT && g_placeTracks == 1);
		place.size = sizeof(GoToPlace);
		std::vector<unsigned char> larger(sizeof(GoToPlace) + 16, 0xAB);
		GoToPlace*                 bigger = reinterpret_cast<GoToPlace*>(larger.data());
		bigger->size                      = static_cast<uint32_t>(larger.size());
		CHECK(api->TrackPlace(bigger, &placeKey) == GOTO_UNKNOWN_TARGET && g_placeTracks == 2);
		CHECK(g_lastPlace.size == sizeof(GoToPlace) && g_lastPlace.name[sizeof(g_lastPlace.name) - 1] == 0);
		CHECK(api->UntrackPlace(1) == GOTO_UNKNOWN_TARGET);
		for (double bad : { std::nan(""), HUGE_VAL, -HUGE_VAL })
		{
			GoToPlace nonFinite = place;
			nonFinite.y         = bad;
			CHECK(api->TrackPlace(&nonFinite, &placeKey) == GOTO_BAD_ARGUMENT && g_placeTracks == 2);
			nonFinite   = place;
			nonFinite.z = bad;
			CHECK(api->TrackPlace(&nonFinite, &placeKey) == GOTO_BAD_ARGUMENT && g_placeTracks == 2);
		}

		// off: a call with a result code answers GOTO_OFF, a count or a value call gives
		// 0, and none of them changes anything; on again, everything works as before
		CHECK(api->TrackItem("Iron") == GOTO_OK);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
		CHECK(api->SetItemColor("Iron", 0x00112233) == GOTO_OK);
		Tick();
		CHECK(api->GetItemColor("Iron") == 0xFF112233);
		const int placeCalls = g_placeTracks;
		GoToItemApiImpl::SetFeatureProbe(&Probe);
		g_probeOn                    = false;
		GoToSource      off[2]       = {};
		GoToTrackedItem offItem[2]   = {};
		GoToTarget      offTarget[2] = {};
		count                        = 99;
		// version 1
		CHECK(api->GetChangeCounter() == 0); // a caller that re-reads on a change sees one when it is back
		CHECK(api->CanTrack("Iron") == GOTO_OFF);
		CHECK(api->TrackItem("Lead") == GOTO_OFF);
		CHECK(api->UntrackItem("Iron") == GOTO_OFF);
		api->ClearTracked(); // does nothing
		CHECK(api->IsTracked("Iron") == GOTO_OFF);
		CHECK(api->ListTracked(offItem, sizeof(GoToTrackedItem), 2) == 0);
		CHECK(api->ListTracked(nullptr, 0, 0) == 0);
		CHECK(api->ListSources("Iron", off, sizeof(GoToSource), 2) == 0);
		CHECK(api->SelectSource("Iron", 1) == GOTO_OFF);
		CHECK(api->GetItemColor("Iron") == 0);
		CHECK(api->SetItemColor("Iron", 0x00445566) == GOTO_OFF);
		CHECK(std::strcmp(api->ResultToString(GOTO_OFF), "Turned off right now.") == 0);
		// version 2
		CHECK(api->TrackTarget(kItem, "Iron") == GOTO_OFF);
		CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OFF);
		CHECK(api->TrackTarget(GOTO_KIND_ORE, "ore.Iron") == GOTO_OFF);
		CHECK(api->TrackTarget(GOTO_KIND_PLACE, "1") == GOTO_OFF);
		CHECK(api->UntrackTarget(kItem, "Iron") == GOTO_OFF);
		CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OFF);
		CHECK(api->IsTrackedTarget(kItem, "Iron") == GOTO_OFF);
		CHECK(api->IsTrackedTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OFF);
		CHECK(api->ListTargets(offTarget, sizeof(GoToTarget), 2, &count) == GOTO_OFF && count == 0);
		CHECK(api->ListTargets(nullptr, 0, 0, nullptr) == GOTO_OFF);
		count = 99;
		CHECK(api->ListTargetSources(kItem, "Iron", off, sizeof(GoToSource), 2, &count) == GOTO_OFF && count == 0);
		CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", off, sizeof(GoToSource), 2, &count) == GOTO_OFF);
		CHECK(api->SelectTargetSource(kItem, "Iron", 1) == GOTO_OFF);
		CHECK(api->SelectTargetSource(GOTO_KIND_MAP, "poi.Cave", 1) == GOTO_OFF);
		CHECK(api->TrackPlace(&place, &placeKey) == GOTO_OFF && g_placeTracks == placeCalls);
		CHECK(api->UntrackPlace(1) == GOTO_OFF);
		CHECK(api->TrackTarget(GOTO_KIND_PLACE + 1, "x") == GOTO_OFF); // off before anything else is looked at
		// nothing moved while off
		Tick();
		g_probeOn = true;
		CHECK(api->GetChangeCounter() != 0);
		CHECK(api->IsTracked("Iron") == 1 && api->IsTrackedTarget(GOTO_KIND_MAP, "poi.Cave") == 1);
		CHECK(api->GetItemColor("Iron") == 0xFF112233);
		CHECK(api->ListTargets(nullptr, 0, 0, &count) == GOTO_OK && count == 2);
		CHECK(api->UntrackTarget(kItem, "Iron") == GOTO_OK);
		CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
		CHECK(api->SetItemColor("Iron", 0) == GOTO_OK);
		GoToItemApiImpl::SetFeatureProbe(nullptr);
		Tick();

		CHECK(std::strcmp(api->ResultToString(GOTO_UNKNOWN_TARGET), "Unknown target") == 0);
		CHECK(std::strcmp(api->ResultToString(GOTO_OFF), "Turned off right now.") == 0);
		CHECK(std::strcmp(api->ResultToString(GOTO_TRACKED_LIMIT), "You're tracking 64 already. Untrack one first.") == 0);

		// a failing list call leaves the count at 0, never at what the caller had
		count = 99;
		CHECK(api->ListTargetSources(GOTO_KIND_MAP, "bogus", nullptr, 0, 0, &count) == GOTO_UNKNOWN_TARGET && count == 0);
		count = 99;
		CHECK(api->ListTargetSources(GOTO_KIND_PLACE + 1, "x", nullptr, 0, 0, &count) == GOTO_UNKNOWN_TARGET && count == 0);
		count = 99;
		CHECK(api->ListTargetSources(GOTO_KIND_MAP, nullptr, nullptr, 0, 0, &count) == GOTO_BAD_ARGUMENT && count == 0);
	}

	// ---- version 3: the search list and the location ticks ----
	{
		const std::string longName(200, 'n');
		const std::string longHint(200, 'h');
		auto              setRows = [&]
		{
			g_browseRows.clear();
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Iron", "Iron Plate", "Smelter", 42, 123.4f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Copper", "Copper Plate", "Smelter, Furnace", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Bolt", "Bolt", "Fabricator", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Long", longName, longHint, 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ORE, "ore.Iron", "Iron Ore", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ORE, "ore.Copper", "Copper Ore", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_MAP, "poi.Cave", "Cave", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_MAP, "building.BaseCore", "Base Core", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_PLACE, "7", "Marker", "", 0, -1.0f)); // a place is never listed
		};
		const auto     fresh     = [](size_t n) { return std::vector<unsigned char>(n, 0xCD); };
		const uint32_t kAllKinds = 0xFFFFFFFFu;
		const size_t   rowSize   = sizeof(GoToSearchRow);
		uint32_t       count     = 99;

		const std::vector<SourceData> savedSources    = g_sources;
		const std::vector<SourceData> savedMapSources = g_mapSources;
		api->ClearTracked();
		Tick();
		g_sources.clear();
		g_mapSources.clear();
		setRows();

		// the catalog cannot be built on this game build
		g_catalogState = GoToItemCatalog::State::Unavailable;
		CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, &count) == GOTO_FEATURE_OFF && count == 0);
		g_catalogState = GoToItemCatalog::State::Ready;

		// the first call after a pause only starts the list, then it is there
		Instance().Reset();
		count = 99;
		CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, &count) == GOTO_NOT_READY && count == 0);
		CHECK(Instance().BrowseWanted()); // the call renewed the lease
		TickBrowse();
		CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 8);
		CHECK(api->SearchRows("", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 8); // an empty query matches all

		// the order: map entries, ore, items, each by name; no place; name, kind and hint filled in
		{
			std::vector<GoToSearchRow> rows(9);
			std::memset(rows.data(), 0xCD, rows.size() * rowSize);
			CHECK(api->SearchRows(nullptr, kAllKinds, rows.data(), static_cast<uint32_t>(rowSize), 9, &count) == GOTO_OK && count == 8);
			const char*    keys[8]  = { "building.BaseCore", "poi.Cave", "ore.Copper", "ore.Iron", "Bolt", "Copper", "Iron", "Long" };
			const uint32_t kinds[8] = { GOTO_KIND_MAP,  GOTO_KIND_MAP,  GOTO_KIND_ORE,  GOTO_KIND_ORE,
			                            GOTO_KIND_ITEM, GOTO_KIND_ITEM, GOTO_KIND_ITEM, GOTO_KIND_ITEM };
			for (int i = 0; i < 8; ++i)
			{
				CHECK(rows[i].size == rowSize);
				CHECK(std::strcmp(rows[i].key, keys[i]) == 0 && rows[i].kind == kinds[i]);
			}
			CHECK(std::strcmp(rows[0].displayName, "Base Core") == 0 && std::strcmp(rows[0].hint, "Building") == 0);
			CHECK(std::strcmp(rows[1].hint, "Point of interest") == 0 && std::strcmp(rows[2].hint, "Ore") == 0);
			CHECK(std::strcmp(rows[6].displayName, "Iron Plate") == 0 && std::strcmp(rows[6].hint, "Smelter") == 0);
			CHECK(rows[6].iconId == 42 && rows[6].nearestMeters == 123.0f); // whole metres
			CHECK(rows[5].iconId == 0 && rows[5].nearestMeters < 0.0f);     // no location yet
			CHECK(rows[6].flags == 0 && rows[6].colorRgba == 0);
			// text that does not fit is cut and still ends in NUL; nothing after it
			CHECK(std::strlen(rows[7].displayName) == sizeof(rows[7].displayName) - 1);
			CHECK(std::strlen(rows[7].hint) == sizeof(rows[7].hint) - 1);
			CHECK(rows[7].displayName[0] == 'n' && rows[7].hint[0] == 'h');
			CHECK(rows[8].size == 0xCDCDCDCDu); // the ninth slot is untouched
		}

		// elementSize below the version-3 size is refused when something would be written
		{
			std::vector<unsigned char> buffer = fresh(4 * rowSize);
			count                             = 99;
			CHECK(api->SearchRows(nullptr, kAllKinds, reinterpret_cast<GoToSearchRow*>(buffer.data()), static_cast<uint32_t>(rowSize) - 1,
			                      4, &count) == GOTO_BAD_ARGUMENT &&
			      count == 0);
			CHECK(std::all_of(buffer.begin(), buffer.end(), [](unsigned char c) { return c == 0xCD; }));
			// ... and counted when nothing would be: no out, or no capacity; outCount is optional
			CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 4, 4, &count) == GOTO_OK && count == 8);
			CHECK(api->SearchRows(nullptr, kAllKinds, reinterpret_cast<GoToSearchRow*>(buffer.data()), 4, 0, &count) == GOTO_OK &&
			      count == 8);
			CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, nullptr) == GOTO_OK);
			// the total can exceed the capacity; the slots past it stay untouched
			CHECK(api->SearchRows(nullptr, kAllKinds, reinterpret_cast<GoToSearchRow*>(buffer.data()), static_cast<uint32_t>(rowSize), 2,
			                      &count) == GOTO_OK &&
			      count == 8);
			CHECK(reinterpret_cast<GoToSearchRow*>(buffer.data())[1].size == rowSize);
			CHECK(buffer[2 * rowSize] == 0xCD && buffer[3 * rowSize + 100] == 0xCD);
		}

		// a larger elementSize is the stride; the tail of each slot is zero
		{
			const size_t               stride = rowSize + 88;
			std::vector<unsigned char> buffer = fresh(4 * stride);
			CHECK(api->SearchRows(nullptr, kAllKinds, reinterpret_cast<GoToSearchRow*>(buffer.data()), static_cast<uint32_t>(stride), 3,
			                      &count) == GOTO_OK &&
			      count == 8);
			for (int i = 0; i < 3; ++i)
			{
				const GoToSearchRow& row = *reinterpret_cast<GoToSearchRow*>(buffer.data() + i * stride);
				CHECK(row.size == rowSize);
				for (size_t b = rowSize; b < stride; ++b)
					CHECK(buffer[i * stride + b] == 0);
			}
			CHECK(std::strcmp(reinterpret_cast<GoToSearchRow*>(buffer.data() + stride)->key, "poi.Cave") == 0);
			CHECK(buffer[3 * stride] == 0xCD);
		}

		// the query: name or hint, any case
		CHECK(api->SearchRows("iron", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 2); // Iron Ore, Iron Plate
		CHECK(api->SearchRows("IrOn", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 2);
		CHECK(api->SearchRows("smelt", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 2); // by the stations
		CHECK(api->SearchRows("FURNACE", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 1);
		CHECK(api->SearchRows("building", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 1); // by the kind's word
		CHECK(api->SearchRows("point of", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 1);
		CHECK(api->SearchRows("hhh", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 1);
		CHECK(api->SearchRows("marker", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 0);
		CHECK(api->SearchRows("zzz", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 0);

		// the kind mask
		CHECK(api->SearchRows(nullptr, 0, nullptr, 0, 0, &count) == GOTO_OK && count == 0);
		CHECK(api->SearchRows(nullptr, GOTO_KIND_BIT(GOTO_KIND_ITEM), nullptr, 0, 0, &count) == GOTO_OK && count == 4);
		CHECK(api->SearchRows(nullptr, GOTO_KIND_BIT(GOTO_KIND_ORE) | GOTO_KIND_BIT(GOTO_KIND_MAP), nullptr, 0, 0, &count) == GOTO_OK &&
		      count == 4);
		CHECK(api->SearchRows(nullptr, GOTO_KIND_BIT(GOTO_KIND_PLACE), nullptr, 0, 0, &count) == GOTO_OK && count == 0);
		{
			GoToSearchRow row;
			CHECK(api->SearchRows("iron", GOTO_KIND_BIT(GOTO_KIND_ORE), &row, sizeof(row), 1, &count) == GOTO_OK && count == 1);
			CHECK(row.kind == GOTO_KIND_ORE && std::strcmp(row.key, "ore.Iron") == 0);
		}

		// the flags and the colour
		{
			CHECK(api->TrackItem("Iron") == GOTO_OK);
			CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			CHECK(api->SetItemColor("Iron", 0xFF112233) == GOTO_OK);
			TickBrowse();
			std::vector<GoToSearchRow> rows(8);
			CHECK(api->SearchRows(nullptr, kAllKinds, rows.data(), static_cast<uint32_t>(rowSize), 8, &count) == GOTO_OK && count == 8);
			CHECK((rows[1].flags & GOTO_ROW_TRACKED) && rows[1].colorRgba != 0);          // poi.Cave
			CHECK((rows[6].flags & GOTO_ROW_TRACKED) && rows[6].colorRgba == 0xFF112233); // Iron
			CHECK(!(rows[5].flags & GOTO_ROW_TRACKED) && rows[5].colorRgba == 0);
			CHECK(!(rows[6].flags & GOTO_ROW_FULL));
			// 63 trackers leave room for one more; 64 fill the set
			for (int i = 0; i < 61; ++i)
				CHECK(api->TrackItem(("K" + std::to_string(i)).c_str()) == GOTO_OK);
			TickBrowse();
			CHECK(api->SearchRows(nullptr, kAllKinds, rows.data(), static_cast<uint32_t>(rowSize), 8, &count) == GOTO_OK);
			CHECK(!(rows[5].flags & GOTO_ROW_FULL));
			CHECK(api->TrackItem("K61") == GOTO_OK);
			TickBrowse();
			CHECK(api->SearchRows(nullptr, kAllKinds, rows.data(), static_cast<uint32_t>(rowSize), 8, &count) == GOTO_OK);
			CHECK((rows[5].flags & GOTO_ROW_FULL) && (rows[6].flags & GOTO_ROW_FULL));
			api->ClearTracked();
			CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			TickBrowse();
		}

		// a feature that is off answers GOTO_OFF, before anything else
		GoToItemApiImpl::SetFeatureProbe(&Probe);
		g_probeOn = false;
		CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, &count) == GOTO_OFF && count == 0);
		CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_OFF);
		CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_OFF);
		g_probeOn = true;
		GoToItemApiImpl::SetFeatureProbe(nullptr);

		// AddTargetPick and RemoveTargetPick
		{
			for (uint64_t key = 1; key <= 20; ++key)
				g_sources.push_back(Src(key, static_cast<double>(key)));
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_NOT_TRACKED);
			CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_NOT_TRACKED);
			CHECK(api->TrackItem("Iron") == GOTO_OK);
			TickBrowse();
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 0) == GOTO_BAD_ARGUMENT);
			CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 0) == GOTO_BAD_ARGUMENT);
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, nullptr, 5) == GOTO_BAD_ARGUMENT);
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "", 5) == GOTO_UNKNOWN_ITEM);
			CHECK(api->AddTargetPick(GOTO_KIND_PLACE + 1, "Iron", 5) == GOTO_UNKNOWN_TARGET);
			CHECK(api->AddTargetPick(GOTO_KIND_MAP, "bogus", 5) == GOTO_UNKNOWN_TARGET);

			// two ticks on a target with none: the nearest and the new one, both ticked
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_OK);
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_OK); // again: no change
			Tick();
			GoToSource list[32];
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 32, &count) == GOTO_OK && count == 16);
			int ticked = 0;
			for (uint32_t i = 0; i < count; ++i)
			{
				if (list[i].flags & GOTO_SOURCE_SELECTED)
				{
					++ticked;
					CHECK(list[i].sourceKey == 1 || list[i].sourceKey == 5);
				}
			}
			CHECK(ticked == 2);

			// O3: every ticked location is listed, also one past the nearest 16 and one
			// the list does not hold at all
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 999) == GOTO_OK);
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 20) == GOTO_OK);
			Tick();
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 32, &count) == GOTO_OK && count == 17);
			bool has999 = false, has20 = false, has5 = false;
			for (uint32_t i = 0; i < count; ++i)
			{
				if (list[i].sourceKey == 999) has999 = (list[i].flags & GOTO_SOURCE_SELECTED) != 0;
				if (list[i].sourceKey == 20) has20 = (list[i].flags & GOTO_SOURCE_SELECTED) != 0;
				if (list[i].sourceKey == 5) has5 = (list[i].flags & GOTO_SOURCE_SELECTED) != 0;
			}
			CHECK(has999 && has20 && has5);
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", nullptr, 0, 0, &count) == GOTO_OK && count == 17);
			{
				// the snapshot's own list agrees (the window reads it this way)
				const auto snapshot = Instance().GetSnapshot();
				CHECK(!snapshot->tracked.empty());
				std::vector<SourceView> shown;
				SourcesWithPicks(snapshot->tracked[0], shown);
				CHECK(shown.size() == 17);
			}

			// unticking: gone from the list again; one that is not ticked is no error
			CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 999) == GOTO_OK);
			CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 20) == GOTO_OK);
			CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 12345) == GOTO_OK);
			Tick();
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", nullptr, 0, 0, &count) == GOTO_OK && count == 16);

			// a map target takes ticks too
			g_mapSources = { Src(1, 10.0), Src(2, 20.0), Src(3, 30.0) };
			CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			Tick();
			CHECK(api->AddTargetPick(GOTO_KIND_MAP, "poi.Cave", 3) == GOTO_OK);
			CHECK(api->AddTargetPick(GOTO_KIND_MAP, "poi.Antenna", 3) == GOTO_NOT_TRACKED);
			CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			api->ClearTracked();
			Tick();

			// the cap counts each ticked location: with 62 others, Iron can hold two
			for (int i = 0; i < 62; ++i)
				CHECK(api->TrackItem(("K" + std::to_string(i)).c_str()) == GOTO_OK);
			CHECK(api->TrackItem("Iron") == GOTO_OK);
			Tick();
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_OK);            // 63 + the nearest and this = 64
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 6) == GOTO_TRACKED_LIMIT); // a 65th
			CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 5) == GOTO_OK);
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 6) == GOTO_OK);
			api->ClearTracked();
			Tick();
		}
		g_sources    = savedSources;
		g_mapSources = savedMapSources;
	}

	// ---- version 3, fix round: unlocated picks, list totals, the SearchRows contract ----
	{
		const std::vector<SourceData> savedSources    = g_sources;
		const std::vector<SourceData> savedMapSources = g_mapSources;
		const uint32_t                kAllKinds       = 0xFFFFFFFFu;
		const size_t                  rowSize         = sizeof(GoToSearchRow);
		uint32_t                      count           = 99;
		api->ClearTracked();
		Tick();
		g_mapSources.clear();

		auto setSources = [&](std::initializer_list<uint64_t> keys)
		{
			g_sources.clear();
			for (uint64_t key : keys)
				g_sources.push_back(Src(key, static_cast<double>(key)));
		};
		auto find = [&](const GoToSource* list, uint32_t n, uint64_t key) -> const GoToSource*
		{
			for (uint32_t i = 0; i < n; ++i)
			{
				if (list[i].sourceKey == key) return &list[i];
			}
			return nullptr;
		};
		auto noPosition = [](const GoToSource& s)
		{ return s.x == 0.0 && s.y == 0.0 && s.z == 0.0 && s.distanceMeters < 0.0f && (s.flags & GOTO_SOURCE_SELECTED) != 0; };
		// How many arrows and map marks the pins and the map would draw for the item.
		auto arrowCount = [&](const char* key)
		{
			int        n        = 0;
			const auto snapshot = Instance().GetSnapshot();
			for (const ItemView& item : snapshot->tracked)
			{
				if (item.itemKey == key) GoToItemPins::ForEachArrow(item, [&](double, double, double, float) { ++n; });
			}
			return n;
		};
		auto markAt = [&](const char* key, double x)
		{
			int        n        = 0;
			const auto snapshot = Instance().GetSnapshot();
			for (const ItemView& item : snapshot->tracked)
			{
				if (item.itemKey == key)
					GoToItemPins::ForEachMark(item,
					                          [&](double mx, double, GoToItemPins::MarkStyle)
					                          {
												  if (mx == x) ++n;
											  });
			}
			return n;
		};

		TEST_BEGIN("sources_fogged_pick_has_no_position")
		{
			setSources({ 1, 2, 3, 4, 5 });
			CHECK(api->TrackItem("Iron") == GOTO_OK);
			Instance().SetHideFogged(true);
			TickFog();
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 3) == GOTO_OK); // the nearest (1) is ticked with it
			TickFog();
			GoToSource list[8];
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 8, &count) == GOTO_OK && count == 5);
			const GoToSource* three = find(list, count, 3);
			CHECK(three && three->x == 300.0 && three->distanceMeters > 2.9f && three->distanceMeters < 3.1f);

			// the fog covers location 3: it stays listed and ticked, with no position
			g_fogFromX = 250.0;
			TickFog();
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 8, &count) == GOTO_OK && count == 3); // 1, 2, 3
			three = find(list, count, 3);
			CHECK(three && noPosition(*three));
			CHECK(find(list, count, 2) && find(list, count, 2)->x == 200.0 &&
			      find(list, count, 2)->distanceMeters > 1.9f); // the rest keep theirs
			CHECK(list[count - 1].sourceKey == 3);              // no distance: last
			// ... and the pins, the map and the window's rows do not point at it
			CHECK(arrowCount("Iron") == 1); // only location 1
			CHECK(markAt("Iron", 300.0) == 0 && markAt("Iron", 0.0) == 0 && markAt("Iron", 100.0) == 1);
			{
				const auto              snapshot = Instance().GetSnapshot();
				std::vector<SourceView> shown;
				SourcesWithPicks(snapshot->tracked[0], shown);
				CHECK(shown.size() == 3 && shown.back().key == 3 && shown.back().distanceMeters < 0.0f);
				const PickView* pick = nullptr;
				for (const PickView& p : snapshot->tracked[0].picks)
					if (p.key == 3) pick = &p;
				CHECK(pick && !pick->located && pick->x == 0.0 && pick->y == 0.0 && pick->z == 0.0 && pick->distanceMeters < 0.0f);
			}

			// it can still be unticked while it is hidden
			CHECK(api->RemoveTargetPick(GOTO_KIND_ITEM, "Iron", 3) == GOTO_OK);
			TickFog();
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", nullptr, 0, 0, &count) == GOTO_OK && count == 2);

			// ticked again, covered, then uncovered: the real position is back
			g_fogFromX = 1e30;
			TickFog();
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 3) == GOTO_OK);
			TickFog();
			g_fogFromX = 250.0;
			TickFog();
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 8, &count) == GOTO_OK);
			CHECK(find(list, count, 3) && noPosition(*find(list, count, 3)));
			g_fogFromX = 1e30;
			TickFog();
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 8, &count) == GOTO_OK && count == 5);
			three = find(list, count, 3);
			CHECK(three && three->x == 300.0 && three->distanceMeters > 2.9f && (three->flags & GOTO_SOURCE_SELECTED));
			CHECK(arrowCount("Iron") == 2 && markAt("Iron", 300.0) == 1);
			Instance().SetHideFogged(false);
			api->ClearTracked();
			TickFog();
		}
		TEST_END

		TEST_BEGIN("sources_fog_filters_untracked_targets")
		{
			setSources({ 1, 2, 3 });
			g_mapSources = { Src(1, 1.0), Src(2, 2.0), Src(3, 3.0) };
			Instance().SetHideFogged(true);
			g_fogFromX = 250.0; // location 3 is in fog
			TickFog();
			GoToSource list[8];
			CHECK(api->ListSources("Iron", list, sizeof(GoToSource), 8) == 2 && !find(list, 2, 3));
			g_fogBegins = g_fogEnds = 0;
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", list, sizeof(GoToSource), 8, &count) == GOTO_OK && count == 2);
			CHECK(g_fogBegins == 1 && g_fogEnds == 1);

			// fog that cannot be read leaves the list whole, and the bracket still closes
			g_fogReadable = false;
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", nullptr, 0, 0, &count) == GOTO_OK && count == 3);
			CHECK(g_fogBegins == 2 && g_fogEnds == 2);
			g_fogReadable = true;

			// off the game thread the fog is not read, so nothing is filtered
			uint32_t    offCount = 0;
			std::thread other([&] { api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", nullptr, 0, 0, &offCount); });
			other.join();
			CHECK(offCount == 3);

			// a tracked target with every location in fog stays tracked, with an empty list
			g_fogFromX = 0.0;
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", nullptr, 0, 0, &count) == GOTO_OK && count == 0);
			CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			TickFog();
			CHECK(api->IsTrackedTarget(GOTO_KIND_MAP, "poi.Cave") == 1);
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", nullptr, 0, 0, &count) == GOTO_OK && count == 0);

			Instance().SetHideFogged(false);
			CHECK(api->ListSources("Iron", nullptr, 0, 0) == 3);
			g_fogFromX = 1e30;
			CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			TickFog();
		}
		TEST_END

		TEST_BEGIN("sources_switch_off_with_fog_on")
		{
			g_mapSources = { Src(1, 1.0), Src(2, 2.0), Src(3, 3.0) };
			Instance().SetHideFogged(true);
			g_fogFromX = 250.0; // location 3 is in fog
			CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			TickFog();
			CHECK(api->AddTargetPick(GOTO_KIND_MAP, "poi.Cave", 3) == GOTO_OK); // the nearest (1) is ticked with it
			TickFog();

			// switched off: only the ticked locations are listed, neither with a position
			g_mapKindOff = true;
			g_mapGroupOn = false;
			TickFog();
			GoToSource list[8];
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", list, sizeof(GoToSource), 8, &count) == GOTO_OK && count == 2);
			CHECK(find(list, count, 1) && noPosition(*find(list, count, 1)));
			CHECK(find(list, count, 3) && noPosition(*find(list, count, 3)));
			CHECK(arrowCount("poi.Cave") == 0 && markAt("poi.Cave", 100.0) == 0 && markAt("poi.Cave", 300.0) == 0);
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Antenna", nullptr, 0, 0, &count) == GOTO_FEATURE_OFF && count == 0);

			// switched on again: the fog still hides location 3
			g_mapKindOff = false;
			g_mapGroupOn = true;
			TickFog();
			CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", list, sizeof(GoToSource), 8, &count) == GOTO_OK && count == 3);
			CHECK(find(list, count, 1) && find(list, count, 1)->x == 100.0 && find(list, count, 2));
			CHECK(find(list, count, 3) && noPosition(*find(list, count, 3)));
			CHECK(arrowCount("poi.Cave") == 1 && markAt("poi.Cave", 300.0) == 0);

			Instance().SetHideFogged(false);
			g_fogFromX = 1e30;
			CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
			TickFog();
		}
		TEST_END

		TEST_BEGIN("sources_unseen_pick_has_no_position")
		{
			setSources({ 1, 2 });
			CHECK(api->TrackItem("Iron") == GOTO_OK);
			Tick();
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 999) == GOTO_OK); // a key the list never held
			Tick();
			GoToSource list[8];
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 8, &count) == GOTO_OK && count == 3);
			CHECK(list[2].sourceKey == 999 && noPosition(list[2]));
			CHECK(arrowCount("Iron") == 1 && markAt("Iron", 0.0) == 0); // the nearest, no arrow at the origin
			{
				const auto              snapshot = Instance().GetSnapshot();
				std::vector<SourceView> shown;
				SourcesWithPicks(snapshot->tracked[0], shown);
				CHECK(shown.size() == 3 && shown[2].key == 999 && shown[2].x == 0.0 && shown[2].distanceMeters < 0.0f);
			}
			api->ClearTracked();
			Tick();
		}
		TEST_END

		// 20 locations; ticked: 1 (nearest), 19, 18, then two the list never held.
		// Locations 18 and 19 then leave the list (their last position and distance stay).
		TEST_BEGIN("sources_total_order_and_capacity")
		{
			std::initializer_list<uint64_t> all = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20 };
			setSources(all);
			CHECK(api->TrackItem("Iron") == GOTO_OK);
			Tick();
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 19) == GOTO_OK);
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 18) == GOTO_OK);
			Tick();
			setSources({ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 20 });
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 999) == GOTO_OK);
			CHECK(api->AddTargetPick(GOTO_KIND_ITEM, "Iron", 998) == GOTO_OK);
			Tick();

			const uint32_t total = 20; // the nearest 16, then 18, 19, 999, 998
			CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", nullptr, 0, 0, &count) == GOTO_OK && count == total);
			const uint64_t expected[total] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 18, 19, 999, 998 };
			{
				GoToSource list[24];
				std::memset(list, 0xCD, sizeof(list));
				CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), 24, &count) == GOTO_OK && count == total);
				for (uint32_t i = 0; i < total; ++i)
					CHECK(list[i].sourceKey == expected[i]);
				CHECK(list[20].size == 0xCDCDCDCDu); // nothing past the total
				CHECK(list[16].distanceMeters > 17.9f && list[16].distanceMeters < 18.1f && (list[16].flags & GOTO_SOURCE_SELECTED));
				CHECK(list[17].distanceMeters > 18.9f && list[17].distanceMeters < 19.1f && (list[17].flags & GOTO_SOURCE_SELECTED));
				CHECK(noPosition(list[18]) && noPosition(list[19])); // unknown ones last, in tick order
				CHECK((list[0].flags & GOTO_SOURCE_NEAREST) && (list[0].flags & GOTO_SOURCE_SELECTED));
			}
			// a capacity below the total: *outCount stays the total, the code writes capacity entries
			for (uint32_t cap : { 1u, 16u, 17u, 19u })
			{
				GoToSource list[24];
				std::memset(list, 0xCD, sizeof(list));
				count = 0;
				CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource), cap, &count) == GOTO_OK && count == total);
				for (uint32_t i = 0; i < cap; ++i)
					CHECK(list[i].sourceKey == expected[i]);
				CHECK(list[cap].size == 0xCDCDCDCDu); // the slot after the last one is untouched
			}
			// a capacity of the old maximum (16) sees only the nearest; the total says more is there
			{
				GoToSource list[16];
				CHECK(api->ListTargetSources(GOTO_KIND_ITEM, "Iron", list, sizeof(GoToSource),
				                             static_cast<uint32_t>(GOTOITEM_MAX_SOURCES_PER_ITEM), &count) == GOTO_OK &&
				      count > static_cast<uint32_t>(GOTOITEM_MAX_SOURCES_PER_ITEM));
			}
			// v1 ListSources reports the same total
			CHECK(api->ListSources("Iron", nullptr, 0, 0) == total);

			TEST_BEGIN("targets_source_count_matches_list")
			{
				GoToTarget targets[4];
				CHECK(api->ListTargets(targets, sizeof(GoToTarget), 4, &count) == GOTO_OK && count == 1);
				CHECK(targets[0].sourceCount == total);
				GoToTrackedItem tracked[2];
				CHECK(api->ListTracked(tracked, sizeof(GoToTrackedItem), 2) == 1);
				CHECK(tracked[0].sourceCount == total);
				// a target with no extra ticks counts only its list
				g_mapSources = { Src(1, 10.0), Src(2, 20.0), Src(3, 30.0) };
				CHECK(api->TrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
				Tick();
				CHECK(api->ListTargets(targets, sizeof(GoToTarget), 4, &count) == GOTO_OK && count == 2);
				uint32_t listed = 0;
				CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", nullptr, 0, 0, &listed) == GOTO_OK);
				CHECK(targets[1].kind == GOTO_KIND_MAP && targets[1].sourceCount == listed && listed == 3);
				// a pick the list does not hold counts in both
				CHECK(api->AddTargetPick(GOTO_KIND_MAP, "poi.Cave", 77) == GOTO_OK);
				Tick();
				CHECK(api->ListTargets(targets, sizeof(GoToTarget), 4, &count) == GOTO_OK);
				CHECK(api->ListTargetSources(GOTO_KIND_MAP, "poi.Cave", nullptr, 0, 0, &listed) == GOTO_OK);
				CHECK(targets[1].sourceCount == listed && listed == 4);
				CHECK(api->UntrackTarget(GOTO_KIND_MAP, "poi.Cave") == GOTO_OK);
				g_mapSources.clear();
			}
			TEST_END
			api->ClearTracked();
			Tick();
		}
		TEST_END

		// ---- the SearchRows contract ----
		g_browseRows.clear();
		g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Long", std::string(200, 'n'), "", 0, -1.0f));
		g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Eclair",
		                            "\xC3\x89"
		                            "clair",
		                            "", 0, -1.0f)); // UTF-8 "E acute" + clair
		g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Latin",
		                            "\xC9"
		                            "x",
		                            "", 0, -1.0f)); // a lone Latin-1 byte + x
		g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Plain", "Plain", "", 0, -1.0f));
		g_browseRows.push_back(BRow(GOTO_KIND_ORE, "ore.Iron", "Iron Ore", "", 0, -1.0f));
		TickBrowse();
		api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, &count); // renews the lease if it had lapsed
		TickBrowse();
		CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 5);

		TEST_BEGIN("searchrows_element_size_below_312_is_bad_argument")
		{
			std::vector<unsigned char> buffer(4 * rowSize, 0xCD);
			GoToSearchRow*             out = reinterpret_cast<GoToSearchRow*>(buffer.data());
			for (uint32_t size : { 0u, 4u, 100u, static_cast<uint32_t>(rowSize) - 4, static_cast<uint32_t>(rowSize) - 1 })
			{
				count = 99;
				CHECK(api->SearchRows(nullptr, kAllKinds, out, size, 4, &count) == GOTO_BAD_ARGUMENT && count == 0);
			}
			CHECK(std::all_of(buffer.begin(), buffer.end(), [](unsigned char c) { return c == 0xCD; }));
			// counting only (no buffer, or no capacity) takes any elementSize
			CHECK(api->SearchRows(nullptr, kAllKinds, nullptr, 0, 4, &count) == GOTO_OK && count == 5);
			CHECK(api->SearchRows(nullptr, kAllKinds, out, 0, 0, &count) == GOTO_OK && count == 5);
			// the smallest size that is taken: 312
			CHECK(api->SearchRows(nullptr, kAllKinds, out, static_cast<uint32_t>(rowSize), 4, &count) == GOTO_OK && count == 5);
		}
		TEST_END

		TEST_BEGIN("searchrows_size_set_and_slot_tail_zeroed")
		{
			for (size_t stride : { rowSize, rowSize + 4, rowSize + 88, rowSize + 3 })
			{
				std::vector<unsigned char> buffer(4 * stride, 0xCD);
				CHECK(api->SearchRows(nullptr, kAllKinds, reinterpret_cast<GoToSearchRow*>(buffer.data()), static_cast<uint32_t>(stride), 3,
				                      &count) == GOTO_OK &&
				      count == 5);
				for (size_t i = 0; i < 3; ++i)
				{
					uint32_t size = 0;
					std::memcpy(&size, buffer.data() + i * stride, sizeof(size)); // not aligned when the stride is not a multiple of 4
					CHECK(size == rowSize);                                       // set on every row written
					for (size_t b = rowSize; b < stride; ++b)
						CHECK(buffer[i * stride + b] == 0); // the tail is zero
				}
				CHECK(buffer[3 * stride] == 0xCD && buffer[4 * stride - 1] == 0xCD); // the fourth slot is untouched
			}
		}
		TEST_END

		TEST_BEGIN("searchrows_unaligned_stride_reads_back")
		{
			// elementSize 315 is not a multiple of 4: slots start at any byte; the rows are written
			// with copies, so nothing is written through a misaligned pointer. Same bytes as the
			// aligned call, plus three zero bytes after each row.
			const size_t               stride = rowSize + 3;
			std::vector<GoToSearchRow> ref(5);
			CHECK(api->SearchRows(nullptr, kAllKinds, ref.data(), static_cast<uint32_t>(rowSize), 5, &count) == GOTO_OK && count == 5);
			std::vector<unsigned char> buffer(6 * stride, 0xCD);
			CHECK(api->SearchRows(nullptr, kAllKinds, reinterpret_cast<GoToSearchRow*>(buffer.data()), static_cast<uint32_t>(stride), 5,
			                      &count) == GOTO_OK &&
			      count == 5);
			for (size_t i = 0; i < 5; ++i)
			{
				CHECK(std::memcmp(buffer.data() + i * stride, &ref[i], rowSize) == 0);
				CHECK(buffer[i * stride + rowSize] == 0 && buffer[i * stride + rowSize + 2] == 0);
			}
			CHECK(buffer[5 * stride] == 0xCD);
		}
		TEST_END

		TEST_BEGIN("searchrows_capacity_never_multiplied")
		{
			// capacity * elementSize is never formed: only min(total, capacity) slots are written, and a
			// slot's offset is computed in 64 bits, so a capacity of 2^32 - 1 cannot wrap.
			std::vector<unsigned char> buffer(6 * rowSize, 0xCD);
			CHECK(api->SearchRows(nullptr, kAllKinds, reinterpret_cast<GoToSearchRow*>(buffer.data()), static_cast<uint32_t>(rowSize),
			                      0xFFFFFFFFu, &count) == GOTO_OK &&
			      count == 5);
			CHECK(reinterpret_cast<GoToSearchRow*>(buffer.data())[4].size == rowSize);
			CHECK(buffer[5 * rowSize] == 0xCD && buffer[6 * rowSize - 1] == 0xCD); // the sixth slot is untouched
			static_assert(sizeof(size_t) == 8, "slot offsets are 64-bit");
		}
		TEST_END

		TEST_BEGIN("searchrows_any_case_is_ascii_only")
		{
			CHECK(api->SearchRows("IRON ore", kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 1);
			// ASCII letters fold, on both sides of the text
			CHECK(api->SearchRows("\xC3\x89"
			                      "CLAIR",
			                      kAllKinds, nullptr, 0, 0, &count) == GOTO_OK &&
			      count == 1);
			CHECK(api->SearchRows("\xC3\x89"
			                      "clair",
			                      kAllKinds, nullptr, 0, 0, &count) == GOTO_OK &&
			      count == 1);
			// a letter outside ASCII does not: lower-case "e acute" (C3 A9) is not "E acute" (C3 89)
			CHECK(api->SearchRows("\xC3\xA9"
			                      "clair",
			                      kAllKinds, nullptr, 0, 0, &count) == GOTO_OK &&
			      count == 0);
			// a Latin-1 byte (C9 vs E9) neither
			CHECK(api->SearchRows("\xC9"
			                      "X",
			                      kAllKinds, nullptr, 0, 0, &count) == GOTO_OK &&
			      count == 1);
			CHECK(api->SearchRows("\xE9"
			                      "x",
			                      kAllKinds, nullptr, 0, 0, &count) == GOTO_OK &&
			      count == 0);
		}
		TEST_END

		TEST_BEGIN("searchrows_query_has_no_length_limit")
		{
			// the whole name is searched, not the 127 characters a row can hold
			CHECK(api->SearchRows(std::string(150, 'n').c_str(), kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 1);
			CHECK(api->SearchRows(std::string(200, 'N').c_str(), kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 1);
			// longer than any name: no match, no error
			CHECK(api->SearchRows(std::string(201, 'n').c_str(), kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 0);
			CHECK(api->SearchRows(std::string(100000, 'x').c_str(), kAllKinds, nullptr, 0, 0, &count) == GOTO_OK && count == 0);
		}
		TEST_END

		TEST_BEGIN("searchrows_no_rows_when_not_ready_off_or_feature_off")
		{
			std::vector<unsigned char> buffer(2 * rowSize, 0xCD);
			GoToSearchRow*             out = reinterpret_cast<GoToSearchRow*>(buffer.data());
			const auto untouched = [&] { return std::all_of(buffer.begin(), buffer.end(), [](unsigned char c) { return c == 0xCD; }); };
			// GOTO_NOT_READY: the first call after a pause
			Instance().Reset();
			count = 99;
			CHECK(api->SearchRows(nullptr, kAllKinds, out, static_cast<uint32_t>(rowSize), 2, &count) == GOTO_NOT_READY && count == 0);
			CHECK(untouched());
			TickBrowse();
			// GOTO_OFF: the feature is switched off
			GoToItemApiImpl::SetFeatureProbe(&Probe);
			g_probeOn = false;
			count     = 99;
			CHECK(api->SearchRows(nullptr, kAllKinds, out, static_cast<uint32_t>(rowSize), 2, &count) == GOTO_OFF && count == 0);
			CHECK(untouched());
			g_probeOn = true;
			GoToItemApiImpl::SetFeatureProbe(nullptr);
			// GOTO_FEATURE_OFF: no catalog on this game build and no rows
			const std::vector<BrowseRow> savedRows = g_browseRows;
			g_browseRows.clear();
			TickBrowse();
			g_catalogState = GoToItemCatalog::State::Unavailable;
			count          = 99;
			CHECK(api->SearchRows(nullptr, kAllKinds, out, static_cast<uint32_t>(rowSize), 2, &count) == GOTO_FEATURE_OFF && count == 0);
			CHECK(untouched());
			g_catalogState = GoToItemCatalog::State::Ready;
			g_browseRows   = savedRows;
			TickBrowse();
			CHECK(api->SearchRows(nullptr, kAllKinds, out, static_cast<uint32_t>(rowSize), 2, &count) == GOTO_OK && count == 5);
			CHECK(!untouched());
		}
		TEST_END

		// The same rows and the same answers are in window_view_test (the window's list), so
		// the two orders are pinned to one result.
		TEST_BEGIN("searchrows_ranks_by_name_fit")
		{
			g_browseRows.clear();
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Battery", "Battery", "Mega Press", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Blueprint", "Blueprint - Pressure Power Generator", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Pressure", "Pressure Tank", "Fabricator", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Titanium", "Titanium Bar", "Smelter", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Standard", "Standard Ammo", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Heat", "Heat Resistant Sheet", "Mega Press", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Anti", "Anti-Radiation Covers", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Antidote", "Antidote Fluid", "Food Station", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Ion", "Ion Stabilizer", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "Ion2", "Ion", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ITEM, "ZincPlate", "Zinc Plate", "", 0, -1.0f));
			g_browseRows.push_back(BRow(GOTO_KIND_ORE, "ZincOre", "Zinc Ore", "", 0, -1.0f));
			TickBrowse();
			api->SearchRows(nullptr, kAllKinds, nullptr, 0, 0, &count); // renews the lease if it had lapsed
			TickBrowse();
			const auto keys = [&](const char* query, uint32_t mask = 0xFFFFFFFFu)
			{
				GoToSearchRow rows[16];
				uint32_t      total = 99;
				std::string   out;
				if (api->SearchRows(query, mask, rows, sizeof(GoToSearchRow), 16, &total) != GOTO_OK) return std::string("error");
				for (uint32_t i = 0; i < total && i < 16; ++i)
				{
					out += rows[i].key;
					out += ' ';
				}
				return out;
			};
			CHECK(keys("pre") == "Pressure Blueprint Battery Heat ");
			CHECK(keys("ion") == "Ion2 Ion Anti Antidote ");
			CHECK(keys("tan") == "Pressure Heat Standard Titanium ");
			CHECK(keys("ti bar") == "Titanium ");
			CHECK(keys("TITANIUM BAR") == "Titanium ");
			CHECK(keys("mega press") == "Battery Heat ");
			CHECK(keys("zzz").empty());
			CHECK(keys("zinc") == "ZincOre ZincPlate ");                        // equal tier: the list's kind order
			CHECK(keys("zinc", GOTO_KIND_BIT(GOTO_KIND_ITEM)) == "ZincPlate "); // a kind left out of the mask is dropped
			CHECK(keys("zinc", GOTO_KIND_BIT(GOTO_KIND_ORE)) == "ZincOre ");
			CHECK(keys("ion", GOTO_KIND_BIT(GOTO_KIND_ORE)).empty());
		}
		TEST_END

		g_sources    = savedSources;
		g_mapSources = savedMapSources;
	}

	// ---- the closing flag ----
	CHECK(api->CanTrack("Iron") == GOTO_OK);
	CHECK(GoToItemApiImpl::Close(200));
	CHECK(GoToItem_GetApi(GOTOITEM_API_VERSION) == nullptr);
	CHECK(api->CanTrack("Iron") == GOTO_NOT_READY);
	CHECK(api->TrackItem("Iron") == GOTO_NOT_READY);
	CHECK(api->SelectSource("Iron", 1) == GOTO_NOT_READY);
	CHECK(api->ListTracked(nullptr, 0, 0) == 0);
	CHECK(api->ListSources("Iron", nullptr, 0, 0) == 0);
	CHECK(api->IsTracked("Iron") == 0);
	CHECK(api->TrackTarget(GOTO_KIND_ITEM, "Iron") == GOTO_NOT_READY);
	CHECK(api->ListTargets(nullptr, 0, 0, nullptr) == GOTO_NOT_READY);

	// Close waits for a call that is inside, up to the bound, and says so when it gave up.
	GoToItemApiImpl::SetActive(true);
	g_blockCopy = true;
	std::thread caller([&] { CHECK(api->CanTrack("Iron") == GOTO_OK); });
	while (g_insideCopy.load() == 0)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	const auto start = std::chrono::steady_clock::now();
	CHECK(!GoToItemApiImpl::Close(60));
	const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	CHECK(waited >= 50 && waited < 1000);
	// A new call while it is closing returns at once.
	CHECK(api->CanTrack("Iron") == GOTO_NOT_READY);
	std::thread release(
		[&]
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(30));
			g_blockCopy = false;
		});
	CHECK(GoToItemApiImpl::Close(1000)); // returns as soon as the caller is out
	release.join();
	caller.join();

	std::printf(g_fail ? "FAILED: %d check(s)\n" : "api_test: all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
