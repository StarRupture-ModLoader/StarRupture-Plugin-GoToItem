#pragma once

/// @file
/// Which locator arrows and which full-map marks a tracked target gets, from its picks and sources in the snapshot. Plain logic with no
/// ImGui or game types, so it can be tested outside the game. The pins (gotoitem_pins.cpp) and the map marks (gotoitem_mapmarks) both
/// read it, so an arrow and its mark agree. Safe on any thread that holds the snapshot.

#include "gotoitem_state.h"

namespace GoToItemPins
{
	/// Calls emit(x, y, z, meters) for each locator arrow a target gets: one per located pick, or, when no pick is located, one at its
	/// nearest source (sources are nearest first). A target with neither gets no arrow.
	template <class Emit>
	inline void ForEachArrow(const GoToItemState::ItemView& item, Emit&& emit)
	{
		bool picked = false;
		for (const GoToItemState::PickView& p : item.picks)
		{
			if (!p.located) continue;
			picked = true;
			emit(p.x, p.y, p.z, p.distanceMeters);
		}
		if (!picked && !item.sources.empty())
		{
			const GoToItemState::SourceView& s = item.sources.front();
			emit(s.x, s.y, s.z, s.distanceMeters);
		}
	}

	/// How a location looks on the full map. Picked and Nearest both have an arrow.
	enum class MarkStyle
	{
		Plain,   ///< Neither picked nor the arrow's target.
		Nearest, ///< Where the arrow goes while no location is ticked.
		Picked   ///< A location the player ticked.
	};

	/// Calls emit(key, x, y, style) for every location of a target the map shows: each listed source, and each located pick the sources
	/// do not show (it dropped out of the list and keeps its last known spot).
	/// @param emit `key` is the location key.
	template <class Emit>
	inline void ForEachLocatedMark(const GoToItemState::ItemView& item, Emit&& emit)
	{
		bool picked = false;
		for (const GoToItemState::PickView& p : item.picks)
			picked = picked || p.located;

		for (size_t i = 0; i < item.sources.size(); ++i)
		{
			const GoToItemState::SourceView& s     = item.sources[i];
			MarkStyle                        style = MarkStyle::Plain;
			if (s.flags & GOTO_SOURCE_SELECTED)
				style = MarkStyle::Picked;
			else if (!picked && i == 0)
				style = MarkStyle::Nearest;
			emit(s.key, s.x, s.y, style);
		}
		for (const GoToItemState::PickView& p : item.picks)
		{
			if (!p.located) continue;
			bool shown = false;
			for (const GoToItemState::SourceView& s : item.sources)
				shown = shown || (s.key == p.key && (s.flags & GOTO_SOURCE_SELECTED));
			if (!shown) emit(p.key, p.x, p.y, MarkStyle::Picked);
		}
	}

	/// Calls emit(x, y, style) for every location of a target the map shows (see ForEachLocatedMark).
	template <class Emit>
	inline void ForEachMark(const GoToItemState::ItemView& item, Emit&& emit)
	{
		ForEachLocatedMark(item, [&](uint64_t, double x, double y, MarkStyle style) { emit(x, y, style); });
	}
}
