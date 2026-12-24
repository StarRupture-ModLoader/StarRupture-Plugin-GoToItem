#pragma once

// What the game map shows, as targets: the map menu lists (buildings, foundables,
// players), personal pins, points of interest and ore nodes, scanned on the game
// thread and copied to plain data. Client build only; the server build compiles
// the same empty calls. Game thread: Init, Shutdown, OnSessionLoaded, Tick. Any
// thread: the queries below, which read the cache Tick keeps.

#include "gotoitem_names.h"
#include "gotoitem_state.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct IPluginSelf;
namespace SDK
{
	class UWorld;
}

namespace GoToItemMapScan
{
	// One category the map has entries for, e.g. "poi.Cave" or "ore.Iron".
	struct Category
	{
		std::string key;
		uint32_t    kind = 0; // GOTO_KIND_MAP or GOTO_KIND_ORE
		std::string name;
		uint32_t    iconId = 0; // PluginImageId value, 0 = none
		uint32_t    count  = 0; // entries found now
	};

	void Init(IPluginSelf* self);
	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(IPluginSelf* self, bool onGameThread);

	// A save finished loading: drop every cached entry.
	void OnSessionLoaded();

	void Tick(SDK::UWorld* world, float deltaSeconds);

	// The map scan is going off (the plugin is off, or unloading): puts back what it
	// changed in the game (bMapMenuOpen) when it is safe to. Game thread.
	void Release(SDK::UWorld* world);

	// True once a scan has finished since the session loaded.
	bool HasScanned();

	// Every category found by the last scan. Empty before the first scan.
	void CopyCategories(std::vector<Category>& out);

	// The nearest entries of one target (at most kMaxSources), nearest first as of the
	// last scan. Empty when none.
	void CopySources(uint32_t kind, const std::string& key, std::vector<GoToItemState::SourceData>& out);

	// Display name and icon of one target; "" and 0 when unknown.
	std::string DisplayName(uint32_t kind, const std::string& key);
	uint32_t    IconId(uint32_t kind, const std::string& key);

	// True when the key has the shape the scan makes (pin, player, foundable.DeadBody or
	// .Drone, poi.<type>, building.<name>, ore.<name>) and its group is on; false on the
	// server build. No cache lookup, so a target not on the map yet is still trackable.
	// A true answer marks the key's family as needed. Any thread.
	bool Known(uint32_t kind, const std::string& key);

	// Whether the browse list needs the categories; set by the state while the
	// window is open. Any thread. A tracked MAP or ORE target needs the scan too.
	void SetWanted(bool wanted);
}

// Plain logic with no game types, so tests\mapscan_test.cpp can run it.
namespace GoToItemMapScanLogic
{
	constexpr double kScanSeconds        = 1.5; // between scans while needed
	constexpr double kNeedSeconds        = 3.0; // a CopySources call keeps its family scanned this long
	constexpr double kTrackedScanSeconds = 5.0; // between scans while only tracked targets need a family
	constexpr double kOreScanSeconds     = 5.0; // between ore scans: a walk of every ore entity, and the deposits do not move

	// FNV-1a, 64 bit.
	inline uint64_t Fnv1a(const void* data, size_t size, uint64_t hash = 14695981039346656037ull)
	{
		const unsigned char* bytes = static_cast<const unsigned char*>(data);
		for (size_t i = 0; i < size; ++i)
		{
			hash ^= bytes[i];
			hash *= 1099511628211ull;
		}
		return hash;
	}

	inline uint64_t Fnv1a(const std::string& text)
	{
		return Fnv1a(text.data(), text.size());
	}

	// World centimetres to whole metres, rounded to nearest.
	inline int64_t RoundMeters(double centimeters)
	{
		return static_cast<int64_t>(centimeters >= 0.0 ? (centimeters / 100.0 + 0.5) : (centimeters / 100.0 - 0.5));
	}

	// Location key of a list entry: the target key and its X,Y at 1 m.
	inline uint64_t PositionKey(const std::string& targetKey, double x, double y)
	{
		const int64_t mx = RoundMeters(x), my = RoundMeters(y);
		uint64_t      hash = Fnv1a(targetKey);
		hash               = Fnv1a(&mx, sizeof(mx), hash);
		return Fnv1a(&my, sizeof(my), hash);
	}

	// ECrPointOfInterestType value (1..7) to the key part, null when unknown.
	inline const char* PoiTypeName(int type)
	{
		static const char* const kNames[] = { nullptr,   "Antenna",       "AbandonedBase",   "Cave",
		                                      "Obelisk", "OrbitalLander", "ForgottenEngine", "EncounterExtraction" };
		return (type >= 1 && type <= 7) ? kNames[type] : nullptr;
	}

	// Only what the game map shows: VisibleUnknown (1) and VisibleDiscovered (2).
	inline bool PoiStateCounts(int state)
	{
		return state == 1 || state == 2;
	}

