/// @file
/// The function table behind GoToItem_GetApi. Each entry checks its arguments, then queues a change
/// for the game tick through GoToItemState or reads the latest snapshot. TrackPlace also binds the
/// caller's actor, so it must run on the game thread; plugin_go_to_item.h requires the game thread
/// for every call.

#include "gotoitem_api.h"
#include "gotoitem_browse_match.h"
#include "gotoitem_state.h"
#include "gotoitem_sources.h"
#include "gotoitem_catalog.h"
#include "gotoitem_net.h"
#include "gotoitem_places.h"
#include "gotoitem_mapscan.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace GoToItemState;

namespace
{
#if !defined(MODLOADER_SERVER_BUILD)
	/// How far from a machine's position a TrackPlace spot still counts as that machine, cm.
	constexpr double kMachineReachCm = 300.0;
#endif

	std::atomic<bool>       g_active{ false };
	std::atomic<int>        g_inFlight{ 0 };
	std::atomic<bool (*)()> g_featureProbe{ nullptr };

	// The smallest GoToPlace a caller may pass: the version-2 layout, whatever the
	// struct grows to later.
	constexpr size_t kPlaceMinSize = offsetof(GoToPlace, actorSerial) + sizeof(int32_t);

	/// Counts one API call in and out, so Close can wait for the callers that are still inside this
	/// DLL. A call is counted in before the open flag is read, so a call that Close does not see has
	/// not yet looked at the flag and will find it off. Every entry holds one for its whole body.
	struct CallScope
	{
		/// Counts the call in.
		CallScope() { g_inFlight.fetch_add(1, std::memory_order_seq_cst); }
		/// Counts the call out.
		~CallScope() { g_inFlight.fetch_sub(1, std::memory_order_seq_cst); }
		CallScope(const CallScope&)            = delete;
		CallScope& operator=(const CallScope&) = delete;
	};

	/// The check every call that returns a result code makes first.
	/// @return GOTO_NOT_READY while the table is closed, GOTO_OFF while Go to Item is turned off, else
	/// GOTO_OK.
	int32_t Gate()
	{
		if (!g_active.load(std::memory_order_acquire)) return GOTO_NOT_READY;
		bool (*probe)() = g_featureProbe.load(std::memory_order_acquire);
		if (probe && !probe()) return GOTO_OFF;
		return GOTO_OK;
	}

	/// Gate, then reads the caller's item key into `out`.
	/// @return GOTO_OK, a Gate result, GOTO_BAD_ARGUMENT for a null key, or GOTO_UNKNOWN_ITEM for an
	/// empty key or one of GOTOITEM_KEY_CHARS characters or more.
	int32_t ReadKey(const char* itemKey, std::string& out)
	{
		if (int32_t r = Gate(); r != GOTO_OK) return r;
		if (!itemKey) return GOTO_BAD_ARGUMENT;
		out = itemKey;
		if (out.empty() || out.size() >= GOTOITEM_KEY_CHARS) return GOTO_UNKNOWN_ITEM;
		return GOTO_OK;
	}

	/// Gate, then checks a version-2 kind and key and copies the key to `out`. For the item kind the
	/// result matches what the version-1 call gives.
	/// @return GOTO_OK, a Gate result, GOTO_UNKNOWN_TARGET for a kind past GOTO_KIND_PLACE,
	/// GOTO_BAD_ARGUMENT for a null key, or for an empty or over-long key GOTO_UNKNOWN_ITEM (item kind)
	/// or GOTO_UNKNOWN_TARGET (other kinds).
	int32_t ReadTarget(uint32_t kind, const char* key, std::string& out)
	{
		if (int32_t r = Gate(); r != GOTO_OK) return r;
		if (kind > GOTO_KIND_PLACE) return GOTO_UNKNOWN_TARGET;
		if (!key) return GOTO_BAD_ARGUMENT;
		out = key;
		if (out.empty() || out.size() >= GOTOITEM_KEY_CHARS) return kind == GOTO_KIND_ITEM ? GOTO_UNKNOWN_ITEM : GOTO_UNKNOWN_TARGET;
		return GOTO_OK;
	}

	/// Checks a MAP or ORE key. The scan's cache is not asked, so a target with no entries yet can be
	/// tracked and shows "no location yet", the way an item does.
	/// @param allowTracked Let a key already in the tracked set pass, so it can still be worked on
	/// after the map stopped showing it.
	/// @return GOTO_OK; GOTO_FEATURE_OFF when the group behind the kind is off (always on the server
	/// build); or GOTO_UNKNOWN_TARGET for a key the map scan would not make. A map list key (building, foundable
	/// or pin) whose own group is off is not known, so it also gives GOTO_UNKNOWN_TARGET.
	int32_t CheckMapKey(uint32_t kind, const std::string& key, bool allowTracked)
	{
		if (allowTracked && Instance().IsTracked(kind, key)) return GOTO_OK;
		if (!GoToItemSources::TargetGroupOn(kind)) return GOTO_FEATURE_OFF;
		if (!TargetKeyWellFormed(kind, key) || !GoToItemMapScan::Known(kind, key)) return GOTO_UNKNOWN_TARGET;
		return GOTO_OK;
	}

