/// @file
/// Puts the map click hint in the full map's key bar (see gotoitem_maphint.h). The row is built the way the game
/// builds its own: a button holding a box, with one of the game's input hint widgets (the key icon) and a text
/// beside it. The style and layout are copied from a row of the game's that is on screen. The game's members are
/// read by name through the loader (PluginLazyField), and widgets are made and changed through the engine's own
/// functions, so nothing here needs a per-build row.
/// @note Runs on the game thread, except Shutdown, which may also run off it.

#include "gotoitem_maphint.h"

#if !defined(MODLOADER_SERVER_BUILD)

#include <CommonInput_classes.hpp>
#include <Engine_classes.hpp>

#include "Plugin Core/Helpers/plugin_helpers.h"
#include "gotoitem_config.h"
#include "gotoitem_map_overlay.h"
#include "object_ref.h"

#include "WBP_CrInputActionWidget_classes.hpp"
#include "WBP_MapMenu_classes.hpp"

#include <cstdio>
#include <cstring>
#include <string>

namespace GoToItemMapHint
{
	namespace
	{
		using Widget = SDK::UWBP_CrInputActionWidget_C;

		/// One of the key rows the game has in its map's bar: the button, the words and the key icon, by member name.
		struct GameRowFields
		{
			PluginLazyField<SDK::UButton*>    button;
			PluginLazyField<SDK::UTextBlock*> label;
			PluginLazyField<Widget*>          hint;
		};

		// The rows the game shows with a keyboard and mouse.
		GameRowFields g_gameRows[] = {
			{ { "CenterOnPlayerButton" }, { "CenterOnPlayerButtonName" }, { "CenterOnPlayerActionWidget" } },
			{ { "ResetFiltersButton" }, { "ResetFiltersButtonName" }, { "ResetFiltersActionWidget" } },
			{ { "CloseButton" }, { "CloseButtonName" }, { "BackActionWidget" } },
		};

		// On a game row's button and words: how they look. On our button: whether it can take focus.
		PluginLazyField<SDK::FButtonStyle>         g_buttonStyle{ "WidgetStyle" };
		PluginLazyField<bool>                      g_focusable{ "IsFocusable" };
		PluginLazyField<SDK::FSlateFontInfo>       g_font{ "Font" };
		PluginLazyField<SDK::FSlateColor>          g_color{ "ColorAndOpacity" };
		PluginLazyField<SDK::FVector2D>            g_shadowOffset{ "ShadowOffset" };
		PluginLazyField<SDK::FLinearColor>         g_shadowColor{ "ShadowColorAndOpacity" };
		PluginLazyField<SDK::ETextTransformPolicy> g_transform{ "TextTransformPolicy" };

		// On a key icon widget: the modifier beside the icon, and the key the icon shows.
		PluginLazyField<SDK::UTextBlock*> g_modifierText{ "TxtMod" };
		PluginLazyField<SDK::USizeBox*>   g_modifierBox{ "ModButton" };
		PluginLazyField<bool>             g_overrideOn{ "OverrideKeyEnable" };
		PluginLazyField<SDK::FKey>        g_overrideKey{ "OverrideKeyKbm" };

		// On a key icon widget: the two pages of its switcher, the key's picture and the key's name.
		PluginLazyField<SDK::UWidgetSwitcher*> g_iconSwitcher{ "IconSwitcher" };
		PluginLazyField<SDK::UImage*>          g_iconImage{ "IcnAction" };
		PluginLazyField<SDK::UTextBlock*>      g_iconText{ "TxtAction" };

		// The input pictures the game keeps on its controller data: key, brush.
		PluginLazyField<SDK::TArray<SDK::FCommonInputKeyBrushConfiguration>> g_brushMap{ "InputBrushDataMap" };

		constexpr int kSettleTicks = 120; // how long a new open may take to show the row
		constexpr int kMaxLevels   = 3;   // from a game row's key icon up to its button

		// This open of the map. Game thread only.
		ObjectRef<SDK::UCrUW_MapMenu> g_map;             // the menu last seen
		bool                          g_open    = false; // the map is open
		bool                          g_logged  = false; // this open has its log line
		bool                          g_settled = false; // the row or the overlay text is decided
		bool                          g_overlay = false; // the text is drawn over the map
		int                           g_ticks   = 0;     // ticks of settling so far

