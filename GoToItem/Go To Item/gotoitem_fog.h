/// @file
/// "Hide locations in fog": whether a world point lies on ground the local player has not uncovered. The game keeps
/// the fog as a mask of one byte per cell, cut into square segments and laid over the map area.
/// The cell geometry here is plain doubles and ints, so it is unit-tested outside the game. The reading of the
/// game's mask is in gotoitem_fog.cpp.
#pragma once

#include <cmath>
#include <cstdint>

namespace GoToItemFog
{
	/// The map area is this wide and tall in world units (cm): the map's terrain widget lays out 6000 widget units
	/// at 100 world units each, and the mask spans the same area. Nothing the game reflects gives it, so it stays a
	/// constant, as the map overlay's world-per-unit scale does.
	constexpr double kMapExtentCm = 600000.0;

	/// A cell counts as uncovered from this byte up. The rendered fog feathers at the edge of explored ground, so
	/// the half-way point is the least surprising line. It is MiniMap's fog threshold too; its strict test is 255,
	/// which would hide a place standing at the very edge of explored ground.
	constexpr int kRevealedMin = 128;

	/// True when a mask cell with this value counts as uncovered.
	inline bool IsRevealedByte(uint8_t value)
	{
		return value >= kRevealedMin;
	}

	/// The mask laid on the map: where it sits, how big a cell is and how it is cut into segments.
	struct Grid
	{
		double originX = 0.0, originY = 0.0; ///< world position of the top-left corner, cm
		double cellX = 0.0, cellY = 0.0;     ///< size of one cell, cm
		int    segX = 0, segY = 0;           ///< segments across and down
		int    segW = 0, segH = 0;           ///< cells across and down in one segment
	};

	/// Lays the mask on the map from the game's map settings.
	/// @param pivotX, pivotY Top-left of the map area in the world, cm.
	/// @param segGridX, segGridY Segments across and down.
	/// @param rtX, rtY Render target size: cells in one segment.
	/// @param out Written only on success.
	/// @return False for a null `out`, a size of zero or less, or a pivot that is not a finite number.
	inline bool MakeGrid(double pivotX, double pivotY, int segGridX, int segGridY, int rtX, int rtY, Grid* out)
	{
		if (!out || segGridX <= 0 || segGridY <= 0 || rtX <= 0 || rtY <= 0 || !std::isfinite(pivotX) || !std::isfinite(pivotY))
			return false;
		out->originX = pivotX;
		out->originY = pivotY;
		out->segX    = segGridX;
		out->segY    = segGridY;
		out->segW    = rtX;
		out->segH    = rtY;
		out->cellX   = kMapExtentCm / (static_cast<double>(segGridX) * rtX);
		out->cellY   = kMapExtentCm / (static_cast<double>(segGridY) * rtY);
		return true;
	}

	/// Finds the segment and the byte inside it that cover a world point. It floors rather than truncates, so a
	/// point just before the origin is outside, not in the first cell.
	/// @param segment, byteIndex Each may be null; written only on success.
	/// @return False when the point is outside the mask or not a finite number, or the grid has no cell size.
	inline bool LocateCell(const Grid& grid, double x, double y, int* segment, int* byteIndex)
	{
		if (!std::isfinite(x) || !std::isfinite(y) || grid.cellX <= 0.0 || grid.cellY <= 0.0) return false;
		const double fx = std::floor((x - grid.originX) / grid.cellX);
		const double fy = std::floor((y - grid.originY) / grid.cellY);
		const double w  = static_cast<double>(grid.segX) * grid.segW;
		const double h  = static_cast<double>(grid.segY) * grid.segH;
		if (fx < 0.0 || fy < 0.0 || fx >= w || fy >= h) return false;
		const int cx = static_cast<int>(fx), cy = static_cast<int>(fy);
		if (segment) *segment = (cy / grid.segH) * grid.segX + (cx / grid.segW);
		if (byteIndex) *byteIndex = (cy % grid.segH) * grid.segW + (cx % grid.segW);
		return true;
	}

	/// True when the player's fog mask can be read right now: client build, the version map rows resolved, and a
	/// local character with a mask of the shape the settings describe. False on a loading screen or outside a game.
	/// @note Game thread only.
	bool Readable();

	/// True when the world point, in cm, is on ground still in fog. False when the mask is not readable or the
	/// point is outside the map: nothing is hidden on a doubt. Between BeginTick and EndTick the mask is looked up
	/// once and reused; outside them each call looks it up on its own.
	/// @note Game thread only.
	bool IsFogged(double x, double y);

	/// Starts a run of IsFogged and Readable calls that share one look at the mask. Pair it with EndTick in the
	/// same tick.
	/// @note Game thread only.
	void BeginTick();
	/// Ends the run BeginTick started and drops the mask's pointers.
	/// @note Game thread only.
	void EndTick();
}
