#pragma once

// Places other plugins ask us to mark (TrackPlace): a fixed point, or an actor
// followed by its object reference, re-resolved each game tick. A place closes
// when the player arrives, when its actor is gone, on Untrack and on a session
// load; it is never saved. Client build only; the server build compiles the same
// calls and refuses Track. Game thread: Init, Shutdown, OnSessionLoaded, Tick. Any
// thread: the rest, which read the list Tick keeps.

#include "gotoitem_state.h"
#include "plugin_go_to_item.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct IPluginSelf;
namespace SDK { class UWorld; }

namespace GoToItemPlaces
{
	// One open place, as plain data.
	struct Place
	{
		uint64_t    key = 0;
		std::string name;
		std::string iconItemKey;
		double      x = 0.0, y = 0.0, z = 0.0;   // world position, cm; follows the actor when there is one
		int32_t     actorIndex = -1;
		int32_t     actorSerial = -1;
	};

	// The player's pawn position, cm; valid false when there is no pawn this tick.
	struct PlayerPos
	{
		bool   valid = false;
		double x = 0.0, y = 0.0, z = 0.0;
	};

	// Asked for each place that follows an actor (actorIndex >= 0). Returns false
	// when the actor is gone, else its position. The game code keeps the object
	// reference; the book never sees a UObject.
	using ActorResolver = std::function<bool(const Place& place, double& x, double& y, double& z)>;

	// The open places: keys, arrival and actor-gone logic. No game types, so a test
	// drives it with a stand-in resolver. Thread-safe.
	class PlaceBook
	{
	public:
		// A key is (seed << 32) | counter. The caller seeds it with something unique
		// per load (so a key a caller kept across a RELOAD is never handed out again)
		// and the counter climbs from 1, so a key is never 0 and never reused.
		explicit PlaceBook(uint32_t seed) : m_seed(seed ? seed : 1u) {}

