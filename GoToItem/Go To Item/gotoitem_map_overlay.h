/// @file
/// A local copy of the SDK's plugin_map_overlay.h, in its own namespace, until the SDK release this plugin builds
/// against ships that header. One difference: the position of each game marker in the building list is remembered
/// (see gotoitem_handle_index.h), not searched for each tick, which is cheaper on a large base.
/// MapOverlay turns any world point into a pixel on the game's open full map, so a plugin can draw its own marks
/// over it. It does the same reads and checks as BetterDrone's drone marker, and fails closed. Header-only. The
/// plugin keeps its own widget (a transparent overlay window of the loader's), tick and snapshot mutex.
/// How the pixel is found: the map's terrain widget lays out 100 world units per widget unit, and its top-left
/// corner is the dev settings' pivot point, so the widget's geometry on screen gives the world-to-pixel transform
/// at any zoom and DPI scale. Each Sample checks that transform against up to three building markers the game
/// itself shows on the same map. When none of the ones it looked at sits where the transform puts it, nothing is
/// drawn.
/// Version map keys: the rows in GoToItemMapOverlay::Fields. In OnPluginLoadHooks call Resolve(self, scanner),
/// which returns false when a key is missed, and build a PluginMap::Feature from KeysWith(your own keys). In
/// PluginInit and PluginShutdown call Init(self) and Shutdown(self), which register and remove the one UI state
/// callback the map-open gate needs.
/// Threads: Sample runs on the game thread and is the only place a UObject is touched. It writes a plain-data
/// Snapshot, which the plugin hands to its render callback under its own lock. ToPixel, PushClip and PopClip are
/// arithmetic and ImGui calls only. No object is kept past the tick: the map, its widgets and the replication
/// helper are looked up again each Sample. Only handle numbers and list positions are remembered.
/// A fault while reading: Sample itself does not catch an access violation, so a plugin may wrap its whole tick in
/// its own __try. SampleGuarded catches it for a plugin that has no such guard; on false, hide the overlay and stop
/// sampling until RELOAD.
#pragma once
#include "gotoitem_handle_index.h"
#include "gotoitem_names.h"
#include "plugin_interface.h"
#include "plugin_map.h"

#include <Chimera_classes.hpp>
#include <ChimeraUI_classes.hpp>
#include <CommonGame_classes.hpp>
#include <Engine_classes.hpp>
#include <UMG_classes.hpp>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <windows.h>

/// A typed version map field row for one SDK class member.
#define GOTOITEM_MAP_OVERLAY_FIELD(Class, Member) SR_FIELD(decltype(SDK::Class::Member), Class, Member, 0)
/// The same row for a member whose size may differ between builds. SR_FIELD_ANY_SIZE gives an untyped
/// PluginFieldSpec and these rows are typed PluginField<T>, so this one is kept.
#define GOTOITEM_MAP_OVERLAY_FIELD_ANY_SIZE(Class, Member)                                                                                 \
	PluginField<decltype(SDK::Class::Member)>                                                                                              \
	{                                                                                                                                      \
		{                                                                                                                                  \
			#Class "::" #Member, #Class, #Member, PLUGIN_FIELD_ANY_SIZE, 0, static_cast<int32_t>(offsetof(SDK::Class, Member))             \
		}                                                                                                                                  \
	}

namespace GoToItemMapOverlay
{
	/// World units per widget unit: the map's terrain widget lays out 6000 widget units for 600000 world units.
	/// With the widget's size on screen, that gives pixels per world unit at any zoom and DPI scale.
	constexpr double kWorldPerLocalUnit = 100.0;

	/// How far, in pixels, a game building marker may sit from where the transform puts it. Further than this means
	/// the transform is wrong, and nothing is drawn.
	constexpr double kTolerancePx = 2.0;

	/// A Sample checks up to this many markers and rejects the transform only when it checked some and none agreed.
	/// A merged cluster marker sits at its cluster's centre and would disagree on its own.
	constexpr int kMaxReferences = 3;
	/// The most map widgets a Sample looks at to find those markers.
	constexpr int kMaxScan = 40;

