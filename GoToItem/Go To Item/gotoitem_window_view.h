#pragma once

/// @file
/// The drawing of the search window, on plain data: no API calls and no plugin state. The rows go through the SDK's shared drawer
/// (plugin_go_to_item_rows.h). The window code fills a Model from the plugin's state and runs Draw each frame; Draw reports what the
/// player clicked in an Action. Keeping it plain lets the same code run outside the game with sample data. The sizing helpers
/// (HeightFit, WidthGrip and the width and height functions) use no ImGui, so they can be tested on their own.
///
/// The draw functions belong on the render callback, inside an ImGui window.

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

/// The search window's view: its plain data, its sizing rules and its draw functions.
namespace GoToItemWindowView
{
	/// An item. The three kind values are the API's GOTO_KIND_*.
	constexpr uint32_t kKindItem = 0;
	/// A kind of map entry.
	constexpr uint32_t kKindMap = 1;
	/// A kind of ore.
	constexpr uint32_t kKindOre = 2;

	/// One thing that can be tracked: an item, a kind of map entry or a kind of ore.
	struct BrowseRow
	{
		uint32_t    kind = kKindItem;      ///< One of kKindItem, kKindMap, kKindOre.
		std::string key;                   ///< The target key the API takes.
		std::string name;                  ///< Shown name; the key when there is none.
		std::string lowerName;             ///< name in lower case, for the filter.
		std::string hint;                  ///< Dim text after the name; empty for an item with no station.
		std::string lowerHint;             ///< hint in lower case, for the filter.
		uint32_t    iconId        = 0;     ///< 0 = none.
		float       nearestMeters = -1.0f; ///< < 0 = no location known yet.
		bool        tracked       = false; ///< Whether the row's checkbox is ticked.
	};

	/// One location of a tracked target.
	struct SourceRow
	{
		uint64_t    key = 0;                ///< Identifies the location in a pick.
		std::string name;                   ///< Shown name of the location.
		float       distanceMeters = -1.0f; ///< < 0 = not known.
		bool        picked         = false; ///< Ticked: this location has its own tracker.
	};

	/// One tracked target, as listed under the search.
	struct TrackedRow
	{
		uint32_t               kind = kKindItem; ///< One of kKindItem, kKindMap, kKindOre.
		std::string            key;              ///< The target key the API takes.
		std::string            name;             ///< Shown name; the key when there is none.
		uint32_t               iconId    = 0;    ///< 0 = none.
		uint32_t               colorRgba = 0;    ///< 0xAARRGGBB.
		std::vector<SourceRow> sources;          ///< Nearest first, then picks that are not in the list; none picked = nearest mode.
	};

	/// Everything the window draws, filled by the window code each frame.
	struct Model
	{
		bool                    apiThere           = true;  ///< The plugin's API answered.
		bool                    off                = false; ///< Go to Item is turned off right now.
		bool                    catalogUnavailable = false; ///< The item list cannot be built on this game build.
		bool                    serverNeedsGti     = false; ///< A client's server never answered: it has no Go to Item.
		uint32_t                maxTracked         = 64;    ///< Cap on TrackingCount.
		std::string             capMessage;                 ///< Tooltip on a tick that cannot be ticked at the cap.
		uint32_t                rowsVersion = 0;            ///< Changes whenever `rows` is replaced.
		std::vector<BrowseRow>  rows;                       ///< Map entries, then ore, then items, each by name.
		std::vector<TrackedRow> tracked;                    ///< In tracking order.
	};

	/// What the window keeps between frames.
	struct State
	{
		GoToItemSearchList::State list;                   ///< The filter text and the highlight.
		std::string               pickerKey;              ///< The tracked target whose location list is open; empty for none.
		uint32_t                  pickerKind = kKindItem; ///< The kind that goes with pickerKey.
		std::string               status;                 ///< Why a click did nothing; cleared by a good click, filter change or reopening.
		bool                      untrackAll   = false;   ///< Yes was clicked in the Untrack all popup; cleared by UntrackAll.
		bool                      closeConfirm = false;   ///< The window was closed: an open Untrack all popup closes on the next draw.

