#pragma once

// Screen locators for the tracked targets, in the style of Satisfactory's: one
// per picked location of each target (one at the nearest when it has no pick), made of the
// icon on a disc in the target's colour, the distance, and an arrow in that
// colour. On screen the arrow points down at the spot with the distance and the
// icon above it; off screen, or behind the camera, the group sits at the screen
// edge with the arrow outermost, pointing the way to turn. The geometry lives in
// gotoitem_pins_math.h. Tick (game thread) projects from the camera and the
// snapshot; Render (render thread) draws what Tick left. Client build only: the
// server has no UI.
//
// The inline drawing helpers below are shared with the map marks, and are what
// the preview harness renders.

#include "gotoitem_pins_math.h"
#include "plugin_interface.h"

#include <cstdint>
#include <string>

struct IPluginSelf;
namespace SDK
{
	class UWorld;
}

namespace GoToItemPins
{
	void Init(IPluginSelf* self);
	// onGameThread is false at process exit or an off-thread unload: then touch no UObject.
	void Shutdown(IPluginSelf* self, bool onGameThread);
	void Tick(SDK::UWorld* world, float deltaSeconds);
	void Render(IModLoaderImGui* imgui);

	// The size of the on-screen locator, in percent (the setting Tracker size). Any
	// thread; kept in range and used by the next frame drawn.
	void SetTrackerPercent(int percent);

	// 0xAARRGGBB (the state's colour) to the draw list's 0xAABBGGRR.
	inline unsigned int ToDrawColor(uint32_t argb, uint32_t alpha)
	{
		const uint32_t r = (argb >> 16) & 0xFF;
		const uint32_t g = (argb >> 8) & 0xFF;
		const uint32_t b = argb & 0xFF;
		return (alpha << 24) | (b << 16) | (g << 8) | r;
	}

	// A disc in fillColor (draw list colour) with the target's icon inside, or its
	// first letter (`letter`, may be empty) when there is no icon or the image is
	// not ready (drawn with a shadow shadowOffset pixels down and right), and a
	// ring around it.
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

	// Draws one locator laid out by GoToItemPinsMath::Locate: the arrow (target
	// colour, dark outline), the distance label (empty = none) and the icon disc.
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
