/// @file
/// The map marks' tick and render (see gotoitem_mapmarks.h). The map itself is the overlay helper's job
/// (gotoitem_map_overlay.h): the transform, the active-map check, the checks against the game's own markers,
/// clipping and dpi. This file decides what to draw where and acts on clicks.
/// Tick (game thread) samples the map and copies the tracked sources into plain data. Render (render thread) copies
/// that under the mutex and places each source with the sampled transform, so a mark follows a pan or zoom on the
/// frame it happens. No UObject pointer is kept past the tick.

#include "gotoitem_mapmarks.h"

#if !defined(MODLOADER_SERVER_BUILD)

#include "Plugin Core/Helpers/plugin_helpers.h"
#include "gotoitem_fields.h"
#include "gotoitem_fog.h"
#include "gotoitem_maphint.h"
#include "gotoitem_mapscan.h"
#include "gotoitem_modules_pure.h"
#include "gotoitem_pins.h"
#include "gotoitem_pins_plan.h"
#include "gotoitem_places.h"
#include "gotoitem_state.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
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
		};

		/// A Ctrl+click Render saw on the map, waiting for the next Tick to act on it.
		struct Click
		{
			bool  pending = false;
			float x = 0.0f, y = 0.0f;
		};

		IPluginSelf*                g_self = nullptr;
		std::mutex                  g_lock;
		Shared                      g_shared;
		Click                       g_click; // under g_lock
		GoToItemMapClick::CapNotice g_capNotice;
		std::vector<Mark>           g_scratch;         // Tick only: keeps its storage between ticks
		Shared                      g_frame;           // Render only: keeps its storage between frames
		bool                        g_faulted = false; // game thread only; hides the marks until RELOAD
		bool                        g_logged  = false; // the mismatch warning has been logged

		using GoToItemMapClick::kRadius;
		using GoToItemMapClick::kArrowFactor;
		constexpr unsigned kRingColor = 0xFFF2F2F2;

		/// Seconds on the steady clock, for the cap notice.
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

		/// Drops the marks, any waiting click and the cap notice, so Render draws nothing.
		void Clear()
		{
			std::lock_guard<std::mutex> guard(g_lock);
			g_shared.map = GoToItemMapOverlay::Snapshot{};
			g_shared.marks.clear();
			g_click.pending = false;
			g_capNotice.Reset();
		}

		/// Whether a click may act on an icon there: with "Hide locations in fog" on, an icon the player has not
		/// uncovered is not clickable.
		/// @note Game thread only.
		bool EntryClickable(double x, double y)
		{
			return !(GoToItemState::Instance().HideFogged() && GoToItemFog::Readable() && GoToItemFog::IsFogged(x, y));
		}

		/// Appends every clickable game map icon the scan has, for the click's hit test.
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
				{
					if (!EntryClickable(source.x, source.y)) continue;
					GoToItemMapClick::Entry entry;
					entry.categoryKey  = category.key;
					entry.categoryName = category.name;
					entry.source       = std::move(source);
					out.push_back(std::move(entry));
				}
			}
		}

		/// Carries out a click's action, through the places module or the state.
		/// @return A GoToResult; the cap notice is shown from it.
		/// @note Game thread only.
		int32_t Execute(const GoToItemMapClick::Action& action)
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
				default: return GoToItemMapClick::ApplyToState(GoToItemState::Instance(), action);
			}
		}

		/// Hands a Ctrl+click on the map canvas, not on one of the loader's windows, to the next Tick.
		/// @note Render thread.
		void DetectClick(IModLoaderImGui* ui, const GoToItemMapOverlay::Snapshot& map)
		{
			if (!ui->IsMouseClicked(0, false)) return;
			IPluginSelf*  self  = g_self;
			IPluginHooks* hooks = self ? self->hooks : nullptr;
			if (!hooks || !hooks->Input || !hooks->Input->IsKeyHeld || !hooks->Input->IsKeyHeld(GoToItemMapClick::kClickCombo)) return;
			float x = 0.0f, y = 0.0f;
			ui->GetMousePos(&x, &y);
			if (x < map.clip[0] || x > map.clip[2] || y < map.clip[1] || y > map.clip[3]) return;
			if (ui->IsWindowHovered(1 << 2)) // ImGuiHoveredFlags_AnyWindow
				return;
			std::lock_guard<std::mutex> guard(g_lock);
			g_click.pending = true;
			g_click.x       = x;
			g_click.y       = y;
		}

		/// Acts on the click Render left, with the map as just sampled. The click is consumed even when there is no
		/// state snapshot.
		/// @note Game thread only.
		void HandleClick(const GoToItemMapOverlay::Snapshot& map, const GoToItemState::Snapshot* snapshot)
		{
			Click click;
			{
				std::lock_guard<std::mutex> guard(g_lock);
				click           = g_click;
				g_click.pending = false;
			}
			if (!click.pending || !snapshot) return;

			GoToItemMapClick::View view;
			view.originX = map.originX;
			view.originY = map.originY;
			view.scale   = map.scale;
			view.dpi     = map.dpi;
			GoToItemFog::BeginTick();
			const GoToItemMapClick::Action action = GoToItemMapClick::Decide(view, click.x, click.y, snapshot->tracked, &GatherEntries);
			GoToItemFog::EndTick();
			if (action.op == GoToItemMapClick::Action::Op::None) return;

			const int32_t result = Execute(action);
			if (g_capNotice.OnResult(result, NowSeconds()))
			{
				const GoToItemApi* api = GoToItem::Get();
				LOG_INFO("%s", api && api->ResultToString ? api->ResultToString(result) : "Tracker limit reached");
			}
		}

		/// Draws the cap text beside the cursor while it is due, with a shadow like the locator labels.
		/// @note Render thread.
		void DrawCapNotice(IModLoaderImGui* ui, float dpi)
		{
			if (!g_capNotice.Visible(NowSeconds())) return;
			const GoToItemApi*   api  = GoToItem::Get();
			const char*          text = api && api->ResultToString ? api->ResultToString(GOTO_TRACKED_LIMIT) : nullptr;
			const PluginDrawList dl   = ui->GetForegroundDrawList();
			if (!text || !dl) return;
			float x = 0.0f, y = 0.0f;
			ui->GetMousePos(&x, &y);
			x += kRadius * dpi;
			y += kRadius * dpi;
			ui->DL_AddText(dl, x + dpi, y + dpi, 0xC0000000, text);
			ui->DL_AddText(dl, x, y, 0xFFFFFFFF, text);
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
		if (g_faulted || !GoToItemModules::EffectiveOn(GoToItemModules::Id::MapMarks, GoToItemFields::MapMarks.On()))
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
			if (result.status != GoToItemMapOverlay::Status::NoMap) GoToItemMapHint::Off();
			Clear();
			return;
		}
		g_logged = false;
		GoToItemMapHint::Tick();

		const auto snapshot = GoToItemState::Instance().GetSnapshot();
		HandleClick(map, snapshot.get());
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
		g_shared.map = map;
		g_shared.marks.swap(marks);
	}

	/// Draws every mark, clipped to the map canvas. Render draws the cap text after it, so no mark covers the text.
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
		// Off (switched off, a host denied it, or nothing resolved): draw nothing, even a last frame.
		if (!ui || !GoToItemModules::EffectiveOn(GoToItemModules::Id::MapMarks, GoToItemFields::AnyFeatureOn())) return;

		Shared& data = g_frame;
		{
			std::lock_guard<std::mutex> guard(g_lock);
			if (!g_shared.map.valid) return;
			data = g_shared;
		}

		DetectClick(ui, data.map);
		if (!data.marks.empty()) DrawMarks(ui, data);
		DrawCapNotice(ui, data.map.dpi);
	}
}

#endif
