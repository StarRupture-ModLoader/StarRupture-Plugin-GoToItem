#pragma once

/// @file
/// The cache behind GoToItemSources: which machines make which item, where each
/// machine is, and the base cores that name them. Plain data, no SDK or UObject
/// types, so the logic can be unit-tested outside the game. Not thread-safe: the
/// owner holds a lock around every call.

#include "gotoitem_names.h"
#include "gotoitem_state.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace GoToItemSources
{
	/// A Mass entity's key, packed as (SerialNumber << 32) | Index. A machine's key is
	/// what a source is told apart by; a base core's is the same value Production
	/// Viewer calls baseKey, so the two plugins agree on a base. 0 is never a real
	/// entity (index 0 is Mass's reserved invalid slot).
	inline uint64_t PackHandle(uint32_t index, uint32_t serialNumber)
	{
		return (static_cast<uint64_t>(serialNumber) << 32) | index;
	}

	/// @return the index half of a PackHandle key.
	inline uint32_t HandleIndex(uint64_t key)
	{
		return static_cast<uint32_t>(key & 0xFFFFFFFFu);
	}
	/// @return the serial number half of a PackHandle key.
	inline uint32_t HandleSerial(uint64_t key)
	{
		return static_cast<uint32_t>(key >> 32);
	}

	/// One item with its sources: what the multiplayer layer sends, and what a list
	/// reads to find the nearest source of every item.
	struct LocalItemSources
	{
		std::string                            itemKey;
		std::vector<GoToItemState::SourceData> sources;
	};

	/// Distance from a point to the nearest source.
	///
	/// @param x,y,z the point, in world units (cm).
	/// @return metres, or -1 when there is no source.
	inline float NearestMeters(const std::vector<GoToItemState::SourceData>& sources, double x, double y, double z)
	{
		double best = -1.0;
		for (const GoToItemState::SourceData& source : sources)
		{
			const double dx = source.x - x, dy = source.y - y, dz = source.z - z;
			const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
			if (best < 0.0 || distance < best) best = distance;
		}
		return best < 0.0 ? -1.0f : static_cast<float>(best / 100.0);
	}

	/// Whether the base core query's elements have the layout the shared-reference
	/// release was written for: an FCrGridEntityHandle of 0x18 bytes, its entity
	/// handle (8 bytes) at 0x0 and its TSharedPtr (object and controller, 0x10
	/// bytes) at 0x8. Builds 127004, 129402 and 130045 all do. Any other layout
	/// means the controller cannot be told from other memory, so the query is not
	/// made. The values come from the loader's map after Resolve.
	inline bool GridHandleLayoutPinned(uint32_t elementSize, int32_t handleOffset, uint32_t handleSize, int32_t dataOffset,
	                                   uint32_t dataSize)
	{
		return elementSize == 0x18 && handleOffset == 0x0 && handleSize == 0x8 && dataOffset == 0x8 && dataSize == 0x10;
	}

	/// Tells a part when its on/off state changes. Feed it the
	/// current state once per tick; it answers with the change, if any. A part
	/// starts as on, so only a return after being off asks for a resync.
	class OnOffEdge
	{
	public:
		enum class Change
		{
			None,
			TurnedOff,
			TurnedOn
		};

		/// @return how the state differs from the last call, and remembers it.
		Change Update(bool on)
		{
			if (on == m_on) return Change::None;
			m_on = on;
			return on ? Change::TurnedOn : Change::TurnedOff;
		}

	private:
		bool m_on = true;
	};

	/// When the plugin as a whole should resync after being off: once, on the first
	/// tick that is on and has a game world loaded. A return while no world is
	/// loaded waits for one, since there is nothing to resync before.
	class ResyncGate
	{
	public:
		/// Feed it once per tick.
		///
		/// @return true once, on the tick the resync should run.
		bool Update(bool on, bool inWorld)
		{
			if (m_edge.Update(on) == OnOffEdge::Change::TurnedOn) m_pending = true;
			if (!on || !inWorld || !m_pending) return false;
			m_pending = false;
			return true;
		}

	private:
		OnOffEdge m_edge;
		bool      m_pending = false;
	};

	/// What a machine is called in a list: its station name, then the base's name
	/// when the player gave the base one. Either part may be missing; the base's
	/// name alone stands in when the station is not known, and "Machine" when
	/// neither is, so a source is never left without a name.
	inline std::string MachineLabel(const std::string& station, const std::string& baseName)
	{
		if (station.empty()) return baseName.empty() ? std::string("Machine") : baseName;
		return baseName.empty() ? station : station + ", " + baseName;
	}

	/// What a Cargo Receiver is called in a list, in front of its base's name.
	inline const char* const kReceiverName = "Cargo Receiver";

	/// The next machines of a pass over the crafters: at most max of them from the
	/// front of the pending list, in order, removed from it.
	inline std::vector<uint64_t> TakeSlice(std::vector<uint64_t>& pending, size_t max)
	{
		const size_t          count = (std::min)(max, pending.size());
		std::vector<uint64_t> slice(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(count));
		pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(count));
		return slice;
	}

	/// How a recipe's station is written, by recipe id; empty when not known (yet).
	using StationLookup = std::string (*)(const std::string& recipeId);

	/// The sources this process found, and the ones the server reported.
	class SourceStore
	{
	public:
		/// The lookup is asked when a list is built, not when a craft is noted, so a
		/// craft that finished before the station text was ready still gets it.
		///
		/// @param stationOf may be null, which leaves station names out.
		explicit SourceStore(StationLookup stationOf = nullptr) : m_stationOf(stationOf) {}

		/// A base core: only what names its machines. An empty name means the player
		/// gave it none.
		struct Base
		{
			double      x = 0.0, y = 0.0, z = 0.0;
			std::string name;
		};

		/// A machine that is a source, from a finished craft or from what it makes or
		/// holds: its own place, and the base core that names it (0 when that core is
		/// gone).
		struct Machine
		{
			double   x = 0.0, y = 0.0, z = 0.0;
			uint64_t baseKey = 0;
		};

		/// A Cargo Receiver as the game's package list names it: the item it is set to
		/// receive, its place, and the base cores around it.
		struct ReceiverNote
		{
			uint64_t              key = 0;
			std::string           itemKey;
			double                x = 0.0, y = 0.0, z = 0.0;
			std::vector<uint64_t> baseKeys;
		};

		/// A Cargo Receiver kept as a source: its own place, and the base core that
		/// names it (0 when none is known).
		struct Receiver
		{
			double   x = 0.0, y = 0.0, z = 0.0;
			uint64_t baseKey = 0;
		};

		/// Adds or updates a base core this process resolved, with where it is and what
		/// the player called it ("" when nothing). A key of 0 is ignored.
		///
		/// @param nameKnown false when the name could not be read: a base already
		/// known keeps the name it has.
		void SetBase(uint64_t baseKey, double x, double y, double z, const std::string& name, bool nameKnown = true)
		{
			if (baseKey == 0) return;
			Base& base = m_bases[baseKey];
			base.x     = x;
			base.y     = y;
			base.z     = z;
			if (nameKnown) base.name = name;
		}

		/// A craft of the item finished in the machine at (x, y, z), inside the given
		/// base cores. The nearest known one names it. The recipe id says what it
		/// crafted, and so what it is called.
		///
		/// @return false, and nothing recorded, when the item key is empty, the
		/// machine key is 0 or no given base core is known.
		bool NoteCraft(const std::string& itemKey, uint64_t machineKey, double x, double y, double z, const std::string& recipeId,
		               const std::vector<uint64_t>& baseKeys)
		{
			if (itemKey.empty() || machineKey == 0) return false;

			const uint64_t nearest = NearestBase(baseKeys, x, y, z);
			if (nearest == 0) return false;

			Machine& machine                    = m_machines[machineKey];
			machine.x                           = x;
			machine.y                           = y;
			machine.z                           = z;
			machine.baseKey                     = nearest;
			m_itemMachines[itemKey][machineKey] = recipeId;
			return true;
		}

		/// Takes the Cargo Receivers the game lists right now, replacing the last list:
		/// each is a source of the item it is set to receive, so one that is no longer
		/// listed stops being one. A receiver with no item or no key is skipped. The
		/// nearest known base core of those given names it; with none known it is still
		/// a source, just without a base name.
		void SetReceivers(const std::vector<ReceiverNote>& notes)
		{
			m_receivers.clear();
			for (const ReceiverNote& note : notes)
			{
				if (note.itemKey.empty() || note.key == 0) continue;
				Receiver& receiver = m_receivers[note.itemKey][note.key];
				receiver.x         = note.x;
				receiver.y         = note.y;
				receiver.z         = note.z;
				receiver.baseKey   = NearestBase(note.baseKeys, note.x, note.y, note.z);
			}
		}

		/// Records what a machine makes or holds right now, whether it is running, full
		/// or idle: the items its recipe makes and the items in its output. This
		/// replaces the machine's last list, so an item it no longer makes or holds
		/// drops out, and leaves the items it got from a finished craft alone. Empty and
		/// repeated item keys are skipped. The recipe id names the machine's station.
		///
		/// @return false, and nothing changed, when the machine key is 0 or, as for a
		/// craft, no known base core is among those given.
		bool SetStanding(uint64_t machineKey, double x, double y, double z, const std::string& recipeId,
		                 const std::vector<std::string>& itemKeys, const std::vector<uint64_t>& baseKeys)
		{
			if (machineKey == 0) return false;
			const uint64_t nearest = NearestBase(baseKeys, x, y, z);
			if (nearest == 0) return false;

			RemoveStanding(machineKey);
			std::vector<std::string> items;
			for (const std::string& itemKey : itemKeys)
			{
				if (!itemKey.empty() && std::find(items.begin(), items.end(), itemKey) == items.end()) items.push_back(itemKey);
			}
			if (items.empty())
			{
				if (!HasCraft(machineKey)) m_machines.erase(machineKey);
				return true;
			}

			Machine& machine = m_machines[machineKey];
			machine.x        = x;
			machine.y        = y;
			machine.z        = z;
			machine.baseKey  = nearest;
			for (const std::string& itemKey : items)
				m_standingItems[itemKey].insert(machineKey);
			Standing& standing = m_standing[machineKey];
			standing.recipeId  = recipeId;
			standing.items     = std::move(items);
			return true;
		}

		/// Records whether the machine's recipe was read and is empty. Such a machine has no product, whatever it
		/// crafted before.
		void NoteRecipe(uint64_t machineKey, bool empty)
		{
			if (empty)
				m_noRecipe.insert(machineKey);
			else
				m_noRecipe.erase(machineKey);
		}

		/// The machine makes and holds nothing now: its standing list goes, the items it
		/// got from a finished craft stay. Needs no base core.
		void DropStanding(uint64_t machineKey)
		{
			RemoveStanding(machineKey);
			if (!HasCraft(machineKey)) m_machines.erase(machineKey);
		}

		/// Forgets every machine's standing list (the craft-learned items stay).
		void ClearStanding()
		{
			std::vector<uint64_t> keys;
			for (const auto& entry : m_standing)
				keys.push_back(entry.first);
			for (uint64_t key : keys)
			{
				RemoveStanding(key);
				if (!HasCraft(key)) m_machines.erase(key);
			}
			m_noRecipe.clear();
		}

		/// The base core was renamed.
		///
		/// @return false when the base is not known or already has that name.
		bool Rename(uint64_t baseKey, const std::string& name)
		{
			auto it = m_bases.find(baseKey);
			if (it == m_bases.end() || it->second.name == name) return false;
			it->second.name = name;
			return true;
		}

		/// The base core is gone. Its machines and receivers stay sources, with no base
		/// name.
		void DropBase(uint64_t baseKey)
		{
			m_bases.erase(baseKey);
			for (auto& entry : m_machines)
			{
				if (entry.second.baseKey == baseKey) entry.second.baseKey = 0;
			}
			for (auto& item : m_receivers)
			{
				for (auto& entry : item.second)
				{
					if (entry.second.baseKey == baseKey) entry.second.baseKey = 0;
				}
			}
		}

		/// The machine is gone: it stops being a source of every item.
		void DropMachine(uint64_t machineKey)
		{
			m_machines.erase(machineKey);
			m_noRecipe.erase(machineKey);
			RemoveStanding(machineKey);
			for (auto it = m_itemMachines.begin(); it != m_itemMachines.end();)
			{
				it->second.erase(machineKey);
				it = it->second.empty() ? m_itemMachines.erase(it) : std::next(it);
			}
		}

		/// @return the key of every base core, for the sweep to check.
		std::vector<uint64_t> BaseKeys() const
		{
			std::vector<uint64_t> keys;
			keys.reserve(m_bases.size());
			for (const auto& entry : m_bases)
				keys.push_back(entry.first);
			return keys;
		}

		/// @return the key of every machine, for the sweep to check.
		std::vector<uint64_t> MachineKeys() const
		{
			std::vector<uint64_t> keys;
			keys.reserve(m_machines.size());
			for (const auto& entry : m_machines)
				keys.push_back(entry.first);
			return keys;
		}

		/// Stores the sources the server reported for an item, replacing the last
		/// report, and marks them remote. An empty list forgets them.
		void SetRemote(const std::string& itemKey, const std::vector<GoToItemState::SourceData>& sources)
		{
			if (sources.empty())
			{
				m_remote.erase(itemKey);
				return;
			}
			std::vector<GoToItemState::SourceData>& list = m_remote[itemKey];
			list                                         = sources;
			for (GoToItemState::SourceData& source : list)
				source.remote = true;
		}

		/// Gives the item's sources: local ones first, then the remote ones this
		/// process does not already know under the same key.
		///
		/// @param[out] out replaced.
		void CopySources(const std::string& itemKey, std::vector<GoToItemState::SourceData>& out) const
		{
			CopyLocalFor(itemKey, out);

			auto remote = m_remote.find(itemKey);
			if (remote != m_remote.end())
			{
				for (const GoToItemState::SourceData& source : remote->second)
				{
					const bool known =
						std::any_of(out.begin(), out.end(), [&](const GoToItemState::SourceData& have) { return have.key == source.key; });
					if (!known) out.push_back(source);
				}
			}
		}

		/// @return true when CopySources would give at least one source, found without
		/// building the list: a receiver, a local machine that is still known, or any
		/// report from the server (one that repeats a local key adds nothing, but then
		/// the local machine counts).
		bool HasSource(const std::string& itemKey) const
		{
			auto remote = m_remote.find(itemKey);
			if (remote != m_remote.end() && !remote->second.empty()) return true;
			auto receivers = m_receivers.find(itemKey);
			if (receivers != m_receivers.end() && !receivers->second.empty()) return true;
			auto standing = m_standingItems.find(itemKey);
			if (standing != m_standingItems.end() && std::any_of(standing->second.begin(), standing->second.end(),
			                                                     [&](uint64_t key) { return m_machines.find(key) != m_machines.end(); }))
				return true;
			auto local = m_itemMachines.find(itemKey);
			if (local == m_itemMachines.end()) return false;
			return std::any_of(local->second.begin(), local->second.end(),
			                   [&](const auto& entry) { return m_machines.find(entry.first) != m_machines.end(); });
		}

		/// What the machine or receiver makes: its recipe's first item, else the item of a finished craft, else the
		/// item a receiver is set to. Empty for a machine with no recipe that only holds items, and for an unknown key.
		std::string ProductOf(uint64_t key) const
		{
			auto standing = m_standing.find(key);
			if (standing != m_standing.end() && !standing->second.recipeId.empty()) return standing->second.items.front();
			if (!m_noRecipe.count(key))
				for (const auto& item : m_itemMachines)
					if (item.second.count(key)) return item.first;
			for (const auto& item : m_receivers)
				if (item.second.count(key)) return item.first;
			return std::string();
		}

		/// The source of the item nearest the point whose product is that item. A server's source counts when this
		/// process does not know what it makes.
		///
		/// @param maxCm how far the source may be, in world units.
		/// @return its key, or 0 when there is none.
		uint64_t SourceNear(const std::string& itemKey, double x, double y, double z, double maxCm) const
		{
			std::vector<GoToItemState::SourceData> sources;
			CopySources(itemKey, sources);
			uint64_t best        = 0;
			double   bestSquared = maxCm * maxCm;
			for (const GoToItemState::SourceData& source : sources)
			{
				const std::string product = ProductOf(source.key);
				const bool        remote  = product.empty() && source.remote;
				if (!remote && !GoToItem::SameName(product, itemKey)) continue;
				const double dx = source.x - x, dy = source.y - y, dz = source.z - z;
				const double squared = dx * dx + dy * dy + dz * dz;
				if (squared > bestSquared) continue;
				best        = source.key;
				bestSquared = squared;
			}
			return best;
		}

		/// Gives every item this process found a source for itself, with those sources.
		///
		/// @param[out] out replaced, sorted by item key.
		void CopyLocal(std::vector<LocalItemSources>& out) const
		{
			out.clear();
			for (const std::string& itemKey : LocalItemKeys())
			{
				LocalItemSources item;
				item.itemKey = itemKey;
				CopyLocalFor(itemKey, item.sources);
				if (!item.sources.empty()) out.push_back(std::move(item));
			}
		}

		/// Gives every item with at least one known source, local or the server's, each
		/// list as CopySources gives it. One pass over the cache, for a list that wants
		/// the nearest source of every item.
		///
		/// @param[out] out replaced: local items first, then the server-only ones.
		void CopyAll(std::vector<LocalItemSources>& out) const
		{
			out.clear();
			const std::vector<std::string> local = LocalItemKeys();
			for (const std::string& itemKey : local)
				AppendAllFor(itemKey, out);
			for (const auto& entry : m_remote)
			{
				if (!std::binary_search(local.begin(), local.end(), entry.first)) AppendAllFor(entry.first, out);
			}
		}

		/// Forgets everything, the server reports included.
		void Clear()
		{
			m_bases.clear();
			m_machines.clear();
			m_itemMachines.clear();
			m_standing.clear();
			m_standingItems.clear();
			m_noRecipe.clear();
			m_receivers.clear();
			m_remote.clear();
		}

		/// Forgets what this process found. The server reports stay.
		void ClearLocal()
		{
			m_bases.clear();
			m_machines.clear();
			m_itemMachines.clear();
			m_standing.clear();
			m_standingItems.clear();
			m_noRecipe.clear();
			m_receivers.clear();
		}

	private:
		/// What a machine makes or holds now (see SetStanding): the recipe that names its
		/// station, and its items.
		struct Standing
		{
			std::string              recipeId;
			std::vector<std::string> items;
		};

		/// Drops the machine's standing list, leaving its entry in m_machines.
		void RemoveStanding(uint64_t machineKey)
		{
			auto entry = m_standing.find(machineKey);
			if (entry == m_standing.end()) return;
			for (const std::string& itemKey : entry->second.items)
			{
				auto holders = m_standingItems.find(itemKey);
				if (holders == m_standingItems.end()) continue;
				holders->second.erase(machineKey);
				if (holders->second.empty()) m_standingItems.erase(holders);
			}
			m_standing.erase(entry);
		}

		/// @return true when a finished craft made the machine a source of any item.
		bool HasCraft(uint64_t machineKey) const
		{
			return std::any_of(m_itemMachines.begin(), m_itemMachines.end(),
			                   [&](const auto& item) { return item.second.find(machineKey) != item.second.end(); });
		}

		/// @return the nearest known base core of those given to (x, y, z), 0 when none
		/// is known.
		uint64_t NearestBase(const std::vector<uint64_t>& baseKeys, double x, double y, double z) const
		{
			uint64_t nearest        = 0;
			double   nearestSquared = 0.0;
			for (uint64_t baseKey : baseKeys)
			{
				auto base = m_bases.find(baseKey);
				if (base == m_bases.end()) continue;
				const double dx = base->second.x - x, dy = base->second.y - y, dz = base->second.z - z;
				const double squared = dx * dx + dy * dy + dz * dz;
				if (nearest == 0 || squared < nearestSquared)
				{
					nearest        = baseKey;
					nearestSquared = squared;
				}
			}
			return nearest;
		}

		/// @return every item a machine or a receiver is a source of, sorted, once each.
		std::vector<std::string> LocalItemKeys() const
		{
			std::vector<std::string> keys;
			for (const auto& entry : m_itemMachines)
				keys.push_back(entry.first);
			for (const auto& entry : m_standingItems)
				keys.push_back(entry.first);
			for (const auto& entry : m_receivers)
				keys.push_back(entry.first);
			std::sort(keys.begin(), keys.end());
			keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
			return keys;
		}

		/// @return the base's name, empty when it has none or is not known.
		std::string BaseNameOf(uint64_t baseKey) const
		{
			auto base = m_bases.find(baseKey);
			return base != m_bases.end() ? base->second.name : std::string();
		}

		/// Appends the item with its sources to out, unless it has none.
		void AppendAllFor(const std::string& itemKey, std::vector<LocalItemSources>& out) const
		{
			LocalItemSources item;
			item.itemKey = itemKey;
			CopySources(itemKey, item.sources);
			if (!item.sources.empty()) out.push_back(std::move(item));
		}

		/// Replaces out with the local sources of the item: crafting machines, then
		/// machines holding it that are not already listed, then receivers.
		void CopyLocalFor(const std::string& itemKey, std::vector<GoToItemState::SourceData>& out) const
		{
			out.clear();
			auto local = m_itemMachines.find(itemKey);
			if (local != m_itemMachines.end())
			{
				for (const auto& entry : local->second)
				{
					auto machine = m_machines.find(entry.first);
					if (machine == m_machines.end()) continue;
					GoToItemState::SourceData source;
					source.key = entry.first;
					source.x   = machine->second.x;
					source.y   = machine->second.y;
					source.z   = machine->second.z;
					source.name =
						MachineLabel(m_stationOf ? m_stationOf(entry.second) : std::string(), BaseNameOf(machine->second.baseKey));
					out.push_back(std::move(source));
				}
			}

			// One row per machine: a machine a craft already named is not listed twice.
			auto standing = m_standingItems.find(itemKey);
			if (standing != m_standingItems.end())
			{
				for (uint64_t machineKey : standing->second)
				{
					auto machine = m_machines.find(machineKey);
					auto detail  = m_standing.find(machineKey);
					if (machine == m_machines.end() || detail == m_standing.end() ||
					    std::any_of(out.begin(), out.end(), [&](const GoToItemState::SourceData& have) { return have.key == machineKey; }))
						continue;
					GoToItemState::SourceData source;
					source.key  = machineKey;
					source.x    = machine->second.x;
					source.y    = machine->second.y;
					source.z    = machine->second.z;
					source.name = MachineLabel(m_stationOf ? m_stationOf(detail->second.recipeId) : std::string(),
					                           BaseNameOf(machine->second.baseKey));
					out.push_back(std::move(source));
				}
			}

			auto receivers = m_receivers.find(itemKey);
			if (receivers == m_receivers.end()) return;
			for (const auto& entry : receivers->second)
			{
				GoToItemState::SourceData source;
				source.key  = entry.first;
				source.x    = entry.second.x;
				source.y    = entry.second.y;
				source.z    = entry.second.z;
				source.name = MachineLabel(kReceiverName, BaseNameOf(entry.second.baseKey));
				out.push_back(std::move(source));
			}
		}

		StationLookup                         m_stationOf = nullptr;
		std::unordered_map<uint64_t, Base>    m_bases;
		std::unordered_map<uint64_t, Machine> m_machines;
		// Per item, the machines that made it, each with the id of the recipe it crafted.
		std::map<std::string, std::map<uint64_t, std::string>, GoToItem::NameLess> m_itemMachines;
		// Per machine, what it makes or holds now; per item, the machines that do.
		std::unordered_map<uint64_t, Standing>                        m_standing;
		std::unordered_set<uint64_t>                                  m_noRecipe; ///< see NoteRecipe
		std::map<std::string, std::set<uint64_t>, GoToItem::NameLess> m_standingItems;
		// Per item, the Cargo Receivers the game lists as set to receive it.
		std::map<std::string, std::map<uint64_t, Receiver>, GoToItem::NameLess>           m_receivers;
		std::map<std::string, std::vector<GoToItemState::SourceData>, GoToItem::NameLess> m_remote;
	};
}
