#pragma once

/// @file
/// What the game map shows, as targets: the map menu lists (buildings, foundables, players), personal pins, points of
/// interest and ore nodes, scanned on the game thread and copied to plain data. Client build only; the server build
/// compiles the same calls doing nothing.
///
/// Init, Shutdown, OnSessionLoaded and Tick are for the game thread. The queries can be called from any thread and read the
/// cache Tick keeps.

#include "gotoitem_modules_pure.h"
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
	/// One category the map has entries for, e.g. "poi.Cave" or "ore.Iron".
	struct Category
	{
		std::string key;        ///< Target key.
		uint32_t    kind = 0;   ///< GOTO_KIND_MAP or GOTO_KIND_ORE.
		std::string name;       ///< Display name.
		uint32_t    iconId = 0; ///< PluginImageId value, 0 = none.
		uint32_t    count  = 0; ///< Entries found by the last scan of its family.
	};

	/// Starts watching whether the game map is open. Without that watch the scan never sets bMapMenuOpen.
	/// @param self The plugin; kept until Shutdown.
	/// @note Game thread only.
	void Init(IPluginSelf* self);
	/// Stops watching the map and, on the game thread with the map closed, puts back bMapMenuOpen if the scan set it.
	/// With the map open the flag stays set.
	/// @param onGameThread False at process exit or an off-thread unload: then no UObject is touched.
	void Shutdown(IPluginSelf* self, bool onGameThread);

	/// A save finished loading: drops every cached entry and scans again as soon as one is needed. Icons and names already
	/// looked up are kept.
	/// @note Game thread only.
	void OnSessionLoaded();

	/// Scans the families that are due and replaces their cached entries, sorted nearest to the local pawn first. Call only
	/// while the plugin is on and in the game's own world. Also sets and clears bMapMenuOpen as the lists are needed.
	/// @param world This tick's world; null does nothing. Not kept.
	/// @param deltaSeconds Time since the last tick, in seconds.
	/// @note Game thread only.
	void Tick(SDK::UWorld* world, float deltaSeconds);

	/// The map scan is going off (the plugin is off, or leaving the game world): puts back bMapMenuOpen when it is safe to.
	/// @param world This tick's world; may be null.
	/// @note Game thread only.
	void Release(SDK::UWorld* world);

	/// True once a scan has finished since the session loaded.
	/// @note Any thread.
	bool HasScanned();

	/// Copies every category the scan has found, empty ones excluded, and so are those whose module is switched off.
	/// @param out Replaced; empty before the first scan.
	/// @note Any thread.
	void CopyCategories(std::vector<Category>& out);

	/// Copies the entries of one target, at most GoToItemMapScanLogic::kMaxSources, nearest first as of the last scan. The
	/// call keeps that target's family scanned for a few seconds.
	/// @param kind GOTO_KIND_MAP or GOTO_KIND_ORE; any other gives nothing.
	/// @param out Replaced; empty when there are none or the kind's module is switched off.
	/// @note Any thread.
	void CopySources(uint32_t kind, const std::string& key, std::vector<GoToItemState::SourceData>& out);

	/// The display name of one target: the cached one, else one made from the key.
	/// @return "" when the key is not cached and not well formed.
	/// @note Any thread.
	std::string DisplayName(uint32_t kind, const std::string& key);
	/// The icon of one target.
	/// @return A PluginImageId value, 0 when unknown.
	/// @note Any thread.
	uint32_t IconId(uint32_t kind, const std::string& key);

	/// Whether the key has the shape the scan makes (pin, player, foundable.DeadBody or .Drone, poi.<type>,
	/// building.<name>, ore.<name>) and its feature group is on. No cache lookup, so a target not on the map yet can still
	/// be tracked. A true answer marks the key's family as needed.
	/// @return False on the server build.
	/// @note Any thread.
	bool Known(uint32_t kind, const std::string& key);

	/// Says whether the browse list needs the categories, which scans every family. The state sets it while the window is
	/// open. A tracked MAP or ORE target keeps its own family scanned without it.
	/// @note Any thread.
	void SetWanted(bool wanted);
}

/// Plain logic with no game types, so tests\mapscan_test.cpp can run it.
namespace GoToItemMapScanLogic
{
	constexpr double kScanSeconds        = 1.5; ///< Seconds between scans while the window or map is open.
	constexpr double kNeedSeconds        = 3.0; ///< Seconds a CopySources call keeps its family scanned.
	constexpr double kTrackedScanSeconds = 5.0; ///< Seconds between scans for tracked targets only.
	constexpr double kOreScanSeconds     = 5.0; ///< Seconds between ore scans: they walk every ore entity, and deposits do not move.

	/// FNV-1a, 64 bit.
	/// @param hash The value to continue from, to hash several pieces as one.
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

	/// FNV-1a of the text's bytes, without a terminator.
	inline uint64_t Fnv1a(const std::string& text)
	{
		return Fnv1a(text.data(), text.size());
	}

