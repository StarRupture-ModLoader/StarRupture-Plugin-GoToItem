/// @file
/// Draws the search window declared in gotoitem_window_view.h: the filter box with its result list, the tracked list with its location
/// pickers, the Untrack all popup and the width grip. Everything here draws through IModLoaderImGui on the render callback and reads
/// only the Model and State it is given.

#include "gotoitem_window_view.h"
#include "gotoitem_browse_match.h"
#include "gotoitem_names.h"
#include "plugin_interface.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace GoToItemWindowView
{
	namespace
	{
		// How many result rows show at once; the list scrolls for the rest.
		constexpr int kVisibleRows = 10;

		constexpr const char* kUntrackAllPopup            = "Untrack all?##GoToItem";
		constexpr int         kWindowFlagAlwaysAutoResize = 1 << 6;

		/// The confirm popup of the Untrack all button. Yes only sets state.untrackAll; the window then untracks the rows the way a
		/// single untick does. Closes itself when there is nothing to untrack or the window was closed while it was up.
		/// @param count The number shown in the question.
		void DrawUntrackAllPopup(IModLoaderImGui* imgui, unsigned count, State& state)
		{
			if (!imgui->BeginPopupModal(kUntrackAllPopup, nullptr, kWindowFlagAlwaysAutoResize))
			{
				state.closeConfirm = false;
				return;
			}
			// Nothing left to untrack, or the window was closed while it was up: close
			// it without drawing its body.
			if (count == 0 || state.closeConfirm)
			{
				state.closeConfirm = false;
				imgui->CloseCurrentPopup();
				imgui->EndPopup();
				return;
			}
			char question[48];
			snprintf(question, sizeof(question), "Untrack all %u?", count);
			imgui->Text(question);
			if (imgui->Button("Yes"))
			{
				state.untrackAll = true;
				imgui->CloseCurrentPopup();
			}
			imgui->SameLine(0, -1);
			if (imgui->Button("No")) imgui->CloseCurrentPopup();
			imgui->EndPopup();
		}

		/// The heading and the table of tracked targets: untick box, colour, icon and name, and the location line with its picker. Only
		/// one picker is open at a time (state.pickerKey).
		void DrawTracked(IModLoaderImGui* imgui, IPluginHooks* hooks, const Model& model, State& state, Action& action)
		{
			DrawTrackingHeading(imgui, model, state);
			if (model.tracked.empty())
			{
				imgui->TextDisabled("Nothing tracked yet.");
				return;
			}

			// The list is part of the window's own scrolling: one scroll for the whole
			// window, not a region of its own.
			const float rowHeight = GoToItemRows::RowHeight(imgui, hooks);
			if (!imgui->BeginTable("##GoToItem_Tracked", 5, 0)) return;
			imgui->TableSetupColumn("##tick", GoToItemRows::kColumnWidthFixed, 0.0f);
			imgui->TableSetupColumn("##swatch", GoToItemRows::kColumnWidthFixed, 0.0f);
			imgui->TableSetupColumn("##target", GoToItemRows::kColumnWidthStretch, 1.0f);
			imgui->TableSetupColumn("##action", GoToItemRows::kColumnWidthFixed, 0.0f);
			imgui->TableSetupColumn("##only", GoToItemRows::kColumnWidthFixed, 0.0f);

			for (const TrackedRow& item : model.tracked)
			{
				imgui->PushIDStr(item.key.c_str());
				imgui->PushIDInt(static_cast<int>(item.kind));

				// The target goes first, for the baseline reason in DrawResultRow.
				imgui->TableNextRow(0, 0.0f);
				imgui->TableSetColumnIndex(2);
				GoToItemRows::DrawIconRow(imgui, hooks, "##row", item.iconId,
				                          [&] { GoToItemRows::TextFitted(imgui, item.name.c_str(), false); });

				imgui->TableSetColumnIndex(0);
				GoToItemRows::CentreInRow(imgui, rowHeight);
				bool ticked = true;
				if (imgui->Checkbox("##untrack", &ticked)) action = { Action::Op::Untrack, item.kind, item.key, 0 };

				imgui->TableSetColumnIndex(1);
				GoToItemRows::CentreInRow(imgui, rowHeight);
				const float r = ((item.colorRgba >> 16) & 0xFF) / 255.0f;
				const float g = ((item.colorRgba >> 8) & 0xFF) / 255.0f;
				const float b = (item.colorRgba & 0xFF) / 255.0f;
				imgui->ColorButton("##color", r, g, b, 1.0f, imgui->GetFrameHeight(), imgui->GetFrameHeight());

				// The location line and, while open, the list to change it.
				GoToItemRows::Row target;
				target.kind = item.kind;
				target.key  = item.key.c_str();
				target.full = Full(model);
				state.locations.clear();
				for (const SourceRow& s : item.sources)
				{
					GoToItemRows::Location location;
					location.sourceKey      = s.key;
					location.name           = s.name.c_str();
					location.distanceMeters = s.distanceMeters;
					location.picked         = s.picked;
					state.locations.push_back(location);
				}
				const bool wasOpen = state.pickerKey == item.key && state.pickerKind == item.kind;
				bool       open    = wasOpen;
				if (ServerNeedsNote(model, item.kind, true, !item.sources.empty()))
				{
					// The drawer's empty location line, with the note for its text. A picker
					// left open would reappear when the note goes, so it closes now.
					open = false;
					imgui->TableNextRow(0, 0.0f);
					imgui->TableSetColumnIndex(0);
					imgui->Dummy(imgui->GetFrameHeight(), imgui->GetFrameHeight());
					imgui->TableSetColumnIndex(2);
					imgui->AlignTextToFramePadding();
					GoToItemRows::TextFitted(imgui, kServerNeedsText, true);
				}
				else
					GoToItemRows::DrawLocations(imgui, item.key.c_str(), target, state.locations.data(),
					                            static_cast<int>(state.locations.size()), open, model.capMessage.c_str(), action,
					                            GoToItemRows::Columns{ 0, 2, 3, 4 });
				if (open != wasOpen)
				{
					state.pickerKey  = open ? item.key : std::string();
					state.pickerKind = item.kind;
				}

				imgui->PopID();
				imgui->PopID();
			}
			imgui->EndTable();
		}

		/// What the list callbacks need; passed through GoToItemSearchList::Draw.
		struct ListContext
		{
			IModLoaderImGui* imgui      = nullptr;
			const Model*     model      = nullptr;
			State*           state      = nullptr;
			Action*          action     = nullptr;
			IPluginHooks*    hooks      = nullptr;
			float            rowHeight  = 0.0f;
			bool             childBegun = false; // CountRows called BeginChild: EndChild is owed
		};

		/// The list's count callback: updates the matches, shows the status or loading line, and opens the scrolling region for the
		/// rows. When it does, childBegun is set and the caller owes an EndChild.
		/// @param p The ListContext.
		/// @return The number of rows to draw; 0 while the list is empty.
		int CountRows(void* p, const char* filter)
		{
			ListContext& c = *static_cast<ListContext*>(p);
			UpdateMatches(*c.model, *c.state, filter);

			// The cap message and the like sit right under the filter box.
			if (!c.state->status.empty()) c.imgui->TextDisabled(c.state->status.c_str());

			if (c.model->rows.empty())
			{
				c.imgui->TextDisabled(c.model->catalogUnavailable ? "The item list is not available on this game build."
				                                                  : "Loading the list...");
				return 0;
			}

			// Every match is listed, in a region that scrolls after kVisibleRows. The
			// height is what that many rows take, the way ImGui sizes a list box; the
			// separator the list draws first is 1 px plus the item spacing.
			const int   count   = static_cast<int>(c.state->matches.size());
			const float spacing = c.imgui->GetFrameHeightWithSpacing() - c.imgui->GetFrameHeight();
			const float height  = (std::min)(count, kVisibleRows) * (c.rowHeight + spacing) + spacing + 1.0f;
			c.imgui->BeginChild("##GoToItem_Results", 0.0f, height, false);
			c.childBegun = true;
			return count;
		}

		/// The list's row callback: draws one match with the shared result row.
		/// @param row Index into state.matches.
		/// @param p The ListContext.
		void DrawRow(IModLoaderImGui* imgui, int row, void* p)
		{
			ListContext&     c = *static_cast<ListContext*>(p);
			const BrowseRow& r = c.model->rows[c.state->matches[row]];

			GoToItemRows::Row shown;
			shown.kind          = r.kind;
			shown.key           = r.key.c_str();
			shown.name          = r.name.c_str();
			shown.hint          = ServerNeedsNote(*c.model, r.kind, r.tracked, r.nearestMeters >= 0.0f) ? kServerNeedsText : r.hint.c_str();
			shown.iconId        = r.iconId;
			shown.nearestMeters = r.nearestMeters;
			shown.tracked       = r.tracked;
			shown.full          = Full(*c.model);
			GoToItemRows::DrawResultRow(imgui, c.hooks, r.key.c_str(), shown, c.rowHeight, c.model->capMessage.c_str(), *c.action);
		}

		/// The filter box and its results. A click on a row, or Enter on the highlighted one, asks for the same track or untrack as the
		/// row's checkbox.
		void DrawSearch(IModLoaderImGui* imgui, IPluginHooks* hooks, const Model& model, State& state, Action& action)
		{
			ListContext c;
			c.imgui     = imgui;
			c.model     = &model;
			c.state     = &state;
			c.action    = &action;
			c.hooks     = hooks;
			c.rowHeight = GoToItemRows::RowHeight(imgui, hooks);

			const GoToItemSearchList::Result result =
				GoToItemSearchList::Draw(imgui, "##GoToItem_Filter", state.list, &CountRows, &DrawRow, &c, "Search", c.rowHeight);
			if (c.childBegun) imgui->EndChild();

			// A click on the row or Enter does what the row's checkbox does.
			int picked = result.clickedRow;
			if (picked < 0 && result.submitted) picked = state.list.highlight;
			if (picked >= 0 && static_cast<size_t>(picked) < state.matches.size())
			{
				const BrowseRow& r = model.rows[state.matches[picked]];
				action             = { r.tracked ? Action::Op::Untrack : Action::Op::Track, r.kind, r.key, 0 };
			}

			if (!model.rows.empty())
			{
				if (state.matches.empty()) imgui->TextDisabled("Nothing matches.");
			}
		}
	}

	float DrawWidthGrip(IModLoaderImGui* imgui, WidthGrip& grip, float contentBottom, float fontScale)
	{
		constexpr int kMouseCursorResizeEW = 4;
		constexpr int kColSeparatorHovered = 29; // ImGuiCol_SeparatorHovered, ImGui's own edge colours
		constexpr int kColSeparatorActive  = 30; // ImGuiCol_SeparatorActive
		float         windowWidth = 0.0f, windowHeight = 0.0f;
		imgui->GetWindowSize(&windowWidth, &windowHeight);
		const float cursorX   = imgui->GetCursorPosX();
		const float cursorY   = imgui->GetCursorPosY();
		const float gripWidth = kGripWidth * fontScale;

		float availX = 0.0f, availY = 0.0f;
		imgui->GetContentRegionAvail(&availX, &availY);
		const bool hasScrollbar = imgui->GetScrollMaxY() > 0.0f;

		imgui->SetCursorPos(GripLeft(windowWidth, cursorX + availX, hasScrollbar, gripWidth), 0.0f);
		imgui->InvisibleButton("##GoToItem_WidthGrip", gripWidth, (std::max)(contentBottom, 1.0f));
		const bool held = imgui->IsItemActive();
		if (held || imgui->IsItemHovered())
		{
			// The loader shows the game's own cursor over a game menu, so this cursor
			// is not always seen; the handle lights up the way ImGui's own window edge does.
			imgui->SetMouseCursor(kMouseCursorResizeEW);
			float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
			imgui->GetItemRectMin(&minX, &minY);
			imgui->GetItemRectMax(&maxX, &maxY);
			imgui->DL_AddRectFilled(imgui->GetWindowDrawList(), minX, minY, maxX, maxY,
			                        imgui->GetColorU32FromCol(held ? kColSeparatorActive : kColSeparatorHovered, 1.0f), 0.0f, 0);
		}
		float dx = 0.0f, dy = 0.0f;
		if (held) imgui->GetMouseDragDelta(0, 0.0f, &dx, &dy);
		imgui->SetCursorPos(cursorX, cursorY);
		return grip.Update(held, dx, windowWidth);
	}

	bool UpdateMatches(const Model& model, State& state, const char* filter)
	{
		if (state.matchesValid && state.matchesVersion == model.rowsVersion && state.matchesFilter == filter) return false;

		// A message about the last click does not outlive the text it was typed under.
		if (state.matchesValid && state.matchesFilter != filter) state.status.clear();

		state.matchesValid   = true;
		state.matchesVersion = model.rowsVersion;
		state.matchesFilter  = filter;
		state.matches        = GoToItemBrowseMatch::RankedHits(model.rows, GoToItemBrowseMatch::ToLower(state.matchesFilter),
		                                                       [](const BrowseRow&) { return true; });
		return true;
	}

	void Draw(IModLoaderImGui* imgui, IPluginHooks* hooks, const Model& model, State& state, Action& action)
	{
		imgui->SeparatorText("Go to Item");
		if (!model.apiThere)
		{
			imgui->TextDisabled("Go to Item is not active.");
			return;
		}
		if (model.off)
		{
			imgui->TextDisabled("Turned off right now.");
			return;
		}

		DrawSearch(imgui, hooks, model, state, action);
		DrawTracked(imgui, hooks, model, state, action);
	}

	void DrawTrackingHeading(IModLoaderImGui* imgui, const Model& model, State& state)
	{
		const unsigned count = static_cast<unsigned>(TrackingCount(model));
		char           heading[48];
		snprintf(heading, sizeof(heading), "Tracking %u", count);
		if (count == 0)
			imgui->SeparatorText(heading);
		else
		{
			imgui->Text(heading);
			imgui->SameLine(0, -1);
			if (imgui->SmallButton("Untrack all")) imgui->OpenPopup(kUntrackAllPopup, 0);
			imgui->Separator();
		}
		DrawUntrackAllPopup(imgui, count, state);
	}

	void UntrackAll(Model& model, State& state, int32_t (*untrack)(uint32_t kind, const char* key))
	{
		state.untrackAll = false;
		// Each row goes the way a single untick does: the status and the browse tick
		// change only for a row that was untracked.
		for (const TrackedRow& row : model.tracked)
		{
			if (untrack(row.kind, row.key.c_str()) < 0) continue;
			state.status.clear();
			for (BrowseRow& browse : model.rows)
				if (browse.kind == row.kind && GoToItem::SameName(browse.key, row.key)) browse.tracked = false;
		}
	}
}
