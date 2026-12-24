#pragma once

// Finds a Mass entity handle in an array of handles without walking the whole
// array every time. Remembers where each handle was found, and that a handle was
// not found, so the map overlay's check of the game's markers stays cheap in a
// large base. Plain numbers only: no UObject is kept. A remembered position is
// compared against the handle again on every use, so a stale one is never
// trusted. Game thread.

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace GoToItemHandleIndex
{
	constexpr int    kRefreshEvery = 64; // samples between full forgets
	constexpr size_t kMaxEntries   = 1024;

	class Cache
	{
	public:
		// Once per sample, with the array's current length. When the length
		// changed (the marker set changed) or after kRefreshEvery samples, forgets
		// the handles that were not found, so they are looked for again. A found
		// position stays: it is checked against the handle on every use. A miss
		// can still go unseen for up to kRefreshEvery samples when one marker is
		// swapped for another with the count unchanged.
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

		// Forgets everything, e.g. when the map is closed.
		void Reset()
		{
			if (m_count == -1 && m_found.empty()) return;
			m_found.clear();
			m_count = -1;
			m_age   = 0;
		}

		// The first position d in [0, count) whose handle (via handleAt(d, &index,
		// &serial)) equals the one asked for, or -1.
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
