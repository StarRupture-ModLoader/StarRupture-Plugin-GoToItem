/// @file
/// The tracked set behind gotoitem_state.h: the target keys and the Tracked.Targets value, the source lists, the command queue, and the
/// per-tick snapshot and browse list. No SDK types, so it is unit-tested outside the game.

#include "gotoitem_state.h"
#include "gotoitem_names.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace GoToItemState
{
	static const uint32_t kPalette[kPaletteSize] = {
		0xFFE69F00, // orange
		0xFF56B4E9, // sky blue
		0xFF009E73, // bluish green
		0xFFF0E442, // yellow
		0xFF0072B2, // blue
		0xFFD55E00, // vermillion
		0xFFCC79A7, // reddish purple
	};

	uint32_t PaletteColor(int slot)
	{
		return kPalette[((slot % kPaletteSize) + kPaletteSize) % kPaletteSize];
	}

	uint32_t HashKey(const std::string& itemKey)
	{
		uint32_t hash = 2166136261u;
		for (unsigned char c : itemKey)
		{
			hash ^= c;
			hash *= 16777619u;
		}
		return hash;
	}

	State& Instance()
	{
		static State s_state;
		return s_state;
	}

	// ----------------------------------------------------------------------
	// Target keys and the Tracked.Targets value
	// ----------------------------------------------------------------------

	/// @return whether text begins with prefix.
	static bool StartsWith(const std::string& text, const char* prefix)
	{
		return text.rfind(prefix, 0) == 0;
	}

	bool TargetKeyWellFormed(uint32_t kind, const std::string& key)
	{
		if (key.empty() || key.size() >= GOTOITEM_KEY_CHARS) return false;
		for (unsigned char c : key)
		{
			if (c < 0x20 || c == 0x7F || c == ';') return false;
		}
		if (kind == GOTO_KIND_MAP)
		{
			if (key == "pin" || key == "player" || key == "foundable.DeadBody" || key == "foundable.Drone") return true;
			return (StartsWith(key, "building.") && key.size() > 9) || (StartsWith(key, "poi.") && key.size() > 4);
		}
		if (kind == GOTO_KIND_ORE) return StartsWith(key, "ore.") && key.size() > 4;
		return false;
	}

	std::string WorldTag(const std::string& sessionName)
	{
		if (sessionName.empty()) return std::string();
		uint64_t hash = 14695981039346656037ull;
		for (unsigned char c : sessionName)
		{
			hash ^= c;
			hash *= 1099511628211ull;
		}
		static const char kHex[] = "0123456789abcdef";
		std::string       tag(16, '0');
		for (int i = 15; i >= 0; --i, hash >>= 4)
			tag[static_cast<size_t>(i)] = kHex[hash & 0xF];
		return tag;
	}

	bool LoadedWorldTag(WorldRole role, const std::string& sessionName, std::string& tag)
	{
		if (role == WorldRole::Unresolved) return false;
		if (role == WorldRole::Client)
		{
			tag.clear();
			return true;
		}
		if (sessionName.empty()) return false;
		tag = WorldTag(sessionName);
		return true;
	}

	std::string FormatTargets(const std::vector<TargetRef>& targets)
	{
		std::string out;
		std::string current;
		for (const TargetRef& target : targets)
		{
			if (!TargetKeyWellFormed(target.kind, target.key)) continue;
			const std::string world = target.kind == GOTO_KIND_MAP ? target.world : std::string();
			if (world != current)
			{
				if (!out.empty()) out += ';';
				out += "W:";
				out += world;
				current = world;
			}
			if (!out.empty()) out += ';';
			out += std::to_string(target.kind);
			out += ':';
			out += target.key;
		}
		return out;
	}

	void ParseTargets(const char* text, std::vector<TargetRef>& out)
	{
		out.clear();
		if (!text) return;
		const char* p = text;
		std::string world;
		while (*p)
		{
			const char* end = p;
			while (*end && *end != ';')
				++end;
			const std::string part(p, end);
			p = *end ? end + 1 : end;

			const size_t colon = part.find(':');
			if (colon == std::string::npos || colon == 0 || colon > 2) continue;
			if (part[0] == 'W' && colon == 1)
			{
				world = part.substr(2);
				continue;
			}
			uint32_t kind   = 0;
			bool     digits = true;
			for (size_t i = 0; i < colon; ++i)
			{
				if (part[i] < '0' || part[i] > '9')
					digits = false;
				else
					kind = kind * 10 + static_cast<uint32_t>(part[i] - '0');
			}
			TargetRef target;
			target.kind = kind;
			target.key  = part.substr(colon + 1);
			if (kind == GOTO_KIND_MAP) target.world = world;
			if (digits && (kind == GOTO_KIND_MAP || kind == GOTO_KIND_ORE) && TargetKeyWellFormed(kind, target.key))
				out.push_back(std::move(target));
		}
	}

	// ----------------------------------------------------------------------
	// Source lists
	// ----------------------------------------------------------------------

	/// @return whether the pick's key is in the target's source list.
	static bool PickInSources(const ItemView& item, const PickView& pick)
	{
		return std::any_of(item.sources.begin(), item.sources.end(), [&](const SourceView& s) { return s.key == pick.key; });
	}

	void SourcesWithPicks(const ItemView& item, std::vector<SourceView>& out)
	{
		out = item.sources;
		for (const PickView& pick : item.picks)
		{
			if (PickInSources(item, pick)) continue;
			SourceView view;
			view.key            = pick.key;
			view.flags          = GOTO_SOURCE_SELECTED;
			view.x              = pick.x;
			view.y              = pick.y;
			view.z              = pick.z;
			view.distanceMeters = pick.distanceMeters;
			view.name           = pick.name;
			out.push_back(std::move(view));
		}
	}

	size_t SourceCountWithPicks(const ItemView& item)
	{
		size_t count = item.sources.size();
		for (const PickView& pick : item.picks)
		{
			if (!PickInSources(item, pick)) ++count;
		}
		return count;
	}

	void BuildSourceViews(const std::vector<SourceData>& raw, const Camera& camera, const std::vector<uint64_t>& pickKeys,
	                      std::vector<SourceView>& out)
	{
		out.clear();
		out.reserve(raw.size());
		for (const SourceData& src : raw)
		{
			SourceView view;
			view.key             = src.key;
			view.x               = src.x;
			view.y               = src.y;
			view.z               = src.z;
			view.name            = src.name;
			view.outputPerMinute = src.outputPerMinute;
			if (src.remote) view.flags |= GOTO_SOURCE_REMOTE;
			if (camera.valid)
			{
				const double dx = src.x - camera.x, dy = src.y - camera.y, dz = src.z - camera.z;
				view.distanceMeters = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0);
			}
			out.push_back(std::move(view));
		}

		// Nearest first; sources with no distance stay last, in the order given.
		std::stable_sort(out.begin(), out.end(),
		                 [](const SourceView& a, const SourceView& b)
		                 {
							 const bool aKnown = a.distanceMeters >= 0.0f, bKnown = b.distanceMeters >= 0.0f;
							 if (aKnown != bKnown) return aKnown;
							 return aKnown && a.distanceMeters < b.distanceMeters;
						 });

		auto picked = [&](uint64_t key) { return key != 0 && std::find(pickKeys.begin(), pickKeys.end(), key) != pickKeys.end(); };

		// Keep the picks first (the nearest ones when they alone fill the cap), then
		// fill with the nearest of the rest. The order stays nearest first.
		const size_t cap = GOTOITEM_MAX_SOURCES_PER_ITEM;
		if (out.size() > cap)
		{
			std::vector<bool> keep(out.size(), false);
			size_t            kept = 0;
			for (size_t i = 0; i < out.size() && kept < cap; ++i)
			{
				if (picked(out[i].key))
				{
					keep[i] = true;
					++kept;
				}
			}
			for (size_t i = 0; i < out.size() && kept < cap; ++i)
			{
				if (!keep[i])
				{
					keep[i] = true;
					++kept;
				}
			}
			size_t to = 0;
			for (size_t i = 0; i < out.size(); ++i)
			{
				if (keep[i]) out[to++] = std::move(out[i]);
			}
			out.resize(to);
		}

		if (!out.empty()) out[0].flags |= GOTO_SOURCE_NEAREST;
		for (SourceView& view : out)
		{
			if (picked(view.key)) view.flags |= GOTO_SOURCE_SELECTED;
		}
	}

	// ----------------------------------------------------------------------
	// Tracked set
	// ----------------------------------------------------------------------

	State::EntryList::iterator State::FindEntry(EntryList& entries, uint32_t kind, const std::string& key)
	{
		return std::find_if(entries.begin(), entries.end(),
		                    [&](const Entry& e) { return e.kind == kind && GoToItem::SameName(e.itemKey, key); });
	}

	int State::Count(const EntryList& entries)
	{
		int total = 0;
		for (const Entry& e : entries)
			total += e.picks.empty() ? 1 : static_cast<int>(e.picks.size());
		return total;
	}

	// The palette slot with the fewest trackers on it, the item's preferred one on a tie.
	int State::FreeSlot(const EntryList& entries, const std::string& itemKey)
	{
		int used[kPaletteSize] = {};
		for (const Entry& e : entries)
			++used[((e.slot % kPaletteSize) + kPaletteSize) % kPaletteSize];
		const int preferred = static_cast<int>(HashKey(itemKey) % kPaletteSize);
		int       best      = preferred;
		for (int i = 1; i < kPaletteSize; ++i)
		{
			const int slot = (preferred + i) % kPaletteSize;
			if (used[slot] < used[best]) best = slot;
		}
		return best;
	}

	uint32_t State::SeedCounter()
	{
		const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		return static_cast<uint32_t>(ms);
	}

	int32_t State::Apply(Model& model, const Command& command, bool& changed)
	{
		changed            = false;
		EntryList& entries = model.entries;
		auto       find    = [&]() { return FindEntry(entries, command.kind, command.itemKey); };

		switch (command.type)
		{
			case CommandType::Track:
			{
				if (command.itemKey.empty()) return GOTO_BAD_ARGUMENT;
				if (find() != entries.end()) return GOTO_ALREADY_TRACKED;
				if (Count(entries) >= kMaxTrackers) return GOTO_TRACKED_LIMIT;
				Entry entry;
				entry.kind      = command.kind;
				entry.itemKey   = command.itemKey;
				entry.slot      = FreeSlot(entries, command.itemKey);
				entry.fromClick = command.fromClick;
				if (command.kind == GOTO_KIND_MAP) entry.world = command.quiet ? command.world : model.world;
				entries.push_back(std::move(entry));
				changed = true;
				return GOTO_OK;
			}
			case CommandType::Untrack:
			{
				auto it = find();
				if (it == entries.end()) return GOTO_NOT_TRACKED;
				entries.erase(it);
				changed = true;
				return GOTO_OK;
			}
			case CommandType::ClearAll:
			{
				const auto first = std::remove_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.kind == command.kind; });
				changed          = first != entries.end();
				entries.erase(first, entries.end());
				return GOTO_OK;
			}
			case CommandType::Select:
			{
				auto it = find();
				if (it == entries.end()) return GOTO_NOT_TRACKED;
				const bool same =
					command.sourceKey == 0 ? it->picks.empty() : it->picks.size() == 1 && it->picks[0].key == command.sourceKey;
				if (same) return GOTO_OK;
				it->picks.clear();
				if (command.sourceKey != 0)
				{
					Pick pick;
					pick.key = command.sourceKey;
					it->picks.push_back(pick);
				}
				changed = true;
				return GOTO_OK;
			}
			case CommandType::AddPick:
			{
				auto it = find();
				if (it == entries.end()) return GOTO_NOT_TRACKED;
				if (command.sourceKey == 0) return GOTO_BAD_ARGUMENT;
				if (std::any_of(it->picks.begin(), it->picks.end(), [&](const Pick& p) { return p.key == command.sourceKey; }))
					return GOTO_OK;
				// With no picks the nearest becomes a pick too, so the arrow on screen stays.
				// The projected side does not know the nearest and holds a place for it (key 0).
				const bool addNearest =
					it->picks.empty() && (model.projected || (it->nearestKey != 0 && it->nearestKey != command.sourceKey));
				const int entryNow   = it->picks.empty() ? 1 : static_cast<int>(it->picks.size());
				const int entryAfter = it->picks.empty() ? (addNearest ? 2 : 1) : entryNow + 1;
				const int after      = Count(entries) - entryNow + entryAfter;
				if (after > kMaxTrackers) return GOTO_TRACKED_LIMIT;
				if (addNearest)
				{
					Pick nearest;
					nearest.key     = model.projected ? 0 : it->nearestKey;
					nearest.located = !model.projected;
					nearest.x       = it->nearestX;
					nearest.y       = it->nearestY;
					nearest.z       = it->nearestZ;
					it->picks.push_back(nearest);
				}
				Pick pick;
				pick.key = command.sourceKey;
				it->picks.push_back(pick);
				changed = true;
				return GOTO_OK;
			}
			case CommandType::RemovePick:
			{
				auto it = find();
				if (it == entries.end()) return GOTO_NOT_TRACKED;
				auto pick = std::find_if(it->picks.begin(), it->picks.end(), [&](const Pick& p) { return p.key == command.sourceKey; });
				if (pick == it->picks.end() && model.projected)
					pick = std::find_if(it->picks.begin(), it->picks.end(), [](const Pick& p) { return p.key == 0; });
				if (pick == it->picks.end()) return GOTO_OK;
				it->picks.erase(pick);
				changed = true;
				return GOTO_OK;
			}
			case CommandType::SetColor:
			{
				// Per item key, tracked or not: untracking keeps it, 0 removes it.
				if (command.itemKey.empty()) return GOTO_BAD_ARGUMENT;
				const uint32_t value = command.colorRgba ? (command.colorRgba | 0xFF000000u) : 0u;
				auto           it    = std::find_if(model.overrides.begin(), model.overrides.end(),
				                                    [&](const ColorOverride& o) { return GoToItem::SameName(o.itemKey, command.itemKey); });
				if (value == 0)
				{
					if (it != model.overrides.end())
					{
						model.overrides.erase(it);
						changed = true;
					}
				}
				else if (it == model.overrides.end())
				{
					model.overrides.push_back({ command.itemKey, value });
					changed = true;
				}
				else
				{
					changed       = it->colorRgba != value;
					it->colorRgba = value;
				}
				return GOTO_OK;
			}
			case CommandType::ClearPicks:
				for (Entry& e : entries)
				{
					changed = changed || !e.picks.empty();
					e.picks.clear();
					e.fromClick = false;
				}
				return GOTO_OK;
			case CommandType::SetWorld:
			{
				// An empty tag is a world not known: nothing is dropped, and what is tracked
				// from here on is tagged with nothing.
				model.world = command.itemKey;
				if (model.world.empty()) return GOTO_OK;
				const auto other = std::stable_partition(entries.begin(), entries.end(),
				                                         [&](const Entry& e) { return e.kind != GOTO_KIND_MAP || e.world == model.world; });
				for (auto it = other; it != entries.end(); ++it)
				{
					// The key can never come back, so its colour override goes with it.
					model.overrides.erase(std::remove_if(model.overrides.begin(), model.overrides.end(), [&](const ColorOverride& o)
					                                     { return GoToItem::SameName(o.itemKey, it->itemKey); }),
					                      model.overrides.end());
				}
				changed = other != entries.end();
				entries.erase(other, entries.end());
				return GOTO_OK;
			}
		}
		return GOTO_BAD_ARGUMENT;
	}

	int32_t State::Submit(const Command& command)
	{
		if (command.kind > GOTO_KIND_PLACE) return GOTO_UNKNOWN_TARGET;
		std::lock_guard<std::mutex> lock(m_queueMutex);
		bool                        changed = false;
		const int32_t               result  = Apply(m_projected, command, changed);
		// The projected side holds a place for the nearest, which only the live side
		// knows, so a pick command always goes through.
		const bool pickCommand = command.type == CommandType::Select || command.type == CommandType::ClearPicks ||
		                         command.type == CommandType::AddPick || command.type == CommandType::RemovePick;
		// The live side learns the world even when nothing is dropped.
		const bool worldCommand = command.type == CommandType::SetWorld;
		if (changed || worldCommand || (pickCommand && result == GOTO_OK)) m_queue.push_back(command);
		return result;
	}

	ClickEffect State::PeekClick(const std::string& itemKey, uint64_t machineKey) const
	{
		std::lock_guard<std::mutex> lock(m_queueMutex);
		for (const Entry& e : m_projected.entries)
		{
			if (e.kind != GOTO_KIND_ITEM || !GoToItem::SameName(e.itemKey, itemKey)) continue;
			const bool ticked = std::any_of(e.picks.begin(), e.picks.end(), [&](const Pick& p) { return p.key == machineKey; });
			return DecideClick(true, ticked, e.picks.size(), e.fromClick);
		}
		return DecideClick(false, false, 0, false);
	}

	bool State::HasPicks(const std::string& itemKey) const
	{
		std::lock_guard<std::mutex> lock(m_queueMutex);
		return std::any_of(m_projected.entries.begin(), m_projected.entries.end(), [&](const Entry& e)
		                   { return e.kind == GOTO_KIND_ITEM && GoToItem::SameName(e.itemKey, itemKey) && !e.picks.empty(); });
	}

	int32_t State::ClickMachine(const std::string& itemKey, uint64_t machineKey, ClickEffect* done, bool tickOnly)
	{
		if (itemKey.empty() || machineKey == 0) return GOTO_BAD_ARGUMENT;
		const ClickEffect effect = PeekClick(itemKey, machineKey);
		if (tickOnly && (effect == ClickEffect::Untick || effect == ClickEffect::Remove))
		{
			if (done) *done = ClickEffect::Tick;
			return GOTO_OK;
		}
		if (done) *done = effect;

		Command command;
		command.kind      = GOTO_KIND_ITEM;
		command.itemKey   = itemKey;
		command.sourceKey = machineKey;
		switch (effect)
		{
			case ClickEffect::Track:
			{
				command.type         = CommandType::Track;
				command.fromClick    = true;
				const int32_t result = Submit(command);
				if (result < 0) return result;
				// Select, not AddPick: only the clicked machine is ticked, not the nearest with it.
				command.type = CommandType::Select;
				break;
			}
			// With no picks AddPick would tick the nearest along with the clicked machine.
			case ClickEffect::Tick: command.type = HasPicks(itemKey) ? CommandType::AddPick : CommandType::Select; break;
			case ClickEffect::Untick: command.type = CommandType::RemovePick; break;
			case ClickEffect::Remove: command.type = CommandType::Untrack; break;
		}
		return Submit(command);
	}

	bool State::IsTracked(uint32_t kind, const std::string& key) const
	{
		std::lock_guard<std::mutex> lock(m_queueMutex);
		return std::any_of(m_projected.entries.begin(), m_projected.entries.end(),
		                   [&](const Entry& e) { return e.kind == kind && GoToItem::SameName(e.itemKey, key); });
	}

	bool State::HasRoom() const
	{
		std::lock_guard<std::mutex> lock(m_queueMutex);
		return Count(m_projected.entries) < kMaxTrackers;
	}

	/// Compares two item lists for everything a UI shows except distances, so Tick knows when to move the change counter.
	/// @return true when the lists look the same.
	static bool SameShape(const std::vector<ItemView>& a, const std::vector<ItemView>& b)
	{
		if (a.size() != b.size()) return false;
		for (size_t i = 0; i < a.size(); ++i)
		{
			const ItemView& x = a[i];
			const ItemView& y = b[i];
			if (x.kind != y.kind || x.iconId != y.iconId || x.itemKey != y.itemKey || x.displayName != y.displayName ||
			    x.colorRgba != y.colorRgba || x.fromClick != y.fromClick || x.selectedSourceKey != y.selectedSourceKey ||
			    x.sources.size() != y.sources.size() || x.picks.size() != y.picks.size())
				return false;
			for (size_t k = 0; k < x.picks.size(); ++k)
			{
				const PickView& p = x.picks[k];
				const PickView& q = y.picks[k];
				if (p.key != q.key || p.located != q.located || p.listed != q.listed || p.name != q.name || p.x != q.x || p.y != q.y ||
				    p.z != q.z)
					return false;
			}
			for (size_t s = 0; s < x.sources.size(); ++s)
			{
				const SourceView& p = x.sources[s];
				const SourceView& q = y.sources[s];
				if (p.key != q.key || p.flags != q.flags || p.name != q.name || p.x != q.x || p.y != q.y || p.z != q.z) return false;
			}
		}
		return true;
	}

	/// Moves the sources in fog behind the others, both kept in their order.
	/// @return The first source in fog.
	static std::vector<SourceData>::iterator PartitionFogged(std::vector<SourceData>& sources, bool (*isFogged)(double x, double y))
	{
		return std::stable_partition(sources.begin(), sources.end(), [isFogged](const SourceData& src) { return !isFogged(src.x, src.y); });
	}

	void State::DropFogged(std::vector<SourceData>& sources) const
	{
		// The thread check comes first: the other members belong to the Tick thread.
		if (m_tickThread.load(std::memory_order_acquire) != std::this_thread::get_id()) return;
		if (!m_hideFogged.load(std::memory_order_acquire) || !m_fog.IsFogged || !m_fog.FogReadable) return;
		if (m_fog.FogBegin) m_fog.FogBegin();
		if (m_fog.FogReadable()) sources.erase(PartitionFogged(sources, m_fog.IsFogged), sources.end());
		if (m_fog.FogEnd) m_fog.FogEnd();
	}

	void State::Tick(const Camera& camera, const Provider& provider, std::chrono::steady_clock::time_point now)
	{
		// The queue is applied to the live set under the queue lock, and the projected
		// set then takes the live one over: every place held for a nearest location is
		// replaced by the real key, and nothing is submitted in between.
		bool anyChange = false;
		{
			std::lock_guard<std::mutex> lock(m_queueMutex);
			std::vector<Command>        queued;
			queued.swap(m_queue);
			for (const Command& command : queued)
			{
				bool changed = false;
				Apply(m_live, command, changed);
				if (changed)
				{
					anyChange            = true;
					const bool persisted = command.type == CommandType::Track || command.type == CommandType::Untrack ||
					                       command.type == CommandType::ClearAll || command.type == CommandType::SetColor ||
					                       command.type == CommandType::SetWorld;
					// A place is never kept, so only a change that is not just places is written.
					const bool placeOnly = command.type != CommandType::SetColor && command.kind == GOTO_KIND_PLACE;
					if (persisted && !placeOnly && !command.quiet) m_persistDirty = true;
				}
			}
			m_projected.entries   = m_live.entries;
			m_projected.overrides = m_live.overrides;
		}

		// Kept for DropFogged.
		m_fog = provider;
		m_tickThread.store(std::this_thread::get_id(), std::memory_order_release);

		auto snapshot    = std::make_shared<Snapshot>();
		snapshot->camera = camera;
		snapshot->tracked.reserve(m_live.entries.size());
		snapshot->overrides = m_live.overrides;

		// With the option on and the fog readable, a location in fog is left out of
		// `raw` (so the sources, the nearest and the selected arrow skip it) and kept in
		// `fogged` for the picks.
		const bool hide =
			m_hideFogged.load(std::memory_order_acquire) && provider.IsFogged && provider.FogReadable && provider.FogReadable();

		std::vector<SourceData> raw, fogged;
		for (Entry& entry : m_live.entries)
		{
			raw.clear();
			if (provider.GetSources) provider.GetSources(entry.kind, entry.itemKey, raw);
			fogged.clear();
			if (hide)
			{
				const auto split = PartitionFogged(raw, provider.IsFogged);
				fogged.assign(std::make_move_iterator(split), std::make_move_iterator(raw.end()));
				raw.erase(split, raw.end());
			}

			ItemView view;
			view.kind    = entry.kind;
			view.itemKey = entry.itemKey;
			if (provider.IconId) view.iconId = provider.IconId(view.kind, entry.itemKey);
			if (provider.DisplayName) view.displayName = provider.DisplayName(view.kind, entry.itemKey);
			if (view.displayName.empty()) view.displayName = entry.itemKey;
			view.colorRgba = PaletteColor(entry.slot);
			view.fromClick = entry.fromClick;
			for (const ColorOverride& o : m_live.overrides)
			{
				if (GoToItem::SameName(o.itemKey, entry.itemKey))
				{
					view.colorRgba = o.colorRgba;
					break;
				}
			}

			std::vector<uint64_t> pickKeys;
			for (const Pick& pick : entry.picks)
				pickKeys.push_back(pick.key);
			BuildSourceViews(raw, camera, pickKeys, view.sources);
			view.nearestMeters = view.sources.empty() ? -1.0f : view.sources[0].distanceMeters;

			// Remember the nearest, so a pick made on a target with no picks can keep it.
			entry.nearestKey = view.sources.empty() ? 0 : view.sources[0].key;
			entry.nearestX   = view.sources.empty() ? 0.0 : view.sources[0].x;
			entry.nearestY   = view.sources.empty() ? 0.0 : view.sources[0].y;
			entry.nearestZ   = view.sources.empty() ? 0.0 : view.sources[0].z;

			// A pick whose location is in the list takes its position from it; one that
			// is not keeps the last position it had. Picks are never dropped here.
			for (Pick& pick : entry.picks)
			{
				PickView pv;
				pv.key = pick.key;
				for (const std::vector<SourceData>* list : { &raw, &fogged })
				{
					const auto found = std::find_if(list->begin(), list->end(), [&](const SourceData& src) { return src.key == pick.key; });
					if (found != list->end())
					{
						pick.located = true;
						pick.x       = found->x;
						pick.y       = found->y;
						pick.z       = found->z;
						pv.listed    = true;
						pv.name      = found->name;
						break;
					}
				}
				// A pick in fog stays a pick (its key and position are kept, so it comes
				// back when uncovered) but is shown as having no location yet.
				const bool inFog = hide && pick.located && provider.IsFogged(pick.x, pick.y);
				if (inFog)
				{
					pv.listed = false;
					pv.name.clear();
				}
				pv.located = pick.located && !inFog;
				// A pick with no location shown carries no position, so nothing reading the
				// snapshot can draw it or leak where a fogged location is. The real spot stays
				// in the entry and comes back when the fog lifts.
				if (pv.located)
				{
					pv.x = pick.x;
					pv.y = pick.y;
					pv.z = pick.z;
				}
				if (pv.located && camera.valid)
				{
					const double dx = pick.x - camera.x, dy = pick.y - camera.y, dz = pick.z - camera.z;
					pv.distanceMeters = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0);
				}
				view.picks.push_back(std::move(pv));
			}
			std::stable_sort(view.picks.begin(), view.picks.end(),
			                 [](const PickView& a, const PickView& b)
			                 {
								 const bool aKnown = a.distanceMeters >= 0.0f, bKnown = b.distanceMeters >= 0.0f;
								 if (aKnown != bKnown) return aKnown;
								 return aKnown && a.distanceMeters < b.distanceMeters;
							 });
			for (const PickView& pv : view.picks)
			{
				if (pv.listed)
				{
					view.selectedSourceKey = pv.key;
					break;
				}
			}
			snapshot->tracked.push_back(std::move(view));
		}

		// Publish the snapshot first and the counter after it, so a reader that
		// sees the new counter finds the snapshot it describes (or a later one).
		uint32_t counter = m_changeCounter.load(std::memory_order_relaxed);
		if (anyChange || !m_lastPublished || !SameShape(m_lastPublished->tracked, snapshot->tracked)) ++counter;
		snapshot->changeCounter = counter;

		{
			std::lock_guard<std::mutex> lock(m_snapshotMutex);
			m_snapshot = snapshot;
		}
		m_lastPublished = std::move(snapshot);
		m_changeCounter.store(counter, std::memory_order_release);

		// The browse list, only while the window wants it. The provider is asked at most
		// once a second (at once when the window has just opened); a change of the
		// tracked set only refreshes the flags on the rows already held.
		if (!BrowseWanted(now))
		{
			m_browseHeld = false;
			return;
		}
		bool refresh = false;
		if (!m_browseHeld || now - m_browseAt >= std::chrono::seconds(1))
		{
			m_browseRows.clear();
			if (provider.CopyBrowseRows) provider.CopyBrowseRows(m_browseRows);
			m_browseAt   = now;
			m_browseHeld = true;
			refresh      = true;
		}
		if (!refresh && !anyChange) return;

		auto browse  = std::make_shared<Browse>();
		browse->rows = m_browseRows;
		for (BrowseRow& row : browse->rows)
		{
			row.tracked = FindEntry(m_live.entries, row.kind, row.key) != m_live.entries.end();
			if (row.nearestMeters >= 0.0f) row.nearestMeters = std::floor(row.nearestMeters + 0.5f);
		}
		const std::vector<BrowseRow>  noRows;
		const std::vector<BrowseRow>& last = m_browseLast ? m_browseLast->rows : noRows;
		if (browse->rows.size() == last.size() && std::equal(browse->rows.begin(), browse->rows.end(), last.begin(),
		                                                     [](const BrowseRow& a, const BrowseRow& b)
		                                                     {
																 return a.kind == b.kind && a.key == b.key && a.name == b.name &&
																        a.hint == b.hint && a.iconId == b.iconId &&
																        a.nearestMeters == b.nearestMeters && a.tracked == b.tracked;
															 }))
			return;
		browse->version = ++m_browseVersion;
		{
			std::lock_guard<std::mutex> lock(m_snapshotMutex);
			m_browse = browse;
		}
		m_browseLast = std::move(browse);
	}

	bool State::RenewBrowseLease(std::chrono::steady_clock::time_point now)
	{
		const bool    wasWanted = BrowseWanted(now);
		const int64_t until     = (now + kBrowseLease).time_since_epoch().count();
		int64_t       seen      = m_browseLeaseUntil.load(std::memory_order_acquire);
		while (seen < until && !m_browseLeaseUntil.compare_exchange_weak(seen, until, std::memory_order_acq_rel))
		{
		}
		return wasWanted;
	}

	bool State::BrowseWanted(std::chrono::steady_clock::time_point now) const
	{
		if (m_browseWanted.load(std::memory_order_acquire)) return true;
		return now.time_since_epoch().count() < m_browseLeaseUntil.load(std::memory_order_acquire);
	}

	void State::ResetPicks()
	{
		// Through the queue, so the any-thread side sees it in order with the rest.
		Command command;
		command.type = CommandType::ClearPicks;
		Submit(command);
	}

	bool State::ConsumePersist(PersistData& out)
	{
		if (!m_persistDirty) return false;
		m_persistDirty = false;
		out.tracked.clear();
		out.targets.clear();
		for (const Entry& entry : m_live.entries)
		{
			if (entry.kind == GOTO_KIND_ITEM)
				out.tracked.push_back(entry.itemKey);
			else if (entry.kind != GOTO_KIND_PLACE)
				out.targets.push_back({ entry.kind, entry.itemKey, entry.world });
		}
		out.overrides = m_live.overrides;
		return true;
	}

	void State::SetHideFogged(bool hide)
	{
		m_hideFogged.store(hide, std::memory_order_release);
	}

	std::shared_ptr<const Snapshot> State::GetSnapshot() const
	{
		std::lock_guard<std::mutex> lock(m_snapshotMutex);
		if (!m_snapshot)
		{
			static const std::shared_ptr<const Snapshot> kEmpty = std::make_shared<const Snapshot>();
			return kEmpty;
		}
		return m_snapshot;
	}

	std::shared_ptr<const Browse> State::GetBrowse() const
	{
		std::lock_guard<std::mutex> lock(m_snapshotMutex);
		if (!m_browse)
		{
			static const std::shared_ptr<const Browse> kEmpty = std::make_shared<const Browse>();
			return kEmpty;
		}
		return m_browse;
	}

	State::State()
	{
		m_projected.projected = true;
	}

	void State::Reset()
	{
		{
			std::lock_guard<std::mutex> lock(m_queueMutex);
			m_projected           = Model();
			m_projected.projected = true;
			m_queue.clear();
		}
		m_live = Model();
		m_tickThread.store(std::thread::id(), std::memory_order_release);
		m_fog = Provider();
		m_lastPublished.reset();
		m_browseRows.clear();
		m_browseLast.reset();
		m_browseHeld   = false;
		m_persistDirty = false;
		m_browseLeaseUntil.store(0, std::memory_order_release);
		m_hideFogged.store(false, std::memory_order_release);
		std::lock_guard<std::mutex> lock(m_snapshotMutex);
		m_snapshot.reset();
		m_browse.reset();
	}
}