		/// The rows that match the filter, as indexes into Model::rows. Rebuilt only when the rows or the filter text change.
		std::vector<uint32_t> matches;
		uint32_t              matchesVersion = 0;     ///< Model::rowsVersion the matches were built from.
		bool                  matchesValid   = false; ///< False until the first UpdateMatches.
		std::string           matchesFilter;          ///< Filter text the matches were built from.

		/// The locations of the target being drawn, in the drawer's form. Kept here so a frame allocates nothing once it has grown.
		std::vector<GoToItemRows::Location> locations;
	};

	/// What the player clicked this frame; the drawer's own type.
	using Action = GoToItemRows::Action;

	/// The font size the saved window sizes are measured at. Sizes scale from it with the current font.
	constexpr float kBaselineFontSize = 15.0f;
	/// The window's width at the baseline font until the player resizes it.
	constexpr float kDefaultWidth = 520.0f;
	/// The narrowest the player can make the window, at the baseline font.
	constexpr float kMinWidth = 400.0f;

	/// The width to give the window, in pixels: the width the player left it at, or the default, scaled to the current font, never
	/// narrower than kMinWidth or wider than the display. On a display narrower than kMinWidth the minimum wins.
	/// @param savedBase Saved width at the baseline font; 0 or less = none yet.
	/// @param fontScale Current font size over kBaselineFontSize.
	inline float WindowWidth(float savedBase, float fontScale, float displayWidth)
	{
		const float width = (savedBase > 0.0f ? savedBase : kDefaultWidth) * fontScale;
		const float most  = (std::max)(kMinWidth * fontScale, displayWidth);
		return (std::min)((std::max)(width, kMinWidth * fontScale), most);
	}

	/// The width as saved in the config: whole pixels at the baseline font, so the setting suits another resolution or font size.
	/// @param width Window width in screen pixels.
	inline int WidthToSave(float width, float fontScale)
	{
		return static_cast<int>(std::lround(width / fontScale));
	}

	/// The shortest the player can make the window, at the baseline font.
	constexpr float kMinHeight = 160.0f;

	/// The height to give the window once the player has set one, in pixels: scaled to the current font, never shorter than kMinHeight
	/// or taller than the display.
	/// @param userBase The player's height at the baseline font.
	inline float WindowHeight(float userBase, float fontScale, float displayHeight)
	{
		const float most = (std::max)(kMinHeight * fontScale, displayHeight);
		return (std::min)((std::max)(userBase * fontScale, kMinHeight * fontScale), most);
	}

	/// Where the window's top goes when it opens, as a fraction of the display's height.
	constexpr float kPlaceY = 0.25f;

	/// The height as saved in the config: whole pixels at the baseline font.
	inline int HeightToSave(float height, float fontScale)
	{
		return static_cast<int>(std::lround(height / fontScale));
	}

	/// The window's height. The loader gives the window the height hint every frame, so the hint has to say what height the window
	/// should have.
	///
	/// Until the player drags the window's bottom edge, the window fits its content. A height of 0 in the hint makes ImGui fit the
	/// window to its content, and while it is fitting it ignores a drag on the window's edge. So Hint() is 0 only while the content's
	/// height is changing (ImGui needs two frames to settle on it) and otherwise repeats the height the fit ended at.
	///
	/// After a drag the player's height is the hint, always, and the content scrolls.
	///
	/// With autoHeight (the Window.AutoHeight setting) the window always fits its content, in no more than `room`, the space below its
	/// top, and the player's height is kept but not used. The window then has no resize of its own (see WidthGrip) and so no drag on
	/// its bottom edge.
	struct HeightFit
	{
		float height     = 0.0f;  ///< The window's height when the last fit ended.
		float content    = -1.0f; ///< The content's height at the end of the last frame.
		int   fitFrames  = 2;     ///< Frames still to ask for a fit.
		float userBase   = 0.0f;  ///< The height the player gave the window, at the baseline font (0 = none yet).
		bool  autoHeight = false; ///< The window fits its content whatever height the player gave it.
		float room       = (std::numeric_limits<float>::max)(); ///< Space below the window's top; the auto height stays within it.