	/// True while the machine an alias key stands for is ticked for its item.
	bool IsTicked(const GoToItemPlaces::AliasBook::Alias& alias)
	{
		const ClickEffect next = Instance().PeekClick(alias.itemKey, alias.machineKey);
		return next == ClickEffect::Untick || next == ClickEffect::Remove;
	}

	/// Unticks an alias key's machine, by the rules of a click on it. Nothing to do when it is not ticked.
	int32_t UntickAlias(const GoToItemPlaces::AliasBook::Alias& alias)
	{
		if (!IsTicked(alias)) return GOTO_OK;
		return Instance().ClickMachine(alias.itemKey, alias.machineKey);
	}

	/// Closes a place, or unticks the machine when the key is an alias.
	int32_t UntrackPlaceKey(uint64_t placeKey)
	{
		GoToItemPlaces::AliasBook::Alias alias;
		if (GoToItemPlaces::FindAlias(placeKey, alias)) return UntickAlias(alias);
		return GoToItemPlaces::Untrack(placeKey);
	}

	/// Checks a PLACE key: the decimal text of a key TrackPlace gave.
	/// @return GOTO_OK when that place is open or still in the tracked set, else GOTO_UNKNOWN_TARGET.
	int32_t CheckPlaceKey(const std::string& key)
	{
		uint64_t placeKey = 0;
		if (!GoToItemPlaces::ParseKey(key, placeKey)) return GOTO_UNKNOWN_TARGET;
		GoToItemPlaces::AliasBook::Alias alias;
		if (!GoToItemPlaces::Known(key) && !Instance().IsTracked(GOTO_KIND_PLACE, key) && !GoToItemPlaces::FindAlias(placeKey, alias))
			return GOTO_UNKNOWN_TARGET;
		return GOTO_OK;
	}

	/// The key check for a MAP, ORE or PLACE target in a call that works on one that may already be
	/// tracked (untrack, sources, select).
	/// @return As CheckPlaceKey or CheckMapKey.
	int32_t CheckTrackedTargetKey(uint32_t kind, const std::string& key)
	{
		return kind == GOTO_KIND_PLACE ? CheckPlaceKey(key) : CheckMapKey(kind, key, true);
	}

	/// True for the two kinds the map scan supplies, MAP and ORE.
	bool IsMapKind(uint32_t kind)
	{
		return kind == GOTO_KIND_MAP || kind == GOTO_KIND_ORE;
	}

	/// @return False only when the item catalog is loaded and lacks the key: any key passes until then.
	bool IsKnownItem(const std::string& key)
	{
		return !GoToItemCatalog::Loaded() || GoToItemCatalog::Known(key);
	}

	/// Copies `text` into a fixed buffer, cut to capacity - 1 bytes and zero-filled to the end.
	/// @pre capacity is at least 1.
	void CopyText(char* dst, size_t capacity, const std::string& text)
	{
		const size_t n = text.size() < capacity - 1 ? text.size() : capacity - 1;
		memcpy(dst, text.data(), n);
		memset(dst + n, 0, capacity - n);
	}

	static_assert(sizeof(size_t) >= 8, "slot offsets must not wrap");
	/// Copies up to `max` records to the caller's array. Each record is built at our own size, then cut
	/// to the caller's element size. The slot offset i * elementSize is formed in 64 bits and
	/// capacity * elementSize is never formed, so a huge capacity cannot wrap.
	/// @param out The caller's array, or null to only count.
	/// @param elementSize The caller's struct size and array stride. Below 4 nothing is written.
	/// @param fill Called as fill(index, record) on a zeroed record whose size field is set.
	/// @return `total`, which can be more than the number written.
	template <class Record, class Fill>
	uint32_t CopyOut(Record* out, uint32_t elementSize, uint32_t max, size_t total, Fill fill)
	{
		if (!out || max == 0 || elementSize < sizeof(uint32_t)) return static_cast<uint32_t>(total);
		const size_t count = total < max ? total : max;
		const size_t bytes = elementSize < sizeof(Record) ? elementSize : sizeof(Record);
		for (size_t i = 0; i < count; ++i)
		{
			Record record;
			memset(&record, 0, sizeof(record));
			record.size = sizeof(Record);
			fill(i, record);
			unsigned char* slot = reinterpret_cast<unsigned char*>(out) + i * elementSize;
			memset(slot, 0, elementSize);
			memcpy(slot, &record, bytes);
		}
		return static_cast<uint32_t>(total);
	}

	/// Copies one source view into the API's record.
	void FillSource(const SourceView& view, GoToSource& out)
	{
		out.flags           = view.flags;
		out.sourceKey       = view.key;
		out.x               = view.x;
		out.y               = view.y;
		out.z               = view.z;
		out.distanceMeters  = view.distanceMeters;
		out.outputPerMinute = view.outputPerMinute;
		CopyText(out.name, sizeof(out.name), view.name);
	}

