/// @file
/// Runs the search window: registers the ImGui widget and its keys, turns the plugin's state into the view's Model each frame, carries
/// out what the view reports as clicked, and saves the size the player gave the window.
///
/// Threads: RenderWidget and what it calls (RefreshModel, RebuildRows, RefreshTracked, RunAction, TrackResize) run on the render
/// callback. OnTick runs on the game tick and does the config writes. The key callbacks, Open and Close touch no UObject or
/// render-side data: they set atomics, the input capture token and the Escape flag, call loader hooks, refresh the cached AutoHeight
/// setting and tell the state whether the browse list is wanted. OnTick and Shutdown also call Close.

#include "gotoitem_window.h"

#include "Plugin Core/Helpers/plugin_helpers.h"
#include "gotoitem_api.h"
#include "gotoitem_browse_match.h"
#include "gotoitem_catalog.h"
#include "gotoitem_config.h"
#include "gotoitem_fields.h"
#include "gotoitem_names.h"
#include "gotoitem_net.h"
#include "gotoitem_state.h"
#include "gotoitem_window_view.h"
#include "plugin_go_to_item.h"
#include "plugin_images.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>

namespace GoToItemWindow
{
	namespace
	{
		static_assert(GoToItemWindowView::kSourceSelectedFlag == GOTO_SOURCE_SELECTED, "the view's pick flag must be the API's");

		IPluginSelf*      g_self             = nullptr;
		WidgetHandle      g_widget           = nullptr;
		PluginWidgetDesc  g_desc             = {};
		PluginWindowHints g_hints            = {};
		void*             g_captureToken     = nullptr;
		bool              g_keyRegistered    = false;
		bool              g_escapeRegistered = false;
		bool              g_tickRegistered   = false;

		// Written by the keybind callbacks, read by the render callback.
		std::atomic<bool> g_open{ false };
		std::atomic<bool> g_focusFilter{ false };
		std::atomic<int>  g_placeFrames{ 0 };
		std::atomic<bool> g_resetStatus{ false };
		std::atomic<bool> g_closeConfirm{ false };

		// Set by the render callback when GoToItem is off; the tick closes the window.
		std::atomic<bool> g_closeRequested{ false };

		// Render thread only.
		GoToItemWindowView::Model                      g_model;
		GoToItemWindowView::State                      g_state;
		uint32_t                                       g_browseVersion = 0;
		bool                                           g_haveModel     = false;
		std::shared_ptr<const GoToItemState::Snapshot> g_snapshot;
		float                                          g_displayW = 1920.0f;
		float                                          g_displayH = 1080.0f;

		// The width the player gave the window, at the baseline font (0 = none yet).
		// Kept from a drag until it is saved; the saving waits for the mouse button
		// to come up, so it is written once per resize.
		float g_widthBase  = 0.0f;
		bool  g_widthDirty = false;

		// The window's height: fitted to its content until the player drags the bottom
		// edge, then the height the player gave it (see HeightFit). Saved like the width.
		GoToItemWindowView::HeightFit g_fit;
		GoToItemWindowView::WidthGrip g_grip;
		bool                          g_heightDirty = false;

		// The width and height to save, set by the render callback and written by the
		// tick (0 = none).
		std::atomic<int> g_pendingWidth{ 0 };
		std::atomic<int> g_pendingHeight{ 0 };

		/// Replaces the model's browse rows with those of a browse snapshot, sorted as the view shows them: map entries, then ore, then
		/// items, each by name. The window opens on the places and items come by search.
		/// @note Render callback. Called only when the snapshot's version moves, not every frame.
		void RebuildRows(GoToItemWindowView::Model& model, const GoToItemState::Browse& browse)
		{
			using namespace GoToItemWindowView;

			model.rows.clear();
			model.rows.reserve(browse.rows.size());
			for (const GoToItemState::BrowseRow& in : browse.rows)
			{
				BrowseRow row;
				row.kind          = in.kind;
				row.key           = in.key;
				row.name          = in.name.empty() ? in.key : in.name;
				row.lowerName     = GoToItemBrowseMatch::ToLower(row.name);
				row.hint          = GoToItemBrowseMatch::RowHint(row.kind, row.key, in.hint);
				row.lowerHint     = GoToItemBrowseMatch::ToLower(row.hint);
				row.iconId        = in.iconId;
				row.nearestMeters = in.nearestMeters;
				row.tracked       = in.tracked;
				model.rows.push_back(std::move(row));
			}
			GoToItemBrowseMatch::SortRows(model.rows);
			model.rowsVersion = browse.version;
		}