		/// Turns auto height on or off. A change makes the next frames fit again, so the window takes its new height at once.
		void SetAutoHeight(bool on)
		{
			if (autoHeight == on) return;
			autoHeight = on;
			content    = -1.0f;
			fitFrames  = 2;
		}

		/// The height hint for the next frame.
		/// @return Height in screen pixels, or 0 to have ImGui fit the content.
		float Hint(float fontScale, float displayHeight) const
		{
			if (userBase > 0.0f && !autoHeight) return WindowHeight(userBase, fontScale, displayHeight);
			if (fitFrames > 0) return 0.0f;
			return autoHeight ? (std::min)(height, (std::max)(room, kMinHeight * fontScale)) : height;
		}

		/// Call at the end of each frame. Starts a new fit when the content's height moves by half a pixel or more. Does nothing but
		/// record the room once the player has set a height and autoHeight is off.
		/// @param contentBottom The cursor's Y at the end of the content, in window pixels.
		/// @param windowHeight The window's current height.
		/// @param roomBelow Space below the window's top.
		void EndFrame(float contentBottom, float windowHeight, float roomBelow = (std::numeric_limits<float>::max)())
		{
			room = roomBelow;
			if (userBase > 0.0f && !autoHeight) return;
			const bool fitted = fitFrames > 0;
			if (std::fabs(contentBottom - content) >= 0.5f)
			{
				content   = contentBottom;
				fitFrames = 2;
			}
			else if (fitted)
				--fitFrames;
			if (fitted) height = windowHeight;
		}

		/// Keeps the player's height within the room below the window's top, so the bottom edge and the grip are on screen when the
		/// window opens. A height that fits is kept, and it never goes under kMinHeight.
		/// @param roomBelow Space below the window's top, in screen pixels.
		void LimitTo(float roomBelow, float fontScale)
		{
			if (userBase > 0.0f) userBase = (std::min)(userBase, (std::max)(roomBelow / fontScale, kMinHeight));
		}

		/// Detects a drag on the window's bottom edge: the mouse is down and the window is not the height the hint gave it. ImGui keeps
		/// the height in whole pixels, so a difference under one pixel is not a drag. The height the drag ends at becomes the player's
		/// height.
		/// @param hintUsed The hint this frame was drawn with; 0 while a fit runs, when ImGui takes no drag.
		/// @return True when the drag moved the height.
		bool Drag(float hintUsed, float windowHeight, bool mouseDown, float fontScale)
		{
			if (autoHeight || !mouseDown || hintUsed <= 0.0f || std::fabs(windowHeight - hintUsed) < 1.0f) return false;
			userBase = windowHeight / fontScale;
			return true;
		}
	};

	/// The window's right edge as a handle for the width, used while the window has no resize of its own (auto height: ImGui would also
	/// let the player drag the bottom edge).
	struct WidthGrip
	{
		bool  active     = false; ///< A drag is in progress.
		float startWidth = 0.0f;  ///< The window's width when the drag began.

		/// Call each frame.
		/// @param held The handle is held.
		/// @param dragDx How far the mouse has moved since the press, in pixels.
		/// @param windowWidth The window's current width.
		/// @return The width the drag asks for, or 0 when there is no drag.
		float Update(bool held, float dragDx, float windowWidth)
		{
			if (!held)
			{
				active = false;
				return 0.0f;
			}
			if (!active)
			{
				active     = true;
				startWidth = windowWidth;
			}
			return startWidth + dragDx;
		}
	};

	/// The handle's width at the baseline font: inside the window's own padding, so it never covers the content.
	constexpr float kGripWidth = 6.0f;