	/// Guard against reading a torn array header as a huge count.
	constexpr int32_t kMaxSaneCount = 100000;

	// ---- version map rows --------------------------------------------------------

	/// The version map rows the overlay reads.
	namespace Fields
	{
		inline auto MapDataHelper    = GOTOITEM_MAP_OVERLAY_FIELD(ACrGameStateBase, MapMenuDataReplicationHelper);
		inline auto BuildingsMarkers = GOTOITEM_MAP_OVERLAY_FIELD_ANY_SIZE(ACrMapMenuDataReplicationHelper, BuildingsMarkerDataContainer);
		inline auto BuildingsMarkerData  = GOTOITEM_MAP_OVERLAY_FIELD(FBuildingsMarkerDataContainer, BuildingsMarkerData);
		inline auto MarkerBuildingHandle = GOTOITEM_MAP_OVERLAY_FIELD(FBuildingMarkerDataFastArrayItem, BuildingHandle);
		inline auto MarkerLocation       = GOTOITEM_MAP_OVERLAY_FIELD(FBuildingMarkerDataFastArrayItem, Location);
		inline auto MapMenuMapArea       = GOTOITEM_MAP_OVERLAY_FIELD(UCrUW_MapMenu, MapMenuMapArea);
		inline auto MapMassMarkers       = GOTOITEM_MAP_OVERLAY_FIELD_ANY_SIZE(UCrUW_MapMenuMapArea, MapMenuMassMarkers);
		inline auto MapTerrain           = GOTOITEM_MAP_OVERLAY_FIELD(UCrUW_MapMenuMapArea, MapMenuTerrain);
		inline auto MapCanvasPanel       = GOTOITEM_MAP_OVERLAY_FIELD(UCrUW_MapMenuMapArea, CanvasPanelMapArea);
		inline auto MarkerWidget         = GOTOITEM_MAP_OVERLAY_FIELD(FEntityMarkerUIRepresentation, Marker);
		inline auto MapPivotPoint        = GOTOITEM_MAP_OVERLAY_FIELD(UCrMapMenuDevSettings, MapAreaPivotPoint);

		/// Size of a marker array item as the running game reflects it; the array is stepped through with
		/// PluginMap::ElementAt.
		inline auto MarkerItemSize = SR_SIZE(FBuildingMarkerDataFastArrayItem);
		/// Size of the widget map's value, checked against the compiled one because PluginMap::ScriptMapView takes
		/// the compiled alignment with it.
		inline auto MarkerRepresentationSize = SR_SIZE_CHECK(FEntityMarkerUIRepresentation);
	}

	/// The keys of the rows in Fields, then `extra`: a field or size row, or a key string, as PluginMap::KeysOf
	/// takes. Use it for the keys of a feature that draws on the map, so a build without them turns off that
	/// feature only.
	template <class... Extra>
	std::vector<const char*> KeysWith(const Extra&... extra)
	{
		return PluginMap::KeysOf(Fields::MapDataHelper, Fields::BuildingsMarkers, Fields::BuildingsMarkerData, Fields::MarkerBuildingHandle,
		                         Fields::MarkerLocation, Fields::MapMenuMapArea, Fields::MapMassMarkers, Fields::MapTerrain,
		                         Fields::MapCanvasPanel, Fields::MarkerWidget, Fields::MapPivotPoint, Fields::MarkerItemSize,
		                         Fields::MarkerRepresentationSize, extra...);
	}

	/// Asks the loader for every row in Fields.
	/// @return False when any did not resolve; the loader has then recorded the failure.
	/// @note Call in OnPluginLoadHooks.
	inline bool Resolve(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		return PluginMap::ResolveFields(scanner, self, Fields::MapDataHelper, Fields::BuildingsMarkers, Fields::BuildingsMarkerData,
		                                Fields::MarkerBuildingHandle, Fields::MarkerLocation, Fields::MapMenuMapArea,
		                                Fields::MapMassMarkers, Fields::MapTerrain, Fields::MapCanvasPanel, Fields::MarkerWidget,
		                                Fields::MapPivotPoint, Fields::MarkerItemSize, Fields::MarkerRepresentationSize);
	}