	inline bool StartsWith(const std::string& text, const char* prefix)
	{
		return text.rfind(prefix, 0) == 0;
	}

	// What a scan can be asked for. Each family is scanned only while something needs it.
	enum Family : int
	{
		kLists = 0,
		kPois  = 1,
		kOre   = 2
	};
	constexpr int kFamilyCount = 3;

	inline unsigned FamilyBit(int family)
	{
		return 1u << family;
	}

	// The family a MAP (kind 1) or ORE (kind 2) key is read from, -1 when it is none.
	// The lists family is the map menu's helper: buildings, foundables, pins, players.
	inline int FamilyOf(uint32_t kind, const std::string& key)
	{
		if (kind == 2) return StartsWith(key, "ore.") ? kOre : -1;
		if (kind != 1) return -1;
		if (StartsWith(key, "poi.")) return kPois;
		if (StartsWith(key, "building.") || StartsWith(key, "foundable.") || key == "pin" || key == "player") return kLists;
		return -1;
	}

	// Keys that need the building, foundable or pin lists (and so bMapMenuOpen).
	inline bool NeedsLists(const std::string& key)
	{
		return StartsWith(key, "building.") || StartsWith(key, "foundable.") || key == "pin";
	}

	// The map the game is played in. Every other world (the main menu's Map_MainMenu, the
	// empty name while loading) has a different player controller and game state, so the
	// scan leaves its objects alone.
	constexpr const char* kGameWorldName = "ChimeraMain";
	inline bool           IsGameWorldName(const std::string& name)
	{
		return GoToItem::SameName(name, kGameWorldName);
	}

	// What to do with bMapMenuOpen this tick. hasFlag is true only for the local player's
	// ACrPlayerControllerBase with the flag's row; any other controller (the main menu's is
	// a smaller class, and +0xF68 on it is not the flag) never has one and always gives None.
	// Raise: needed, allowed to write, a scan is due and the flag is clear. Lower: the need
	// ended, GoToItem is sure the map is closed and the flag is still set.
	enum class MapFlagAction
	{
		None,
		Raise,
		Lower
	};
	inline MapFlagAction MapFlagStep(bool hasFlag, bool needed, bool raised, bool mayWrite, bool scanDue, uint8_t flag, bool mapClosedKnown)
	{
		if (!hasFlag || (!needed && !raised)) return MapFlagAction::None;
		if (needed) return mayWrite && scanDue && flag == 0 ? MapFlagAction::Raise : MapFlagAction::None;
		return mapClosedKnown && flag != 0 ? MapFlagAction::Lower : MapFlagAction::None;
	}

	inline bool IsPoiTypeName(const std::string& name)
	{
		for (int type = 1; type <= 7; ++type)
			if (name == PoiTypeName(type)) return true;
		return false;
	}

	// A MAP key (kind 1) or ORE key (kind 2) of the shape the scan makes: pin, player,
	// foundable.DeadBody or .Drone, poi.<a type name>, building.<name>, ore.<name>.
	inline bool WellFormed(uint32_t kind, const std::string& key)
	{
		if (kind == 1)
			return key == "pin" || key == "player" || key == "foundable.DeadBody" || key == "foundable.Drone" ||
			       (StartsWith(key, "building.") && key.size() > 9) || (StartsWith(key, "poi.") && IsPoiTypeName(key.substr(4)));
		if (kind == 2) return StartsWith(key, "ore.") && key.size() > 4;
		return false;
	}