	/// World centimetres to whole metres, rounded to nearest.
	inline int64_t RoundMeters(double centimeters)
	{
		return static_cast<int64_t>(centimeters >= 0.0 ? (centimeters / 100.0 + 0.5) : (centimeters / 100.0 - 0.5));
	}

	/// The source key of a map entry that has no identity of its own: the target key hashed with its X and Y at 1 m, so it
	/// stays the same between scans.
	/// @param x World position, cm.
	/// @param y World position, cm.
	inline uint64_t PositionKey(const std::string& targetKey, double x, double y)
	{
		const int64_t mx = RoundMeters(x), my = RoundMeters(y);
		uint64_t      hash = Fnv1a(targetKey);
		hash               = Fnv1a(&mx, sizeof(mx), hash);
		return Fnv1a(&my, sizeof(my), hash);
	}

	/// The key part for an ECrPointOfInterestType value (1..7).
	/// @return Null when unknown.
	inline const char* PoiTypeName(int type)
	{
		static const char* const kNames[] = { nullptr,   "Antenna",       "AbandonedBase",   "Cave",
		                                      "Obelisk", "OrbitalLander", "ForgottenEngine", "EncounterExtraction" };
		return (type >= 1 && type <= 7) ? kNames[type] : nullptr;
	}

	/// Only what the game map shows: VisibleUnknown (1) and VisibleDiscovered (2).
	inline bool PoiStateCounts(int state)
	{
		return state == 1 || state == 2;
	}

	/// True when text begins with prefix; case matters.
	inline bool StartsWith(const std::string& text, const char* prefix)
	{
		return text.rfind(prefix, 0) == 0;
	}

	/// What a scan can be asked for. Each family is scanned only while something needs it.
	enum Family : int
	{
		kLists = 0, ///< The map menu lists: buildings, foundables, pins and players.
		kPois  = 1, ///< Points of interest.
		kOre   = 2  ///< Ore deposits.
	};
	constexpr int kFamilyCount = 3; ///< Number of families.

	/// The family's bit in the mask NeedTimer::Advance returns.
	inline unsigned FamilyBit(int family)
	{
		return 1u << family;
	}

	/// The family a MAP (kind 1) or ORE (kind 2) key is read from.
	/// @return A Family value, or -1 when the key belongs to none.
	inline int FamilyOf(uint32_t kind, const std::string& key)
	{
		if (kind == 2) return StartsWith(key, "ore.") ? kOre : -1;
		if (kind != 1) return -1;
		if (StartsWith(key, "poi.")) return kPois;
		if (StartsWith(key, "building.") || StartsWith(key, "foundable.") || key == "pin" || key == "player") return kLists;
		return -1;
	}

	/// Tells whether the player's switches let the cached entries of a kind be shown. The cache is kept while a
	/// switch is off, so it is filtered when read.
	/// @param kind GOTO_KIND_MAP (1) or GOTO_KIND_ORE (2).
	/// @note Any thread.
	inline bool KindSwitchedOn(uint32_t kind)
	{
		return GoToItemModules::On(kind == 2 ? GoToItemModules::Id::OreDeposits : GoToItemModules::Id::MapEntries);
	}

	/// True for keys that need the building, foundable or pin lists, and so bMapMenuOpen.
	inline bool NeedsLists(const std::string& key)
	{
		return StartsWith(key, "building.") || StartsWith(key, "foundable.") || key == "pin";
	}

	/// The map the game is played in. Every other world (the main menu's Map_MainMenu, the empty name while loading) has a
	/// different player controller and game state, so the scan leaves its objects alone.
	constexpr const char* kGameWorldName = "ChimeraMain";
	/// True when the world name is the game's own map; case is ignored.
	inline bool IsGameWorldName(const std::string& name)
	{
		return GoToItem::SameName(name, kGameWorldName);
	}

	/// What to do with bMapMenuOpen this tick.
	enum class MapFlagAction
	{
		None,  ///< Leave it.
		Raise, ///< Set it, so the game keeps the lists up to date.
		Lower  ///< Clear it again.
	};
	/// Decides the next change to bMapMenuOpen. Raise: needed, allowed to write, a scan is due and the flag is clear.
	/// Lower: the need ended, the map is surely closed and the flag is still set.
	/// @param hasFlag True only for the local player's ACrPlayerControllerBase with the flag's row. Any other controller
	///   (the main menu's is a smaller class) never has one and always gives None.
	/// @param raised The scan set the flag and has not put it back.
	inline MapFlagAction MapFlagStep(bool hasFlag, bool needed, bool raised, bool mayWrite, bool scanDue, uint8_t flag, bool mapClosedKnown)
	{
		if (!hasFlag || (!needed && !raised)) return MapFlagAction::None;
		if (needed) return mayWrite && scanDue && flag == 0 ? MapFlagAction::Raise : MapFlagAction::None;
		return mapClosedKnown && flag != 0 ? MapFlagAction::Lower : MapFlagAction::None;
	}

	/// True when name is one that PoiTypeName returns.
	inline bool IsPoiTypeName(const std::string& name)
	{
		for (int type = 1; type <= 7; ++type)
			if (name == PoiTypeName(type)) return true;
		return false;
	}