	// ---- the menu layer and the map-open gate ----------------------------------

	/// The layer UCrUIManagerSubsystem opens the map, the inventory and, in older game builds, the building
	/// windows on, and the death screen. The HUD layout pushes its escape menu there too. The HUD itself sits on another layer, so an empty
	/// stack here means no menu is up.
	constexpr const char* kMenuLayerTag = "UI.Layer.Menu";

	/// The layer the building menu opens on in newer game builds.
	constexpr const char* kGameMenuLayerTag = "UI.Layer.GameMenu";

	/// The local player's controller.
	/// @return Null outside a game. The pointer is valid for the current tick only.
	/// @note Game thread only.
	inline SDK::ACrPlayerControllerBase* LocalController()
	{
		SDK::UWorld* world = PluginSdkRuntime::GetWorld();
		if (!world) return nullptr;

		SDK::APlayerController* pc = SDK::UGameplayStatics::GetPlayerController(world, 0);
		if (!pc || !pc->IsA(SDK::ACrPlayerControllerBase::StaticClass())) return nullptr;

		return static_cast<SDK::ACrPlayerControllerBase*>(pc);
	}

	/// The local player's UI layer with this gameplay tag.
	/// @pre `pc` is not null.
	/// @return Null when there is no such layer. Valid for the current tick only.
	/// @note Game thread only.
	inline SDK::UCommonActivatableWidgetContainerBase* FindLayer(SDK::ACrPlayerControllerBase* pc, const char* tag)
	{
		auto* ui = static_cast<SDK::UGameUIManagerSubsystem*>(
			SDK::USubsystemBlueprintLibrary::GetGameInstanceSubsystem(pc, SDK::UCrUIManagerSubsystem::StaticClass()));
		SDK::UGameUIPolicy* policy = ui ? ui->CurrentPolicy : nullptr;
		if (!policy) return nullptr;

		for (int32_t i = 0; i < policy->RootViewportLayouts.Num(); ++i)
		{
			const SDK::FRootViewportLayoutInfo& info = policy->RootViewportLayouts[i];
			if (!info.RootLayout || info.LocalPlayer != pc->Player) continue;

			// Not const: the SDK's const TMap indexer does not compile.
			auto& layers = info.RootLayout->Layers;
			for (int32_t l = 0; l < layers.NumAllocated(); ++l)
			{
				if (!layers.IsValidIndex(l)) continue;

				SDK::UCommonActivatableWidgetContainerBase* stack = layers[l].Value();
				if (stack && GoToItem::SameName(layers[l].Key().TagName.ToString(), tag)) return stack;
			}
		}

		return nullptr;
	}

	/// The local player's menu layer.
	/// @pre `pc` is not null.
	/// @return Null when there is none. Valid for the current tick only.
	/// @note Game thread only.
	inline SDK::UCommonActivatableWidgetContainerBase* FindMenuLayer(SDK::ACrPlayerControllerBase* pc)
	{
		return FindLayer(pc, kMenuLayerTag);
	}

	/// The menu of type T, if it is the active widget on the layer (the stack's DisplayedWidget) and not already
	/// closing.
	/// @pre `layer` is not null.
	/// @return Null otherwise. Valid for the current tick only.
	/// @note Game thread only.
	template <class T>
	T* ActiveMenu(SDK::UCommonActivatableWidgetContainerBase* layer)
	{
		SDK::UCommonActivatableWidget* top = layer->DisplayedWidget;
		if (!top || !top->bIsActive || !top->IsA(T::StaticClass())) return nullptr;

		return static_cast<T*>(top);
	}

	/// The full map menu, if it is the active widget on the layer; see ActiveMenu.
	inline SDK::UCrUW_MapMenu* ActiveMap(SDK::UCommonActivatableWidgetContainerBase* layer)
	{
		return ActiveMenu<SDK::UCrUW_MapMenu>(layer);
	}

	/// The loader's UI state, as OnUIState last stored it. Any thread.
	inline std::atomic<uint64_t> g_uiState{ 0 };

