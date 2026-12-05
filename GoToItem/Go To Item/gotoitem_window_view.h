#pragma once

// The drawing of the search window, on plain data: no API calls and no plugin
// state; the rows go through the SDK's shared drawer (plugin_go_to_item_rows.h).
// The window code fills a Model from the plugin's API and runs Draw each frame; Draw reports what the player clicked in an Action. Keeping it
// plain lets the preview harness render the same code with sample data.

#include "gotoitem_search_list.h"
#include "plugin_go_to_item_rows.h"
#include "plugin_interface.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

struct IModLoaderImGui;
struct IPluginHooks;

namespace GoToItemWindowView
{
	// The kinds a row or a tracked target can have. The values are the API's GOTO_KIND_*.
	constexpr uint32_t kKindItem = 0;
	constexpr uint32_t kKindMap = 1;
	constexpr uint32_t kKindOre = 2;

	// One thing that can be tracked: an item, a kind of map entry or a kind of ore.
	struct BrowseRow
	{
		uint32_t    kind = kKindItem;
		std::string key;
		std::string name;
		std::string lowerName;     // name in lower case, for the filter
		std::string hint;          // dim text after the name; empty for an item
		std::string lowerHint;     // hint in lower case, for the filter
		uint32_t    iconId = 0;    // 0 = none
		float       nearestMeters = -1.0f;   // < 0 = no location known yet
		bool        tracked = false;
	};

	struct SourceRow
	{
		uint64_t    key = 0;
		std::string name;
		float       distanceMeters = -1.0f;
		bool        picked = false;          // ticked: this location has its own tracker
	};

	struct TrackedRow
	{
		uint32_t    kind = kKindItem;
		std::string key;
		std::string name;
		uint32_t    iconId = 0;
		uint32_t    colorRgba = 0;           // 0xAARRGGBB
		std::vector<SourceRow> sources;      // nearest first, then picks that are out of the list; none picked = nearest mode
	};

	struct Model
	{
		bool                    apiThere = true;      // the plugin's API answered
		bool                    off = false;          // GoToItem is turned off right now
		bool                    catalogUnavailable = false;   // the item list cannot be built on this game build
		bool                    serverNeedsGti = false;       // a client's server never answered: it has no Go to Item
		uint32_t                maxTracked = 64;
		std::string             capMessage;           // the tooltip on a tick that cannot be ticked at the cap
		uint32_t                rowsVersion = 0;      // changes whenever `rows` is replaced
		std::vector<BrowseRow>  rows;                 // map entries, then ore, then items, each by name
		std::vector<TrackedRow> tracked;              // in tracking order
	};

	// What the window keeps between frames.
	struct State
	{
		GoToItemSearchList::State list;      // the filter text and the highlight
		std::string pickerKey;               // the tracked target whose location list is open
		uint32_t    pickerKind = kKindItem;
		std::string status;                  // why the last click did nothing; cleared when the filter text changes
		float       trackedHeight = 0.0f;    // what the tracked list took last frame; sizes its scrolling region
		bool        untrackAll = false;      // Yes was clicked in the Untrack all popup; the window clears it once it has untracked the rows
		bool        closeConfirm = false;    // the window was closed: the Untrack all popup, if still open, closes on the next draw

		// The rows that match the filter, as indexes into Model::rows. Rebuilt
		// only when the rows or the filter text change.
		std::vector<uint32_t> matches;
		uint32_t    matchesVersion = 0;
		bool        matchesValid = false;
		std::string matchesFilter;

		// The locations of the target being drawn, in the form the drawer takes. Kept
		// here so a frame allocates nothing once it has grown.
		std::vector<GoToItemRows::Location> locations;
	};

	// What the player clicked this frame; the drawer's own type.
	using Action = GoToItemRows::Action;

	// The window's width at the baseline font size, and the narrowest the player can
	// make it. Both scale with the font, like the rest of the window.
	constexpr float kBaselineFontSize = 15.0f;
	constexpr float kDefaultWidth = 520.0f;
	constexpr float kMinWidth = 400.0f;

	// The width to give the window: the width the player left it at (savedBase, at
	// the baseline font; 0 = none yet) or the default, scaled to the current font,
	// never narrower than kMinWidth or wider than the display.
	inline float WindowWidth(float savedBase, float fontScale, float displayWidth)
	{
		const float width = (savedBase > 0.0f ? savedBase : kDefaultWidth) * fontScale;
		const float most = (std::max)(kMinWidth * fontScale, displayWidth);
		return (std::min)((std::max)(width, kMinWidth * fontScale), most);
	}

