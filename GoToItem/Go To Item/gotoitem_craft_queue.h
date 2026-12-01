#pragma once

// The crafts the game signalled and the tick has yet to look at. The craft hook
// may run on any thread, so it only writes an entity handle here; everything
// that reads the game happens when the tick drains the queue. Plain data, no SDK
// or UObject types, so it can be unit-tested outside the game.

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace GoToItemSources
{
	// A crafter that signalled a finished craft. The world key is the world's
	// address as a plain number, only compared with the tick's world, never read
	// through.
	struct CraftEvent
	{
		uint32_t  index = 0;
		uint32_t  serial = 0;
		uintptr_t worldKey = 0;

		bool operator==(const CraftEvent& other) const
		{
			return index == other.index && serial == other.serial && worldKey == other.worldKey;
		}
	};

	class CraftQueue
	{
	public:
		// A busy base finishes a few hundred crafts between two ticks at most; more
		// than this is dropped, newest first.
		static constexpr size_t kCapacity = 256;

		// False when the queue is full and the event was dropped. An event equal to
		// one already waiting is not added again (the crafter is read once per tick
		// however many crafts it finished), which counts as success.
		bool Push(uint32_t index, uint32_t serial, uintptr_t worldKey)
		{
			const CraftEvent event{ index, serial, worldKey };
			std::lock_guard<std::mutex> lock(m_mutex);
			for (size_t i = 0; i < m_count; ++i)
			{
				if (m_events[(m_head + i) % kCapacity] == event)
					return true;
			}
			if (m_count == kCapacity)
				return false;
			m_events[(m_head + m_count) % kCapacity] = event;
			++m_count;
			return true;
		}

		// Hands the oldest events to fn, at most maxCount of them, and removes them.
		// fn runs outside the lock. Returns how many were handed over.
		template <typename Fn>
		size_t Drain(size_t maxCount, Fn&& fn)
		{
			std::vector<CraftEvent> taken;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				const size_t count = m_count < maxCount ? m_count : maxCount;
				taken.reserve(count);
				for (size_t i = 0; i < count; ++i)
					taken.push_back(m_events[(m_head + i) % kCapacity]);
				m_head = (m_head + count) % kCapacity;
				m_count -= count;
			}
			for (const CraftEvent& event : taken)
				fn(event);
			return taken.size();
		}

		void Clear()
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_head = 0;
			m_count = 0;
		}

	private:
		std::mutex m_mutex;
		std::array<CraftEvent, kCapacity> m_events{};
		size_t m_head = 0;
		size_t m_count = 0;
	};
}
