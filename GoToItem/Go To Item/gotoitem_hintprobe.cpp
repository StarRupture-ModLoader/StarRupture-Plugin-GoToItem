/// @file
/// Temporary: the one-time log of the map's hint bar (see gotoitem_hintprobe.h).
/// @note Game thread only.

#include "gotoitem_hintprobe.h"

#if !defined(MODLOADER_SERVER_BUILD)

#include <Engine_classes.hpp>

#include "Plugin Core/Helpers/plugin_helpers.h"
#include "gotoitem_map_overlay.h"

#include "EnhancedInput_classes.hpp"
#include "WBP_CrInputActionWidget_classes.hpp"
#include "WBP_MapMenu_classes.hpp"

#include <string>

namespace GoToItemHintProbe
{
	namespace
	{
		using Widget = SDK::UWBP_CrInputActionWidget_C;

		PluginLazyField<SDK::UTextBlock*>   g_actionText{ "TxtAction" };
		PluginLazyField<SDK::UInputAction*> g_inputAction{ "AssociatedInputAction" };
		PluginLazyField<bool>               g_overrideOn{ "OverrideKeyEnable" };
		PluginLazyField<SDK::FKey>          g_overrideKey{ "OverrideKeyKbm" };

		bool g_done  = false;
		int  g_waits = 0; // ticks spent waiting for the bar to be laid out

		/// A widget's class name, or "?".
		std::string ClassOf(const SDK::UObject* object)
		{
			return object && object->Class ? object->Class->GetName() : std::string("?");
		}

		/// Logs one widget's place on screen, and its anchors when its slot is a canvas slot.
		void LogPlace(SDK::UWidget* widget, SDK::UObject* ctx, const char* label)
		{
			GoToItemMapOverlay::Geo geo;
			if (!GoToItemMapOverlay::SampleGeo(widget, ctx, &geo)) return;
			LOG_INFO("Hint probe:   %s '%s' at (%.0f, %.0f) size %.0f x %.0f, slot '%s'", label, ClassOf(widget).c_str(), geo.topLeft[0],
			         geo.topLeft[1], geo.absSize[0], geo.absSize[1], ClassOf(widget->Slot).c_str());
			if (widget->Slot && widget->Slot->IsA(SDK::UCanvasPanelSlot::StaticClass()))
			{
				const auto*          slot    = static_cast<const SDK::UCanvasPanelSlot*>(widget->Slot);
				const SDK::FAnchors  anchors = slot->GetAnchors();
				const SDK::FVector2D at      = slot->GetPosition();
				LOG_INFO("Hint probe:     anchors (%.2f, %.2f) to (%.2f, %.2f), position (%.0f, %.0f)", anchors.Minimum.X,
				         anchors.Minimum.Y, anchors.Maximum.X, anchors.Maximum.Y, at.X, at.Y);
			}
		}

		/// Logs one hint: its text, its input action, its set key and the panels above it.
		void LogHint(const IPluginObjectProperties* properties, SDK::UObject* ctx, const char* name, Widget* hint)
		{
			SDK::UTextBlock**   text       = g_actionText.In(properties, hint);
			SDK::UInputAction** action     = g_inputAction.In(properties, hint);
			bool*               overrideOn = g_overrideOn.In(properties, hint);
			SDK::FKey*          key        = g_overrideKey.In(properties, hint);

			const std::string said =
				text && *text ? SDK::UKismetTextLibrary::Conv_TextToString((*text)->GetText()).ToString() : std::string("?");
			const std::string act = action && *action ? (*action)->GetName() : std::string("none");
			const std::string set = overrideOn && *overrideOn && key ? key->KeyName.ToString() : std::string("from the action");
			LOG_INFO("Hint probe: %s text '%s', action '%s', key %s", name, said.c_str(), act.c_str(), set.c_str());

			SDK::UWidget* at = hint;
			for (int i = 0; at && i < 16; ++i, at = at->GetParent())
				LogPlace(at, ctx, i == 0 ? "hint" : "parent");
		}
	}

	/// Waits up to 120 ticks for the bar to be laid out, so the positions are real.
	void Run(SDK::UCrUW_MapMenu* map)
	{
		if (g_done || !map->IsA(SDK::UWBP_MapMenu_C::StaticClass())) return;
		IPluginHooks*                  hooks      = GetHooks();
		const IPluginObjectProperties* properties = hooks ? hooks->ObjectProperties : nullptr;
		SDK::APlayerController*        owner      = map->GetOwningPlayer();
		if (!properties || !owner) return;

		// The menu's hints, by the names it keeps them under.
		static PluginLazyField<Widget*> hints[] = {
			{ "PlaceMarkerActionWidget" }, { "CenterOnPlayerActionWidget" }, { "ZoomInActionWidget" },        { "ZoomOutActionWidget" },
			{ "MoveInputWidget" },         { "ResetFiltersActionWidget" },   { "NavigateFilterInputWidget" }, { "ChangeFilterInputWidget" },
			{ "BackActionWidget" },
		};

		Widget**                first = hints[0].In(properties, map);
		GoToItemMapOverlay::Geo geo;
		const bool              laidOut = first && *first && GoToItemMapOverlay::SampleGeo(*first, owner, &geo) && geo.absSize[0] > 0.0;
		if (!laidOut && ++g_waits < 120) return;
		g_done = true;

		LogPlace(map, owner, "map menu");
		for (PluginLazyField<Widget*>& field : hints)
		{
			Widget** hint = field.In(properties, map);
			if (hint && *hint) LogHint(properties, owner, field.member, *hint);
		}
	}
}

#endif