		/// Rebuilds the model's tracked targets, with their icons and distances, whenever the tracker publishes a new snapshot, so
		/// distances follow the player and a place (which is not in the browse list) gets its icon too. Does nothing while the
		/// snapshot is the one already used.
		/// @note Render callback.
		void RefreshTracked()
		{
			using namespace GoToItemWindowView;

			std::shared_ptr<const GoToItemState::Snapshot> snapshot = GoToItemState::Instance().GetSnapshot();
			if (!snapshot || snapshot == g_snapshot) return;
			g_snapshot = snapshot;

			g_model.tracked.clear();
			for (const GoToItemState::ItemView& item : snapshot->tracked)
			{
				TrackedRow row;
				row.kind      = item.kind;
				row.key       = item.itemKey;
				row.name      = item.displayName.empty() ? item.itemKey : item.displayName;
				row.iconId    = item.iconId;
				row.colorRgba = item.colorRgba;
				// A pick the list does not hold (too far for the 16) still counts and
				// can still be unticked: SourcesWithPicks puts it after the list.
				std::vector<GoToItemState::SourceView> shown;
				GoToItemState::SourcesWithPicks(item, shown);
				for (const GoToItemState::SourceView& source : shown)
				{
					SourceRow out;
					out.key            = source.key;
					out.name           = source.name;
					out.distanceMeters = source.distanceMeters;
					out.picked         = IsPicked(source.flags);
					row.sources.push_back(std::move(out));
				}
				g_model.tracked.push_back(std::move(row));
			}
		}

		/// Brings the model up to date for this frame. Browse rows are rebuilt only when the browse version moves (the state builds
		/// that list about once a second, so distances follow the player).
		/// @param api The plugin's API, for the tracking cap and the text of its result codes.
		/// @note Render callback.
		void RefreshModel(const GoToItemApi* api)
		{
			const std::shared_ptr<const GoToItemState::Browse> browse = GoToItemState::Instance().GetBrowse();
			if (!g_haveModel || browse->version != g_browseVersion)
			{
				RebuildRows(g_model, *browse);
				g_browseVersion = browse->version;
			}
			g_model.catalogUnavailable = GoToItemCatalog::GetState() == GoToItemCatalog::State::Unavailable;
			g_model.serverNeedsGti     = GoToItemNet::ServerNeedsGoToItem();
			g_model.maxTracked         = api->maxTrackedItems;
			if (g_model.capMessage.empty() && api->ResultToString) g_model.capMessage = api->ResultToString(GOTO_TRACKED_LIMIT);
			RefreshTracked();
			g_haveModel = true;
		}

		/// Does what the player clicked: track, untrack, select a source, or add or remove a picked location. A failure puts the API's
		/// text for it in the window's status line. A successful track or untrack ticks or unticks the browse row at once; the next
		/// browse snapshot confirms it.
		/// @param api Must have TrackTarget, UntrackTarget and SelectTargetSource.
		/// @note Render callback.
		void RunAction(const GoToItemApi* api, const GoToItemWindowView::Action& action)
		{
			using Op = GoToItemWindowView::Action::Op;

			int32_t result = GOTO_OK;
			switch (action.op)
			{
				case Op::Track: result = api->TrackTarget(action.kind, action.key.c_str()); break;
				case Op::Untrack: result = api->UntrackTarget(action.kind, action.key.c_str()); break;
				case Op::Select: result = api->SelectTargetSource(action.kind, action.key.c_str(), action.sourceKey); break;
				case Op::AddPick:
				case Op::RemovePick:
				{
					GoToItemState::Command command;
					command.type = action.op == Op::AddPick ? GoToItemState::CommandType::AddPick : GoToItemState::CommandType::RemovePick;
					command.kind = action.kind;
					command.itemKey   = action.key;
					command.sourceKey = action.sourceKey;
					result            = GoToItemState::Instance().Submit(command);
					break;
				}
				case Op::None: return;
			}

			if (result < 0)
			{
				g_state.status = api->ResultToString ? api->ResultToString(result) : "That did not work.";
				return;
			}
			g_state.status.clear();

			// Show the new tick at once; the next browse snapshot confirms it.
			if (action.op == Op::Track || action.op == Op::Untrack)
				for (GoToItemWindowView::BrowseRow& row : g_model.rows)
					if (row.kind == action.kind && GoToItem::SameName(row.key, action.key)) row.tracked = action.op == Op::Track;
		}

