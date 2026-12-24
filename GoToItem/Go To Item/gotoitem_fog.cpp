/// @file
/// Reads the local player's fog mask from the game; the rows it needs are FogRows in gotoitem_fields.h. Every
/// object is fetched on the tick that asks and only plain data is kept: the segment array's header and the grid.
/// The pointers inside it are not held past EndTick, because the game frees and rebuilds the mask on travel and
/// save load.
/// The server build has no player map, so there the same calls do nothing.

#include "gotoitem_fog.h"

#if defined(MODLOADER_SERVER_BUILD)

// The server build has no player map to read: the same calls, doing nothing.
namespace GoToItemFog
{
	/// Server build: there is never a mask to read.
	bool Readable()
	{
		return false;
	}
	/// Server build: nothing is ever in fog.
	bool IsFogged(double, double)
	{
		return false;
	}
	/// Server build: nothing to start.
	void BeginTick() {}
	/// Server build: nothing to drop.
	void EndTick() {}
}

#else

#include "gotoitem_fields.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include "Basic.hpp"
#include "CoreUObject_classes.hpp"
#include "Engine_classes.hpp"
#include "Chimera_classes.hpp"
#include "Chimera_structs.hpp"
#include "ChimeraUI_classes.hpp"
#include "plugin_map.h"

#include <cstring>

namespace GoToItemFog
{
	namespace
	{
		namespace R = GoToItemFields::FogRows;

		/// What one look at the player's mask gives: the segment array as the character's component holds it, and
		/// the grid laid over it.
		struct Mask
		{
			Grid           grid;
			const uint8_t* segments     = nullptr; // the segment array's data
			int32_t        segmentCount = 0;
		};

		bool g_inTick = false;
		bool g_looked = false; // g_mask was looked up in this tick
		bool g_have   = false; // ... and could be read
		Mask g_mask;

		/// Looks up the local player's mask.
		/// @param out Written only on success.
		/// @return False when any link in the chain is missing, or the array does not match the grid.
		/// @note Game thread only. The pointers in `out` are for the current tick only.
		bool Acquire(Mask* out)
		{
			if (!GoToItemFields::Fog.On() || R::SegmentSize.resolvedSize < sizeof(R::RawTArray)) return false;

			SDK::UWorld* world = PluginSdkRuntime::GetWorld();
			if (!world) return false;
			SDK::APlayerController* pc = SDK::UGameplayStatics::GetPlayerController(world, 0);
			if (!pc || !pc->IsA(SDK::ACrPlayerControllerBase::StaticClass())) return false;

			const auto*                  characterAt = R::Character.In(static_cast<const void*>(pc));
			SDK::ACrCharacterPlayerBase* character   = characterAt ? *characterAt : nullptr;
			if (!character || !SDK::UKismetSystemLibrary::IsValid(character)) return false;

			const auto*                         componentAt = R::Component.In(static_cast<const void*>(character));
			SDK::UCrPlayerMapMenuDataComponent* component   = componentAt ? *componentAt : nullptr;
			if (!component || !SDK::UKismetSystemLibrary::IsValid(component) || component->Outer != character) return false;

			const R::RawTArray*         segmentsAt = R::Segments.In(static_cast<const void*>(component));
			SDK::UCrMapMenuDevSettings* settings   = SDK::UCrMapMenuDevSettings::GetDefaultObj();
			const auto*                 pivot      = R::Pivot.In(static_cast<const void*>(settings));
			const auto*                 gridSize   = R::GridSize.In(static_cast<const void*>(settings));
			const auto*                 targetSize = R::TargetSize.In(static_cast<const void*>(settings));
			if (!segmentsAt || !pivot || !gridSize || !targetSize) return false;

			Mask mask;
			if (!MakeGrid(pivot->X, pivot->Y, gridSize->X, gridSize->Y, targetSize->X, targetSize->Y, &mask.grid)) return false;

			// The array header is copied once and checked against the grid: a mask
			// that is being rebuilt, or one of another shape, is not read.
			const R::RawTArray header = *segmentsAt;
			if (!header.Data || header.Num != mask.grid.segX * mask.grid.segY || header.Max < header.Num) return false;
			mask.segments     = static_cast<const uint8_t*>(header.Data);
			mask.segmentCount = header.Num;
			*out              = mask;
			return true;
		}

		/// Between BeginTick and EndTick: looks the mask up on first use only.
		/// @return True when g_mask holds a readable mask.
		bool Look()
		{
			if (!g_looked)
			{
				g_looked = true;
				g_have   = Acquire(&g_mask);
			}
			return g_have;
		}

		/// Reads the mask cell under a world point.
		/// @param revealed Set to the cell's verdict, only when it could be read.
		/// @return False when the point is outside the mask or the segment does not match the grid.
		bool ReadCell(const Mask& mask, double x, double y, bool* revealed)
		{
			int segment = 0, index = 0;
			if (!LocateCell(mask.grid, x, y, &segment, &index)) return false;

			const uint8_t* element = PluginMap::ElementAt(mask.segments, mask.segmentCount, segment, R::SegmentSize);
			if (!element) return false;
			R::RawTArray cells;
			std::memcpy(&cells, element, sizeof(cells));
			if (!cells.Data || cells.Num != mask.grid.segW * mask.grid.segH || cells.Max < cells.Num || index >= cells.Num) return false;

			*revealed = IsRevealedByte(static_cast<const uint8_t*>(cells.Data)[index]);
			return true;
		}
	}

	/// See gotoitem_fog.h.
	bool Readable()
	{
		if (g_inTick) return Look();
		Mask mask;
		return Acquire(&mask);
	}

	/// A cell that cannot be read counts as uncovered.
	bool IsFogged(double x, double y)
	{
		Mask        once;
		const Mask* mask = &once;
		if (g_inTick)
		{
			if (!Look()) return false;
			mask = &g_mask;
		}
		else if (!Acquire(&once))
			return false;

		bool revealed = true;
		return ReadCell(*mask, x, y, &revealed) && !revealed;
	}

	/// Forgets the last look, so the next call reads the mask afresh.
	void BeginTick()
	{
		g_inTick = true;
		g_looked = false;
		g_have   = false;
		g_mask   = Mask();
	}

	/// Drops the pointers; see gotoitem_fog.h.
	void EndTick()
	{
		g_inTick = false;
		g_looked = false;
		g_have   = false;
		g_mask   = Mask();
	}
}

#endif