		ClickKey g_clickKey; // the key the row and the overlay text show

		ObjectRef<SDK::UTexture2D> g_mouseTexture[3]; // left, right, middle (IconKind's order)
		std::string                g_keyIcon;         // what the row's key cap shows, for the log line

		const char*                g_action = kActionText; // the words the hint should show
		const char*                g_shown  = nullptr;     // the words last written to the row
		ObjectRef<SDK::UTextBlock> g_words;                // the row's words

		ObjectRef<SDK::UWidget> g_row;    // our row in the bar
		std::string             g_beside; // the game row it copies, for the log line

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

		/// Copies a button slot's padding and alignment to another. Does nothing unless both are button slots.
		void CopyButtonSlot(const SDK::UPanelSlot* from, SDK::UPanelSlot* to)
		{
			if (!from || !to || !from->IsA(SDK::UButtonSlot::StaticClass()) || !to->IsA(SDK::UButtonSlot::StaticClass())) return;
			const auto* theirs = static_cast<const SDK::UButtonSlot*>(from);
			auto*       mine   = static_cast<SDK::UButtonSlot*>(to);
			mine->SetPadding(theirs->Padding);
			mine->SetHorizontalAlignment(theirs->HorizontalAlignment);
			mine->SetVerticalAlignment(theirs->VerticalAlignment);
		}

		/// Makes game text from a string.
		/// @pre The string is ASCII; both texts used here come from literals in this plugin.
		SDK::FText TextOf(const std::string& text)
		{
			const std::wstring wide(text.begin(), text.end());
			return SDK::UKismetTextLibrary::Conv_StringToText(SDK::FString(wide.c_str()));
		}

		/// The function that makes a key icon widget draw its icon from the key set on it. Found by name.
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

		/// A row of the game's that is on screen, as the model for ours. Valid for the current tick only.
		struct ModelRow
		{
			const char*        name   = nullptr; ///< the button's member name; null: no row found
			SDK::UPanelWidget* bar    = nullptr; ///< the box holding the rows
			SDK::UButton*      button = nullptr;
			SDK::UTextBlock*   label  = nullptr;
			SDK::UWidget*      inner  = nullptr; ///< the button's content
			SDK::UWidget*      icon   = nullptr; ///< the content's child that holds the key icon
		};

		/// The first of the game's rows that is shown, sits in a horizontal box and has its parts where expected.
		/// @note Game thread only.
		ModelRow FindModelRow(const IPluginObjectProperties* properties, SDK::UCrUW_MapMenu* map)
		{
			for (GameRowFields& fields : g_gameRows)
			{
				SDK::UButton**    button = fields.button.In(properties, map);
				SDK::UTextBlock** label  = fields.label.In(properties, map);
				Widget**          hint   = fields.hint.In(properties, map);
				if (!button || !*button || !label || !*label || !hint || !*hint || !(*button)->IsVisible()) continue;
				SDK::UPanelWidget* bar = (*button)->GetParent();
				if (!bar || !bar->IsA(SDK::UHorizontalBox::StaticClass())) continue;

				SDK::UWidget* icon  = nullptr;
				SDK::UWidget* inner = *hint;
				for (int level = 1; level <= kMaxLevels && inner; ++level)
				{
					SDK::UWidget* up = inner->GetParent();
					if (up == *button)
					{
						if (icon) return { fields.button.member, bar, *button, *label, inner, icon };
						break;
					}
					icon  = inner;
					inner = up;
				}
			}
			return {};
		}

		/// A new plain widget, owned by the same tree as the game's rows.
		/// @return Null when the engine would not make one.
		/// @note Game thread only.
		template <class T>
		T* Spawn(SDK::UObject* outer)
		{
			SDK::UObject* made = SDK::UGameplayStatics::SpawnObject(T::StaticClass(), outer);
			return made && made->IsA(T::StaticClass()) ? static_cast<T*>(made) : nullptr;
		}

		/// Makes our label look like the game's. A look that cannot be read keeps the engine's default.
		/// @note Game thread only.
		void StyleLabel(const IPluginObjectProperties* properties, SDK::UTextBlock* model, SDK::UTextBlock* mine)
		{
			if (const auto* font = g_font.In(properties, model)) mine->SetFont(*font);
			if (const auto* color = g_color.In(properties, model)) mine->SetColorAndOpacity(*color);
			if (const auto* offset = g_shadowOffset.In(properties, model)) mine->SetShadowOffset(*offset);
			if (const auto* shadow = g_shadowColor.In(properties, model)) mine->SetShadowColorAndOpacity(*shadow);
			if (const auto* transform = g_transform.In(properties, model)) mine->SetTextTransformPolicy(*transform);
		}

