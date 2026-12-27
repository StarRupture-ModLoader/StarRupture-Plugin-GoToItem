/// @file
/// Adds the map click hint to the game's full map (see gotoitem_maphint.h). The hint is one of the game's own input
/// hint widgets (the key icon and its text). Everything about the game's widgets is read by name through the loader
/// (PluginLazyField). The one call into the game's own widget classes, the icon refresh, is found by name and
/// called through ProcessEvent, so it needs no per-build row and no SDK wrapper code for those classes.
/// @note Runs on the game thread, except Shutdown, which may also run off it.

#include "gotoitem_maphint.h"

#if !defined(MODLOADER_SERVER_BUILD)

#include <Engine_classes.hpp>

#include "Plugin Core/Helpers/plugin_helpers.h"
#include "gotoitem_hintprobe.h"
#include "gotoitem_map_overlay.h"
#include "gotoitem_mapmarks.h"
#include "object_ref.h"

#include "WBP_CrInputActionWidget_classes.hpp"
#include "WBP_MapMenu_classes.hpp"

#include <string>
#include <vector>

namespace GoToItemMapHint
{
	namespace
	{
		using Widget = SDK::UWBP_CrInputActionWidget_C;

		// On the map menu: the hints already in its bar. The first one that is there and
		// has a parent is the model for where the new one goes and how it is laid out.
		PluginLazyField<Widget*> g_placeMarker{ "PlaceMarkerActionWidget" };
		PluginLazyField<Widget*> g_centerOnPlayer{ "CenterOnPlayerActionWidget" };
		PluginLazyField<Widget*> g_zoomIn{ "ZoomInActionWidget" };

		// On a hint widget: its text, the modifier beside the icon, and the key the icon shows.
		PluginLazyField<SDK::UTextBlock*> g_actionText{ "TxtAction" };
		PluginLazyField<SDK::UTextBlock*> g_modifierText{ "TxtMod" };
		PluginLazyField<SDK::USizeBox*>   g_modifierBox{ "ModButton" };
		PluginLazyField<bool>             g_overrideOn{ "OverrideKeyEnable" };
		PluginLazyField<SDK::FKey>        g_overrideKey{ "OverrideKeyKbm" };

		MenuOnce<ObjectRef<SDK::UCrUW_MapMenu>> g_once;
		ObjectRef<SDK::UUserWidget>             g_row;
		bool                                    g_logged = false; // one line per session

		/// A box slot's layout, kept by value: the vertical and the horizontal box slot carry the same four
		/// settings.
		struct SlotLayout
		{
			bool                      valid = false;
			SDK::FMargin              padding{};
			SDK::FSlateChildSize      size{};
			SDK::EHorizontalAlignment horizontal{};
			SDK::EVerticalAlignment   vertical{};
		};

		/// Reads a box slot's layout.
		/// @return `valid` false when the slot is null or not a vertical or horizontal box slot.
		SlotLayout LayoutOf(const SDK::UPanelSlot* slot)
		{
			SlotLayout layout;
			if (!slot) return layout;
			if (slot->IsA(SDK::UVerticalBoxSlot::StaticClass()))
			{
				const auto* theirs = static_cast<const SDK::UVerticalBoxSlot*>(slot);
				layout             = { true, theirs->Padding, theirs->Size, theirs->HorizontalAlignment, theirs->VerticalAlignment };
			}
			else if (slot->IsA(SDK::UHorizontalBoxSlot::StaticClass()))
			{
				const auto* theirs = static_cast<const SDK::UHorizontalBoxSlot*>(slot);
				layout             = { true, theirs->Padding, theirs->Size, theirs->HorizontalAlignment, theirs->VerticalAlignment };
			}
			return layout;
		}

		/// Writes the four layout settings to a box slot.
		template <class BoxSlot>
		void ApplyTo(BoxSlot* mine, const SlotLayout& layout)
		{
			mine->SetPadding(layout.padding);
			mine->SetSize(layout.size);
			mine->SetHorizontalAlignment(layout.horizontal);
			mine->SetVerticalAlignment(layout.vertical);
		}

		/// Gives a slot the copied layout. Does nothing for a null slot, an invalid layout or another kind of slot.
		void Apply(SDK::UPanelSlot* slot, const SlotLayout& layout)
		{
			if (!slot || !layout.valid) return;
			if (slot->IsA(SDK::UVerticalBoxSlot::StaticClass()))
				ApplyTo(static_cast<SDK::UVerticalBoxSlot*>(slot), layout);
			else if (slot->IsA(SDK::UHorizontalBoxSlot::StaticClass()))
				ApplyTo(static_cast<SDK::UHorizontalBoxSlot*>(slot), layout);
		}