	/// Where the handle starts, as a window-local X. It runs along the window's edge, unless the window has a vertical scrollbar, which
	/// would cover it; then it moves to the content's right end, in the padding left of the scrollbar.
	/// @param contentRight Window-local X of the content's right end.
	inline float GripLeft(float windowWidth, float contentRight, bool hasScrollbar, float gripWidth)
	{
		return hasScrollbar ? contentRight : windowWidth - gripWidth;
	}

	/// Draws the handle along the window's right edge, as tall as the content, and feeds it to `grip`. The cursor is left where it was.
	/// @param contentBottom The cursor's Y at the end of the content.
	/// @return What WidthGrip::Update returns: the width asked for, or 0.
	/// @note Render callback, inside the window.
	float DrawWidthGrip(IModLoaderImGui* imgui, WidthGrip& grip, float contentBottom, float fontScale);

	/// What a row says when this client's server has no Go to Item (in place of the hint in the results, of the location line in the
	/// tracked list). Only tracked items: the server answers for those alone, while a map target or ore is read on the client
	/// itself.
	constexpr const char* kServerNeedsText = "Server needs Go to Item";
	/// Whether a row shows kServerNeedsText: a tracked item with no location on a server without Go to Item.
	inline bool ServerNeedsNote(const Model& model, uint32_t kind, bool tracked, bool hasLocation)
	{
		return model.serverNeedsGti && kind == kKindItem && tracked && !hasLocation;
	}

	/// GOTO_SOURCE_SELECTED in the API's source flags: the source is a pick.
	constexpr uint32_t kSourceSelectedFlag = 1u << 1;
	/// Whether the API's source flags mark a pick.
	inline bool IsPicked(uint32_t sourceFlags)
	{
		return (sourceFlags & kSourceSelectedFlag) != 0;
	}

	/// The number of picked locations of a target (0 = nearest mode).
	inline uint32_t PickCount(const TrackedRow& item)
	{
		uint32_t n = 0;
		for (const SourceRow& s : item.sources)
			if (s.picked) ++n;
		return n;
	}

	/// What the cap counts: a target with no picks is one tracker, and each pick is one. A place is a target with no picks, so it
	/// counts one.
	inline uint32_t TrackingCount(const Model& model)
	{
		uint32_t n = 0;
		for (const TrackedRow& item : model.tracked)
			n += (std::max)(1u, PickCount(item));
		return n;
	}

	/// Whether the tracking cap is reached, so nothing more can be ticked.
	inline bool Full(const Model& model)
	{
		return TrackingCount(model) >= model.maxTracked;
	}

	/// Fills state.matches for `filter` when the filter or the model's rows changed since the last call, best match first (see
	/// gotoitem_browse_match.h). A changed filter also clears state.status.
	/// @return True when the matches were rebuilt.
	bool UpdateMatches(const Model& model, State& state, const char* filter);

	/// Draws the window's content in the current ImGui window.
	/// @param hooks Gives the rows their icons; may be null.
	/// @param action Receives what the player clicked; the caller carries it out.
	/// @note Render callback.
	void Draw(IModLoaderImGui* imgui, IPluginHooks* hooks, const Model& model, State& state, Action& action);

	/// The "Tracking N" heading. With N > 0 an Untrack all button sits beside it and opens the "Untrack all N?" Yes/No popup (Yes sets
	/// state.untrackAll); with N = 0 it is a plain heading. Draw calls it; it is declared here for the unit test.
	void DrawTrackingHeading(IModLoaderImGui* imgui, const Model& model, State& state);

	/// Run after Draw set state.untrackAll. Every tracked row goes through `untrack`, the call a single untick makes, so the state,
	/// colours and config end up as if each was unticked in turn. The matching browse rows show unticked at once.
	/// @param untrack The API's UntrackTarget; a negative result leaves that row as it was.
	void UntrackAll(Model& model, State& state, int32_t (*untrack)(uint32_t kind, const char* key));
}