		/// Puts our box in the bar, inside a button styled and laid out like the model's so it is spaced like the
		/// game's rows. Without such a button the box goes into the bar on its own.
		/// @return The widget added to the bar, or null when the bar would take neither.
		/// @note Game thread only.
		SDK::UWidget* AddToBar(const IPluginObjectProperties* properties, const ModelRow& model, SDK::UHorizontalBox* box)
		{
			const SlotLayout layout = LayoutOf(model.button->Slot);
			SDK::UButton*    button = Spawn<SDK::UButton>(model.bar->Outer);
			const auto*      style  = g_buttonStyle.In(properties, model.button);
			bool*            focus  = g_focusable.In(properties, button);
			if (button && style && focus)
			{
				// Before it is attached: the on-screen button takes these when it is built.
				*focus = false;
				button->SetStyle(*style);
				button->SetVisibility(SDK::ESlateVisibility::HitTestInvisible);
				if (SDK::UPanelSlot* slot = model.bar->AddChild(button))
				{
					Apply(slot, layout);
					if (SDK::UPanelSlot* content = button->AddChild(box))
					{
						CopyButtonSlot(model.inner->Slot, content);
						return button;
					}
					button->RemoveFromParent();
				}
			}
			box->SetVisibility(SDK::ESlateVisibility::HitTestInvisible);
			SDK::UPanelSlot* slot = model.bar->AddChild(box);
			if (!slot) return nullptr;
			Apply(slot, layout);
			return box;
		}

		/// The game's picture of a mouse button: the texture by its name, else that button's entry of the controller
		/// data the game's own key icons come from. Kept weakly, so the object table is walked only when it is gone.
		/// @return Null when neither has it.
		/// @note Game thread only.
		SDK::UTexture2D* MouseTexture(IconKind kind, const std::string& keyName)
		{
			ObjectRef<SDK::UTexture2D>& kept = g_mouseTexture[static_cast<int>(kind)];
			if (SDK::UTexture2D* texture = kept.Get()) return texture;

			IPluginHooks*                  hooks      = GetHooks();
			IPluginObjectWalker*           walker     = hooks ? hooks->ObjectWalker : nullptr;
			const IPluginObjectProperties* properties = hooks ? hooks->ObjectProperties : nullptr;
			if (!walker || !walker->IsReady() || !properties) return nullptr;

			constexpr const char* kTextureNames[] = { "SR_HUD_mouseLeftButton", "SR_HUD_mouseRightButton", "SR_HUD_mouseMiddleButton" };
			constexpr int         kMaxFound       = 32;
			PluginObjectInfo      found[kMaxFound];
			SDK::UTexture2D*      texture = nullptr;

			int total = walker->FindObjectsByNameInto(kTextureNames[static_cast<int>(kind)], PluginObjectLookup_InstanceOnly, found,
			                                          kMaxFound);
			for (int i = 0; i < total && i < kMaxFound && !texture; ++i)
				if (std::strcmp(found[i].className, "Texture2D") == 0) texture = static_cast<SDK::UTexture2D*>(found[i].object);

			if (!texture)
			{
				/// Largest key-brush map taken as real; a bigger count means the read hit the wrong object.
				constexpr int kMaxBrushes = 4096;
				total = walker->FindObjectsByClassNameInto("CommonInputBaseControllerData", PluginObjectLookup_Both, found, kMaxFound);
				for (int k = 0; k < total && k < kMaxFound && !texture; ++k)
				{
					auto* data = static_cast<SDK::UCommonInputBaseControllerData*>(found[k].object);
					auto* map  = data ? g_brushMap.In(properties, data) : nullptr;
					if (!map || map->Num() <= 0 || map->Num() > kMaxBrushes) continue;
					for (int i = 0; i < map->Num() && !texture; ++i)
					{
						const SDK::FCommonInputKeyBrushConfiguration& entry    = (*map)[i];
						SDK::UObject*                                 resource = entry.KeyBrush.ResourceObject;
						if (resource && resource->IsA(SDK::UTexture2D::StaticClass()) && entry.Key.KeyName.ToString() == keyName)
							texture = static_cast<SDK::UTexture2D*>(resource);
					}
				}
			}
			kept.Set(texture);
			return texture;
		}

