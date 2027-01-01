/// @file
/// Places other plugins ask Go to Item to mark (TrackPlace): a fixed point, or an actor followed by its object
/// reference and re-resolved each game tick. A place stays until it is unticked (Untrack) or a session loads. It is
/// never saved. When its actor is gone it stays where the actor was last seen.
/// PlaceBook holds the open places with no game types. gotoitem_places.cpp wires it to the tracked state and the
/// game. The server build compiles the same calls and refuses Track.
/// @note Init, OnSessionLoaded, Tick and Track run on the game thread. Shutdown may also run off it and touches
///   no UObject. The other calls may come from any thread.
#pragma once

#include "gotoitem_state.h"
#include "plugin_go_to_item.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct IPluginSelf;
namespace SDK
{
	class UWorld;
}

namespace GoToItemPlaces
{
	/// One open place, as plain data.
	struct Place
	{
		uint64_t    key = 0;                   ///< identifies the place; never 0 once prepared
		std::string name;                      ///< display name, also the label on its location
		std::string iconItemKey;               ///< item whose icon the place shows; empty for none
		double      x = 0.0, y = 0.0, z = 0.0; ///< world position, cm; follows the actor when there is one
		int32_t     actorIndex  = -1;          ///< object index of the followed actor; -1 for a fixed point
		int32_t     actorSerial = -1;          ///< serial number the caller gave with the index; stored, never checked
	};

	/// Asked for each place that follows an actor (actorIndex >= 0). Fills the actor's position and returns true,
	/// or returns false when the actor does not resolve now. The game code keeps the object reference; the book
	/// never sees a UObject.
	using ActorResolver = std::function<bool(const Place& place, double& x, double& y, double& z)>;

	/// The open places: their keys and the follow-the-actor logic. No game types, so a test drives it with a
	/// stand-in resolver.
	/// @note Thread-safe.
	class PlaceBook
	{
	public:
		/// Starts an empty book. A key is (seed << 32) | counter, and the counter climbs from 1, so a key is never
		/// 0 and never reused.
		/// @param seed Unique per load, so a key a caller kept across a RELOAD is never handed out again. 0 is
		///   taken as 1.
		explicit PlaceBook(uint32_t seed) : m_seed(seed ? seed : 1u) {}