		/// Follows a drag on the window's edge. The size it ends at becomes the window's size at once (the hints apply every frame, so
		/// they must follow the drag) and, once the mouse button is up, is handed to the tick to be saved, one write per resize.
		///
		/// ImGui keeps the size in whole pixels, so a difference under one pixel is the hint's fraction and not a drag, and a size is
		/// only taken while the button is down. With AutoHeight on, the height always fits the content and only the width grip resizes;
		/// with it off, the height fits until the player sets one (see HeightFit).
		/// @pre Called at the end of the frame, inside the window, on the render callback.
		void TrackResize(IModLoaderImGui* imgui, float fontScale)
		{
			float width = 0.0f, height = 0.0f;
			imgui->GetWindowSize(&width, &height);
			const bool  mouseDown     = imgui->IsMouseDown(0);
			const bool  autoHeight    = g_fit.autoHeight;
			const float contentBottom = imgui->GetCursorPosY();
			if (autoHeight)
			{
				// No resize of the window's own: the handle on its right edge drags the width.
				const float asked = GoToItemWindowView::DrawWidthGrip(imgui, g_grip, contentBottom, fontScale);
				if (asked > 0.0f)
				{
					g_widthBase  = asked / fontScale;
					g_widthDirty = true;
				}
			}
			else if (g_fit.Drag(g_hints.height, height, mouseDown, fontScale))
				g_heightDirty = true;
			float windowX = 0.0f, windowY = 0.0f;
			imgui->GetWindowPos(&windowX, &windowY);
			g_fit.EndFrame(contentBottom, height, (std::max)(0.0f, g_displayH - windowY));
			g_hints.height = g_fit.Hint(fontScale, g_displayH); // the next frame's window size, so a change fits at once
			if (!autoHeight && mouseDown && std::fabs(width - g_hints.width) >= 1.0f)
			{
				g_widthBase  = width / fontScale;
				g_widthDirty = true;
			}
			if (g_widthDirty && !mouseDown)
			{
				const float settled = GoToItemWindowView::WindowWidth(g_widthBase, fontScale, g_displayW);
				g_pendingWidth.store((std::max)(1, GoToItemWindowView::WidthToSave(settled, fontScale)));
				g_widthDirty = false;
			}
			if (g_heightDirty && !mouseDown)
			{
				g_pendingHeight.store((std::max)(1, GoToItemWindowView::HeightToSave(g_hints.height, fontScale)));
				g_heightDirty = false;
			}
		}