	/// @return The tracked entry of this kind and key (case ignored) in `snapshot`, or null. The
	/// pointer lives as long as the snapshot.
	const ItemView* FindTracked(const Snapshot& snapshot, uint32_t kind, const std::string& key)
	{
		for (const ItemView& item : snapshot.tracked)
		{
			if (item.kind == kind && GoToItem::SameName(item.itemKey, key)) return &item;
		}
		return nullptr;
	}

	// ---- the table ----------------------------------------------------------

	/// See GoToItemApi::GetChangeCounter.
	/// @return The state's change counter, or 0 while closed or turned off.
	uint32_t Api_GetChangeCounter()
	{
		CallScope scope;
		// 0 while off, like the other value calls: a caller that re-reads when the
		// counter moves then sees it move once GoToItem is back on.
		if (Gate() != GOTO_OK) return 0;
		return Instance().ChangeCounter();
	}

	/// Whether an item can be located now. See GoToItemApi::CanTrack.
	/// @return GOTO_OK when a source is known, or on a joined client where the server is only asked
	/// once the item is tracked. Else a ReadKey result, GOTO_FEATURE_OFF, GOTO_NOT_READY with no world,
	/// GOTO_UNKNOWN_ITEM or GOTO_NO_LOCATION_YET. Changes nothing.
	int32_t Api_CanTrack(const char* itemKey)
	{
		CallScope   scope;
		std::string key;
		if (int32_t r = ReadKey(itemKey, key); r != GOTO_OK) return r;
		if (!GoToItemSources::FeatureOn()) return GOTO_FEATURE_OFF;
		if (!GoToItemSources::WorldReady()) return GOTO_NOT_READY;
		if (!IsKnownItem(key)) return GOTO_UNKNOWN_ITEM;
		if (GoToItemSources::HasSource(key)) return GOTO_OK;
		// A joined client gets sources from the server only for items it tracks, so
		// an untracked item has none here whatever the server knows. Tracking it asks
		// the server; the answer then shows in the tracked item's sources.
		return GoToItemNet::IsRemoteClient() ? GOTO_OK : GOTO_NO_LOCATION_YET;
	}

	/// Queues tracking an item; it shows in the lists after the next tick, but IsTracked sees it at once.
	/// Needs no world and no known source.
	/// @return GOTO_OK, GOTO_ALREADY_TRACKED, GOTO_TRACKED_LIMIT, GOTO_FEATURE_OFF, GOTO_UNKNOWN_ITEM
	/// or a ReadKey result.
	int32_t Api_TrackItem(const char* itemKey)
	{
		CallScope   scope;
		std::string key;
		if (int32_t r = ReadKey(itemKey, key); r != GOTO_OK) return r;
		if (!GoToItemSources::FeatureOn()) return GOTO_FEATURE_OFF;
		if (!IsKnownItem(key)) return GOTO_UNKNOWN_ITEM;
		Command command;
		command.type    = CommandType::Track;
		command.itemKey = key;
		return Instance().Submit(command);
	}

	/// Queues removing an item. Works also while item lookup is off on this game build.
	/// @return GOTO_OK, GOTO_NOT_TRACKED or a ReadKey result.
	int32_t Api_UntrackItem(const char* itemKey)
	{
		CallScope   scope;
		std::string key;
		if (int32_t r = ReadKey(itemKey, key); r != GOTO_OK) return r;
		Command command;
		command.type    = CommandType::Untrack;
		command.itemKey = key;
		return Instance().Submit(command);
	}

	/// Queues removing every tracked item. Map, ore and place targets stay. Does nothing while closed
	/// or turned off.
	void Api_ClearTracked()
	{
		CallScope scope;
		if (Gate() != GOTO_OK) return;
		// The items only: the map targets and another mod's place stay.
		Command command;
		command.type = CommandType::ClearAll;
		command.kind = GOTO_KIND_ITEM;
		Instance().Submit(command);
	}

	/// @return 1 when the item is tracked, 0 when not or when the call fails for any other reason
	/// (closed, bad key), and GOTO_OFF while turned off. Compare with 1.
	int32_t Api_IsTracked(const char* itemKey)
	{
		CallScope     scope;
		std::string   key;
		const int32_t r = ReadKey(itemKey, key);
		if (r == GOTO_OFF) return r;
		if (r != GOTO_OK) return 0;
		return Instance().IsTracked(key) ? 1 : 0;
	}

