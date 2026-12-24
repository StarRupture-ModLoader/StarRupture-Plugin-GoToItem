#pragma once

// Marks on the game's full map for every listed location of every tracked target: the
// icon (or the name's first letter) on a big coloured circle with a light outline ring, placed with the
// SDK's map overlay helper. The locations that have a locator arrow are drawn bigger
// (see GoToItemPins::MarkStyle): ticked ones with an extra ring, the nearest one while nothing is ticked. Tick (game thread) samples the map transform from
// the snapshot; Render (render thread) draws. Client build only.
//
// Ctrl+click on the open full map changes what is tracked (kClickCombo). On one of our
// marks it toggles that location's arrow; on a game icon it tracks that spot as a place.
// Render notices the click, Tick decides and applies it with the map transform it has
// just sampled. The deciding is plain logic (GoToItemMapClick) with no game types, so
// it can be unit-tested outside the game.

#include "gotoitem_pins_plan.h"
#include "gotoitem_state.h"

#include <atomic>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

struct IPluginSelf;
struct IModLoaderImGui;
namespace SDK
{
	class UWorld;
}

namespace GoToItemMapClick
{
	// The click that acts on the map, one place to change it (the loader's key name form).
	constexpr const char* kClickCombo = "Ctrl+LeftMouseButton";

	constexpr float  kRadius        = 15.0f; // a mark's radius in widget units
	constexpr float  kArrowFactor   = 1.3f;  // a mark with an arrow is this much bigger
	constexpr double kNoticeSeconds = 2.0;   // how long the cap text stays beside the cursor

	// The map as the sampled snapshot has it: pixel = origin + world * scale.
	struct View
	{
		double originX = 0.0, originY = 0.0;
		double scale = 0.0;  // pixels per world unit
		float  dpi   = 1.0f; // pixels per widget unit
	};

	// The world point under a pixel; false while the scale is unusable.
	inline bool ToWorld(const View& view, float px, float py, double* wx, double* wy)
	{
		if (!(view.scale > 0.0)) return false;
		*wx = (px - view.originX) / view.scale;
		*wy = (py - view.originY) / view.scale;
		return true;
	}

	// A mark's radius in world units: what Render draws, so a click and the picture agree.
	inline double MarkRadiusWorld(const View& view, bool arrow)
	{
		return static_cast<double>(kRadius) * view.dpi * (arrow ? kArrowFactor : 1.0f) / view.scale;
	}

	// A game map icon the scan found, with the category it belongs to.
	struct Entry
	{
		std::string               categoryKey;
		std::string               categoryName;
		GoToItemState::SourceData source;
	};

	struct Action
	{
		enum class Op
		{
			None,
			AddPick,
			RemovePick,
			Untrack,
			UntrackPlace,
			TrackPlace
		};
		Op          op   = Op::None;
		uint32_t    kind = GOTO_KIND_ITEM; // the target's kind (AddPick, RemovePick, Untrack)
		std::string itemKey;               // the target key; for UntrackPlace the decimal place key
		uint64_t    sourceKey = 0;         // AddPick, RemovePick: the location
		std::string name;                  // TrackPlace
		double      x = 0.0, y = 0.0, z = 0.0;
	};

	// The mark under the point. The one drawn on top wins: picked over nearest over
	// plain (the draw order), the closest centre within a style. A picked mark is
	// removed as a pick, or its target is untracked when it is the last pick; a nearest
	// mark has no pick to remove, so its target is untracked; a plain one is added as
	// a pick. A place is untracked through the places module.
	inline Action HitMark(const View& view, double wx, double wy, const std::vector<GoToItemState::ItemView>& items)
	{
		Action best;
		int    bestStyle = -1;
		double bestDist  = 0.0;
		for (const GoToItemState::ItemView& item : items)
		{
			GoToItemPins::ForEachLocatedMark(item,
			                                 [&](uint64_t key, double x, double y, GoToItemPins::MarkStyle style)
			                                 {
												 const double dx = x - wx, dy = y - wy;
												 const double dist  = std::sqrt(dx * dx + dy * dy);
												 const bool   arrow = style != GoToItemPins::MarkStyle::Plain;
												 if (dist > MarkRadiusWorld(view, arrow)) return;
												 const int rank = static_cast<int>(style);
												 if (rank < bestStyle || (rank == bestStyle && dist >= bestDist)) return;

												 Action a;
												 a.kind      = item.kind;
												 a.itemKey   = item.itemKey;
												 a.sourceKey = key;
												 if (item.kind == GOTO_KIND_PLACE)
													 a.op = Action::Op::UntrackPlace;
												 else if (style == GoToItemPins::MarkStyle::Plain)
													 a.op = Action::Op::AddPick;
												 else if (style == GoToItemPins::MarkStyle::Picked && item.picks.size() > 1)
													 a.op = Action::Op::RemovePick;
												 else
													 a.op = Action::Op::Untrack;
												 best      = std::move(a);
												 bestStyle = rank;
												 bestDist  = dist;
											 });
		}
		return best;
	}