		/// The window's draw function: sets the size and position hints, builds the model, draws the view, runs the clicked action and
		/// tracks resizes. While Go to Item is off it draws a short note and asks the tick to close the window.
		/// @note Render callback, only while the widget is visible.
		void RenderWidget(IModLoaderImGui* imgui)
		{
			if (!imgui) return;

			const float fontScale = (std::max)(1.0f, imgui->GetFontSize() / GoToItemWindowView::kBaselineFontSize);
			imgui->GetDisplaySize(&g_displayW, &g_displayH);
			g_hints.width = GoToItemWindowView::WindowWidth(g_widthBase, fontScale, g_displayW);

			// Auto height: the window has no resize of its own, so its bottom edge cannot be
			// dragged; the width has a handle of ours (TrackResize).
			g_fit.SetAutoHeight(GoToItemConfig::GetAutoHeight());
			if (g_fit.autoHeight)
				g_hints.extra_window_flags |= PluginWindowFlags_NoResize;
			else
				g_hints.extra_window_flags &= ~PluginWindowFlags_NoResize;

			// The window is placed on the frames after it opens and then left for
			// the player to move.
			if (g_placeFrames.load() > 0)
			{
				g_placeFrames.fetch_sub(1);
				g_hints.pos_x = g_displayW * 0.5f;
				g_hints.pos_y = g_displayH * GoToItemWindowView::kPlaceY;
				g_fit.LimitTo(g_displayH * (1.0f - GoToItemWindowView::kPlaceY), fontScale);
			}
			else
			{
				g_hints.pos_x = -1.0f;
				g_hints.pos_y = -1.0f;
			}

			IPluginHooks* hooks = g_self ? g_self->hooks : nullptr;
			if (g_focusFilter.exchange(false)) g_state.list.focusFilter = true;
			if (g_resetStatus.exchange(false)) g_state.status.clear();
			if (g_closeConfirm.exchange(false)) g_state.closeConfirm = true;

			// Turned off (a host denied it, or nothing resolved): the window closes
			// on the next tick and stays closed when GoToItem comes back.
			if (!GoToItemFields::AnyFeatureOn())
			{
				g_closeRequested.store(true);
				GoToItemWindowView::Model off;
				off.off = true;
				GoToItemWindowView::Action ignored;
				GoToItemWindowView::Draw(imgui, hooks, off, g_state, ignored);
				TrackResize(imgui, fontScale);
				return;
			}

			const GoToItemApi* api = GoToItem::Get();
			if (!api || !GOTOITEM_HAS(api, TrackTarget) || !GOTOITEM_HAS(api, UntrackTarget) || !GOTOITEM_HAS(api, SelectTargetSource))
			{
				GoToItemWindowView::Model none;
				none.apiThere = false;
				GoToItemWindowView::Action ignored;
				GoToItemWindowView::Draw(imgui, hooks, none, g_state, ignored);
				TrackResize(imgui, fontScale);
				return;
			}

			RefreshModel(api);
			GoToItemWindowView::Action action;
			GoToItemWindowView::Draw(imgui, hooks, g_model, g_state, action);
			{
				// The window is Go to Item itself, so it works with PublicApi off.
				const GoToItemApiImpl::InternalScope internal;
				RunAction(api, action);
				if (g_state.untrackAll) GoToItemWindowView::UntrackAll(g_model, g_state, api->UntrackTarget);
			}
			TrackResize(imgui, fontScale);
		}

		/// Escape key callback: closes the window.
		void OnEscapePressed(EModKey, EModKeyEvent);
		/// Closes the window if it is open.
		void Close();

		/// Binds Escape to close the window. Does nothing if already bound or there are no input hooks.
		void AcquireEscape()
		{
			if (g_escapeRegistered || !g_self || !g_self->hooks->Input) return;
			g_self->hooks->Input->RegisterKeybindByName("Escape", EModKeyEvent::Pressed, &OnEscapePressed);
			g_escapeRegistered = true;
		}

		/// Removes the Escape binding AcquireEscape made, if any.
		void ReleaseEscape()
		{
			if (!g_escapeRegistered || !g_self || !g_self->hooks->Input) return;
			g_self->hooks->Input->UnregisterKeybindByName("Escape", EModKeyEvent::Pressed, &OnEscapePressed);
			g_escapeRegistered = false;
		}

		/// Shows the window, takes input capture, asks for the browse list, focuses the filter and binds Escape. Does nothing if
		/// already open. The window is placed on the first two frames after this and is then the player's to move.
		void Open()
		{
			if (g_open.exchange(true)) return;
			GoToItemConfig::RefreshAutoHeight();
			g_placeFrames.store(2);
			g_focusFilter.store(true);
			g_resetStatus.store(true);
			GoToItemState::Instance().SetBrowseWanted(true);
			if (g_self && g_self->hooks->UI && g_widget)
			{
				g_self->hooks->UI->SetWidgetVisible(g_widget, true);
				if (!g_captureToken) g_captureToken = g_self->hooks->UI->AcquireInputCapture();
			}
			AcquireEscape();
		}

		/// Hides the window, releases input capture and the Escape binding, and stops asking for the browse list. Does nothing if
		/// already closed. Also asks the next draw to close an Untrack all popup that was still up.
		void Close()
		{
			if (!g_open.exchange(false)) return;
			// A modal that was up stays open in ImGui while the window is not drawn.
			g_closeConfirm.store(true);
			GoToItemState::Instance().SetBrowseWanted(false);
			if (g_self && g_self->hooks->UI && g_widget)
			{
				g_self->hooks->UI->SetWidgetVisible(g_widget, false);
				if (g_captureToken) g_self->hooks->UI->ReleaseInputCapture(g_captureToken);
				g_captureToken = nullptr;
			}
			ReleaseEscape();
		}