	// "poi.Cave" -> "Cave", "building.BaseCore" -> "Base Core", "pin" -> "Pin".
	inline std::string ReadableName(const std::string& key)
	{
		const size_t      dot  = key.find('.');
		const std::string part = dot == std::string::npos ? key : key.substr(dot + 1);
		std::string       out;
		for (size_t i = 0; i < part.size(); ++i)
		{
			const char c = part[i];
			if (c == '_')
			{
				out += ' ';
				continue;
			}
			const bool upper     = c >= 'A' && c <= 'Z';
			const bool prevLower = i > 0 && part[i - 1] >= 'a' && part[i - 1] <= 'z';
			if (upper && prevLower) out += ' ';
			out += (i == 0 && c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
		}
		return out;
	}

	// The nearest entries of a category the store keeps and a query copies out
	// (CopySources), and the number of tries a failed icon gets. The API shows fewer
	// per item; the map marks draw all of them.
	constexpr size_t kMaxSources   = 256;
	constexpr int    kIconAttempts = 3;

	inline bool ShouldRetryIcon(uint32_t icon, int attempts)
	{
		return icon == 0 && attempts < kIconAttempts;
	}

	// Sorts a category's entries nearest first by the distance on the ground plane to
	// (x, y), the pawn as of the scan, so the first kMaxSources are the nearest.
	inline void SortNearest(std::vector<GoToItemState::SourceData>& entries, double x, double y)
	{
		auto dist = [&](const GoToItemState::SourceData& s) { return (s.x - x) * (s.x - x) + (s.y - y) * (s.y - y); };
		std::stable_sort(entries.begin(), entries.end(),
		                 [&](const GoToItemState::SourceData& a, const GoToItemState::SourceData& b) { return dist(a) < dist(b); });
	}

	// The ore actors and the ore Mass entities see the same deposit, but not always at
	// the same centimetre: two entries of one category closer than this are one deposit.
	inline constexpr double kSameSpotCm = 150.0;

	// Drops the entries that lie within kSameSpotCm (x and y) of an earlier kept entry,
	// keeping the order (so a chain of close entries keeps its first and the ones beyond). A grid of kSameSpotCm cells keeps it linear in the entries.
	inline void DedupeNear(std::vector<GoToItemState::SourceData>& entries)
	{
		auto cellOf  = [](double v) { return static_cast<int64_t>(std::floor(v / kSameSpotCm)); };
		auto cellKey = [](int64_t cx, int64_t cy) { return static_cast<uint64_t>(cx) * 0x9E3779B97F4A7C15ull ^ static_cast<uint64_t>(cy); };
		std::unordered_map<uint64_t, std::vector<size_t>> cells;
		std::vector<GoToItemState::SourceData>            kept;
		kept.reserve(entries.size());
		for (auto& entry : entries)
		{
			const int64_t cx = cellOf(entry.x), cy = cellOf(entry.y);
			bool          sameSpot = false;
			for (int64_t dx = -1; dx <= 1 && !sameSpot; ++dx)
				for (int64_t dy = -1; dy <= 1 && !sameSpot; ++dy)
				{
					auto cell = cells.find(cellKey(cx + dx, cy + dy));
					if (cell == cells.end()) continue;
					for (size_t index : cell->second)
					{
						const double ox = kept[index].x - entry.x, oy = kept[index].y - entry.y;
						if (ox * ox + oy * oy <= kSameSpotCm * kSameSpotCm)
						{
							sameSpot = true;
							break;
						}
					}
				}
			if (sameSpot) continue;
			cells[cellKey(cx, cy)].push_back(kept.size());
			kept.push_back(std::move(entry));
		}
		entries.swap(kept);
	}

	// When to scan, per family. The clock is the sum of the tick deltas. Wanted is set
	// by the window (every family, kScanSeconds); a call that needs a target
	// (CopySources) keeps that target's family going for kNeedSeconds, scanned every
	// kTrackedScanSeconds when only tracked targets need it. The ore is the exception: it
	// is scanned every kOreScanSeconds either way. The map being open (a click
	// on it may track a game icon) needs the lists and the POIs, every kScanSeconds, but not
	// the ore. The first need scans at once. Any thread.
	class NeedTimer
	{
	public:
		void SetWanted(bool wanted) { m_wanted.store(wanted); }
		void SetMapOpen(bool open) { m_mapOpen.store(open); }
		void Touch(int family)
		{
			if (family >= 0 && family < kFamilyCount) m_touched[family].store(m_now.load());
		}
		bool Needed(int family) const { return Wanted(family) || m_now.load() - m_touched[family].load() <= kNeedSeconds; }
		bool Active() const
		{
			for (int f = 0; f < kFamilyCount; ++f)
				if (Needed(f)) return true;
			return false;
		}

		// Once per tick: the bits (FamilyBit) of the families due for a scan now.
		unsigned Advance(double deltaSeconds)
		{
			m_now.store(m_now.load() + deltaSeconds);
			unsigned due = 0;
			for (int f = 0; f < kFamilyCount; ++f)
			{
				if (!Needed(f))
				{
					m_sinceScan[f] = kTrackedScanSeconds;
					continue;
				}
				m_sinceScan[f] += deltaSeconds;
				if (m_sinceScan[f] < (f == kOre ? kOreScanSeconds : Wanted(f) ? kScanSeconds : kTrackedScanSeconds)) continue;
				m_sinceScan[f] = 0.0;
				due |= FamilyBit(f);
			}
			return due;
		}

		// Make the next Advance scan, e.g. after the cache was dropped.
		void ScanSoon()
		{
			for (double& since : m_sinceScan)
				since = kTrackedScanSeconds;
		}

	private:
		// The window wants every family; an open map wants all but the ore.
		bool Wanted(int family) const { return m_wanted.load() || (m_mapOpen.load() && family != kOre); }

		std::atomic<bool>   m_wanted{ false };
		std::atomic<bool>   m_mapOpen{ false };
		std::atomic<double> m_now{ 0.0 };
		std::atomic<double> m_touched[kFamilyCount]   = { -1.0e9, -1.0e9, -1.0e9 };
		double              m_sinceScan[kFamilyCount] = { kTrackedScanSeconds, kTrackedScanSeconds, kTrackedScanSeconds };
	};
}