	/// A MAP key (kind 1) or ORE key (kind 2) of the shape the scan makes: pin, player, foundable.DeadBody or .Drone,
	/// poi.<a type name>, building.<name>, ore.<name>.
	inline bool WellFormed(uint32_t kind, const std::string& key)
	{
		if (kind == 1)
			return key == "pin" || key == "player" || key == "foundable.DeadBody" || key == "foundable.Drone" ||
			       (StartsWith(key, "building.") && key.size() > 9) || (StartsWith(key, "poi.") && IsPoiTypeName(key.substr(4)));
		if (kind == 2) return StartsWith(key, "ore.") && key.size() > 4;
		return false;
	}

	/// A display name made from a key: "poi.Cave" -> "Cave", "building.BaseCore" -> "Base Core", "pin" -> "Pin".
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

	/// The nearest entries of a category that CopySources copies out. The API shows fewer per item; the map marks draw all
	/// of them.
	constexpr size_t kMaxSources   = 256;
	constexpr int    kIconAttempts = 3; ///< Tries a failed icon gets.

	/// True while an icon is still 0 and has tries left.
	inline bool ShouldRetryIcon(uint32_t icon, int attempts)
	{
		return icon == 0 && attempts < kIconAttempts;
	}

	/// Sorts a category's entries nearest first by ground-plane distance to (x, y), the pawn as of the scan, so the first
	/// kMaxSources are the nearest. Ties keep their order.
	inline void SortNearest(std::vector<GoToItemState::SourceData>& entries, double x, double y)
	{
		auto dist = [&](const GoToItemState::SourceData& s) { return (s.x - x) * (s.x - x) + (s.y - y) * (s.y - y); };
		std::stable_sort(entries.begin(), entries.end(),
		                 [&](const GoToItemState::SourceData& a, const GoToItemState::SourceData& b) { return dist(a) < dist(b); });
	}

	/// The ore actors and the ore Mass entities see the same deposit, but not always at the same centimetre: two entries of
	/// one category closer than this are one deposit.
	inline constexpr double kSameSpotCm = 150.0;

	/// Drops the entries within kSameSpotCm (x and y) of an earlier kept entry, keeping the order, so a chain of close
	/// entries keeps its first and the ones beyond its reach. A grid of kSameSpotCm cells keeps it linear in the number of
	/// entries.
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

	/// When to scan, per family. The clock is the sum of the tick deltas. The window wants every family, every
	/// kScanSeconds. A call that needs a target (CopySources) keeps that target's family going for kNeedSeconds, scanned
	/// every kTrackedScanSeconds when only tracked targets need it. The ore is the exception: it is scanned every
	/// kOreScanSeconds either way. An open map (a click on it may track a game icon) needs the lists and the POIs every
	/// kScanSeconds, but not the ore. The first need scans at once.
	///
	/// @note SetWanted, SetMapOpen, Touch, Needed and Active work from any thread. Advance and ScanSoon belong to the
	///   thread that ticks.
	class NeedTimer
	{
	public:
		/// Says whether the window wants every family.
		void SetWanted(bool wanted) { m_wanted.store(wanted); }
		/// Says whether the game map is open.
		void SetMapOpen(bool open) { m_mapOpen.store(open); }
		/// Marks a family as needed from now; a value that is no family is ignored.
		void Touch(int family)
		{
			if (family >= 0 && family < kFamilyCount) m_touched[family].store(m_now.load());
		}
		/// True while the family is wanted or was touched within kNeedSeconds.
		/// @param family A Family value, not -1.
		bool Needed(int family) const { return Wanted(family) || m_now.load() - m_touched[family].load() <= kNeedSeconds; }
		/// True when any family is needed.
		bool Active() const
		{
			for (int f = 0; f < kFamilyCount; ++f)
				if (Needed(f)) return true;
			return false;
		}

		/// Call once per tick: moves the clock on.
		/// @param deltaSeconds Seconds since the last call.
		/// @return The bits (FamilyBit) of the families due for a scan now.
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

		/// Makes the next Advance scan every needed family, e.g. after the cache was dropped.
		void ScanSoon()
		{
			for (double& since : m_sinceScan)
				since = kTrackedScanSeconds;
		}

	private:
		/// The window wants every family; an open map wants all but the ore.
		bool Wanted(int family) const { return m_wanted.load() || (m_mapOpen.load() && family != kOre); }

		std::atomic<bool>   m_wanted{ false };                                      ///< The window is open.
		std::atomic<bool>   m_mapOpen{ false };                                     ///< The game map is open.
		std::atomic<double> m_now{ 0.0 };                                           ///< Clock, seconds.
		std::atomic<double> m_touched[kFamilyCount]   = { -1.0e9, -1.0e9, -1.0e9 }; ///< Last Touch per family.
		double              m_sinceScan[kFamilyCount] = { kTrackedScanSeconds, kTrackedScanSeconds,
		                                                  kTrackedScanSeconds }; ///< Seconds since each family's last scan.
	};
}