	// The width as saved in the config: whole pixels at the baseline font, so the
	// same setting suits another resolution or font size.
	inline int WidthToSave(float width, float fontScale)
	{
		return static_cast<int>(std::lround(width / fontScale));
	}

	// The window's height at the baseline font size, and the shortest the player can
	// make it. Both scale with the font, like the width.
	constexpr float kMinHeight = 160.0f;

	// The height to give the window once the player has set one (userBase, at the
	// baseline font), scaled to the current font, never shorter than kMinHeight or
	// taller than the display.
	inline float WindowHeight(float userBase, float fontScale, float displayHeight)
	{
		const float most = (std::max)(kMinHeight * fontScale, displayHeight);
		return (std::min)((std::max)(userBase * fontScale, kMinHeight * fontScale), most);
	}

	// Where the window's top goes when it opens, as a fraction of the display's height.
	constexpr float kPlaceY = 0.25f;

	// The height as saved in the config: whole pixels at the baseline font.
	inline int HeightToSave(float height, float fontScale)
	{
		return static_cast<int>(std::lround(height / fontScale));
	}

	// The window's height. The loader gives the window the height hint every frame, so the
	// hint has to say what height the window should have.
	//
	// Until the player drags the window's bottom edge, the window fits its content. A height
	// of 0 in the hint makes ImGui fit the window to its content, and while it is fitting it
	// ignores a drag on the window's edge. So Hint() is 0 only while the content's height is
	// changing (ImGui needs two frames to settle on it) and otherwise repeats the height the
	// fit ended at.
	//
	// After a drag the player's height is the hint, always, and the content scrolls.
	//
	// With autoHeight (the Window.AutoHeight setting) the window always fits its content, in
	// no more than `room`, the space below its top, and the player's height is kept but not
	// used. The window then has no resize of its own (see WidthGrip) and so no drag on its
	// bottom edge.
	struct HeightFit
	{
		float height = 0.0f;       // the window's height when the last fit ended
		float content = -1.0f;     // the content's height at the end of the last frame
		int   fitFrames = 2;       // frames still to ask for a fit
		float userBase = 0.0f;     // the height the player gave the window, at the baseline font (0 = none yet)
		bool  autoHeight = false;  // the window fits its content whatever height the player gave it
		float room = (std::numeric_limits<float>::max)();   // the space below the window's top; the auto height stays within it

		// Turns auto height on or off. A change makes the next frames fit again, so the
		// window takes its new height at once.
		void SetAutoHeight(bool on)
		{
			if (autoHeight == on)
				return;
			autoHeight = on;
			content = -1.0f;
			fitFrames = 2;
		}

		float Hint(float fontScale, float displayHeight) const
		{
			if (userBase > 0.0f && !autoHeight)
				return WindowHeight(userBase, fontScale, displayHeight);
			if (fitFrames > 0)
				return 0.0f;
			return autoHeight ? (std::min)(height, (std::max)(room, kMinHeight * fontScale)) : height;
		}

		// At the end of a frame: where the content ends and how tall the window is, and the
		// room below the window's top. Nothing to fit once the player has set a height,
		// unless the window fits its content whatever the player set.
		void EndFrame(float contentBottom, float windowHeight, float roomBelow = (std::numeric_limits<float>::max)())
		{
			room = roomBelow;
			if (userBase > 0.0f && !autoHeight)
				return;
			const bool fitted = fitFrames > 0;
			if (std::fabs(contentBottom - content) >= 0.5f)
			{
				content = contentBottom;
				fitFrames = 2;
			}
			else if (fitted)
				--fitFrames;
			if (fitted)
				height = windowHeight;
		}

		// Keeps the player's height within the room below the window's top, so the bottom
		// edge and the grip are on screen when the window opens. A height that fits is kept.
		void LimitTo(float room, float fontScale)
		{
			if (userBase > 0.0f)
				userBase = (std::min)(userBase, (std::max)(room / fontScale, kMinHeight));
		}

		// A drag on the window's bottom edge: the mouse is down and the window is not the
		// height the hint gave it (hintUsed, which is 0 while a fit runs; ImGui does not
		// take a drag then). ImGui keeps the height in whole pixels, so a difference under
		// one pixel is not a drag. The height it ends at becomes the player's height.
		// Returns true when the drag moved the height.
		bool Drag(float hintUsed, float windowHeight, bool mouseDown, float fontScale)
		{
			if (autoHeight || !mouseDown || hintUsed <= 0.0f || std::fabs(windowHeight - hintUsed) < 1.0f)
				return false;
			userBase = windowHeight / fontScale;
			return true;
		}
	};