		/// Makes game text from a string.
		/// @pre The string is ASCII; both texts used here come from literals in this plugin.
		SDK::FText TextOf(const std::string& text)
		{
			const std::wstring wide(text.begin(), text.end());
			return SDK::UKismetTextLibrary::Conv_StringToText(SDK::FString(wide.c_str()));
		}

		/// A hint already in the map's bar, to copy.
		/// @return The first of the known hints that is there and in a panel, or null.
		Widget* FindModel(const IPluginObjectProperties* properties, SDK::UCrUW_MapMenu* map)
		{
			PluginLazyField<Widget*>* const candidates[] = { &g_placeMarker, &g_centerOnPlayer, &g_zoomIn };
			for (PluginLazyField<Widget*>* field : candidates)
			{
				Widget** found = field->In(properties, map);
				if (found && *found && (*found)->GetParent()) return *found;
			}
			return nullptr;
		}

		/// The function that makes a hint widget draw its icon from the key set on it. Found by name.
		/// @return Null when the class is null or the game has no such function.
		SDK::UFunction* RefreshFunction(SDK::UClass* hintClass)
		{
			return hintClass ? hintClass->GetFunction("CrUW_AdvanceInputActionWidget", "OnInputSettingsApplied") : nullptr;
		}

		/// Calls the icon refresh on a hint widget.
		/// @pre Both are non-null.
		void Refresh(Widget* widget, SDK::UFunction* func)
		{
			widget->ProcessEvent(func, nullptr);
		}

		/// Where the new hint goes: a panel, and the layout of the slot to copy.
		struct Place
		{
			SDK::UPanelWidget* panel = nullptr; ///< null: no box above the model
			SlotLayout         layout;
		};

		/// The first box above the model hint, with the layout of its child that holds the model.
		/// @note Game thread only.
		Place FindPlace(Widget* model)
		{
			std::vector<SDK::UPanelWidget*> panels;
			std::vector<std::string>        chain;
			for (SDK::UPanelWidget* at = model->GetParent(); at && static_cast<int>(panels.size()) < kMaxHintLevels; at = at->GetParent())
			{
				panels.push_back(at);
				chain.push_back(at->Class ? at->Class->GetName() : std::string());
			}

			Place     place;
			const int index = PickHintPanel(chain);
			if (index < 0) return place;
			const SDK::UWidget* wrapper = index == 0 ? static_cast<SDK::UWidget*>(model) : panels[index - 1];
			place.panel                 = panels[index];
			place.layout                = LayoutOf(wrapper->Slot);
			return place;
		}

		/// The menu's root canvas, where the hint goes when the map's hints are in no box.
		/// @return Null when the menu's root is not a canvas.
		/// @note Game thread only.
		SDK::UCanvasPanel* RootCanvas(SDK::UCrUW_MapMenu* map)
		{
			SDK::UWidget* root = map->WidgetTree ? map->WidgetTree->RootWidget : nullptr;
			return root && root->IsA(SDK::UCanvasPanel::StaticClass()) ? static_cast<SDK::UCanvasPanel*>(root) : nullptr;
		}

		/// Puts a canvas slot at the bottom centre, below the map, sized to its content.
		/// @note Game thread only.
		void PinToBottom(SDK::UCanvasPanelSlot* slot)
		{
			SDK::FAnchors anchors{};
			anchors.Minimum.X = anchors.Maximum.X = 0.5;
			anchors.Minimum.Y = anchors.Maximum.Y = 1.0;
			SDK::FVector2D alignment{};
			alignment.X = 0.5;
			alignment.Y = 1.0;
			slot->SetAnchors(anchors);
			slot->SetAlignment(alignment);
			slot->SetPosition(SDK::FVector2D{});
			slot->SetAutoSize(true);
		}