		// Makes the place and its key, not yet open; false only when the counter is used
		// up. Prepare, submit the Track to the state, then Insert, so the state holds the
		// key before an arrival can close it.
		bool Prepare(const GoToPlace& in, Place& out)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_counter == 0xFFFFFFFFu)
				return false;
			out = Place();
			out.key = (uint64_t(m_seed) << 32) | uint64_t(++m_counter);
			out.name.assign(in.name, strnlen(in.name, sizeof(in.name)));
			out.iconItemKey.assign(in.iconItemKey, strnlen(in.iconItemKey, sizeof(in.iconItemKey)));
			out.x = in.x;
			out.y = in.y;
			out.z = in.z;
			out.actorIndex = in.actorIndex;
			out.actorSerial = in.actorSerial;
			return true;
		}

		void Insert(const Place& place)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_places.emplace(place.key, place);
		}

		// Prepare and Insert in one step; 0 only when the counter is used up.
		uint64_t Add(const GoToPlace& in)
		{
			Place p;
			if (!Prepare(in, p))
				return 0;
			Insert(p);
			return p.key;
		}

		// False when there is no such place (GoToItem's GOTO_UNKNOWN_TARGET).
		bool Remove(uint64_t key)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_places.erase(key) != 0;
		}

		// Closes every place; the keys it had go to `closed` when given. The counter
		// keeps climbing, so those keys are not handed out again.
		void Clear(std::vector<uint64_t>* closed = nullptr)
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (closed)
				for (const auto& kv : m_places)
					closed->push_back(kv.first);
			m_places.clear();
		}

		bool Known(uint64_t key) const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_places.count(key) != 0;
		}

		bool Get(uint64_t key, Place& out) const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			auto it = m_places.find(key);
			if (it == m_places.end())
				return false;
			out = it->second;
			return true;
		}

		size_t Count() const
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			return m_places.size();
		}

		// One game tick. A place that follows an actor takes the actor's position, and
		// closes when the actor is gone. Any place closes when the player is within
		// GOTO_PLACE_ARRIVE_METERS of it on the ground plane (the pawn; height is ignored,
		// so a place at z = 0 can be reached). The closed keys are removed
		// here and returned.
		std::vector<uint64_t> Update(const ActorResolver& resolve, const PlayerPos& player)
		{
			std::vector<uint64_t> closed;
			std::lock_guard<std::mutex> lock(m_mutex);
			constexpr double kArriveCm = double(GOTO_PLACE_ARRIVE_METERS) * 100.0;
			for (auto it = m_places.begin(); it != m_places.end();)
			{
				Place& p = it->second;
				bool close = false;
				if (p.actorIndex >= 0)
				{
					double x = 0.0, y = 0.0, z = 0.0;
					if (resolve && resolve(p, x, y, z))
					{
						p.x = x;
						p.y = y;
						p.z = z;
					}
					else
						close = true;
				}
				if (!close && player.valid)
				{
					const double dx = p.x - player.x, dy = p.y - player.y;
					close = std::sqrt(dx * dx + dy * dy) <= kArriveCm;
				}
				if (close)
				{
					closed.push_back(it->first);
					it = m_places.erase(it);
				}
				else
					++it;
			}
			return closed;
		}

		// The place's one location, labelled with its name; empty when not open.
		void CopySources(uint64_t key, std::vector<GoToItemState::SourceData>& out) const
		{
			out.clear();
			Place p;
			if (!Get(key, p))
				return;
			GoToItemState::SourceData s;
			s.key = p.key;
			s.x = p.x;
			s.y = p.y;
			s.z = p.z;
			s.name = p.name;
			out.push_back(std::move(s));
		}

	private:
		mutable std::mutex                 m_mutex;
		std::unordered_map<uint64_t, Place> m_places;
		uint32_t                           m_seed;
		uint32_t                           m_counter = 0;
	};

	// The seed for the next load from the counter the process kept (text of a decimal,
	// null or malformed = none yet): one more, never 0.
	inline uint32_t NextSeed(const char* previous)
	{
		uint64_t value = 0;
		for (const char* c = previous; c && *c >= '0' && *c <= '9' && value <= 0xFFFFFFFFull; ++c)
			value = value * 10 + uint64_t(*c - '0');
		if (value >= 0xFFFFFFFFull)
			return 1u;
		return static_cast<uint32_t>(value + 1);
	}

	// A key's decimal text, the key of its GOTO_KIND_PLACE target; false when the
	// text is not a plain decimal uint64.
	inline bool ParseKey(const std::string& text, uint64_t& out)
	{
		if (text.empty() || text.size() > 20)
			return false;
		uint64_t v = 0;
		for (char c : text)
		{
			if (c < '0' || c > '9')
				return false;
			const uint64_t digit = uint64_t(c - '0');
			if (v > (UINT64_MAX - digit) / 10)
				return false;
			v = v * 10 + digit;
		}
		out = v;
		return true;
	}

	void Init(IPluginSelf* self);
	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(IPluginSelf* self, bool onGameThread);

	// A save finished loading: close every place.
	void OnSessionLoaded();

	void Tick(SDK::UWorld* world, float deltaSeconds);

	// Mark a place. `place` is a full GoToPlace here (the API has already read it up
	// to the caller's size and zero-filled the rest). *outKey is the new place's key.
	// A GoToResult (GOTO_TRACKED_LIMIT when the tracked list is full, GOTO_NOT_READY
	// when the key counter is used up). Game thread: an actor index is bound to its
	// object now.
	int32_t Track(const GoToPlace& place, uint64_t* outKey);

	// Close one place by its key. A GoToResult (GOTO_UNKNOWN_TARGET when it is not open).
	int32_t Untrack(uint64_t placeKey);

	// True when the decimal key is an open place.
	bool Known(const std::string& key);

	// The place's one location; empty when it is not open.
	void CopySources(const std::string& key, std::vector<GoToItemState::SourceData>& out);

	// Display name and icon of one place; "" and 0 when unknown.
	std::string DisplayName(const std::string& key);
	uint32_t IconId(const std::string& key);
}