	/// Copies the tracked items (not the map, ore or place targets) from the latest snapshot, at most
	/// one tick old. See GoToItemApi::ListTracked.
	/// @return The number of tracked items, which can exceed `max`; 0 while closed or turned off.
	uint32_t Api_ListTracked(GoToTrackedItem* out, uint32_t elementSize, uint32_t max)
	{
		CallScope scope;
		if (Gate() != GOTO_OK) return 0;
		// The items only: v1 callers know no other kind.
		const auto                   snapshot = Instance().GetSnapshot();
		std::vector<const ItemView*> items;
		for (const ItemView& item : snapshot->tracked)
		{
			if (item.kind == GOTO_KIND_ITEM) items.push_back(&item);
		}
		return CopyOut(out, elementSize, max, items.size(),
		               [&](size_t i, GoToTrackedItem& record)
		               {
						   const ItemView& item     = *items[i];
						   record.colorRgba         = item.colorRgba;
						   record.sourceCount       = static_cast<uint32_t>(SourceCountWithPicks(item));
						   record.flags             = item.selectedSourceKey ? GOTO_ITEM_HAS_PICK : 0;
						   record.selectedSourceKey = item.selectedSourceKey;
						   record.nearestMeters     = item.nearestMeters;
						   CopyText(record.itemKey, sizeof(record.itemKey), item.itemKey);
						   CopyText(record.displayName, sizeof(record.displayName), item.displayName);
					   });
	}

	/// The locations of one target, as ListSources and ListTargetSources give them. A tracked target
	/// gives the snapshot's list with its ticked locations; any other is built now from the source,
	/// place or map-scan cache, nearest first and capped. "Hide locations in fog" leaves fogged
	/// locations out of both; off the game thread a list built now is not filtered.
	/// @return The total number of locations, which can exceed `max`.
	/// @pre The caller has checked the kind and key and holds a CallScope.
	uint32_t ListTargetSourcesOf(uint32_t kind, const std::string& key, GoToSource* out, uint32_t elementSize, uint32_t max)
	{
		const auto snapshot = Instance().GetSnapshot();

		// A tracked item's list is the one in the snapshot; any other is built now.
		std::vector<SourceView>        built;
		const std::vector<SourceView>* views = nullptr;
		if (const ItemView* item = FindTracked(*snapshot, kind, key))
		{
			// Every ticked location is in the list, also one the nearest 16 leave out.
			SourcesWithPicks(*item, built);
			views = &built;
		}
		else
		{
			std::vector<SourceData> raw;
			if (kind == GOTO_KIND_ITEM)
				GoToItemSources::CopySources(key, raw);
			else if (kind == GOTO_KIND_PLACE)
				GoToItemPlaces::CopySources(key, raw);
			else
				GoToItemMapScan::CopySources(kind, key, raw);
			Instance().DropFogged(raw);
			BuildSourceViews(raw, snapshot->camera, {}, built);
			views = &built;
		}
		return CopyOut(out, elementSize, max, views->size(), [&](size_t i, GoToSource& record) { FillSource((*views)[i], record); });
	}

	/// See GoToItemApi::ListSources.
	/// @return The total number of sources, or 0 when the key is refused (closed, off, null or bad).
	/// No result code tells these apart from an item with no sources.
	uint32_t Api_ListSources(const char* itemKey, GoToSource* out, uint32_t elementSize, uint32_t max)
	{
		CallScope   scope;
		std::string key;
		if (ReadKey(itemKey, key) != GOTO_OK) return 0;
		return ListTargetSourcesOf(GOTO_KIND_ITEM, key, out, elementSize, max);
	}

	/// Queues replacing a tracked item's picks with one location (key 0 goes back to the nearest). A
	/// source not in the list yet is kept and picked when it appears.
	/// @return GOTO_OK, GOTO_NOT_TRACKED or a ReadKey result.
	int32_t Api_SelectSource(const char* itemKey, uint64_t sourceKey)
	{
		CallScope   scope;
		std::string key;
		if (int32_t r = ReadKey(itemKey, key); r != GOTO_OK) return r;
		if (!Instance().IsTracked(key)) return GOTO_NOT_TRACKED;
		// Replaces the target's picks with this one location. A source the list
		// does not hold yet (a client's list comes from the server, a new machine may not be
		// seen yet) is kept: the pick takes its place when its source appears.
		Command command;
		command.type      = CommandType::Select;
		command.itemKey   = key;
		command.sourceKey = sourceKey;
		return Instance().Submit(command);
	}

	/// @return The tracked item's colour, else its saved override, as 0xAARRGGBB. 0 when there is
	/// neither, or the key is refused.
	uint32_t Api_GetItemColor(const char* itemKey)
	{
		CallScope   scope;
		std::string key;
		if (ReadKey(itemKey, key) != GOTO_OK) return 0;
		const auto snapshot = Instance().GetSnapshot();
		if (const ItemView* item = FindTracked(*snapshot, GOTO_KIND_ITEM, key)) return item->colorRgba;
		for (const ColorOverride& o : snapshot->overrides)
		{
			if (GoToItem::SameName(o.itemKey, key)) return o.colorRgba;
		}
		return 0;
	}