		/// Escape key callback, bound only while the window is open.
		void OnEscapePressed(EModKey, EModKeyEvent)
		{
			Close();
		}

		/// Closes the window when the render callback asked for it, and writes a resized width or height to the config.
		/// @note Game tick.
		void OnTick(float)
		{
			if (g_closeRequested.exchange(false)) Close();
			const int width = g_pendingWidth.exchange(0);
			if (width > 0) GoToItemConfig::SaveWindowWidth(width);
			const int height = g_pendingHeight.exchange(0);
			if (height > 0) GoToItemConfig::SaveWindowHeight(height);
		}

		/// Toggle key callback: closes an open window; opens a closed one only while Go to Item has a feature on.
		void OnWindowKeyPressed(EModKey, EModKeyEvent)
		{
			if (g_open.load())
				Close();
			else if (GoToItemFields::AnyFeatureOn())
				Open();
		}
	}

	void Init(IPluginSelf* self)
	{
		g_self = self;
		if (!self || !self->hooks || !self->hooks->UI)
		{
			LOG_WARN("GoToItemWindow: UI hooks unavailable, the window is off");
			return;
		}

		g_widthBase  = static_cast<float>(GoToItemConfig::GetWindowWidth());
		g_widthDirty = false;
		g_pendingWidth.store(0);
		g_heightDirty = false;
		g_pendingHeight.store(0);
		g_hints.width     = GoToItemWindowView::WindowWidth(g_widthBase, 1.0f, g_displayW);
		g_fit             = GoToItemWindowView::HeightFit();
		g_fit.userBase    = static_cast<float>(GoToItemConfig::GetWindowHeight());
		g_hints.height    = g_fit.Hint(1.0f, g_displayH);
		g_hints.pos_x     = -1.0f;
		g_hints.pos_y     = -1.0f;
		g_hints.pivot_x   = 0.5f;
		g_hints.pivot_y   = 0.0f; // top-anchored, so the list grows downwards
		g_hints.size_cond = 0;
		g_hints.pos_cond  = 0;
		g_hints.extra_window_flags =
			PluginWindowFlags_NoTitleBar | PluginWindowFlags_NoSavedSettings | PluginWindowFlags_PauseMenuMouseInputs;

		g_desc.name        = "Go to Item";
		g_desc.renderFn    = &RenderWidget;
		g_desc.windowHints = &g_hints;
		g_widget           = self->hooks->UI->RegisterWidget(&g_desc);
		if (g_widget) self->hooks->UI->SetWidgetVisible(g_widget, false);

		char keyName[32] = {};
		GoToItemConfig::GetWindowKey(keyName, sizeof(keyName));
		if (self->hooks->Input)
		{
			self->hooks->Input->RegisterKeybindByName(keyName, EModKeyEvent::Pressed, &OnWindowKeyPressed);
			g_keyRegistered = true;
		}
		if (self->hooks->Engine)
		{
			self->hooks->Engine->RegisterOnTick(&OnTick);
			g_tickRegistered = true;
		}
		LOG_INFO("GoToItemWindow: registered, key '%s'", keyName);
	}

	void Shutdown(IPluginSelf* self, bool)
	{
		if (g_tickRegistered && self && self->hooks && self->hooks->Engine) self->hooks->Engine->UnregisterOnTick(&OnTick);
		g_tickRegistered = false;
		g_closeRequested.store(false);
		Close();
		if (self && self->hooks && self->hooks->Input && g_keyRegistered)
		{
			// The key may have been rebound in the config since Init: read it again.
			char keyName[32] = {};
			GoToItemConfig::GetWindowKey(keyName, sizeof(keyName));
			self->hooks->Input->UnregisterKeybindByName(keyName, EModKeyEvent::Pressed, &OnWindowKeyPressed);
		}
		g_keyRegistered = false;

		if (g_widget && self && self->hooks && self->hooks->UI) self->hooks->UI->UnregisterWidget(g_widget);
		g_widget = nullptr;
		g_self   = nullptr;
	}
}