		/// Shows the switcher's page that holds a widget.
		/// @return False when no page does.
		/// @note Game thread only.
		bool ShowPage(SDK::UWidgetSwitcher* switcher, SDK::UWidget* widget)
		{
			SDK::UWidget* page = widget;
			while (page && page->GetParent() != switcher)
				page = page->GetParent();
			if (page) switcher->SetActiveWidget(page);
			return page != nullptr;
		}

		/// Puts the click key on the icon widget: the game's mouse picture, else the key's short name, so the
		/// widget's designed key is never left showing.
		/// @return False when the widget can show neither.
		/// @note Game thread only.
		bool SetKeyCap(const IPluginObjectProperties* properties, Widget* icon, const std::string& key)
		{
			SDK::UWidgetSwitcher** switcher = g_iconSwitcher.In(properties, icon);
			if (!switcher || !*switcher) return false;

			const IconKind kind = IconKindOf(key);
			if (kind != IconKind::Text)
			{
				SDK::UImage**    image   = g_iconImage.In(properties, icon);
				SDK::UTexture2D* texture = image && *image ? MouseTexture(kind, key) : nullptr;
				if (texture)
				{
					// This, unlike writing the brush's field, drops the brush's cached draw handle.
					(*image)->SetBrushResourceObject(texture);
					if (ShowPage(*switcher, *image))
					{
						g_keyIcon = "mouse picture";
						return true;
					}
				}
			}
			SDK::UTextBlock** text = g_iconText.In(properties, icon);
			if (!text || !*text) return false;
			const std::string cap = KeyCapText(key);
			(*text)->SetText(TextOf(cap));
			g_keyIcon = "text \"" + cap + "\"";
			return ShowPage(*switcher, *text);
		}

		/// Whether a bar child is a Go to Item row: a box holding our words, on its own or inside a button.
		/// @note Game thread only.
		bool IsHintRow(SDK::UWidget* child)
		{
			// Ours never takes the cursor; the game's rows do.
			if (!child || child->GetVisibility() != SDK::ESlateVisibility::HitTestInvisible) return false;
			if (child->IsA(SDK::UButton::StaticClass())) child = static_cast<SDK::UButton*>(child)->GetChildAt(0);
			if (!child || !child->IsA(SDK::UHorizontalBox::StaticClass())) return false;
			auto* box = static_cast<SDK::UHorizontalBox*>(child);
			for (int32_t i = 0; i < box->GetChildrenCount(); ++i)
			{
				SDK::UWidget* part = box->GetChildAt(i);
				if (!part || !part->IsA(SDK::UTextBlock::StaticClass())) continue;
				const SDK::FText text = static_cast<SDK::UTextBlock*>(part)->GetText();
				const std::string words = SDK::UKismetTextLibrary::Conv_TextToString(text).ToString();
				if (words == kActionText || words == kTrackText || words == kUntrackText) return true;
			}
			return false;
		}

		/// Takes out rows left in the bar by an earlier load of the plugin, which no reference here names.
		/// @note Game thread only, with the map open.
		void RemoveLeftoverRows(SDK::UPanelWidget* bar)
		{
			for (int32_t i = bar->GetChildrenCount() - 1; i >= 0; --i)
			{
				SDK::UWidget* child = bar->GetChildAt(i);
				if (IsHintRow(child)) child->RemoveFromParent();
			}
		}