		/// Makes a place and its key without opening it. Call Prepare, submit the Track to the state, then Insert,
		/// so a Track the state refuses leaves nothing in the book.
		/// @param in The caller's place. Its name and icon key are read up to the size of their arrays.
		/// @param out Receives the new place.
		/// @return False, with `out` untouched, only when the key counter is used up.
		bool Prepare(const GoToPlace& in, Place& out)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_counter == 0xFFFFFFFFu) return false;
			out     = Place();
			out.key = (uint64_t(m_seed) << 32) | uint64_t(++m_counter);
			out.name.assign(in.name, strnlen(in.name, sizeof(in.name)));
			out.iconItemKey.assign(in.iconItemKey, strnlen(in.iconItemKey, sizeof(in.iconItemKey)));
			out.x           = in.x;
			out.y           = in.y;
			out.z           = in.z;
			out.actorIndex  = in.actorIndex;
			out.actorSerial = in.actorSerial;
			return true;
		}

		/// Opens a place made by Prepare. Does nothing when its key is already open.
		void Insert(const Place& place)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_places.emplace(place.key, place);
		}

		/// Prepare and Insert in one step.
		/// @return The new key, or 0 when the key counter is used up.
		uint64_t Add(const GoToPlace& in)
		{
			Place p;
			if (!Prepare(in, p)) return 0;
			Insert(p);
			return p.key;
		}

		/// Closes one place.
		/// @return False when there is no such place (GoToItem's GOTO_UNKNOWN_TARGET).
		bool Remove(uint64_t key)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_places.erase(key) != 0;
		}

		/// Closes every place. The counter keeps climbing, so the old keys are not handed out again.
		/// @param closed When given, the closed keys are appended to it.
		void Clear(std::vector<uint64_t>* closed = nullptr)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (closed)
				for (const auto& kv : m_places)
					closed->push_back(kv.first);
			m_places.clear();
		}

		/// True when the key is an open place.
		bool Known(uint64_t key) const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_places.count(key) != 0;
		}

		/// Copies one open place.
		/// @return False, with `out` untouched, when the key is not open.
		bool Get(uint64_t key, Place& out) const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto                        it = m_places.find(key);
			if (it == m_places.end()) return false;
			out = it->second;
			return true;
		}

		/// Number of open places.
		size_t Count() const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_places.size();
		}

		/// One game tick. A place that follows an actor takes the actor's position while it resolves. The game
		/// destroys and respawns machine actors as the camera moves, so a place that does not resolve keeps its
		/// last position and is asked again next tick. Nothing closes here.
		/// @param resolve Runs under the book's lock, so it must not call back into the book. An empty function
		///   does nothing.
		void Update(const ActorResolver& resolve)
		{
			if (!resolve) return;
			std::lock_guard<std::mutex> lock(m_mutex);
			for (auto& kv : m_places)
			{
				Place& p = kv.second;
				double x = 0.0, y = 0.0, z = 0.0;
				if (p.actorIndex >= 0 && resolve(p, x, y, z))
				{
					p.x = x;
					p.y = y;
					p.z = z;
				}
			}
		}

		/// The place's one location, labelled with its name.
		/// @param out Cleared first; left empty when the place is not open.
		void CopySources(uint64_t key, std::vector<GoToItemState::SourceData>& out) const
		{
			out.clear();
			Place p;
			if (!Get(key, p)) return;
			GoToItemState::SourceData s;
			s.key  = p.key;
			s.x    = p.x;
			s.y    = p.y;
			s.z    = p.z;
			s.name = p.name;
			out.push_back(std::move(s));
		}

	private:
		mutable std::mutex                  m_mutex;
		std::unordered_map<uint64_t, Place> m_places;
		uint32_t                            m_seed;
		uint32_t                            m_counter = 0;
	};

	/// The keys TrackPlace gave for clicks on machines: each stands for one machine's tick on one item.
	/// @note Thread-safe.
	class AliasBook
	{
	public:
		/// What a key stands for.
		struct Alias
		{
			std::string itemKey;
			uint64_t    machineKey = 0;
		};

		/// The key of this item at this machine: the one given before, else one from `newKey`.
		/// @param newKey Returns an unused place key, or 0 when there is none.
		/// @return The key, or 0 when `newKey` has none.
		uint64_t Add(const std::string& itemKey, uint64_t machineKey, const std::function<uint64_t()>& newKey)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			for (const auto& kv : m_aliases)
				if (kv.second.machineKey == machineKey && kv.second.itemKey == itemKey) return kv.first;
			const uint64_t key = newKey();
			if (key) m_aliases.emplace(key, Alias{ itemKey, machineKey });
			return key;
		}

		/// @return False, with `out` untouched, when the key is not an alias.
		bool Find(uint64_t key, Alias& out) const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto                        it = m_aliases.find(key);
			if (it == m_aliases.end()) return false;
			out = it->second;
			return true;
		}

		/// Forgets every alias.
		void Clear()
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_aliases.clear();
		}

	private:
		mutable std::mutex                  m_mutex;
		std::unordered_map<uint64_t, Alias> m_aliases;
	};

	/// The seed for the next load: one more than the seed the process kept.
	/// @param previous The kept seed as decimal text. Only its leading digits are read; null or no digits counts as
	///   none yet.
	/// @return Never 0. Starts again at 1 when the kept value has reached the 32-bit limit.
	inline uint32_t NextSeed(const char* previous)
	{
		uint64_t value = 0;
		for (const char* c = previous; c && *c >= '0' && *c <= '9' && value <= 0xFFFFFFFFull; ++c)
			value = value * 10 + uint64_t(*c - '0');
		if (value >= 0xFFFFFFFFull) return 1u;
		return static_cast<uint32_t>(value + 1);
	}

	/// Reads a place key from its decimal text, which is the target key of a GOTO_KIND_PLACE target.
	/// @return False, with `out` untouched, when the text is not a plain decimal uint64.
	inline bool ParseKey(const std::string& text, uint64_t& out)
	{
		if (text.empty() || text.size() > 20) return false;
		uint64_t v = 0;
		for (char c : text)
		{
			if (c < '0' || c > '9') return false;
			const uint64_t digit = uint64_t(c - '0');
			if (v > (UINT64_MAX - digit) / 10) return false;
			v = v * 10 + digit;
		}
		out = v;
		return true;
	}

	/// Keeps `self` for the icon lookups until Shutdown.
	/// @note Game thread.
	void Init(IPluginSelf* self);
	/// Closes every place, tells the state, and drops the actor references.
	/// @param onGameThread False at process exit or an off-thread unload, when no UObject may be touched.
	void Shutdown(IPluginSelf* self, bool onGameThread);

	/// A save finished loading: closes every place.
	/// @note Game thread.
	void OnSessionLoaded();

	/// Moves each place that follows an actor to where the actor is now. Does nothing without a world, or in the
	/// server build.
	/// @param deltaSeconds Not used.
	/// @note Game thread only.
	void Tick(SDK::UWorld* world, float deltaSeconds);

	/// Marks a place and adds it to the tracked list. An actor index is bound to its object now; an index that is
	/// not a live actor leaves a fixed point at the given coordinates.
	/// @param place A full GoToPlace: the API has already read it up to the caller's size and zero-filled the rest.
	/// @param outKey When not null, receives the new place's key, or 0 on failure.
	/// @return A GoToResult, negative on failure: GOTO_TRACKED_LIMIT when the tracked list is full, GOTO_NOT_READY
	///   when the key counter is used up, GOTO_UNKNOWN_TARGET in the server build, or whatever the state refuses
	///   the Track with.
	/// @note Game thread only.
	int32_t Track(const GoToPlace& place, uint64_t* outKey);

	/// Closes one place by its key and removes it from the tracked list.
	/// @return GOTO_OK, or GOTO_UNKNOWN_TARGET when the place is not open.
	int32_t Untrack(uint64_t placeKey);

	/// The place key for a click on a machine that TrackPlace routed to the item, and its log line. The same item
	/// at the same machine gives the same key; every other machine its own. Dropped when a session loads.
	/// @param name The caller's name for the spot, for the log.
	/// @return The key, or 0 when the key counter is used up.
	uint64_t AddAlias(const std::string& name, const std::string& itemKey, uint64_t machineKey,
	                  GoToItemState::ClickEffect done);

	/// @return False, with `out` untouched, when the key is not one AddAlias gave since the last session load.
	bool FindAlias(uint64_t placeKey, AliasBook::Alias& out);

	/// True when the decimal key is an open place.
	bool Known(const std::string& key);

	/// The place's one location.
	/// @param out Cleared first; left empty when the place is not open.
	void CopySources(const std::string& key, std::vector<GoToItemState::SourceData>& out);

	/// The place's name, or an empty string when it is not open.
	std::string DisplayName(const std::string& key);
	/// The loader's image id for the place's icon.
	/// @return 0 when the place is not open, has no icon item, or the loader has no image for it.
	uint32_t IconId(const std::string& key);
}