	/// Queues a colour override for an item, tracked or not; 0 removes it. Any other value is made
	/// opaque.
	/// @return GOTO_OK, GOTO_UNKNOWN_ITEM or a ReadKey result.
	int32_t Api_SetItemColor(const char* itemKey, uint32_t colorRgba)
	{
		CallScope   scope;
		std::string key;
		if (int32_t r = ReadKey(itemKey, key); r != GOTO_OK) return r;
		if (!IsKnownItem(key)) return GOTO_UNKNOWN_ITEM;
		Command command;
		command.type      = CommandType::SetColor;
		command.itemKey   = key;
		command.colorRgba = colorRgba;
		return Instance().Submit(command);
	}

	// ---- version 2: targets -------------------------------------------------
	// Kind ITEM goes to the v1 entries above. MAP and ORE are checked here and
	// queued the same way. PLACE comes only from TrackPlace, and the places module
	// removes it. Every call returns GOTO_OFF while GoToItem is turned off.

	/// Tracks a target of any kind. An item goes to Api_TrackItem; a place is refused, as it comes only
	/// from TrackPlace.
	/// @return GOTO_OK, GOTO_ALREADY_TRACKED, GOTO_TRACKED_LIMIT, or why the target was refused
	/// (GOTO_UNKNOWN_TARGET, GOTO_FEATURE_OFF, or a ReadTarget result).
	int32_t Api_TrackTarget(uint32_t kind, const char* key)
	{
		CallScope   scope;
		std::string text;
		if (int32_t r = ReadTarget(kind, key, text); r != GOTO_OK) return r;
		if (kind == GOTO_KIND_ITEM) return Api_TrackItem(key);
		if (!IsMapKind(kind)) return GOTO_UNKNOWN_TARGET;
		if (int32_t r = CheckMapKey(kind, text, false); r != GOTO_OK) return r;
		Command command;
		command.type    = CommandType::Track;
		command.kind    = kind;
		command.itemKey = text;
		return Instance().Submit(command);
	}

	/// Removes a target of any kind. A place is closed by the places module; the rest is queued.
	/// @return GOTO_OK, GOTO_NOT_TRACKED, GOTO_UNKNOWN_TARGET, GOTO_FEATURE_OFF or a ReadTarget result.
	/// A place that is not open gives GOTO_UNKNOWN_TARGET.
	int32_t Api_UntrackTarget(uint32_t kind, const char* key)
	{
		CallScope   scope;
		std::string text;
		if (int32_t r = ReadTarget(kind, key, text); r != GOTO_OK) return r;
		if (kind == GOTO_KIND_ITEM) return Api_UntrackItem(key);
		if (kind == GOTO_KIND_PLACE)
		{
			// The places module closes it and tells the state.
			uint64_t placeKey = 0;
			if (!GoToItemPlaces::ParseKey(text, placeKey)) return GOTO_UNKNOWN_TARGET;
			return UntrackPlaceKey(placeKey);
		}
		if (int32_t r = CheckMapKey(kind, text, true); r != GOTO_OK) return r;
		Command command;
		command.type    = CommandType::Untrack;
		command.kind    = kind;
		command.itemKey = text;
		return Instance().Submit(command);
	}

	/// @return 1 tracked, 0 not (also for a null key), GOTO_UNKNOWN_TARGET for an unknown kind, or
	/// GOTO_OFF or GOTO_NOT_READY. Compare with 1. The key's shape is not checked.
	int32_t Api_IsTrackedTarget(uint32_t kind, const char* key)
	{
		CallScope scope;
		if (int32_t r = Gate(); r != GOTO_OK) return r;
		if (kind > GOTO_KIND_PLACE) return GOTO_UNKNOWN_TARGET;
		if (!key) return 0;
		if (kind == GOTO_KIND_PLACE)
		{
			uint64_t                         placeKey = 0;
			GoToItemPlaces::AliasBook::Alias alias;
			if (GoToItemPlaces::ParseKey(key, placeKey) && GoToItemPlaces::FindAlias(placeKey, alias)) return IsTicked(alias) ? 1 : 0;
		}
		return Instance().IsTracked(kind, key) ? 1 : 0;
	}

	/// Copies every tracked target of every kind, in tracking order, from the latest snapshot.
	/// @param outCount Optional. Set to the total, which can exceed `capacity`; 0 on failure.
	/// @return GOTO_OK or a Gate result.
	int32_t Api_ListTargets(GoToTarget* out, uint32_t elementSize, uint32_t capacity, uint32_t* outCount)
	{
		CallScope scope;
		if (outCount) *outCount = 0;
		if (int32_t r = Gate(); r != GOTO_OK) return r;
		const auto     snapshot = Instance().GetSnapshot();
		const uint32_t total    = CopyOut(out, elementSize, capacity, snapshot->tracked.size(),
		                                  [&](size_t i, GoToTarget& record)
		                                  {
										   const ItemView& item     = snapshot->tracked[i];
										   record.kind              = item.kind;
										   record.colorRgba         = item.colorRgba;
										   record.selectedSourceKey = item.selectedSourceKey;
										   record.nearestMeters     = item.nearestMeters;
										   record.sourceCount       = static_cast<uint32_t>(SourceCountWithPicks(item));
										   CopyText(record.key, sizeof(record.key), item.itemKey);
										   CopyText(record.displayName, sizeof(record.displayName), item.displayName);
										  });
		if (outCount) *outCount = total;
		return GOTO_OK;
	}

