#pragma once

/// @file
/// Screen locators for the tracked targets, in the style of Satisfactory's: one per picked location of each target (one at the nearest
/// when it has no located pick), made of the icon on a disc in the target's colour, the distance, and an arrow in that colour. On screen the
/// arrow points down at the spot with the distance and the icon above it; off screen, or behind the camera, the group sits at the
/// screen edge with the arrow outermost, pointing the way to turn. The geometry lives in gotoitem_pins_math.h.
///
/// Tick (game thread) copies the camera and the markers from the state's snapshot; Render (render thread) projects them and draws.
/// Client build only: the server has no UI.
///
/// The inline drawing helpers below are shared with the map marks.

#include "gotoitem_pins_math.h"
#include "plugin_interface.h"

#include <cstdint>
#include <string>

struct IPluginSelf;
namespace SDK
{
	class UWorld;
}

/// The screen locators and the drawing helpers they share with the map marks.
namespace GoToItemPins
{
	/// Asks for the item icons and watches for game menus, during which the locators hide.
	/// @param self Kept for the hooks until Shutdown.
	void Init(IPluginSelf* self);
	/// Stops watching the menus and drops the pending frame.
	/// @param onGameThread False at process exit or an off-thread unload, when no UObject may be touched. The pins touch none, so the
	///   value is not used.
	void Shutdown(IPluginSelf* self, bool onGameThread);
	/// Takes this tick's camera and markers from the state's snapshot for Render to draw. Leaves no frame while Go to Item or the
	/// Locators switch is off, or the camera is not valid. Neither parameter is used.
	/// @note Game thread.
	void Tick(SDK::UWorld* world, float deltaSeconds);
	/// Draws the locators on the foreground draw list, above every ImGui window. Draws nothing while a game menu is up, or Go to Item or
	/// the Locators switch is off.
	/// @note Render thread.
	void Render(IModLoaderImGui* imgui);

	/// Sets the size of the on-screen locator (the Tracker size setting). Kept in range and used by the next frame drawn.
	/// @param percent Percent of the normal size.
	/// @note Any thread.
	void SetTrackerPercent(int percent);

	/// The state's 0xAARRGGBB colour as the draw list's 0xAABBGGRR.
	/// @param alpha 0 to 255; replaces the colour's own alpha.
	inline unsigned int ToDrawColor(uint32_t argb, uint32_t alpha)
	{
		const uint32_t r = (argb >> 16) & 0xFF;
		const uint32_t g = (argb >> 8) & 0xFF;
		const uint32_t b = argb & 0xFF;
		return (alpha << 24) | (b << 16) | (g << 8) | r;
	}

	/// Draws a filled disc with the target's icon inside and a ring around it. With no icon, or while the image is not ready, the disc
	/// shows `letter` with a shadow instead.
	/// @param images May be null.
	/// @param fillColor, ringColor Draw list colours (0xAABBGGRR).
	/// @param shadowOffset Pixels the letter's shadow sits down and right.
	/// @param icon 0 = none.
	/// @param letter May be empty.
	/// @note Render thread.
	inline void DrawIconDisc(IModLoaderImGui* ui, PluginDrawList dl, IPluginImages* images, float cx, float cy, float radius,
	                         unsigned int fillColor, unsigned int ringColor, float ringThickness, float shadowOffset, PluginImageId icon,
	                         const std::string& letter)
	{
		const unsigned int white = 0xFFFFFFFF;
		ui->DL_AddCircleFilled(dl, cx, cy, radius, fillColor, 0);

		bool drawn = false;
		if (images && icon)
		{
			const float half = radius * 0.72f;
			if (PluginTextureHandle tex = images->GetSized(icon, static_cast<int>(half * 2.0f), nullptr, nullptr))
			{
				ui->DL_AddImage(dl, tex, cx - half, cy - half, cx + half, cy + half, 0.0f, 0.0f, 1.0f, 1.0f, white);
				drawn = true;
			}
		}
		if (!drawn && !letter.empty())
		{
			const float size = radius * 1.1f;
			float       tw = 0.0f, th = 0.0f;
			ui->CalcTextSize(letter.c_str(), &tw, &th, false, -1.0f);
			const float font  = ui->GetFontSize();
			const float scale = font > 0.0f ? size / font : 1.0f;
			const float x = cx - tw * scale * 0.5f, y = cy - th * scale * 0.5f;
			ui->DL_AddTextSized(dl, size, x + shadowOffset, y + shadowOffset, 0xC0000000, letter.c_str());
			ui->DL_AddTextSized(dl, size, x, y, white, letter.c_str());
		}
		ui->DL_AddCircle(dl, cx, cy, radius, ringColor, 0, ringThickness);
	}

	/// Draws one locator laid out by GoToItemPinsMath::Locate: the arrow in the target's colour with a dark outline, the distance label
	/// and the icon disc.
	/// @param colorArgb The target's colour, 0xAARRGGBB.
	/// @param label Empty or null for none.
	/// @param labelW, labelH The label's size in pixels, the same as given to Locate.
	/// @note Render thread.
	inline void DrawLocator(IModLoaderImGui* ui, PluginDrawList dl, IPluginImages* images, const GoToItemPinsMath::Layout& l,
	                        const GoToItemPinsMath::Metrics& m, uint32_t colorArgb, PluginImageId icon, const std::string& letter,
	                        const char* label, float labelW, float labelH)
	{
		const unsigned int fill   = ToDrawColor(colorArgb, 0xFF);
		const unsigned int dark   = 0xE6141414;
		const unsigned int white  = 0xFFFFFFFF;
		const unsigned int shadow = 0xC0000000;

		const float px = -l.dirY * m.arrowHalfWidth, py = l.dirX * m.arrowHalfWidth;
		ui->DL_AddTriangle(dl, l.tipX, l.tipY, l.baseX + px, l.baseY + py, l.baseX - px, l.baseY - py, dark, m.outline * 2.0f);
		ui->DL_AddTriangleFilled(dl, l.tipX, l.tipY, l.baseX + px, l.baseY + py, l.baseX - px, l.baseY - py, fill);

		if (label && label[0])
		{
			const float tx = l.labelX - labelW * 0.5f, ty = l.labelY - labelH * 0.5f;
			ui->DL_AddTextSized(dl, m.fontSize, tx + m.outline, ty + m.outline, shadow, label);
			ui->DL_AddTextSized(dl, m.fontSize, tx, ty, white, label);
		}

		DrawIconDisc(ui, dl, images, l.iconX, l.iconY, m.iconRadius, fill, white, m.outline * 2.0f, m.outline, icon, letter);
	}
}