	/// The loader's UI state callback: stores the new state.
	inline void OnUIState(uint64_t, uint64_t newState, void*)
	{
		g_uiState.store(newState, std::memory_order_relaxed);
	}

	/// Registers the callback that tells whether the map is on the menu layer. The loader's tick runs before the
	/// plugin's, so the state a tick reads is the state of that frame.
	/// Without it (no `GameMenu` hooks on the loader) ActiveLocalMap always returns null and Sample reports NoMap.
	/// @note Call from PluginInit.
	inline void Init(IPluginSelf* self)
	{
		if (self && self->hooks && self->hooks->GameMenu)
			self->hooks->GameMenu->RegisterOnUIStateChanged(PLUGIN_UI_MAP, &OnUIState, nullptr);
	}

	/// Removes the callback and clears the stored state.
	/// @note Call from PluginShutdown, after the last Sample or ActiveLocalMap.
	inline void Shutdown(IPluginSelf* self)
	{
		if (self && self->hooks && self->hooks->GameMenu) self->hooks->GameMenu->UnregisterOnUIStateChanged(&OnUIState, nullptr);

		g_uiState.store(0, std::memory_order_relaxed);
	}

	/// The full map, if it is the active widget on the local player's menu layer.
	/// @return Null otherwise, without walking the layers when the UI state says no map is up. Valid for the
	///   current tick only.
	/// @note Game thread only.
	inline SDK::UCrUW_MapMenu* ActiveLocalMap()
	{
		// No map on the menu layer, no walk of it.
		if (!(g_uiState.load(std::memory_order_relaxed) & PLUGIN_UI_MAP)) return nullptr;

		SDK::ACrPlayerControllerBase*               pc    = LocalController();
		SDK::UCommonActivatableWidgetContainerBase* layer = pc ? FindMenuLayer(pc) : nullptr;
		return layer ? ActiveMap(layer) : nullptr;
	}

	// ---- reading the map's geometry --------------------------------------------

	/// A widget's on-screen geometry, as plain data.
	struct Geo
	{
		bool   visible;      ///< the widget's IsVisible()
		double topLeft[2];   ///< viewport pixels
		double absSize[2];   ///< size on screen
		double localSize[2]; ///< size in the widget's own units
	};