	/// Copies the locations of one target, tracked or not. See GoToItemApi::ListTargetSources.
	/// @param outCount Optional. Set to the total, which can exceed `capacity`; 0 on failure.
	/// @return GOTO_OK, or why the kind or key was refused. An item key is not checked against the
	/// catalog.
	int32_t Api_ListTargetSources(uint32_t kind, const char* key, GoToSource* out, uint32_t elementSize, uint32_t capacity,
	                              uint32_t* outCount)
	{
		CallScope scope;
		if (outCount) *outCount = 0;
		std::string text;
		if (int32_t r = ReadTarget(kind, key, text); r != GOTO_OK) return r;
		if (kind != GOTO_KIND_ITEM)
		{
			if (int32_t r = CheckTrackedTargetKey(kind, text); r != GOTO_OK) return r;
		}
		const uint32_t total = ListTargetSourcesOf(kind, text, out, elementSize, capacity);
		if (outCount) *outCount = total;
		return GOTO_OK;
	}

	/// Like Api_SelectSource for any kind.
	/// @return GOTO_OK, GOTO_NOT_TRACKED, or why the kind or key was refused.
	int32_t Api_SelectTargetSource(uint32_t kind, const char* key, uint64_t sourceKey)
	{
		CallScope   scope;
		std::string text;
		if (int32_t r = ReadTarget(kind, key, text); r != GOTO_OK) return r;
		if (kind == GOTO_KIND_ITEM) return Api_SelectSource(key, sourceKey);
		if (int32_t r = CheckTrackedTargetKey(kind, text); r != GOTO_OK) return r;
		if (!Instance().IsTracked(kind, text)) return GOTO_NOT_TRACKED;
		Command command;
		command.type      = CommandType::Select;
		command.kind      = kind;
		command.itemKey   = text;
		command.sourceKey = sourceKey;
		return Instance().Submit(command);
	}

	// ---- version 3: the search list -------------------------------------------

	/// One browse row prepared for matching, in the window's order.
	struct CachedRow
	{
		uint32_t    kind = GOTO_KIND_ITEM;
		std::string key;
		std::string name;
		std::string lowerName;
		std::string hint;
		std::string lowerHint;
		uint32_t    iconId        = 0;
		float       nearestMeters = -1.0f;
	};

	// The browse list as of one version, sorted once, so a caller that asks every
	// frame does not sort it again. A place is never a search result.
	std::mutex             g_cacheMutex;
	uint32_t               g_cacheVersion = 0;
	std::vector<CachedRow> g_cacheRows;

	/// Replaces the cached search rows with `browse`, sorted, leaving places out.
	/// @pre g_cacheMutex is held.
	void RebuildCache(const Browse& browse)
	{
		g_cacheRows.clear();
		g_cacheRows.reserve(browse.rows.size());
		for (const BrowseRow& in : browse.rows)
		{
			if (in.kind == GOTO_KIND_PLACE) continue;
			CachedRow row;
			row.kind          = in.kind;
			row.key           = in.key;
			row.name          = in.name.empty() ? in.key : in.name;
			row.lowerName     = GoToItemBrowseMatch::ToLower(row.name);
			row.hint          = GoToItemBrowseMatch::RowHint(row.kind, row.key, in.hint);
			row.lowerHint     = GoToItemBrowseMatch::ToLower(row.hint);
			row.iconId        = in.iconId;
			row.nearestMeters = in.nearestMeters;
			g_cacheRows.push_back(std::move(row));
		}
		GoToItemBrowseMatch::SortRows(g_cacheRows);
		g_cacheVersion = browse.version;
	}

