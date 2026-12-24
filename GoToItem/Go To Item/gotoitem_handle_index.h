#pragma once

/// @file
/// A remembered-position lookup of a Mass entity handle in an array of handles, so that the map overlay's check of the game's
/// building markers does not search the whole array for every widget on every tick.
///
/// It holds plain numbers only, no UObject pointer: the caller reads the array through a callback. A remembered position is
/// compared against the handle again on every use, so a stale one is never trusted. A remembered "not found" is trusted until
/// Begin() forgets it. Used by MapOverlay (gotoitem_map_overlay.h). Game thread.

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace GoToItemHandleIndex
{
	/// Samples after which Begin() forgets the handles that were not found even though the length is unchanged.
	/// kMaxEntries: remembered handles above which Begin() drops them all.
	constexpr int    kRefreshEvery = 64; // samples between full forgets
	constexpr size_t kMaxEntries   = 1024;

	/// Remembers where each handle was found, or that it was not. Not thread safe: game thread only.
	class Cache
	{
	public:
		/// Call once per sample, before Find().
		///
		/// A found position is kept, because Find() checks it against the handle again. Handles that were not found are forgotten
		/// when the length changed (the marker set changed) or after kRefreshEvery samples, so they are looked for again. A marker
		/// swapped for another with the count unchanged can therefore stay unseen for up to kRefreshEvery samples. Once more than
		/// kMaxEntries handles are remembered, everything is dropped.
		/// @param count the array's current length
		void Begin(int32_t count)
		{
			if (m_found.size() > kMaxEntries)
			{
				m_found.clear();
			}
			else if (count != m_count || ++m_age >= kRefreshEvery)
			{
				for (auto it = m_found.begin(); it != m_found.end();)
					it = it->second < 0 ? m_found.erase(it) : std::next(it);
			}
			else
			{
				return;
			}
			m_count = count;
			m_age   = 0;
		}

		/// Forgets every handle and the last length, e.g. when the map is closed.
		void Reset()
		{
			if (m_count == -1 && m_found.empty()) return;
			m_found.clear();
			m_count = -1;
			m_age   = 0;
		}

		/// Finds a handle in the array, from its remembered position when that still holds it, else by scanning.
		/// @param index the handle's index
		/// @param serial the handle's serial number
		/// @param count the array's current length
		/// @param handleAt called as handleAt(d, &index, &serial) for d in [0, count); returns false when element d has no handle
		/// @return the first position whose handle equals the one asked for, or -1 (which is also remembered until Begin() forgets it)
		/// @pre Begin() was called for this sample
		template <class HandleAt>
		int32_t Find(int32_t index, int32_t serial, int32_t count, HandleAt&& handleAt)
		{
			const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(index)) << 32) | static_cast<uint32_t>(serial);
			const auto     it  = m_found.find(key);
			if (it != m_found.end())
			{
				const int32_t at = it->second;
				if (at < 0) return -1;
				if (at < count && Matches(at, index, serial, handleAt)) return at;
			}

			int32_t found = -1;
			for (int32_t d = 0; d < count; ++d)
			{
				if (Matches(d, index, serial, handleAt))
				{
					found = d;
					break;
				}
			}
			m_found[key] = found;
			return found;
		}

	private:
		/// @return true when element d has a handle and it equals (index, serial)
		template <class HandleAt>
		static bool Matches(int32_t d, int32_t index, int32_t serial, HandleAt& handleAt)
		{
			int32_t i = 0;
			int32_t s = 0;
			return handleAt(d, &i, &s) && i == index && s == serial;
		}

		std::unordered_map<uint64_t, int32_t> m_found;
		int32_t                               m_count = -1;
		int                                   m_age   = 0;
	};
}
