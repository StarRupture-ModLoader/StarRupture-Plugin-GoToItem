#pragma once

/// @file
/// The tracked set and everything derived from it: the commands that change it, the snapshot and browse list the UI and the API read, and
/// the value the config keeps. No SDK or UObject types in here, so the logic can be unit-tested outside the game.
///
/// Threads:
/// - Submit and the readers (ChangeCounter, GetSnapshot) are safe from any thread. A command is validated on the spot against the set as
///   it will be once the queue is applied, and applied for real by Tick on the game thread.
/// - Tick, ConsumePersist and Reset are game thread only.
/// - DropFogged is safe from any thread, but only filters on the thread that last ran Tick.
/// - Readers get one immutable snapshot per tick; it is replaced as a whole. The snapshot is published before the change counter moves,
///   and carries the counter it was published with: once the first tick has run, a reader that read counter N and then takes the snapshot
///   gets one with changeCounter >= N.

#include "plugin_go_to_item.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace GoToItemState
{
	constexpr int kPaletteSize = GOTOITEM_MAX_TRACKED_ITEMS;

	/// The live cap on trackers, reported through GoToItemApi::maxTrackedItems. A target
	/// with no picks counts as one, each pick counts as one, each place counts as one.
	/// The header's GOTOITEM_MAX_TRACKED_ITEMS stays 7: it is the palette size and the
	/// size of a v1 caller's buffer.
	constexpr int kMaxTrackers = 64;

	/// Okabe-Ito colour-blind safe palette (black left out), 0xAARRGGBB.
	uint32_t PaletteColor(int slot);

	/// FNV-1a of the key: the preferred palette slot is this mod kPaletteSize.
	uint32_t HashKey(const std::string& itemKey);

	/// One source of an item as the source tracker reports it.
	struct SourceData
	{
		uint64_t    key = 0;
		double      x = 0.0, y = 0.0, z = 0.0;
		std::string name;
		bool        remote          = false;
		float       outputPerMinute = -1.0f;
	};

	/// Where the player is looking from, sampled once per tick by the plugin.
	struct Camera
	{
		bool   valid = false;
		double x = 0.0, y = 0.0, z = 0.0; ///< view target (the pawn, or the drone), world units (cm)
		double camX = 0.0, camY = 0.0, camZ = 0.0;
		double pitchDeg = 0.0, yawDeg = 0.0, rollDeg = 0.0; ///< the camera's rotation
		double fovDeg = 0.0;                                ///< horizontal field of view; 0 = unknown
	};

	/// A source in a snapshot: distance filled in, flags set.
	struct SourceView
	{
		uint64_t    key   = 0;
		uint32_t    flags = 0; ///< GOTO_SOURCE_*
		double      x = 0.0, y = 0.0, z = 0.0;
		float       distanceMeters  = -1.0f;
		float       outputPerMinute = -1.0f;
		std::string name;
	};

	/// One picked location of a target. A pick whose key is in the current source list
	/// takes its position from there (`located`, `listed`); otherwise it keeps the last
	/// position it had until the player unticks it.
	struct PickView
	{
		uint64_t    key     = 0;
		bool        located = false; ///< x, y, z hold a position (a pick made by key alone has none yet)
		bool        listed  = false; ///< the key is in the source list right now
		double      x = 0.0, y = 0.0, z = 0.0;
		float       distanceMeters = -1.0f;
		std::string name;
	};

	/// One tracked target of any kind. `itemKey` holds the target key for every kind.
	/// Arrows: one per located pick, nearest first; with no located pick, one at the
	/// nearest source (sources[0]).
	struct ItemView
	{
		uint32_t              kind   = GOTO_KIND_ITEM; ///< GOTO_KIND_*
		uint32_t              iconId = 0;              ///< PluginImageId value, 0 = none
		std::string           itemKey;
		std::string           displayName;
		uint32_t              colorRgba         = 0;
		uint64_t              selectedSourceKey = 0; ///< the nearest pick that is in the source list; 0 with none
		std::vector<PickView> picks;                 ///< every pick: nearest first, those with no distance last
		float                 nearestMeters = -1.0f;
		bool                  fromClick     = false; ///< a click on a machine made the target, not the window
		/// Nearest first, at most GOTOITEM_MAX_SOURCES_PER_ITEM; every listed pick is in it (up to the cap), flagged
		/// GOTO_SOURCE_SELECTED.
		std::vector<SourceView> sources;
	};

	/// A tracked target of kind MAP or ORE as the config keeps it. Items and places are not stored this way. `world` is the tag of the
	/// world a MAP target was tracked in (see WorldTag); empty for a target saved before the tag existed, and for ORE, which is not tied to
	/// one.
	struct TargetRef
	{
		uint32_t    kind = GOTO_KIND_MAP;
		std::string key;
		std::string world;
	};

	/// The tag kept for a world: 16 hex digits of the FNV-1a 64 hash of the session name,
	/// so no name text reaches the config. Empty for an empty name (the world is not known).
	std::string WorldTag(const std::string& sessionName);

	/// What this process is in the world that just loaded. Unresolved: the net mode is
	/// not known yet (or not reported), so the world cannot be told yet.
	enum class WorldRole
	{
		Unresolved,
		Client,
		Host
	};

	/// The tag for the world that just loaded, or false while it cannot be told yet:
	/// the role is Unresolved, or a Host has no session name set yet. The caller waits
	/// and asks again. A client has no identity of its own for the server's world (the
	/// session name it reads is its own local value, not the server's), so a client
	/// gets the empty tag: not known. Standalone, listen server and dedicated server
	/// are Host and take the tag of the session name.
	bool LoadedWorldTag(WorldRole role, const std::string& sessionName, std::string& tag);

	/// Whether a key has the shape its kind uses, without asking anything about the
	/// game: MAP is "building.<name>", "poi.<Type>", "foundable.DeadBody",
	/// "foundable.Drone", "pin" or "player"; ORE is "ore.<resource>". No key may hold
	/// a control character or ';' (the config separator), or reach
	/// GOTOITEM_KEY_CHARS. ITEM and PLACE keys are not checked here (false).
	bool TargetKeyWellFormed(uint32_t kind, const std::string& key);

	/// The Tracked.Targets config value: "kind:key;kind:key", kind in decimal, MAP and
	/// ORE only. Format skips a target it cannot store. Parse skips every part that is
	/// bad (no ':', a kind that is not MAP or ORE, a key that is not well formed) and
	/// keeps the rest, in order. A part "W:<tag>" sets the world tag of the targets that
	/// follow it ("W:" clears it): Format writes one whenever the tag changes, and an
	/// older build skips it as a part it does not know.
	std::string FormatTargets(const std::vector<TargetRef>& targets);
	/// Reads a Tracked.Targets value back. See FormatTargets for the format.
	/// @param text  the config value; null gives an empty list.
	/// @param out   replaced with the targets that could be read.
	void ParseTargets(const char* text, std::vector<TargetRef>& out);

	/// A colour the user picked for an item. Kept per item key, whether or not the
	/// item is tracked; only SetColor with 0 removes it.
	struct ColorOverride
	{
		std::string itemKey;
		uint32_t    colorRgba = 0; ///< 0xAARRGGBB, opaque
	};

	/// What the game tick publishes for readers on any thread.
	struct Snapshot
	{
		uint32_t                   changeCounter = 0;
		Camera                     camera;
		std::vector<ItemView>      tracked;   ///< in the order they were tracked
		std::vector<ColorOverride> overrides; ///< every colour override, tracked item or not
	};

	/// One row of the browse list (the search window): a thing that can be tracked,
	/// tracked or not.
	struct BrowseRow
	{
		uint32_t    kind = GOTO_KIND_ITEM; ///< GOTO_KIND_*
		std::string key;
		std::string name;
		std::string hint;                  ///< dim text after the name (the stations that make an item); may be empty
		uint32_t    iconId        = 0;     ///< PluginImageId value, 0 = none
		float       nearestMeters = -1.0f; ///< < 0 = unknown
		bool        tracked       = false;
	};

	/// Built on the game tick, at most once a second, while the window is open or an API caller keeps asking (SetBrowseWanted,
	/// RenewBrowseLease).
	struct Browse
	{
		uint32_t               version = 0; ///< climbs by one each time changed rows are published
		std::vector<BrowseRow> rows;
	};

	/// What the tracker needs from the outside. All run on the game thread inside Tick.
	/// `kind` is GOTO_KIND_*; `key` is the target key of that kind.
	struct Provider
	{
		void (*GetSources)(uint32_t kind, const std::string& key, std::vector<SourceData>& out) = nullptr;
		/// The name to show for a target. An empty answer makes Tick show the key instead.
		std::string (*DisplayName)(uint32_t kind, const std::string& key) = nullptr;
		uint32_t (*IconId)(uint32_t kind, const std::string& key)         = nullptr; ///< PluginImageId, 0 = none
		/// Rows for the browse list (name, icon, nearest distance); State sets `tracked`
		/// and rounds the distance to whole metres. Called on the game thread, at most
		/// once a second, only while the list is wanted (the window is open, or an API
		/// caller's lease has not run out).
		void (*CopyBrowseRows)(std::vector<BrowseRow>& out) = nullptr;
		/// "Hide locations in fog": whether the player's fog can be read right now, and
		/// whether a world point (x, y) is in it. Game thread. Tick asks FogReadable at
		/// most once, DropFogged once per list, both only while the option is on. IsFogged
		/// is asked only while FogReadable returned true.
		bool (*FogReadable)()                = nullptr;
		bool (*IsFogged)(double x, double y) = nullptr;
		/// Optional pair around a run of the two above, so the run shares one look at the
		/// fog. State::DropFogged calls them; Tick's caller brackets Tick itself.
		void (*FogBegin)() = nullptr;
		void (*FogEnd)()   = nullptr;
	};

	/// Select replaces the target's picks with that one key (0 = none, nearest mode).
	/// AddPick adds a location; on a target with no picks the nearest location becomes a
	/// pick too, so the arrow on screen stays. RemovePick takes one away; the target
	/// stays tracked, in nearest mode once the last is gone. ClearPicks (a save loaded)
	/// drops every pick: location keys belong to the world they were made in. Picks are
	/// kept in memory only (there is no world identity to restore them against), so a
	/// RELOAD of the plugin drops them too.
	///
	/// SetWorld (itemKey = a WorldTag) says which world is loaded: the tracked MAP targets
	/// tagged with another world, or with none, are dropped with their colour overrides. An
	/// empty tag means the world is not known (not yet, or a client) and drops nothing. A
	/// MAP target tracked afterwards (not quiet) takes the tag of the world loaded, which
	/// is none when it is not known, so it is dropped by the next load of a known world.
	enum class CommandType
	{
		Track,
		Untrack,
		ClearAll,
		Select,
		SetColor,
		ClearPicks,
		AddPick,
		RemovePick,
		SetWorld
	};

	/// One queued change. Which fields count depends on `type` (see CommandType).
	struct Command
	{
		CommandType type = CommandType::Track;
		uint32_t    kind = GOTO_KIND_ITEM; ///< GOTO_KIND_*, the kind of the key
		std::string itemKey;               ///< the target key of that kind
		uint64_t    sourceKey = 0;
		uint32_t    colorRgba = 0;
		bool        quiet     = false; ///< restored from the config: not written back
		std::string world;             ///< Track, quiet: the tag saved with the target
		bool        fromClick = false; ///< Track: made by a click on a machine
	};

	/// What a click on a machine does to the item the machine makes.
	enum class ClickEffect
	{
		Track,  ///< the item is not tracked: track it with only this machine ticked
		Tick,   ///< tracked, this machine not ticked: tick it
		Untick, ///< this machine ticked: untick it; with none left the item goes back to the nearest
		Remove  ///< the last tick of a target a click made: untrack it
	};

	/// The rule behind a click on a machine.
	///
	/// @param tracked whether the item is tracked.
	/// @param ticked whether the clicked machine is one of its picks.
	/// @param pickCount how many picks the item has.
	/// @param fromClick whether a click made the target.
	inline ClickEffect DecideClick(bool tracked, bool ticked, size_t pickCount, bool fromClick)
	{
		if (!tracked) return ClickEffect::Track;
		if (!ticked) return ClickEffect::Tick;
		return fromClick && pickCount <= 1 ? ClickEffect::Remove : ClickEffect::Untick;
	}

	/// What a click on the machine would do now, for a label shown before the click.
	///
	/// @param item the machine's item in the snapshot, null when it is not tracked.
	inline ClickEffect ClickEffectOn(const ItemView* item, uint64_t machineKey)
	{
		if (!item) return DecideClick(false, false, 0, false);
		bool ticked = false;
		for (const PickView& pick : item->picks)
			ticked = ticked || pick.key == machineKey;
		return DecideClick(true, ticked, item->picks.size(), item->fromClick);
	}

	/// What the config keeps: the tracked items in order, the MAP and ORE targets in
	/// order (PLACE is never kept), and every colour override.
	struct PersistData
	{
		std::vector<std::string>   tracked; ///< ITEM keys
		std::vector<TargetRef>     targets;
		std::vector<ColorOverride> overrides;
	};

	/// Sources of one item for a reader that is not in a snapshot (an item that is
	/// not tracked): distance, flags, nearest first, capped. The picks in `pickKeys`
	/// are kept (the nearest ones when they alone fill the cap) and flagged SELECTED.
	void BuildSourceViews(const std::vector<SourceData>& raw, const Camera& camera, const std::vector<uint64_t>& pickKeys,
	                      std::vector<SourceView>& out);

	/// The locations to show for a tracked target: its source list (nearest first), then
	/// each pick that is not in it (the list is capped, and a pick can be a place no longer
	/// listed), flagged SELECTED, nearest first with those that have no distance last. A
	/// ticked location is never left out. A pick with no location shown (not seen yet, or
	/// in fog with "hide locations in fog" on) has x, y, z = 0 and distanceMeters < 0.
	void SourcesWithPicks(const ItemView& item, std::vector<SourceView>& out);

	/// How many entries SourcesWithPicks gives for the item.
	size_t SourceCountWithPicks(const ItemView& item);

	/// The tracked set. Changes are queued from any thread and applied by Tick; readers take published copies.
	class State
	{
	public:
		/// Starts with nothing tracked.
		State();

		/// Queues a command after checking it against the set as it will be once the queue is applied. Any thread; the change itself is
		/// applied on the next Tick.
		///
		/// @return what the API gives back: GOTO_OK, or GOTO_UNKNOWN_TARGET, GOTO_BAD_ARGUMENT, GOTO_ALREADY_TRACKED, GOTO_NOT_TRACKED or
		///         GOTO_TRACKED_LIMIT.
		int32_t Submit(const Command& command);

		/// What a click on the machine would do to the item, by the set as it will be once the queue is applied. Any thread.
		ClickEffect PeekClick(const std::string& itemKey, uint64_t machineKey) const;

		/// Whether the tracked item has any pick, by the set as it will be once the queue is applied. Any thread.
		bool HasPicks(const std::string& itemKey) const;

		/// A click on a machine that makes the item: tracks, ticks, unticks or removes it as DecideClick says. On an item
		/// with no picks only the clicked machine is ticked. Any thread.
		///
		/// @param[out] done optional, what the click did.
		/// @param tickOnly never unticks: a ticked machine is left as it is, and done says Tick.
		/// @return GOTO_OK, or what Submit gave for the change that failed.
		int32_t ClickMachine(const std::string& itemKey, uint64_t machineKey, ClickEffect* done = nullptr, bool tickOnly = false);

		/// Game thread: apply the queued commands, rebuild the snapshot. The browse list
		/// is rebuilt while it is wanted, at most once a second (`now` is for tests; the
		/// plugin leaves it), and its tracked flags follow a change of the set at once.
		void Tick(const Camera& camera, const Provider& provider,
		          std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

		/// Drops every pick, since source keys do not survive a save load. Queued like any command, so it applies on the next Tick.
		/// @note Game thread.
		void ResetPicks();

		/// Game thread: true once after the tracked set or a colour override changed
		/// (not for a restore); fills `out` with what to write to the config.
		bool ConsumePersist(PersistData& out);

		/// Game thread: a write ConsumePersist handed out was not made after all; the
		/// next ConsumePersist hands the same data out again.
		void RestorePersist() { m_persistDirty = true; }

		/// Any thread: whether the target is in the set once the queue is applied (a
		/// click is visible at once, before the next Tick).
		bool IsTracked(uint32_t kind, const std::string& key) const;
		/// The same question for an ITEM key. Any thread.
		bool IsTracked(const std::string& itemKey) const { return IsTracked(GOTO_KIND_ITEM, itemKey); }

		/// Any thread: whether the set, once the queue is applied, has room for one more
		/// tracker (fewer than kMaxTrackers, counted as described there). A caller
		/// that must not start work for a target the cap would refuse (the places module,
		/// before it makes a key) asks this first. It is only a look: Submit of the Track
		/// command is the real test and returns GOTO_TRACKED_LIMIT itself, synchronously,
		/// although the change is applied on the next Tick.
		bool HasRoom() const;

		/// @return the counter of the newest published snapshot. It moves when the tracked set or a colour changes, or a target's name,
		/// icon, picks or sources change. A change of only distances, output rate or camera does not move it. Any thread.
		uint32_t ChangeCounter() const { return m_changeCounter.load(std::memory_order_acquire); }
		/// @return the last published snapshot, never null, empty before the first Tick. Any thread; hold the pointer as long as needed.
		std::shared_ptr<const Snapshot> GetSnapshot() const;

		/// Any thread: the browse list as last built; never null, empty until built.
		std::shared_ptr<const Browse> GetBrowse() const;

		/// Any thread: the window sets this while it is open. Tick builds the browse
		/// list while it is true.
		void SetBrowseWanted(bool wanted) { m_browseWanted.store(wanted, std::memory_order_release); }

		/// Any thread: a caller of the API's search list asks for the browse list.
		/// The list is built until kBrowseLease after the last ask, so it stays
		/// built while calls keep coming and is dropped when they stop. Returns true
		/// when the list was already wanted, though it may not be built yet (false: this
		/// ask starts it, and its first build comes on the next Tick).
		bool RenewBrowseLease(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

		/// Any thread: the window has it open, or the lease has not run out.
		bool BrowseWanted(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) const;

		static constexpr std::chrono::seconds kBrowseLease{ 5 };

		/// Any thread: the option "hide locations in fog". With it on and the fog
		/// readable, a location in fog is left out of the sources, the nearest and
		/// the pins (a pick in fog is kept, and shows again once uncovered). It is the
		/// plugin setting Hide locations in fog; a change is applied on the next Tick,
		/// and at once by DropFogged.
		void SetHideFogged(bool hide);
		/// @return the option as last set. Any thread.
		bool HideFogged() const { return m_hideFogged.load(std::memory_order_acquire); }

		/// Removes the sources in fog from a list built outside Tick, under the same
		/// conditions as Tick, using the fog functions Tick was last given. Any thread:
		/// reading the fog touches game objects, so off the thread that last ran Tick
		/// (and before the first Tick) the list is left as it is.
		void DropFogged(std::vector<SourceData>& sources) const;

		/// For shutdown and tests: drops the tracked set, queue, snapshot and browse list, ends the API's lease and turns fog
		/// hiding off. The counters and the window's SetBrowseWanted flag are kept.
		void Reset();

	private:
		/// key 0 stands for "the nearest" on the projected side, where the nearest is not known.
		struct Pick
		{
			uint64_t key     = 0;
			bool     located = false;
			double   x = 0.0, y = 0.0, z = 0.0;
		};

		struct Entry
		{
			uint32_t          kind = GOTO_KIND_ITEM;
			std::string       itemKey; ///< the target key, whatever the kind
			std::string       world;   ///< MAP only: WorldTag of the world it was tracked in; empty = none
			int               slot = 0;
			std::vector<Pick> picks;              ///< in pick order; empty = nearest mode
			uint64_t          nearestKey = 0;     ///< live copy only: the nearest location as of the last tick
			bool              fromClick  = false; ///< see ItemView::fromClick; not kept in the config
			double            nearestX = 0.0, nearestY = 0.0, nearestZ = 0.0;
		};
		using EntryList = std::vector<Entry>;

		struct Model
		{
			bool                       projected = false;
			EntryList                  entries;
			std::vector<ColorOverride> overrides;
			std::string                world; ///< WorldTag of the world loaded; empty = not known yet
		};

		/// Starts somewhere that moves between loads of the DLL, so a counter value a
		/// caller cached before a RELOAD is not seen again.
		static uint32_t SeedCounter();
		/// Applies one command to a model; the queue check and Tick both use it.
		/// @param model    changed in place.
		/// @param command  the command.
		/// @param changed  set to whether the tracked set, picks or colours changed.
		/// @return the GOTO_* result the API gives back.
		static int32_t Apply(Model& model, const Command& command, bool& changed);
		/// @return the entry of that kind and key (letter case ignored), or entries.end().
		static EntryList::iterator FindEntry(EntryList& entries, uint32_t kind, const std::string& key);
		/// @return the palette slot with the fewest targets on it, the item's preferred one (from HashKey) on a tie.
		static int FreeSlot(const EntryList& entries, const std::string& itemKey);
		/// @return the number of trackers: an entry with no picks counts as one, otherwise each pick counts.
		static int Count(const EntryList& entries);

		mutable std::mutex   m_queueMutex;
		Model                m_projected; ///< the set once the queue is applied; picks not kept
		std::vector<Command> m_queue;

		Model                           m_live; ///< game thread only
		bool                            m_persistDirty = false;
		std::shared_ptr<const Snapshot> m_lastPublished; ///< game thread only: to tell whether the change counter must move

		/// Browse list, game thread only: the rows the provider gave last, what was
		/// published, when the provider was last asked.
		std::vector<BrowseRow>                m_browseRows;
		std::shared_ptr<const Browse>         m_browseLast;
		std::chrono::steady_clock::time_point m_browseAt;
		bool                                  m_browseHeld    = false; ///< the list was wanted on the last tick
		uint32_t                              m_browseVersion = 0;

		mutable std::mutex              m_snapshotMutex;
		std::shared_ptr<const Snapshot> m_snapshot;
		std::shared_ptr<const Browse>   m_browse; ///< under m_snapshotMutex
		std::atomic<bool>               m_browseWanted{ false };
		std::atomic<int64_t>            m_browseLeaseUntil{ 0 }; ///< steady_clock ticks; 0 = no lease
		std::atomic<bool>               m_hideFogged{ false };
		std::atomic<std::thread::id>    m_tickThread{}; ///< the thread that last ran Tick
		Provider                        m_fog;          ///< m_tickThread only: the provider Tick was last given
		std::atomic<uint32_t>           m_changeCounter{ SeedCounter() };
	};

	/// The plugin's one instance.
	State& Instance();
}