		/// Adds the hint to the menu's bar. The checks that need no widget come before one is created, and the rest
		/// before it is attached, so a widget that fails them is never shown and nothing keeps it alive.
		/// @return An empty string on success, else why not; the map then simply has no hint.
		std::string AddHint(SDK::UCrUW_MapMenu* map)
		{
			IPluginHooks*                  hooks      = GetHooks();
			const IPluginObjectProperties* properties = hooks ? hooks->ObjectProperties : nullptr;
			if (!properties) return "this loader cannot read the game's widgets by name";

			Widget* model = FindModel(properties, map);
			if (!model) return "the map has none of the game's hints to copy";
			const Combo combo = ParseCombo(GoToItemMapClick::kClickCombo);
			if (!combo.valid) return "the map click key is not one the hint can show";

			SDK::UClass* hintClass = Widget::StaticClass();
			if (!hintClass) return "the game's hint widget is not loaded";
			SDK::UFunction* refresh = RefreshFunction(hintClass);
			if (!refresh) return "the game's hint has no icon refresh";
			SDK::APlayerController* owner = map->GetOwningPlayer();
			if (!owner) return "the map has no player to create a hint for";
			SDK::UUserWidget* made = SDK::UWidgetBlueprintLibrary::Create(map, hintClass, owner);
			if (!made) return "the game would not create a hint";
			Widget* row = static_cast<Widget*>(made);

			SDK::UTextBlock** text = g_actionText.In(properties, row);
			if (!text || !*text) return "the game's hint has no text to set";
			bool*      overrideOn  = g_overrideOn.In(properties, row);
			SDK::FKey* overrideKey = g_overrideKey.In(properties, row);
			if (!overrideOn || !overrideKey) return "the game's hint cannot be given a key";

			// A key that already looks up its details (anything but the unset key) is not
			// ours to rename: that cache would still describe the old key.
			const uint8_t* pad = overrideKey->Pad_8;
			for (size_t i = 0; i < sizeof(overrideKey->Pad_8); ++i)
				if (pad[i]) return "the game's hint already holds a key";

			SDK::UTextBlock** modText       = g_modifierText.In(properties, row);
			SDK::USizeBox**   modBox        = g_modifierBox.In(properties, row);
			const bool        modifierShown = modText && *modText && modBox && *modBox;

			// Attached first: the widget's own construct code runs on attach, and the key
			// and text are set after it.
			row->SetVisibility(SDK::ESlateVisibility::HitTestInvisible);
			const Place        place  = FindPlace(model);
			SDK::UCanvasPanel* canvas = place.panel ? nullptr : RootCanvas(map);
			SDK::UPanelWidget* panel  = place.panel ? place.panel : canvas;
			if (!panel) return "the map has no panel for another hint";
			SDK::UPanelSlot* slot = panel->AddChild(row);
			if (!slot) return "the map's hint panel would not take another hint";
			if (canvas)
				PinToBottom(static_cast<SDK::UCanvasPanelSlot*>(slot));
			else
				Apply(slot, place.layout);
			g_row.Set(row);

			const std::wstring keyName(combo.key.begin(), combo.key.end());
			overrideKey->KeyName = SDK::UKismetStringLibrary::Conv_StringToName(SDK::FString(keyName.c_str()));
			*overrideOn          = true;
			Refresh(row, refresh);

			// After the refresh, which sets the icon and may touch the texts.
			(*text)->SetText(TextOf(Label(combo, modifierShown)));
			if (modifierShown && !combo.modifier.empty())
			{
				(*modText)->SetText(TextOf(combo.modifier));
				(*modBox)->SetVisibility(SDK::ESlateVisibility::SelfHitTestInvisible);
			}

			if (!g_logged)
				LOG_INFO("Map hint added ('%s', %s, %s)", GoToItemMapClick::kClickCombo,
				         modifierShown ? "modifier beside the icon" : "modifier in the text",
				         canvas ? "at the bottom of the screen: the map's hints are in no box" : "in the map's hint bar");
			return {};
		}
	}

	/// Looks up the open map and adds its hint if due. A failure is recorded for that menu, so it is not retried
	/// every tick. Only the first attempt since load is logged.
	void Tick()
	{
		SDK::UCrUW_MapMenu* map = GoToItemMapOverlay::ActiveLocalMap();
		if (!map) return; // a menu that stays open keeps its hint, so nothing is forgotten here
		GoToItemHintProbe::Run(map);

		const ObjectRef<SDK::UCrUW_MapMenu> ref(map);
		if (!g_once.Due(ref, g_row.Get() != nullptr)) return;

		std::string why;
		if (!map->IsA(SDK::UWBP_MapMenu_C::StaticClass()))
			why = "the open map is not the game's full map";
		else
			why = AddHint(map);

		g_once.Handled(ref, why.empty());
		if (!why.empty() && !g_logged) LOG_WARN("Map hint not added: %s", why.c_str());
		g_logged = true;
	}

	/// The row is taken out only while a map is open: a closed menu may already be in the garbage collector's
	/// purge, where a call on it is fatal. With no map open the state is kept, so the same menu opened again is not
	/// given a second row.
	void Off()
	{
		if (!GoToItemMapOverlay::ActiveLocalMap()) return;
		if (SDK::UUserWidget* row = g_row.Get()) row->RemoveFromParent();
		g_row.Reset();
		g_once.Reset();
	}

	/// Off the game thread it only forgets the weak references.
	void Shutdown(bool onGameThread)
	{
		if (onGameThread) Off();
		g_row.Reset();
		g_once.Reset();
		g_logged = false;
	}
}

#endif