	// The game icon nearest the point, within a plain mark's radius: track that spot.
	inline Action HitEntry(const View& view, double wx, double wy, const std::vector<Entry>& entries)
	{
		const double reach    = MarkRadiusWorld(view, false);
		const Entry* best     = nullptr;
		double       bestDist = 0.0;
		for (const Entry& entry : entries)
		{
			const double dx = entry.source.x - wx, dy = entry.source.y - wy;
			const double dist = std::sqrt(dx * dx + dy * dy);
			if (dist <= reach && (!best || dist < bestDist))
			{
				best     = &entry;
				bestDist = dist;
			}
		}

		Action a;
		if (!best) return a;
		a.op   = Action::Op::TrackPlace;
		a.name = best->source.name.empty() ? best->categoryName : best->source.name;
		a.x    = best->source.x;
		a.y    = best->source.y;
		a.z    = best->source.z;
		return a;
	}

	// What a click at pixel (px, py) does. Our marks come first; the game's icons are
	// asked for (getEntries fills the vector) only when no mark is under the point.
	inline Action Decide(const View& view, float px, float py, const std::vector<GoToItemState::ItemView>& items,
	                     const std::function<void(std::vector<Entry>&)>& getEntries)
	{
		double wx, wy;
		if (!ToWorld(view, px, py, &wx, &wy)) return Action();
		Action a = HitMark(view, wx, wy, items);
		if (a.op != Action::Op::None || !getEntries) return a;
		std::vector<Entry> entries;
		getEntries(entries);
		return HitEntry(view, wx, wy, entries);
	}

	// Sends the part of an action the state can do (a pick or an untrack); the places
	// module does the rest. The state's own result, GOTO_BAD_ARGUMENT for the others.
	inline int32_t ApplyToState(GoToItemState::State& state, const Action& action)
	{
		GoToItemState::Command command;
		command.kind      = action.kind;
		command.itemKey   = action.itemKey;
		command.sourceKey = action.sourceKey;
		switch (action.op)
		{
			case Action::Op::AddPick: command.type = GoToItemState::CommandType::AddPick; break;
			case Action::Op::RemovePick: command.type = GoToItemState::CommandType::RemovePick; break;
			case Action::Op::Untrack: command.type = GoToItemState::CommandType::Untrack; break;
			default: return GOTO_BAD_ARGUMENT;
		}
		return state.Submit(command);
	}

	// The cap text: shown beside the cursor for kNoticeSeconds after a click the cap
	// refused, and logged once until a click works again. `now` is seconds on any
	// steady clock. OnResult runs on the game thread, Visible on the render thread.
	class CapNotice
	{
	public:
		// True when the caller should write the log line (the first refusal since a click worked).
		bool OnResult(int32_t result, double now)
		{
			if (result == GOTO_TRACKED_LIMIT)
			{
				m_shownAt.store(now);
				return !m_logged.exchange(true);
			}
			if (result >= 0) m_logged.store(false);
			return false;
		}
		bool Visible(double now) const
		{
			const double at = m_shownAt.load();
			return at >= 0.0 && now >= at && now - at < kNoticeSeconds;
		}
		void Reset()
		{
			m_shownAt.store(-1.0);
			m_logged.store(false);
		}

	private:
		std::atomic<double> m_shownAt{ -1.0 };
		std::atomic<bool>   m_logged{ false };
	};
}

namespace GoToItemMapMarks
{
	void Init(IPluginSelf* self);
	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(IPluginSelf* self, bool onGameThread);
	void Tick(SDK::UWorld* world, float deltaSeconds);
	void Render(IModLoaderImGui* imgui);
}
