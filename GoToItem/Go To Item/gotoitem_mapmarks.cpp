/// @file
/// The map marks' tick and render (see gotoitem_mapmarks.h). The map itself is the overlay helper's job
/// (gotoitem_map_overlay.h): the transform, the active-map check, the checks against the game's own markers,
/// clipping and dpi. This file decides what to draw where and acts on clicks.
/// Tick (game thread) samples the map and copies the tracked sources into plain data. Render (render thread) copies
/// that under the mutex and places each source with the sampled transform, so a mark follows a pan or zoom on the
/// frame it happens. No UObject pointer is kept past the tick.

#include "gotoitem_mapmarks.h"
#include "gotoitem_catalog.h"

#if !defined(MODLOADER_SERVER_BUILD)

#include "Plugin Core/Helpers/plugin_helpers.h"
#include "gotoitem_config.h"
#include "gotoitem_fields.h"
#include "gotoitem_fog.h"
#include "gotoitem_maphint.h"
#include "gotoitem_mapscan.h"
#include "gotoitem_pins.h"
#include "gotoitem_pins_plan.h"
#include "gotoitem_places.h"
#include "gotoitem_sources.h"
#include "gotoitem_state.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace GoToItemMapMarks
{
	namespace
	{
		/// One mark to draw, as plain data.
		struct Mark
		{
			double                  worldX = 0.0, worldY = 0.0;
			uint32_t                color  = 0; // ImGui ABGR, opaque
			uint32_t                iconId = 0; // 0 = the circle shows the letter
			std::string             letter;
			GoToItemPins::MarkStyle style = GoToItemPins::MarkStyle::Plain;
		};

		/// What Tick hands to Render.
		struct Shared
		{
			GoToItemMapOverlay::Snapshot map{}; // map.valid false = draw nothing
			std::vector<Mark>            marks;
			GoToItemMapClick::Notice     notice;           // the words at a click that did nothing
			bool                         hintText = false; // draw hintLabel over the map
			std::string                  hintLabel;
		};

		/// A click Render saw on the map, waiting for the next Tick to act on it.
		struct Click
		{
			bool  pending = false;
			float x = 0.0f, y = 0.0f;
		};

		/// Where Render last saw the cursor, for the hint's words.
		struct Cursor
		{
			bool  onMap = false; ///< on the map canvas and on none of the loader's windows
			float x = 0.0f, y = 0.0f;
		};

		/// The machine under the cursor as last looked up.
		struct Hover
		{
			bool                   valid = false;
			GoToItemMapClick::View view{};
			float                  x = 0.0f, y = 0.0f;
			double                 at          = 0.0; ///< NowSeconds of the lookup
			bool                   overMachine = false;
			std::string            itemKey;
			uint64_t               machineKey = 0;
		};

		/// A lookup gathers every machine, so it runs only after the cursor or the map moved, and no more often than this.
		constexpr double kHoverEverySeconds = 0.1;
		constexpr float  kHoverMovePx       = 2.0f;

		Cursor                         g_cursor; // under g_lock
		Hover                          g_hover;  // Tick only
		IPluginSelf*                   g_self = nullptr;
		std::mutex                     g_lock;
		Shared                         g_shared;
		Click                          g_click;           // under g_lock
		GoToItemMapClick::ClickGesture g_gesture;         // Render only
		GoToItemMapClick::HeldEdge     g_edge;            // Render only
		GoToItemMapHint::ClickKey      g_clickKey;        // Render only
		std::vector<Mark>              g_scratch;         // Tick only: keeps its storage between ticks
		Shared                         g_frame;           // Render only: keeps its storage between frames
		bool                           g_faulted = false; // game thread only; hides the marks until RELOAD
		bool                           g_logged  = false; // the mismatch warning has been logged

		using GoToItemMapClick::kRadius;
		using GoToItemMapClick::kArrowFactor;
		constexpr unsigned kRingColor = 0xFFF2F2F2;

		/// Seconds on the steady clock, for the click's notice.
		double NowSeconds()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		/// The loader's image library.
		/// @return Null before Init, or on a loader or build without the library.
		IPluginImages* Images()
		{
			IPluginSelf*  self  = g_self;
			IPluginHooks* hooks = self ? self->hooks : nullptr;
			return hooks ? hooks->Images : nullptr;
		}

		/// Drops the marks, any waiting click and the click's notice, so Render draws nothing.
		void Clear()
		{
			std::lock_guard<std::mutex> guard(g_lock);
			g_shared.map = GoToItemMapOverlay::Snapshot{};
			g_shared.marks.clear();
			g_click.pending = false;
			g_cursor.onMap  = false;
			g_hover.valid   = false;
			g_shared.notice = GoToItemMapClick::Notice{};
		}

		/// Whether a spot may be clicked: with "Hide locations in fog" on, one the player has not uncovered may not.
		/// @note Game thread only.
		bool IsHidden(double x, double y)
		{
			return GoToItemState::Instance().HideFogged() && GoToItemFog::Readable() && GoToItemFog::IsFogged(x, y);
		}

		/// Adds one spot to the click's hit test.
		/// @note Game thread only.
		GoToItemMapClick::Entry& AddEntry(std::vector<GoToItemMapClick::Entry>& out, const std::string& categoryName,
		                                  GoToItemState::SourceData&& source)
		{
			GoToItemMapClick::Entry entry;
			entry.categoryName = categoryName;
			entry.fogged       = IsHidden(source.x, source.y);
			entry.source       = std::move(source);
			out.push_back(std::move(entry));
			return out.back();
		}

		/// Appends every game map icon the scan has, then every machine that makes or receives an item, for the
		/// click's hit test.
		/// @note Game thread only.
		void GatherEntries(std::vector<GoToItemMapClick::Entry>& out)
		{
			std::vector<GoToItemMapScan::Category> categories;
			GoToItemMapScan::CopyCategories(categories);
			std::vector<GoToItemState::SourceData> sources;
			for (const GoToItemMapScan::Category& category : categories)
			{
				if (category.kind != GOTO_KIND_MAP) continue;
				GoToItemMapScan::CopySources(category.kind, category.key, sources);
				for (GoToItemState::SourceData& source : sources)
					AddEntry(out, category.name, std::move(source));
			}

			// A machine is listed under every item it has; it is one spot, with the item it makes.
			std::vector<GoToItemSources::LocalItemSources> machines;
			GoToItemSources::CopyAllSources(machines);
			std::unordered_set<uint64_t> seen;
			for (GoToItemSources::LocalItemSources& item : machines)
				for (GoToItemState::SourceData& source : item.sources)
				{
					if (!seen.insert(source.key).second) continue;
					std::string product = GoToItemSources::ProductOf(source.key);
					// A server's source is listed under its item without this process knowing what it makes.
					if (product.empty() && source.remote) product = item.itemKey;
					GoToItemMapClick::Entry& entry = AddEntry(out, "Machine", std::move(source));
					entry.machine                  = true;
					entry.itemKey                  = std::move(product);
				}
		}

		/// Carries out a click's action, through the places module or the state.
		/// @return A GoToResult; the click's notice and log line are made from it.
		/// @note Game thread only.
		int32_t Execute(GoToItemMapClick::Action& action)
		{
			using Op = GoToItemMapClick::Action::Op;
			switch (action.op)
			{
				case Op::UntrackPlace:
				{
					uint64_t placeKey = 0;
					if (!GoToItemPlaces::ParseKey(action.itemKey, placeKey)) return GOTO_UNKNOWN_TARGET;
					return GoToItemPlaces::Untrack(placeKey);
				}
				case Op::TrackPlace:
				{
					GoToPlace place{};
					place.size = sizeof(place);
					strncpy_s(place.name, sizeof(place.name), action.name.c_str(), _TRUNCATE);
					place.x           = action.x;
					place.y           = action.y;
					place.z           = action.z;
					place.actorIndex  = -1;
					place.actorSerial = -1;
					uint64_t key      = 0;
					return GoToItemPlaces::Track(place, &key);
				}
				case Op::ClickMachine:
					action.itemName = GoToItemCatalog::DisplayName(action.itemKey);
					return GoToItemMapClick::ApplyToState(GoToItemState::Instance(), action, &action.effect);
				default: return GoToItemMapClick::ApplyToState(GoToItemState::Instance(), action);
			}
		}

		/// Hands a click on the map canvas, not on one of the loader's windows, to the next Tick. A press that moves
		/// or is held is not a click. The key is only read, so the game still gets it.
		/// @note Render thread.
		void DetectClick(IModLoaderImGui* ui, const GoToItemMapOverlay::Snapshot& map)
		{
			if (GoToItemConfig::RefreshMapClickKey(g_clickKey))
			{
				g_gesture.Reset();
				g_edge.Reset();
			}
			const auto held = [](const char* name)
			{
				IPluginSelf*  self  = g_self;
				IPluginHooks* hooks = self ? self->hooks : nullptr;
				return hooks && hooks->Input && hooks->Input->IsKeyHeld && hooks->Input->IsKeyHeld(name);
			};

			// ImGui has the left, right and middle buttons. Any other key is read through the loader.
			const int    button = GoToItemMapClick::MouseButtonOf(g_clickKey.combo.key);
			const double now    = NowSeconds();
			bool         pressed, released;
			if (button >= 0)
			{
				pressed  = ui->IsMouseClicked(button, false);
				released = ui->IsMouseReleased(button);
			}
			else
			{
				const GoToItemMapClick::HeldEdge::Edge edge = g_edge.Update(held(g_clickKey.name.c_str()), now);
				pressed                                     = edge.pressed;
				released                                    = edge.released;
			}

			float x = 0.0f, y = 0.0f;
			ui->GetMousePos(&x, &y);
			const bool onMap = x >= map.clip[0] && x <= map.clip[2] && y >= map.clip[1] && y <= map.clip[3] &&
			                   !ui->IsWindowHovered(1 << 2); // ImGuiHoveredFlags_AnyWindow
			{
				std::lock_guard<std::mutex> guard(g_lock);
				g_cursor = Cursor{ onMap, x, y };
			}
			if (pressed)
			{
				bool inside = onMap;
				// The button may already be up again on a quick tap, so only the modifiers are asked about.
				if (inside && button >= 0 && !g_clickKey.combo.modifier.empty())
					inside = GoToItemMapClick::ModifiersMatch(g_clickKey.combo.modifier, held("LeftControl") || held("RightControl"),
					                                          held("LeftShift") || held("RightShift"), held("LeftAlt") || held("RightAlt"));
				g_gesture.Press(x, y, now, inside);
			}
			if (!released || !g_gesture.Release(x, y, now, map.dpi)) return;
			std::lock_guard<std::mutex> guard(g_lock);
			g_click.pending = true;
			g_click.x       = g_gesture.PressX();
			g_click.y       = g_gesture.PressY();
		}

		/// Draws the hint in the map's bottom left corner, with the notice's shadow.
		/// @note Render thread.
		void DrawHintText(IModLoaderImGui* ui, const std::string& text, const GoToItemMapOverlay::Snapshot& map)
		{
			const PluginDrawList dl = ui->GetForegroundDrawList();
			if (!dl) return;
			float width = 0.0f, height = 0.0f;
			ui->CalcTextSize(text.c_str(), &width, &height, false, -1.0f);
			const float x = map.clip[0] + 8.0f * map.dpi;
			const float y = map.clip[3] - 8.0f * map.dpi - height;
			ui->DL_AddText(dl, x + map.dpi, y + map.dpi, 0xC0000000, text.c_str());
			ui->DL_AddText(dl, x, y, 0xFFFFFFFF, text.c_str());
		}

		/// The sampled map transform, as the hit test takes it.
		GoToItemMapClick::View ViewOf(const GoToItemMapOverlay::Snapshot& map)
		{
			GoToItemMapClick::View view;
			view.originX = map.originX;
			view.originY = map.originY;
			view.scale   = map.scale;
			view.dpi     = map.dpi;
			return view;
		}

		/// What a click at a pixel would do, by the click's own hit test.
		/// @note Game thread only.
		GoToItemMapClick::Hit HitAt(const GoToItemMapClick::View& view, float x, float y, const GoToItemState::Snapshot* snapshot)
		{
			const std::vector<GoToItemState::ItemView> none;
			GoToItemFog::BeginTick();
			GoToItemMapClick::Hit hit = GoToItemMapClick::Decide(view, x, y, snapshot ? snapshot->tracked : none, &GatherEntries);
			GoToItemFog::EndTick();
			return hit;
		}

		/// The hint's words for where the cursor is. The machine is looked up when the cursor or the map has moved;
		/// what a click on it would do is read from the snapshot each time.
		/// @note Game thread only.
		const char* HoverAction(const GoToItemMapOverlay::Snapshot& map, const GoToItemState::Snapshot* snapshot)
		{
			Cursor cursor;
			{
				std::lock_guard<std::mutex> guard(g_lock);
				cursor = g_cursor;
			}
			if (!cursor.onMap)
			{
				g_hover.valid = false;
				return GoToItemMapHint::kActionText;
			}

			const GoToItemMapClick::View view  = ViewOf(map);
			const bool                   moved = !g_hover.valid || std::fabs(cursor.x - g_hover.x) > kHoverMovePx ||
			                                     std::fabs(cursor.y - g_hover.y) > kHoverMovePx || view.originX != g_hover.view.originX ||
			                                     view.originY != g_hover.view.originY || view.scale != g_hover.view.scale;
			const double                 now   = NowSeconds();
			if (moved && (!g_hover.valid || now - g_hover.at >= kHoverEverySeconds))
			{
				const GoToItemMapClick::Hit hit = HitAt(view, cursor.x, cursor.y, snapshot);
				g_hover.valid                   = true;
				g_hover.view                    = view;
				g_hover.x                       = cursor.x;
				g_hover.y                       = cursor.y;
				g_hover.at                      = now;
				g_hover.overMachine =
					hit.miss == GoToItemMapClick::Miss::None && hit.action.op == GoToItemMapClick::Action::Op::ClickMachine;
				g_hover.itemKey    = hit.action.itemKey;
				g_hover.machineKey = hit.action.sourceKey;
			}

			const GoToItemState::ItemView* item = nullptr;
			if (g_hover.overMachine && snapshot)
				for (const GoToItemState::ItemView& tracked : snapshot->tracked)
					if (tracked.kind == GOTO_KIND_ITEM && GoToItem::SameName(tracked.itemKey, g_hover.itemKey)) item = &tracked;
			return GoToItemMapHint::HoverText(g_hover.overMachine, GoToItemState::ClickEffectOn(item, g_hover.machineKey));
		}

		/// Acts on the click Render left, with the map as just sampled: one log line per click, and a notice at the
		/// spot when nothing could be done.
		/// @note Game thread only.
		void HandleClick(const GoToItemMapOverlay::Snapshot& map, const GoToItemState::Snapshot* snapshot)
		{
			Click click;
			{
				std::lock_guard<std::mutex> guard(g_lock);
				click           = g_click;
				g_click.pending = false;
			}
			if (!click.pending) return;

			GoToItemMapClick::Hit hit = HitAt(ViewOf(map), click.x, click.y, snapshot);

			const int32_t      result = hit.miss == GoToItemMapClick::Miss::None ? Execute(hit.action) : GOTO_OK;
			const GoToItemApi* api    = GoToItem::Get();
			const char*        limit  = api && api->ResultToString ? api->ResultToString(GOTO_TRACKED_LIMIT) : "Tracker limit reached";

			const GoToItemMapClick::Report report = GoToItemMapClick::Describe(click.x, click.y, hit, result, limit);
			LOG_INFO("%s", report.log.c_str());

			std::lock_guard<std::mutex> guard(g_lock);
			g_shared.notice = GoToItemMapClick::Notice{ report.screen, click.x, click.y, NowSeconds() };
		}

		/// Draws a click's notice beside the spot while it is due, with a shadow like the locator labels.
		/// @note Render thread.
		void DrawNotice(IModLoaderImGui* ui, const GoToItemMapClick::Notice& notice, float dpi)
		{
			if (!notice.Visible(NowSeconds())) return;
			const PluginDrawList dl = ui->GetForegroundDrawList();
			if (!dl) return;
			const float x = notice.x + kRadius * dpi;
			const float y = notice.y + kRadius * dpi;
			ui->DL_AddText(dl, x + dpi, y + dpi, 0xC0000000, notice.text.c_str());
			ui->DL_AddText(dl, x, y, 0xFFFFFFFF, notice.text.c_str());
		}
	}

	/// See gotoitem_mapmarks.h.
	void Init(IPluginSelf* self)
	{
		g_self    = self;
		g_faulted = false;
		g_logged  = false;
		GoToItemMapOverlay::Init(self);
	}

	/// See gotoitem_mapmarks.h.
	void Shutdown(IPluginSelf* self, bool onGameThread)
	{
		GoToItemMapHint::Shutdown(onGameThread);
		GoToItemMapOverlay::Shutdown(self);
		Clear();
		g_self = nullptr;
	}

	/// A mismatch with the game's own markers is logged once until the map reads correctly again.
	void Tick(SDK::UWorld*, float)
	{
		if (g_faulted || !GoToItemFields::MapMarks.On())
		{
			GoToItemMapHint::Off();
			Clear();
			return;
		}

		GoToItemMapOverlay::Snapshot map;
		GoToItemMapOverlay::Result   result;
		if (!GoToItemMapOverlay::SampleGuarded(&map, &result))
		{
			g_faulted = true;
			LOG_ERROR("Map marks off until reload: reading the map faulted");
			GoToItemMapHint::Off();
			Clear();
			return;
		}
		if (result.status != GoToItemMapOverlay::Status::Ready)
		{
			if (result.status == GoToItemMapOverlay::Status::Mismatch && !g_logged)
			{
				g_logged = true;
				LOG_WARN("Map marks hidden: the game's own markers are not where the map transform puts them");
			}
			if (result.status == GoToItemMapOverlay::Status::NoMap)
				GoToItemMapHint::Tick(); // it sees the map close
			else
				GoToItemMapHint::Off();
			Clear();
			return;
		}
		g_logged = false;
		GoToItemMapHint::Tick();
		const auto snapshot = GoToItemState::Instance().GetSnapshot();
		HandleClick(map, snapshot.get());
		GoToItemMapHint::SetAction(HoverAction(map, snapshot.get()));
		std::string hintLabel;
		const bool  hintText = GoToItemMapHint::OverlayText(&hintLabel);
		// After the swap below, g_scratch holds last tick's marks and is reused.
		std::vector<Mark>& marks = g_scratch;
		marks.clear();
		if (snapshot)
		{
			for (const auto& item : snapshot->tracked)
			{
				const std::string letter = GoToItemPinsMath::FirstLetter(item.displayName.empty() ? item.itemKey : item.displayName);
				const uint32_t    color  = GoToItemPins::ToDrawColor(item.colorRgba, 0xFF);
				GoToItemPins::ForEachMark(item,
				                          [&](double x, double y, GoToItemPins::MarkStyle style)
				                          {
											  marks.emplace_back();
											  Mark& mark  = marks.back();
											  mark.worldX = x;
											  mark.worldY = y;
											  mark.color  = color;
											  mark.iconId = item.iconId;
											  mark.letter = letter;
											  mark.style  = style;
										  });
			}
		}

		std::lock_guard<std::mutex> guard(g_lock);
		g_shared.map      = map;
		g_shared.hintText = hintText;
		g_shared.hintLabel.swap(hintLabel);
		g_shared.marks.swap(marks);
	}

	/// Draws every mark, clipped to the map canvas. Render draws the click's notice after it, so no mark covers the text.
	/// @note Render thread.
	static void DrawMarks(IModLoaderImGui* ui, const Shared& data)
	{
		IPluginImages*       images = Images();
		const float          dpi    = data.map.dpi;
		const PluginDrawList dl     = ui->GetForegroundDrawList();
		if (!dl) return;
		GoToItemMapOverlay::PushClip(ui, dl, data.map);

		// The ones with an arrow go last, so they sit on top: plain, then the nearest, then picked.
		// A mark with an arrow is bigger with a thick ring; a picked one also gets a ring of its colour around it.
		using GoToItemPins::MarkStyle;
		for (const MarkStyle pass : { MarkStyle::Plain, MarkStyle::Nearest, MarkStyle::Picked })
		{
			const bool arrow = pass != MarkStyle::Plain;
			for (const Mark& mark : data.marks)
			{
				if (mark.style != pass) continue;

				float px, py;
				GoToItemMapOverlay::ToPixel(data.map, mark.worldX, mark.worldY, &px, &py);
				const float r = kRadius * dpi * (arrow ? kArrowFactor : 1.0f);

				GoToItemPins::DrawIconDisc(ui, dl, images, px, py, r, mark.color, kRingColor, (arrow ? 3.0f : 1.5f) * dpi, dpi, mark.iconId,
				                           mark.letter);
				if (pass == MarkStyle::Picked) ui->DL_AddCircle(dl, px, py, r + 3.0f * dpi, mark.color, 0, 2.0f * dpi);
			}
		}

		GoToItemMapOverlay::PopClip(ui, dl);
	}

	/// Works from its own copy of what Tick shared, so the lock is not held while drawing.
	void Render(IModLoaderImGui* ui)
	{
		// Off (a host denied it, or nothing resolved): draw nothing, even a last frame.
		if (!ui || !GoToItemFields::AnyFeatureOn())
		{
			g_gesture.Reset();
			return;
		}

		Shared& data = g_frame;
		{
			std::lock_guard<std::mutex> guard(g_lock);
			if (!g_shared.map.valid)
			{
				g_gesture.Reset(); // a press never pairs with a release after the map was gone
				return;
			}
			data = g_shared;
		}

		DetectClick(ui, data.map);
		if (!data.marks.empty()) DrawMarks(ui, data);
		if (data.hintText) DrawHintText(ui, data.hintLabel, data.map);
		DrawNotice(ui, data.notice, data.map.dpi);
	}
}

#endif