	/// Reads a widget's cached geometry.
	/// @return False when reading it faulted.
	/// @note Game thread only.
	inline bool SampleGeo(SDK::UWidget* w, SDK::UObject* worldContext, Geo* out)
	{
		__try
		{
			memset(out, 0, sizeof(*out));
			out->visible = w->IsVisible();

			const SDK::FGeometry geo       = w->GetCachedGeometry();
			const SDK::FVector2D localSize = SDK::USlateBlueprintLibrary::GetLocalSize(geo);
			const SDK::FVector2D absSize   = SDK::USlateBlueprintLibrary::GetAbsoluteSize(geo);
			out->localSize[0]              = localSize.X;
			out->localSize[1]              = localSize.Y;
			out->absSize[0]                = absSize.X;
			out->absSize[1]                = absSize.Y;

			SDK::FVector2D origin;
			origin.X = 0.0;
			origin.Y = 0.0;
			SDK::FVector2D pixel;
			SDK::FVector2D viewport;
			SDK::USlateBlueprintLibrary::LocalToViewport(worldContext, geo, origin, &pixel, &viewport);
			out->topLeft[0] = pixel.X;
			out->topLeft[1] = pixel.Y;
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	/// True when the widget has a size on screen and in its own units, so its geometry can be used.
	inline bool LaidOut(const Geo& g)
	{
		return g.absSize[0] > 0.0 && g.absSize[1] > 0.0 && g.localSize[0] > 0.0 && g.localSize[1] > 0.0;
	}

	/// World to viewport pixels.
	struct Transform
	{
		double originX, originY; ///< pixel of the world origin
		double scale;            ///< pixels per world unit
	};

	/// Builds the transform: the terrain widget's top-left corner is the dev settings' pivot point, and its
	/// on-screen size per widget unit gives the scale.
	/// @param pivotX, pivotY World position of the map area's top-left.
	/// @pre LaidOut(terrain).
	inline Transform MakeTransform(const Geo& terrain, double pivotX, double pivotY)
	{
		Transform t;
		t.scale   = terrain.absSize[0] / terrain.localSize[0] / kWorldPerLocalUnit;
		t.originX = terrain.topLeft[0] - pivotX * t.scale;
		t.originY = terrain.topLeft[1] - pivotY * t.scale;
		return t;
	}

	namespace Detail
	{
		inline int32_t g_refIndex = -1; ///< Tick only. Handle index of the marker that agreed last tick, which is tried first; -1 for none.
		inline int32_t g_refSerial = 0; ///< Tick only. Serial number of that handle.

		/// Tick only. Where each widget's handle sits in the building markers, so the walk in CheckReferences does
		/// not search the whole array per widget per tick.
		inline GoToItemHandleIndex::Cache g_buildingIndex;

		/// Compares one game building marker with where the transform puts it; its widget's top-left corner sits on
		/// the building's world point.
		/// @return 1 when it is where the transform says, 0 when it is not, and -1 when it cannot be judged: null,
		///   hidden, not laid out, or expected outside the canvas, where Slate does not paint it and its geometry
		///   is stale.
		/// @note Game thread only.
		inline int CompareReference(SDK::UCrUW_MapMenuMarker* marker, double worldX, double worldY, SDK::UObject* ctx, const Transform& t,
		                            const Geo& canvas)
		{
			const double expectedX = t.originX + worldX * t.scale;
			const double expectedY = t.originY + worldY * t.scale;
			if (expectedX < canvas.topLeft[0] || expectedX > canvas.topLeft[0] + canvas.absSize[0] || expectedY < canvas.topLeft[1] ||
			    expectedY > canvas.topLeft[1] + canvas.absSize[1])
				return -1;

			Geo g;
			if (!marker || !SampleGeo(marker, ctx, &g) || !g.visible || !LaidOut(g)) return -1;

			const double dx = expectedX - g.topLeft[0];
			const double dy = expectedY - g.topLeft[1];
			return std::fabs(dx) <= kTolerancePx && std::fabs(dy) <= kTolerancePx ? 1 : 0;
		}

		/// Looks at up to kMaxReferences building markers the game shows and counts how many sit where the
		/// transform puts them. A fault while reading leaves both counts at 0.
		/// @param checked, agreed Receive the counts.
		/// @param widgetMapFault Set to the loader's reason text, and nothing is counted, when the widget map
		///   cannot be walked at the running game's layout. Otherwise left alone.
		/// @note Game thread only.
		inline void CheckReferences(SDK::UCrUW_MapMenuMapArea* area, SDK::ACrMapMenuDataReplicationHelper* helper, SDK::UObject* ctx,
		                            const Transform& t, const Geo& canvas, int* checked, int* agreed, const char** widgetMapFault)
		{
			*checked = 0;
			*agreed  = 0;
			__try
			{
				auto* widgetsAt   = Fields::MapMassMarkers.In(area);
				auto* containerAt = Fields::BuildingsMarkers.In(helper);
				auto* dataAt      = containerAt ? Fields::BuildingsMarkerData.In(containerAt) : nullptr;
				if (!widgetsAt || !dataAt) return;

				// The widget map is walked at the stride of the running game's
				// pair layout (key and value sizes), not the compiled one.
				const PluginMap::ScriptMapView widgets(widgetsAt,
				                                       PluginMap::MapLayout(sizeof(SDK::FMassEntityHandle), alignof(SDK::FMassEntityHandle),
				                                                            Fields::MarkerRepresentationSize.resolvedSize,
				                                                            alignof(SDK::FEntityMarkerUIRepresentation)));
				if (!widgets)
				{
					*widgetMapFault = widgets.ReasonText();
					return;
				}

				auto&         data    = *dataAt;
				const int32_t dataNum = data.Num();
				if (widgets.Num() > kMaxSaneCount || dataNum < 0 || dataNum > kMaxSaneCount) return;

				g_buildingIndex.Begin(dataNum);
				int  scanned = 0;
				bool done    = false;
				for (int pass = 0; pass < 2 && !done; ++pass)
				{
					widgets.ForEach(
						[&](uint8_t* keyAt, uint8_t* valueAt)
						{
							const auto& handle = *reinterpret_cast<const SDK::FMassEntityHandle*>(keyAt);
							const bool  isLast = handle.Index == g_refIndex && handle.SerialNumber == g_refSerial;
							if (isLast != (pass == 0)) return true;
							if (pass == 1 && ++scanned > kMaxScan) return false;

							// Where this handle sits in the building markers is remembered
							// and checked again each time, not searched for each tick.
							const int32_t d = g_buildingIndex.Find(handle.Index, handle.SerialNumber, dataNum,
							                                       [&](int32_t at, int32_t* index, int32_t* serial)
							                                       {
																	   const auto* h = Fields::MarkerBuildingHandle.In(
																		   PluginMap::ElementAt(data, at, Fields::MarkerItemSize));
																	   if (!h) return false;
																	   *index  = h->Index;
																	   *serial = h->SerialNumber;
																	   return true;
																   });
							if (d >= 0)
							{
								const uint8_t* b        = PluginMap::ElementAt(data, d, Fields::MarkerItemSize);
								const auto*    location = Fields::MarkerLocation.In(b);
								auto*          marker   = Fields::MarkerWidget.In(valueAt);
								if (location && marker)
								{
									const int r = CompareReference(*marker, location->X, location->Y, ctx, t, canvas);
									if (r >= 0)
									{
										++*checked;
										if (r == 1)
										{
											++*agreed;
											g_refIndex  = handle.Index;
											g_refSerial = handle.SerialNumber;
										}
										else if (isLast)
											g_refIndex = -1;
									}
								}
							}

							if (*checked >= kMaxReferences)
							{
								done = true;
								return false;
							}
							return true;
						});
				}
			}
			__except (EXCEPTION_EXECUTE_HANDLER)
			{
				*checked = 0;
				*agreed  = 0;
			}
		}

		/// The game state's map data helper, which holds the building markers.
		/// @return Null outside a game or when the field is not available. Valid for the current tick only.
		/// @note Game thread only.
		inline SDK::ACrMapMenuDataReplicationHelper* ReplicationHelper()
		{
			SDK::UWorld* world = PluginSdkRuntime::GetWorld();
			if (!world || !world->GameState || !world->GameState->IsA(SDK::ACrGameStateBase::StaticClass())) return nullptr;

			return PluginMap::ValueOr(Fields::MapDataHelper, static_cast<SDK::ACrGameStateBase*>(world->GameState));
		}
	}

	// ---- sampling the map ----------------------------------------------------------

	/// What the render callback draws from, as plain numbers.
	struct Snapshot
	{
		bool   valid;            ///< false: draw nothing
		double originX, originY; ///< pixel of the world origin
		double scale;            ///< pixels per world unit
		float  dpi;              ///< pixels per widget unit
		float  clip[4];          ///< the map canvas in viewport pixels: left, top, right, bottom
	};

	/// What a Sample found.
	enum class Status
	{
		Ready,      ///< the snapshot is valid
		NoMap,      ///< the map is not the active widget on the menu layer
		Unreadable, ///< a widget, the dev settings or the geometry could not be read
		Mismatch    ///< the game's own markers are not where the transform puts them
	};

	/// The outcome of a Sample.
	struct Result
	{
		Status      status;         ///< see Status
		int         checked;        ///< markers compared; with Mismatch, how many
		const char* widgetMapFault; ///< null, or why the game's widget map could not be walked (the
									///< transform stands, as with no markers to compare against)
	};

	/// Reads the open map's transform and checks it against the game's markers.
	/// When the marker rows are unresolved but the transform rows are, it can return Ready with `checked` 0, so it
	/// fails closed only behind that Feature check. With no markers to compare against, the transform stands.
	/// @param out Valid only when the status is Ready, else all zero. Hide the overlay on anything but Ready.
	/// @pre The Feature built from KeysWith is On().
	/// @note Game thread only, once per tick.
	inline Result Sample(Snapshot* out)
	{
		*out          = Snapshot{};
		Result result = { Status::NoMap, 0, nullptr };

		SDK::UCrUW_MapMenu* map = ActiveLocalMap();
		if (!map) Detail::g_buildingIndex.Reset(); // cheap when already empty
		SDK::UCrUW_MapMenuMapArea*  area          = PluginMap::ValueOr(Fields::MapMenuMapArea, map);
		SDK::UCrMapMenuDevSettings* settings      = SDK::UCrMapMenuDevSettings::GetDefaultObj();
		auto*                       terrainWidget = PluginMap::ValueOr(Fields::MapTerrain, area);
		auto*                       canvasWidget  = PluginMap::ValueOr(Fields::MapCanvasPanel, area);
		const auto*                 pivot         = Fields::MapPivotPoint.In(settings);
		if (!area || !terrainWidget || !canvasWidget || !pivot)
		{
			result.status = map ? Status::Unreadable : Status::NoMap;
			return result;
		}

		SDK::ACrPlayerControllerBase* pc = LocalController();
		Geo                           terrain, canvas;
		if (!SampleGeo(terrainWidget, pc, &terrain) || !SampleGeo(canvasWidget, pc, &canvas) || !LaidOut(terrain) || !LaidOut(canvas))
		{
			result.status = Status::Unreadable;
			return result;
		}

		const Transform t = MakeTransform(terrain, pivot->X, pivot->Y);

		// Hidden when markers the game placed are not where the transform says;
		// with none to compare against, the transform stands.
		SDK::ACrMapMenuDataReplicationHelper* helper  = Detail::ReplicationHelper();
		int                                   checked = 0;
		int                                   agreed  = 0;
		if (helper) Detail::CheckReferences(area, helper, pc, t, canvas, &checked, &agreed, &result.widgetMapFault);
		result.checked = checked;
		if (checked > 0 && agreed == 0)
		{
			result.status = Status::Mismatch;
			return result;
		}

		out->valid    = true;
		out->originX  = t.originX;
		out->originY  = t.originY;
		out->scale    = t.scale;
		out->dpi      = static_cast<float>(canvas.absSize[0] / canvas.localSize[0]);
		out->clip[0]  = static_cast<float>(canvas.topLeft[0]);
		out->clip[1]  = static_cast<float>(canvas.topLeft[1]);
		out->clip[2]  = static_cast<float>(canvas.topLeft[0] + canvas.absSize[0]);
		out->clip[3]  = static_cast<float>(canvas.topLeft[1] + canvas.absSize[1]);
		result.status = Status::Ready;
		return result;
	}

	/// Sample under structured exception handling. It is separate from Sample because a function with __try may not
	/// hold objects that need unwinding, and Sample's callees may.
	/// @return False after an access violation: `out` is zeroed, and the plugin hides its overlay and stops
	///   sampling until RELOAD. `result` is not written.
	/// @note Game thread only.
	inline bool SampleGuarded(Snapshot* out, Result* result)
	{
		__try
		{
			*result = Sample(out);
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			*out = Snapshot{};
			return false;
		}
	}

	// ---- drawing (render thread) -------------------------------------------------

	/// The viewport pixel of a world point, as the game's own map puts it (X right, Y down).
	/// @pre The snapshot is valid.
	inline void ToPixel(const Snapshot& s, double worldX, double worldY, float* px, float* py)
	{
		*px = static_cast<float>(s.originX + worldX * s.scale);
		*py = static_cast<float>(s.originY + worldY * s.scale);
	}

	/// Keeps what is drawn until PopClip inside the map canvas.
	/// @note Render thread.
	inline void PushClip(IModLoaderImGui* ui, PluginDrawList dl, const Snapshot& s)
	{
		ui->DL_PushClipRect(dl, s.clip[0], s.clip[1], s.clip[2], s.clip[3], true);
	}

	/// Removes the clip PushClip set.
	/// @note Render thread.
	inline void PopClip(IModLoaderImGui* ui, PluginDrawList dl)
	{
		ui->DL_PopClipRect(dl);
	}
}

#undef GOTOITEM_MAP_OVERLAY_FIELD
#undef GOTOITEM_MAP_OVERLAY_FIELD_ANY_SIZE
