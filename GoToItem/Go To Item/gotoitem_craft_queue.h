#pragma once

/// @file
/// The crafts the game signalled and the tick has yet to look at. The craft hook
/// may run on any thread, so it only writes an entity handle here; everything
/// that reads the game happens when the tick drains the queue. Also holds the
/// filter the hook uses to pick out its signal name. Plain data, no SDK or
/// UObject types, so it can be unit-tested outside the game.

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace GoToItemSources
{
	/// A crafter that signalled a finished craft. index and serial are the two
	/// halves of its entity handle. The world key is the world's address as a plain
	/// number, only compared with the tick's world, never read through.
	struct CraftEvent
	{
		uint32_t  index    = 0;
		uint32_t  serial   = 0;
		uintptr_t worldKey = 0;

		bool operator==(const CraftEvent& other) const
		{
			return index == other.index && serial == other.serial && worldKey == other.worldKey;
		}
	};

	/// A fixed-size ring of finished crafts, safe to use from any thread.
	class CraftQueue
	{
	public:
		/// A busy base finishes a few hundred crafts between two ticks at most; more
		/// than this is dropped, newest first.
		static constexpr size_t kCapacity = 256;

		/// Adds a finished craft. An event equal to one already waiting is not added
		/// again (the crafter is read once per tick however many crafts it
		/// finished), which counts as success.
		///
		/// @return false when the queue is full and the event was dropped.
		/// @note Any thread. Takes the lock and scans the waiting events.
		bool Push(uint32_t index, uint32_t serial, uintptr_t worldKey)
		{
			const CraftEvent            event{ index, serial, worldKey };
			std::lock_guard<std::mutex> lock(m_mutex);
			for (size_t i = 0; i < m_count; ++i)
			{
				if (m_events[(m_head + i) % kCapacity] == event) return true;
			}
			if (m_count == kCapacity) return false;
			m_events[(m_head + m_count) % kCapacity] = event;
			++m_count;
			return true;
		}

		/// Hands the oldest events to fn, at most maxCount of them, and removes them.
		/// fn takes a const CraftEvent& and runs on the calling thread outside the
		/// lock, so it may call Push.
		///
		/// @return how many events were handed over.
		template <typename Fn>
		size_t Drain(size_t maxCount, Fn&& fn)
		{
			std::vector<CraftEvent> taken;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				const size_t                count = m_count < maxCount ? m_count : maxCount;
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

		/// Drops every waiting event.
		void Clear()
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_head  = 0;
			m_count = 0;
		}

	private:
		std::mutex                        m_mutex;
		std::array<CraftEvent, kCapacity> m_events{};
		size_t                            m_head  = 0;
		size_t                            m_count = 0;
	};

	/// Tells the one signal name the hook wants from the rest by its 64-bit FName
	/// (comparison index and number), so a signal costs a few integer compares and
	/// no string. The engine has no name-from-string call here, so the name is
	/// learned from its text the first time it is seen, and each other name is
	/// remembered as not wanted the first time it is seen. Only a name not met
	/// before pays for the text. Any thread; a lost race only costs one extra text
	/// check.
	class SignalNameFilter
	{
	public:
		/// How many unwanted names are remembered. Names past this pay for the text
		/// check every time.
		static constexpr size_t kMaxRejected = 128;

		/// @param name the 64-bit FName; 0 never matches.
		/// @param isWanted gives the answer from the name's text and is called only
		/// for a name not remembered yet.
		/// @return true when the name is the wanted one.
		template <class IsWanted>
		bool Matches(uint64_t name, IsWanted&& isWanted)
		{
			if (name == 0) return false;
			if (name == m_wanted.load(std::memory_order_relaxed)) return true;
			const size_t count = std::min<size_t>(m_rejectedCount.load(std::memory_order_acquire), kMaxRejected);
			for (size_t i = 0; i < count; ++i)
				if (m_rejected[i].load(std::memory_order_relaxed) == name) return false;

			if (isWanted())
			{
				m_wanted.store(name, std::memory_order_relaxed);
				return true;
			}
			const size_t slot = m_rejectedCount.fetch_add(1, std::memory_order_acq_rel);
			if (slot < kMaxRejected) m_rejected[slot].store(name, std::memory_order_relaxed);
			return false;
		}

	private:
		std::atomic<uint64_t>                           m_wanted{ 0 };
		std::atomic<size_t>                             m_rejectedCount{ 0 };
		std::array<std::atomic<uint64_t>, kMaxRejected> m_rejected{};
	};
}