		/// Builds our row in the model's bar and keeps it in g_row. The checks that need no widget come before one is
		/// created, and the key icon's before anything is attached, so a row that fails them is never shown.
		/// @return An empty string on success, else why not.
		/// @note Game thread only.
		std::string BuildRow(const IPluginObjectProperties* properties, SDK::UCrUW_MapMenu* map, const ModelRow& model)
		{
			const Combo& combo     = g_clickKey.combo;
			SDK::UClass* hintClass = Widget::StaticClass();
			if (!hintClass) return "the game's key icon widget is not loaded";
			SDK::UFunction* refresh = RefreshFunction(hintClass);
			if (!refresh) return "the game's key icon has no refresh";
			SDK::APlayerController* owner = map->GetOwningPlayer();
			if (!owner) return "the map has no player to create a key icon for";
			SDK::UUserWidget* made = SDK::UWidgetBlueprintLibrary::Create(map, hintClass, owner);
			if (!made) return "the game would not create a key icon";
			Widget* icon = static_cast<Widget*>(made);

			bool*      overrideOn  = g_overrideOn.In(properties, icon);
			SDK::FKey* overrideKey = g_overrideKey.In(properties, icon);
			if (!overrideOn || !overrideKey) return "the game's key icon cannot be given a key";
			// A key that already looks up its details (anything but the unset key) is not
			// ours to rename: that cache would still describe the old key.
			const uint8_t* pad = overrideKey->Pad_8;
			for (size_t i = 0; i < sizeof(overrideKey->Pad_8); ++i)
				if (pad[i]) return "the game's key icon already holds a key";
			SDK::UTextBlock** modText = g_modifierText.In(properties, icon);
			SDK::USizeBox**   modBox  = g_modifierBox.In(properties, icon);
			if (!combo.modifier.empty() && !(modText && *modText && modBox && *modBox))
				return "the game's key icon cannot show the modifier";

			SDK::UHorizontalBox* box   = Spawn<SDK::UHorizontalBox>(model.bar->Outer);
			SDK::UTextBlock*     words = Spawn<SDK::UTextBlock>(model.bar->Outer);
			if (!box || !words) return "the engine would not create the row";
			icon->SetVisibility(SDK::ESlateVisibility::HitTestInvisible);
			SDK::UPanelSlot* iconSlot  = box->AddChild(icon);
			SDK::UPanelSlot* wordsSlot = box->AddChild(words);
			if (!iconSlot || !wordsSlot) return "the row would not take its parts";
			Apply(iconSlot, LayoutOf(model.icon->Slot));
			if (model.label->GetParent() == model.inner) Apply(wordsSlot, LayoutOf(model.label->Slot));
			StyleLabel(properties, model.label, words);
			words->SetText(TextOf(g_action));
			g_words.Set(words);
			g_shown = g_action;

			// Attached before the key is set: the icon's own construct code runs on attach.
			SDK::UWidget* row = AddToBar(properties, model, box);
			if (!row) return "the map's key bar would not take another row";
			g_row.Set(row);

			const std::wstring keyName(combo.key.begin(), combo.key.end());
			overrideKey->KeyName = SDK::UKismetStringLibrary::Conv_StringToName(SDK::FString(keyName.c_str()));
			*overrideOn          = true;
			Refresh(icon, refresh);
			// After the refresh, which may touch the modifier.
			if (!combo.modifier.empty())
			{
				(*modText)->SetText(TextOf(combo.modifier));
				(*modBox)->SetVisibility(SDK::ESlateVisibility::SelfHitTestInvisible);
			}
			else if (modBox && *modBox)
				(*modBox)->SetVisibility(SDK::ESlateVisibility::Collapsed);
			if (!SetKeyCap(properties, icon, combo.key)) return "the game's key icon cannot show the key";
			return {};
		}

		/// Takes our row out of its bar, if it is still alive.
		/// @note Game thread only, with the row's own menu (g_map) open.
		void RemoveRow()
		{
			if (SDK::UWidget* row = g_row.Get()) row->RemoveFromParent();
			g_row.Reset();
		}

		/// Writes this open's one "Map hint:" line, if it has none yet.
		void LogOnce(const std::string& line)
		{
			if (!g_logged) LOG_INFO("Map hint: %s", line.c_str());
			g_logged = true;
		}

		/// Gives up on the row for this open: the words are drawn over the map instead.
		/// @note Game thread only, with the map open.
		void UseOverlay(const std::string& why)
		{
			RemoveRow();
			g_overlay = true;
			g_settled = true;
			LogOnce("overlay text, because " + why);
		}

		/// The map is no longer open: the next one seen is a new open. Our row stays with its menu.
		void Closed()
		{
			if (!g_open) return;
			LogOnce("not checked, the map closed first");
			g_open    = false;
			g_logged  = false;
			g_settled = false;
			g_overlay = false;
			g_action  = kActionText;
		}