	// The window's right edge as a handle for the width, used while the window has no
	// resize of its own (auto height: ImGui would also let the player drag the bottom edge).
	// Update is called each frame with whether the handle is held, how far the mouse has
	// moved since the press and the window's current width; it returns the width the drag
	// asks for, or 0 when there is no drag.
	struct WidthGrip
	{
		bool  active = false;
		float startWidth = 0.0f;

		float Update(bool held, float dragDx, float windowWidth)
		{
			if (!held)
			{
				active = false;
				return 0.0f;
			}
			if (!active)
			{
				active = true;
				startWidth = windowWidth;
			}
			return startWidth + dragDx;
		}
	};

	// The handle's width at the baseline font: inside the window's own padding, so it never
	// covers the content.
	constexpr float kGripWidth = 6.0f;

	// Where the handle starts (window-local X). Along the window's edge, unless the window
	// has a vertical scrollbar: that would cover the handle, so it moves to the content's
	// right end (contentRight), in the padding left of the scrollbar.
	inline float GripLeft(float windowWidth, float contentRight, bool hasScrollbar, float gripWidth)
	{
		return hasScrollbar ? contentRight : windowWidth - gripWidth;
	}

	// Draws the handle along the window's right edge, as tall as the content (contentBottom,
	// the cursor's Y at the end of the content), and returns what WidthGrip::Update does.
	// The cursor is left where it was.
	float DrawWidthGrip(IModLoaderImGui* imgui, WidthGrip& grip, float contentBottom, float fontScale);

	// What an item row says in place of its location when the server of this client
	// has no Go to Item. Only tracked items: the server answers for those alone, and a
	// map target or ore is read on the client itself.
	constexpr const char* kServerNeedsText = "Server needs Go to Item";
	inline bool ServerNeedsNote(const Model& model, uint32_t kind, bool tracked, bool hasLocation)
	{
		return model.serverNeedsGti && kind == kKindItem && tracked && !hasLocation;
	}

	// GOTO_SOURCE_SELECTED in the API's source flags: the source is a pick.
	constexpr uint32_t kSourceSelectedFlag = 1u << 1;
	inline bool IsPicked(uint32_t sourceFlags)
	{
		return (sourceFlags & kSourceSelectedFlag) != 0;
	}

	// The number of picked locations of a target (0 = nearest mode).
	inline uint32_t PickCount(const TrackedRow& item)
	{
		uint32_t n = 0;
		for (const SourceRow& s : item.sources)
			if (s.picked)
				++n;
		return n;
	}

	// What the cap counts: a target with no picks is one tracker, each pick is one.
	// A place is a target with no picks, so it counts one.
	inline uint32_t TrackingCount(const Model& model)
	{
		uint32_t n = 0;
		for (const TrackedRow& item : model.tracked)
			n += (std::max)(1u, PickCount(item));
		return n;
	}

	inline bool Full(const Model& model)
	{
		return TrackingCount(model) >= model.maxTracked;
	}

	// The height of the tracked list's scrolling region: what the list took last frame,
	// at most maxHeight; the most before it has been measured. The list scrolls when
	// it is taller, so up to 64 trackers never overflow the window.
	inline float ScrollHeight(float contentHeight, float maxHeight)
	{
		return contentHeight > 0.0f ? (std::min)(contentHeight, maxHeight) : maxHeight;
	}

	// Fills state.matches for `filter` when it or the model's rows changed since the
	// last call, best match first (see gotoitem_browse_match.h); returns true when it did.
	bool UpdateMatches(const Model& model, State& state, const char* filter);

	// Draws the window's content in the current ImGui window. hooks (may be null)
	// gives the rows their icons.
	void Draw(IModLoaderImGui* imgui, IPluginHooks* hooks, const Model& model, State& state, Action& action);

	// The "Tracking N" heading: with N > 0 an Untrack all button beside it, which opens
	// the "Untrack all N?" Yes/No popup (Yes raises state.untrackAll); with N = 0 the
	// plain heading. Draw calls it; it is declared for the unit test.
	void DrawTrackingHeading(IModLoaderImGui* imgui, const Model& model, State& state);

	// Runs after Draw raised state.untrackAll: every tracked row goes through `untrack`,
	// the call a single untick makes, so the state, the colours and the config end up as
	// if each was unticked in turn. The browse rows show unticked at once.
	void UntrackAll(Model& model, State& state, int32_t (*untrack)(uint32_t kind, const char* key));
}
