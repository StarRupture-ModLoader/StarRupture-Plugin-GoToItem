#include "gotoitem_fog.h"

#if defined(MODLOADER_SERVER_BUILD)

// The server build has no player map to read: the same calls, doing nothing.
namespace GoToItemFog
{
	bool Readable()
	{
		return false;
	}
	bool IsFogged(double, double)
	{
		return false;
	}
	void BeginTick() {}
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

// What is read is listed in gotoitem_fields.h (FogRows). Every object is fetched
// on the tick that asks and only plain data is kept: the segment array's header
// and the grid. The pointers inside it are not held past EndTick, because the
// game frees and rebuilds the mask on travel and save load.

namespace GoToItemFog
{
	namespace
	{
		namespace R = GoToItemFields::FogRows;

		// What one look at the player's mask gives: the segment array as the
		// character's component holds it and the grid laid over it.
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

		// The local player's mask, or false when any link in the chain is missing.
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

		// Between BeginTick and EndTick: the mask is looked up on first use only.
		bool Look()
		{
			if (!g_looked)
			{
				g_looked = true;
				g_have   = Acquire(&g_mask);
			}
			return g_have;
		}

		// True when the byte under the point could be read; `revealed` is its verdict.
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

	bool Readable()
	{
		if (g_inTick) return Look();
		Mask mask;
		return Acquire(&mask);
	}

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

	void BeginTick()
	{
		g_inTick = true;
		g_looked = false;
		g_have   = false;
		g_mask   = Mask();
	}

	void EndTick()
	{
		g_inTick = false;
		g_looked = false;
		g_have   = false;
		g_mask   = Mask();
	}
}

#endif