		/// One tick of showing the row: builds it once a game row can be copied, then waits until it is on screen.
		/// @note Game thread only.
		void Settle(SDK::UCrUW_MapMenu* map)
		{
			++g_ticks;
			IPluginHooks*                  hooks      = GetHooks();
			const IPluginObjectProperties* properties = hooks ? hooks->ObjectProperties : nullptr;
			if (!properties) return UseOverlay("this loader cannot read the game's widgets by name");
			if (!map->IsA(SDK::UWBP_MapMenu_C::StaticClass())) return UseOverlay("the open map is not the game's full map");

			if (!g_row.Get())
			{
				const ModelRow model = FindModelRow(properties, map);
				if (!model.name)
				{
					if (g_ticks >= kSettleTicks) UseOverlay("the map shows none of the game's key rows");
					return;
				}
				RemoveLeftoverRows(model.bar);
				g_beside              = model.name;
				const std::string why = BuildRow(properties, map, model);
				if (!why.empty()) UseOverlay(why);
				return; // a new row is laid out on a later frame
			}

			GoToItemMapOverlay::Geo geo;
			SDK::UWidget*           row = g_row.Get();
			if (GoToItemMapOverlay::SampleGeo(row, map->GetOwningPlayer(), &geo) && geo.visible && geo.absSize[0] > 0.0 &&
			    geo.absSize[1] > 0.0)
			{
				char at[96];
				std::snprintf(at, sizeof(at), "), at (%.0f, %.0f) size %.0f x %.0f, visible", geo.topLeft[0], geo.topLeft[1],
				              geo.absSize[0], geo.absSize[1]);
				g_settled = true;
				LogOnce("game bar (beside " + g_beside + at + ", key icon: " + g_keyIcon);
			}
			else if (g_ticks >= kSettleTicks)
				UseOverlay("the row in the key bar never showed");
		}
	}

	/// Notices a new open (or a new menu), keeps the row from last time only while it is still in this map's bar,
	/// and settles it. Once settled, nothing is touched until the next open.
	void Tick()
	{
		SDK::UCrUW_MapMenu* map = GoToItemMapOverlay::ActiveLocalMap();
		if (!map) return Closed();

		if (GoToItemConfig::RefreshMapClickKey(g_clickKey))
		{
			// The row shows the old key.
			RemoveRow();
			g_settled = false;
			g_overlay = false;
			g_ticks   = 0;
		}

		const ObjectRef<SDK::UCrUW_MapMenu> ref(map);
		if (g_open && !(g_map == ref)) Closed();
		if (!g_open)
		{
			g_open = true;
			// A row in another menu is only forgotten: that menu is closed (see Off).
			if (!(g_map == ref)) g_row.Reset();
			g_map   = ref;
			g_ticks = 0;

			IPluginHooks*                  hooks      = GetHooks();
			const IPluginObjectProperties* properties = hooks ? hooks->ObjectProperties : nullptr;
			SDK::UWidget*                  row        = g_row.Get();
			const ModelRow                 model      = row && properties ? FindModelRow(properties, map) : ModelRow{};
			if (model.name && row->GetParent() == model.bar)
				g_beside = model.name;
			else
				RemoveRow();
		}
		if (!g_settled) Settle(map);
	}

	/// See gotoitem_maphint.h.
	void SetAction(const char* text)
	{
		g_action = text;
		if (g_shown == g_action) return;
		SDK::UTextBlock* words = g_words.Get();
		if (!words || !g_row.Get()) return;
		words->SetText(TextOf(g_action));
		g_shown = g_action;
	}

	/// The row is taken out only while its own menu is open: a closed menu may already be in the garbage collector's
	/// purge, where a call on it is fatal. This open's log line is not written twice.
	void Off()
	{
		SDK::UCrUW_MapMenu* map = GoToItemMapOverlay::ActiveLocalMap();
		if (!map) return Closed();
		if (!(g_map == ObjectRef<SDK::UCrUW_MapMenu>(map))) g_row.Reset();
		RemoveRow();
		g_settled = false;
		g_overlay = false;
		g_ticks   = 0;
	}

	/// See gotoitem_maphint.h.
	bool OverlayText(std::string* text)
	{
		if (!g_overlay) return false;
		*text = Label(g_clickKey.combo, g_action);
		return true;
	}

	/// Off the game thread it only forgets the weak references.
	void Shutdown(bool onGameThread)
	{
		if (onGameThread) Off();
		g_row.Reset();
		g_map.Reset();
		g_open    = false;
		g_logged  = false;
		g_settled = false;
		g_overlay = false;
	}
}

#endif