	/// The rows of GoToItem's search list for a query. See GoToItemApi::SearchRows.
	/// A call that passes the state and size checks renews a lease that keeps the browse list being built.
	/// @param outCount Optional. Set to the number of matching rows; 0 on failure.
	/// @return GOTO_OK; a Gate result; GOTO_BAD_ARGUMENT when `elementSize` is smaller than the row
	/// struct and rows would be written; GOTO_FEATURE_OFF when the item catalog is unavailable and no
	/// rows exist; or GOTO_NOT_READY when this call started the list or it is not built yet (ask again
	/// on a later tick).
	int32_t Api_SearchRows(const char* query, uint32_t kindMask, GoToSearchRow* out, uint32_t elementSize, uint32_t capacity,
	                       uint32_t* outCount)
	{
		CallScope scope;
		if (outCount) *outCount = 0;
		if (int32_t r = Gate(); r != GOTO_OK) return r;
		if (out && capacity != 0 && elementSize < sizeof(GoToSearchRow)) return GOTO_BAD_ARGUMENT;

		// Each call keeps the list being built; the first one after a pause only starts it.
		State&                              state     = Instance();
		const bool                          wasWanted = state.RenewBrowseLease();
		const std::shared_ptr<const Browse> browse    = state.GetBrowse();
		if (browse->rows.empty() && GoToItemCatalog::GetState() == GoToItemCatalog::State::Unavailable) return GOTO_FEATURE_OFF;
		if (!wasWanted || browse->version == 0) return GOTO_NOT_READY;

		const std::string                     term     = GoToItemBrowseMatch::ToLower(query ? query : "");
		const std::shared_ptr<const Snapshot> snapshot = state.GetSnapshot();
		const bool                            full     = !state.HasRoom();

		std::lock_guard<std::mutex> lock(g_cacheMutex);
		if (g_cacheVersion != browse->version) RebuildCache(*browse);
		const std::vector<uint32_t> hits  = GoToItemBrowseMatch::RankedHits(g_cacheRows, term, [kindMask](const CachedRow& row)
		                                                                    { return (kindMask & GOTO_KIND_BIT(row.kind)) != 0; });
		const uint32_t              total = CopyOut(out, elementSize, capacity, hits.size(),
		                                            [&](size_t i, GoToSearchRow& record)
		                                            {
										   const CachedRow& row     = g_cacheRows[hits[i]];
										   const ItemView*  tracked = FindTracked(*snapshot, row.kind, row.key);
										   record.kind              = row.kind;
										   record.iconId            = row.iconId;
										   record.nearestMeters     = row.nearestMeters;
										   record.colorRgba         = tracked ? tracked->colorRgba : 0;
										   record.flags =
											   (state.IsTracked(row.kind, row.key) ? GOTO_ROW_TRACKED : 0u) | (full ? GOTO_ROW_FULL : 0u);
										   CopyText(record.key, sizeof(record.key), row.key);
										   CopyText(record.displayName, sizeof(record.displayName), row.name);
										   CopyText(record.hint, sizeof(record.hint), row.hint);
													});
		if (outCount) *outCount = total;
		return GOTO_OK;
	}

	/// The body of AddTargetPick and RemoveTargetPick: the checkbox of a location, through the same
	/// command the window's checkboxes send. The caller holds the CallScope.
	/// @return GOTO_OK, GOTO_NOT_TRACKED, GOTO_BAD_ARGUMENT for source key 0,
	/// GOTO_TRACKED_LIMIT when an added pick would pass the cap, or why the kind or key was refused.
	int32_t SubmitPick(CommandType type, uint32_t kind, const char* key, uint64_t sourceKey)
	{
		std::string text;
		if (int32_t r = ReadTarget(kind, key, text); r != GOTO_OK) return r;
		if (kind != GOTO_KIND_ITEM)
		{
			if (int32_t r = CheckTrackedTargetKey(kind, text); r != GOTO_OK) return r;
		}
		if (!Instance().IsTracked(kind, text)) return GOTO_NOT_TRACKED;
		if (sourceKey == 0) return GOTO_BAD_ARGUMENT;
		Command command;
		command.type      = type;
		command.kind      = kind;
		command.itemKey   = text;
		command.sourceKey = sourceKey;
		return Instance().Submit(command);
	}

	/// Queues ticking one location of a tracked target. See SubmitPick.
	int32_t Api_AddTargetPick(uint32_t kind, const char* key, uint64_t sourceKey)
	{
		CallScope scope;
		return SubmitPick(CommandType::AddPick, kind, key, sourceKey);
	}

	/// Queues unticking one location of a tracked target. See SubmitPick.
	int32_t Api_RemoveTargetPick(uint32_t kind, const char* key, uint64_t sourceKey)
	{
		CallScope scope;
		return SubmitPick(CommandType::RemovePick, kind, key, sourceKey);
	}

	/// Marks a place and tracks it. Reads the caller's struct only up to its `size`.
	/// @param outKey Set to 0, then to the new place's key on success.
	/// @return GOTO_OK, GOTO_BAD_ARGUMENT (null pointers, too small a struct, non-finite position),
	/// GOTO_TRACKED_LIMIT, GOTO_NOT_READY or a Gate result. On the server build a valid call gives
	/// GOTO_UNKNOWN_TARGET.
	/// @note Call from the game thread: a given actor index is bound to its object now.
	int32_t Api_TrackPlace(const GoToPlace* place, uint64_t* outKey)
	{
		CallScope scope;
		if (int32_t r = Gate(); r != GOTO_OK) return r;
		if (!place || !outKey || place->size < kPlaceMinSize) return GOTO_BAD_ARGUMENT;
		if (!std::isfinite(place->x) || !std::isfinite(place->y) || !std::isfinite(place->z)) return GOTO_BAD_ARGUMENT;
		// Read only what the caller's struct holds; the rest stays zero.
		GoToPlace full;
		memset(&full, 0, sizeof(full));
		memcpy(&full, place, place->size < sizeof(full) ? place->size : sizeof(full));
		full.size                                      = sizeof(full);
		full.name[sizeof(full.name) - 1]               = '\0';
		full.iconItemKey[sizeof(full.iconItemKey) - 1] = '\0';
		*outKey                                        = 0;
#if !defined(MODLOADER_SERVER_BUILD)
		// A spot on a machine that makes the caller's item is a click on that machine, except that it never unticks.
		const std::string icon = full.iconItemKey;
		if (!icon.empty() && GoToItemSources::FeatureOn())
			if (const uint64_t machine = GoToItemSources::SourceNear(icon, full.x, full.y, full.z, kMachineReachCm))
			{
				std::string item = GoToItemSources::ProductOf(machine);
				if (item.empty()) item = icon; // a server's machine
				ClickEffect   done   = ClickEffect::Track;
				const int32_t result = Instance().ClickMachine(item, machine, &done, true);
				if (result < 0) return result;
				*outKey = GoToItemPlaces::AddAlias(full.name, item, machine, done);
				return *outKey ? GOTO_OK : GOTO_NOT_READY;
			}
#endif
		return GoToItemPlaces::Track(full, outKey);
	}

