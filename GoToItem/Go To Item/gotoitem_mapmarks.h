/// @file
/// Marks on the game's full map for every listed location of every tracked target: the icon (or the name's first
/// letter) on a big coloured circle with a light outline ring, placed with the map overlay helper. The locations
/// that have a locator arrow are drawn bigger (see GoToItemPins::MarkStyle): ticked ones with an extra ring, and
/// the nearest one while nothing is ticked.
/// Tick (game thread) samples the map transform; Render (render thread) draws.
/// A click on the open full map with the map click key (Menu.MapClickKey, the right mouse button by default)
/// changes what is tracked. On one of the marks it toggles that location's arrow; on a machine or a game map icon it tracks that spot as a place. A drag or a held button does
/// nothing. Render notices the click, and
/// Tick decides and applies it with the map transform it has just sampled, writes one log line, and shows a few
/// words at the spot when nothing could be done. The deciding and the wording are plain logic (GoToItemMapClick)
/// with no game types, so they are unit-tested outside the game.
/// @note Client build only.
#pragma once

#include "gotoitem_names.h"
#include "gotoitem_pins_plan.h"
#include "gotoitem_state.h"

#include <cmath>
#include <cstdio>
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
	/// A click is a press and release no further apart than this, in time and in widget units.
	constexpr double kMaxHoldSeconds = 0.35;
	constexpr float  kMaxMovePx      = 6.0f;

	/// The mouse button number of a key name: 0 left, 1 right, 2 middle, -1 for any other key.
	inline int MouseButtonOf(const std::string& key)
	{
		if (key == "LeftMouseButton") return 0;
		if (key == "RightMouseButton") return 1;
		if (key == "MiddleMouseButton") return 2;
		return -1;
	}

	/// Whether the modifiers held are exactly those a combo's modifier text names ("Ctrl+Shift"), as the
	/// loader's IsKeyHeld rules for a whole combo.
	inline bool ModifiersMatch(const std::string& modifier, bool ctrl, bool shift, bool alt)
	{
		const auto names = [&modifier](const char* word) { return modifier.find(word) != std::string::npos; };
		return ctrl == names("Ctrl") && shift == names("Shift") && alt == names("Alt");
	}

	/// Finds the press and the release of a key that can only be asked whether it is down.
	/// @note Not synchronized: Render alone owns it.
	class HeldEdge
	{
	public:
		/// A wait between two calls longer than this starts over, as after Reset().
		static constexpr double kStaleSeconds = 0.25;

		/// What changed since the last call.
		struct Edge
		{
			bool pressed  = false;
			bool released = false;
		};

		/// Takes the key's state now, in seconds on any steady clock. A key already down on the first call, or
		/// after a wait, was not pressed here.
		Edge Update(bool held, double now)
		{
			Edge edge;
			if (m_seen && now - m_at <= kStaleSeconds) edge = { held && !m_held, !held && m_held };
			m_seen = true;
			m_held = held;
			m_at   = now;
			return edge;
		}

		/// Forgets the key's state.
		void Reset() { m_seen = false; }

	private:
		bool   m_seen = false;
		bool   m_held = false;
		double m_at   = 0.0;
	};

	/// Tells a click from a drag or a hold. Positions are viewport pixels, times seconds on any steady clock.
	/// @note Not synchronized: Render alone owns it.
	class ClickGesture
	{
	public:
		/// The button went down. Only a press on the map, not over a loader window, can become a click.
		void Press(float x, float y, double now, bool inside)
		{
			m_armed = inside;
			m_x     = x;
			m_y     = y;
			m_at    = now;
		}

		/// The button came up.
		/// @return True when it completes a click, which is at PressX, PressY.
		bool Release(float x, float y, double now, float dpi)
		{
			const bool  armed = m_armed;
			const float dx = x - m_x, dy = y - m_y, limit = kMaxMovePx * dpi;
			m_armed = false;
			return armed && now - m_at <= kMaxHoldSeconds && dx * dx + dy * dy <= limit * limit;
		}

		/// Forgets a press.
		void Reset() { m_armed = false; }

		/// @return Where the button last went down, across.
		float PressX() const { return m_x; }

		/// @return Where the button last went down, down the screen.
		float PressY() const { return m_y; }

	private:
		bool   m_armed = false;
		float  m_x = 0.0f, m_y = 0.0f;
		double m_at = 0.0;
	};

	constexpr float  kRadius        = 15.0f; ///< a mark's radius in widget units
	constexpr float  kArrowFactor   = 1.3f;  ///< a mark with an arrow is this much bigger
	constexpr double kNoticeSeconds = 2.0;   ///< how long the words stay at a click that did nothing

	/// The map as the sampled snapshot has it: pixel = origin + world * scale.
	struct View
	{
		double originX = 0.0, originY = 0.0; ///< pixel of the world origin
		double scale = 0.0;                  ///< pixels per world unit
		float  dpi   = 1.0f;                 ///< pixels per widget unit
	};

	/// The world point under a pixel.
	/// @return False, with the outputs untouched, when the view's scale is not positive.
	inline bool ToWorld(const View& view, float px, float py, double* wx, double* wy)
	{
		if (!(view.scale > 0.0)) return false;
		*wx = (px - view.originX) / view.scale;
		*wy = (py - view.originY) / view.scale;
		return true;
	}

	/// A mark's radius in world units. It is what Render draws, so a click and the picture agree.
	/// @param arrow True for a mark with a locator arrow, which is drawn bigger.
	/// @pre view.scale is positive.
	inline double MarkRadiusWorld(const View& view, bool arrow)
	{
		return static_cast<double>(kRadius) * view.dpi * (arrow ? kArrowFactor : 1.0f) / view.scale;
	}

	/// A spot a click can track: a game map icon the scan found, or a machine, with the category it belongs to.
	struct Entry
	{
		std::string               categoryName;
		GoToItemState::SourceData source;
		bool                      fogged  = false; ///< hidden by the fog setting, so it cannot be clicked
		bool                      machine = false; ///< a machine or receiver, whose key is source.key
		std::string               itemKey;         ///< what the machine makes; empty when not known
	};

	/// What a click on the map asks for.
	struct Action
	{
		/// The kind of change.
		enum class Op
		{
			None,
			AddPick,
			RemovePick,
			Untrack,
			UntrackPlace,
			TrackPlace,
			ClickMachine ///< itemKey is what the machine makes, sourceKey the machine
		};
		Op                         op   = Op::None;
		uint32_t                   kind = GOTO_KIND_ITEM; ///< the target's kind (AddPick, RemovePick, Untrack)
		std::string                itemKey;               ///< the target key; for UntrackPlace the decimal place key
		uint64_t                   sourceKey = 0;         ///< AddPick, RemovePick: the location
		std::string                name;                  ///< what was hit, for the log; TrackPlace also names the new place with it
		double                     x = 0.0, y = 0.0, z = 0.0;
		std::string                itemName;                                   ///< ClickMachine: the item's name, for the log
		GoToItemState::ClickEffect effect = GoToItemState::ClickEffect::Track; ///< ClickMachine: what was done
	};

	/// Why a click hit nothing.
	enum class Miss
	{
		None,       ///< it hit something
		NoView,     ///< the map's transform is unusable
		Fogged,     ///< what is there is hidden by the fog setting
		NothingNear ///< no mark, machine or icon in reach
	};

	/// The outcome of a click's hit test.
	struct Hit
	{
		Action      action; ///< Op::None on a miss
		Miss        miss = Miss::None;
		std::string nearName;           ///< Fogged: what is hidden there; NothingNear: the nearest spot, if any
		double      reachMeters = 0.0;  ///< NothingNear: how far a click reaches
		double      nearMeters  = -1.0; ///< NothingNear: distance to the nearest spot; < 0 with none
	};

	/// The action for the mark under a world point. The mark drawn on top wins: picked over nearest over plain,
	/// then the closest centre within a style. A picked mark is removed as a pick, or its target is untracked when
	/// it is the last pick. A nearest mark has no pick to remove, so its target is untracked. A plain mark is added
	/// as a pick. A place is untracked through the places module.
	/// @return Op::None when no mark is under the point.
	/// @pre view.scale is positive.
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
												 a.name      = item.displayName.empty() ? item.itemKey : item.displayName;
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

	/// The name an entry goes by: its own, or its category's when it has none.
	inline const std::string& EntryName(const Entry& entry)
	{
		return entry.source.name.empty() ? entry.categoryName : entry.source.name;
	}

	/// The hit for the entry nearest the point, within a plain mark's radius: track that spot.
	/// @return TrackPlace named after the entry. On a miss, Fogged when a hidden entry is in reach, else
	///   NothingNear with the nearest visible entry.
	/// @pre view.scale is positive.
	inline Hit HitEntry(const View& view, double wx, double wy, const std::vector<Entry>& entries)
	{
		const double reach      = MarkRadiusWorld(view, false);
		const Entry* best       = nullptr;
		const Entry* hidden     = nullptr;
		double       bestDist   = 0.0;
		double       hiddenDist = 0.0;
		for (const Entry& entry : entries)
		{
			const double dx = entry.source.x - wx, dy = entry.source.y - wy;
			const double dist = std::sqrt(dx * dx + dy * dy);
			if (entry.fogged)
			{
				if (dist <= reach && (!hidden || dist < hiddenDist))
				{
					hidden     = &entry;
					hiddenDist = dist;
				}
			}
			else if (!best || dist < bestDist)
			{
				best     = &entry;
				bestDist = dist;
			}
		}

		Hit hit;
		if (best && bestDist <= reach && best->machine && !best->itemKey.empty())
		{
			hit.action.op        = Action::Op::ClickMachine;
			hit.action.kind      = GOTO_KIND_ITEM;
			hit.action.itemKey   = best->itemKey;
			hit.action.sourceKey = best->source.key;
			hit.action.name      = EntryName(*best);
		}
		else if (best && bestDist <= reach)
		{
			hit.action.op   = Action::Op::TrackPlace;
			hit.action.name = EntryName(*best);
			hit.action.x    = best->source.x;
			hit.action.y    = best->source.y;
			hit.action.z    = best->source.z;
		}
		else if (hidden)
		{
			hit.miss     = Miss::Fogged;
			hit.nearName = EntryName(*hidden);
		}
		else
		{
			hit.miss        = Miss::NothingNear;
			hit.reachMeters = reach / 100.0;
			if (best)
			{
				hit.nearName   = EntryName(*best);
				hit.nearMeters = bestDist / 100.0;
			}
		}
		return hit;
	}

	/// What a click at a pixel does. The tracker's marks come first; the machines and icons are looked at only when
	/// no mark is under the point.
	/// @param getEntries Fills the vector with the machines and icons. It is called only when needed, and may be empty.
	inline Hit Decide(const View& view, float px, float py, const std::vector<GoToItemState::ItemView>& items,
	                  const std::function<void(std::vector<Entry>&)>& getEntries)
	{
		Hit    hit;
		double wx, wy;
		if (!ToWorld(view, px, py, &wx, &wy))
		{
			hit.miss = Miss::NoView;
			return hit;
		}
		hit.action       = HitMark(view, wx, wy, items);
		Action&    mark  = hit.action;
		const bool isHit = mark.op != Action::Op::None;
		if (isHit && (mark.kind != GOTO_KIND_ITEM || mark.op == Action::Op::UntrackPlace)) return hit;
		std::vector<Entry> entries;
		if (getEntries) getEntries(entries);
		if (!isHit) return HitEntry(view, wx, wy, entries);
		// An item's mark on a machine follows the machine rule, so a click never removes a window-tracked item.
		for (const Entry& entry : entries)
		{
			if (!entry.machine || entry.source.key != mark.sourceKey) continue;
			// A mark whose item is ticked here unticks that item, whatever the machine makes now.
			bool ticked = false;
			for (const GoToItemState::ItemView& item : items)
				if (item.kind == GOTO_KIND_ITEM && GoToItem::SameName(item.itemKey, mark.itemKey))
					for (const GoToItemState::PickView& pick : item.picks)
						ticked = ticked || pick.key == mark.sourceKey;
			if (!ticked && !entry.itemKey.empty()) mark.itemKey = entry.itemKey;
			mark.op   = Action::Op::ClickMachine;
			mark.name = EntryName(entry);
			break;
		}
		return hit;
	}

	/// What one click did, in words.
	struct Report
	{
		std::string log;    ///< the click's one log line
		std::string screen; ///< the few words to show at the spot; empty when the click worked
	};

	/// Puts a click's outcome into words.
	/// @param result The GoToResult of carrying out the action; ignored on a miss.
	/// @param limitText What to show when the tracker is full.
	inline Report Describe(float px, float py, const Hit& hit, int32_t result, const char* limitText)
	{
		char at[64];
		std::snprintf(at, sizeof(at), "Map click at (%.0f, %.0f): ", px, py);
		const std::string name = "\"" + hit.action.name + "\"";
		Report            report;
		std::string       what;
		switch (hit.miss)
		{
			case Miss::NoView: what = "the map view could not be read"; break;
			case Miss::Fogged:
				what          = "\"" + hit.nearName + "\" is in fog";
				report.screen = "In fog";
				break;
			case Miss::NothingNear:
			{
				char text[64];
				std::snprintf(text, sizeof(text), "nothing within %.0f m", hit.reachMeters);
				what = text;
				if (hit.nearMeters >= 0.0)
				{
					std::snprintf(text, sizeof(text), "\" %.0f m, size unknown)", hit.nearMeters);
					what += " (nearest \"" + hit.nearName + text;
				}
				report.screen = "Nothing to track here";
				break;
			}
			case Miss::None:
				if (result == GOTO_TRACKED_LIMIT)
				{
					what          = "tracker limit, nothing changed for " + name;
					report.screen = limitText;
				}
				else if (result < 0)
					what = "could not change " + name + " (error " + std::to_string(result) + ")";
				else if (hit.action.op == Action::Op::ClickMachine)
				{
					const std::string& item = hit.action.itemName.empty() ? hit.action.itemKey : hit.action.itemName;
					const char*        verb = "tracked";
					if (hit.action.effect == GoToItemState::ClickEffect::Tick) verb = "ticked";
					if (hit.action.effect == GoToItemState::ClickEffect::Untick) verb = "unticked";
					if (hit.action.effect == GoToItemState::ClickEffect::Remove) verb = "untracked";
					what = std::string(verb) + " \"" + item + "\" from " + name;
				}
				else if (hit.action.op == Action::Op::TrackPlace)
					what = "tracked " + name;
				else if (hit.action.op == Action::Op::AddPick)
					what = "picked a location of " + name;
				else if (hit.action.op == Action::Op::RemovePick)
					what = "unpicked a location of " + name;
				else
					what = "untracked " + name;
				break;
		}
		report.log = at + what;
		return report;
	}

	/// Submits the part of an action the state can do: adding or removing a pick, untracking, and a click on a
	/// machine. The places module does the rest.
	/// @param[out] done when given, what a ClickMachine did.
	/// @return The state's result, or GOTO_BAD_ARGUMENT for any other action.
	inline int32_t ApplyToState(GoToItemState::State& state, const Action& action, GoToItemState::ClickEffect* done = nullptr)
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
			case Action::Op::ClickMachine: return state.ClickMachine(action.itemKey, action.sourceKey, done);
			default: return GOTO_BAD_ARGUMENT;
		}
		return state.Submit(command);
	}

	/// The words shown at a click that could do nothing, for kNoticeSeconds. `now` is seconds on any steady clock.
	/// @note Not synchronized: the owner's lock guards it between the game and render threads.
	struct Notice
	{
		std::string text;
		float       x = 0.0f, y = 0.0f; ///< the click, in viewport pixels
		double      shownAt = 0.0;

		/// True while the words should be drawn.
		bool Visible(double now) const { return !text.empty() && now >= shownAt && now - shownAt < kNoticeSeconds; }
	};
}

namespace GoToItemMapMarks
{
	/// Keeps `self`, clears the fault and log state, and registers the map-open callback.
	/// @note Call from PluginInit.
	void Init(IPluginSelf* self);
	/// Removes the hint, unregisters the map callback and drops the marks.
	/// @param onGameThread False at process exit or an off-thread unload, when no UObject may be touched.
	void Shutdown(IPluginSelf* self, bool onGameThread);
	/// Samples the map, keeps the hint up to date, applies a waiting click and copies the marks for Render. Clears
	/// the marks while the feature is off or no map is open. After a fault reading the map it stays off until
	/// RELOAD.
	/// @param world, deltaSeconds Not used.
	/// @note Game thread only.
	void Tick(SDK::UWorld* world, float deltaSeconds);
	/// Draws the last sampled marks and a click's notice, and records a click on the map for the next Tick.
	/// Also draws the hint over the map when the key bar cannot show it.
	/// Draws nothing while no map was sampled or every feature is off.
	/// @note Render thread. Touches no UObject.
	void Render(IModLoaderImGui* imgui);
}