	/// Closes a place by the key TrackPlace gave.
	/// @return GOTO_OK, GOTO_UNKNOWN_TARGET when it is not open, or a Gate result.
	int32_t Api_UntrackPlace(uint64_t placeKey)
	{
		CallScope scope;
		if (int32_t r = Gate(); r != GOTO_OK) return r;
		return UntrackPlaceKey(placeKey);
	}

	static_assert(GoToItemState::kMaxTrackers == 64, "the GOTO_TRACKED_LIMIT text below names the cap");

	/// @return A short player-facing text for a GoToResult, "Unknown result" for any other value. It
	/// works while closed or off. The text lives in this DLL, so copy it rather than keep it.
	const char* Api_ResultToString(int32_t result)
	{
		CallScope scope;
		switch (result)
		{
			case GOTO_OK: return "OK";
			case GOTO_ALREADY_TRACKED: return "Already tracked";
			case GOTO_UNKNOWN_ITEM: return "Unknown item";
			case GOTO_NO_LOCATION_YET: return "No machine is known to make this yet";
			case GOTO_FEATURE_OFF: return "Item lookup is off on this game version";
			case GOTO_TRACKED_LIMIT: return "You're tracking 64 already. Untrack one first.";
			case GOTO_NOT_TRACKED: return "Not tracked";
			case GOTO_UNKNOWN_SOURCE: return "That machine does not make this item";
			case GOTO_NOT_READY: return "Not ready yet";
			case GOTO_BAD_ARGUMENT: return "Bad argument";
			case GOTO_UNKNOWN_TARGET: return "Unknown target";
			case GOTO_OFF: return "Turned off right now.";
			default: return "Unknown result";
		}
	}

	const GoToItemApi g_api = {
		sizeof(GoToItemApi),
		GOTOITEM_API_VERSION,
		GoToItemState::kMaxTrackers,
		GOTOITEM_MAX_SOURCES_PER_ITEM,
		&Api_GetChangeCounter,
		&Api_CanTrack,
		&Api_TrackItem,
		&Api_UntrackItem,
		&Api_ClearTracked,
		&Api_IsTracked,
		&Api_ListTracked,
		&Api_ListSources,
		&Api_SelectSource,
		&Api_GetItemColor,
		&Api_SetItemColor,
		&Api_ResultToString,
		&Api_TrackTarget,
		&Api_UntrackTarget,
		&Api_IsTrackedTarget,
		&Api_ListTargets,
		&Api_ListTargetSources,
		&Api_SelectTargetSource,
		&Api_TrackPlace,
		&Api_UntrackPlace,
		&Api_SearchRows,
		&Api_AddTargetPick,
		&Api_RemoveTargetPick,
	};
}

namespace GoToItemApiImpl
{
	/// Stores the probe; any thread may then call it through Gate. See the header.
	void SetFeatureProbe(bool (*anyFeatureOn)())
	{
		g_featureProbe.store(anyFeatureOn, std::memory_order_release);
	}

	/// Opens or closes the table. See the header.
	void SetActive(bool active)
	{
		g_active.store(active, std::memory_order_seq_cst);
	}

	/// Closes the table and polls until no call is inside or `waitMs` passes. See the header.
	bool Close(unsigned waitMs)
	{
		g_active.store(false, std::memory_order_seq_cst);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
		while (g_inFlight.load(std::memory_order_seq_cst) > 0)
		{
			if (std::chrono::steady_clock::now() >= deadline) return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	}
}

/// Serves the table. See the header.
extern "C" __declspec(dllexport) const GoToItemApi* GoToItem_GetApi(uint32_t wantedVersion)
{
	CallScope scope;
	if (wantedVersion == 0 || wantedVersion > GOTOITEM_API_VERSION) return nullptr;
	return g_active.load(std::memory_order_acquire) ? &g_api : nullptr;
}