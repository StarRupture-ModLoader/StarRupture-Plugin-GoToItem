/// @file
/// The plugin's entry points and its wiring. It declares the plugin to the loader, resolves patterns,
/// starts and stops the parts, runs them on the engine tick, and connects the tracked state to the
/// sources, catalog, map scan and places. The server build has no UI: it keeps the tracked set and
/// the sources, and the clients draw.

#include "plugin.h"
#include "Helpers/plugin_helpers.h"
#include "Go To Item/gotoitem_api.h"
#include "Go To Item/gotoitem_catalog.h"
#include "Go To Item/gotoitem_config.h"
#include "Go To Item/gotoitem_fields.h"
#include "Go To Item/gotoitem_fog.h"
#include "Go To Item/gotoitem_icons.h"
#include "Go To Item/gotoitem_mapmarks.h"
#include "Go To Item/gotoitem_mapscan.h"
#include "Go To Item/gotoitem_modules.h"
#include "Go To Item/gotoitem_net.h"
#include "Go To Item/gotoitem_pins.h"
#include "Go To Item/gotoitem_places.h"
#include "Go To Item/gotoitem_sources.h"
#include "Go To Item/gotoitem_state.h"
#include "Go To Item/gotoitem_window.h"
#include "Go To Item/gotoitem_wire.h"
#include "Engine_classes.hpp"
#include "plugin_map.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

// Global plugin self pointer: stable for the plugin's lifetime, retained from OnPluginLoadHooks
static IPluginSelf* g_self = nullptr;

/// @return The handle kept from the loader, or null.
IPluginSelf* GetSelf()
{
	return g_self;
}

// Plugin metadata
#ifndef MODLOADER_BUILD_TAG
#define MODLOADER_BUILD_TAG "dev"
#endif

// The loader refuses a DLL whose target doesn't match its own build. The server
// build has no UI: it keeps the tracked set and the sources, the clients draw.
#if defined(MODLOADER_SERVER_BUILD)
#define PLUGIN_TARGET_THIS PLUGIN_TARGET_SERVER
static const char* kBuildFlavour = "server";
#else
#define PLUGIN_TARGET_THIS PLUGIN_TARGET_CLIENT
static const char* kBuildFlavour = "client";
#define GOTOITEM_HAS_UI 1
#endif

// PLUGIN_DECLARED_INTERFACE is this plugin's own minimum (77, from the project
// definitions), not the SDK's newest, so it loads on every loader that has it.
static PluginInfo s_pluginInfo = { "GoToItem",         MODLOADER_BUILD_TAG,  "msantoro12",       "Go to Item", PLUGIN_DECLARED_INTERFACE,
                                   PLUGIN_TARGET_THIS, PLUGIN_GAME_BUILT_CL, PLUGIN_MAP_MIGRATED };

// ---------------------------------------------------------------------------
// Engine tick (game thread)
// ---------------------------------------------------------------------------

#if defined(GOTOITEM_HAS_UI)
// While the player flies the building drone, the camera should be the drone's.
// That is not verified, so the camera is checked against the drone, and when it
// is farther away than this the drone's own pose is used for the pins.
static constexpr double kDroneCameraMaxCm = 3000.0;

/// While the player pilots the building drone and the camera is farther than kDroneCameraMaxCm from it,
/// replaces the camera pose and position with the drone's.
///
/// @param pc     The local player controller, not null.
/// @param camera Already filled from the camera; updated in place.
/// @pre Game thread.
static void SamplePilot(SDK::APlayerController* pc, GoToItemState::Camera& camera)
{
	SDK::ACrCharacterPlayerBase* character = nullptr;
	if (GoToItemFields::Pilot.On() && pc->IsA(SDK::ACrPlayerControllerBase::StaticClass()))
		character = PluginMap::ValueOr(GoToItemFields::PlayerCharacter, static_cast<const SDK::ACrPlayerControllerBase*>(pc));

	const bool   piloting = character && PluginMap::ValueOr(GoToItemFields::PilotStatus, character, SDK::EPlayerCharacterStatus::None) ==
	                                         SDK::EPlayerCharacterStatus::BuildingDrone;
	SDK::AActor* drone =
		piloting ? PluginMap::ValueOr(GoToItemFields::PilotDrone, character, static_cast<SDK::ACrCharacterDroneBase*>(nullptr)) : nullptr;

	SDK::FVector  droneLoc{};
	SDK::FRotator droneRot{};
	bool          followsDrone = true;
	if (drone)
	{
		droneLoc        = drone->K2_GetActorLocation();
		droneRot        = drone->K2_GetActorRotation();
		const double dx = camera.camX - droneLoc.X, dy = camera.camY - droneLoc.Y, dz = camera.camZ - droneLoc.Z;
		followsDrone = dx * dx + dy * dy + dz * dz <= kDroneCameraMaxCm * kDroneCameraMaxCm;
	}

	if (drone && !followsDrone)
	{
		camera.x = camera.camX = droneLoc.X;
		camera.y = camera.camY = droneLoc.Y;
		camera.z = camera.camZ = droneLoc.Z;
		camera.pitchDeg        = droneRot.Pitch;
		camera.yawDeg          = droneRot.Yaw;
		camera.rollDeg         = droneRot.Roll;
	}
}
#endif

/// Where the player is looking from, sampled once per tick and shared by the distances (state) and
/// the screen pins. The position is the view target's (the pawn on foot, the drone while piloting).
/// The camera pose is read the way the loader's own look-at code reads it, since the control rotation
/// can differ in a vehicle.
///
/// @return The sample. `valid` is false when there is no world or player controller. `fovDeg` is the
///         horizontal field of view in degrees, 0 when the game gives none usable.
/// @pre Game thread.
static GoToItemState::Camera SampleCamera(SDK::UWorld* world)
{
	GoToItemState::Camera   camera;
	SDK::APlayerController* pc = world ? SDK::UGameplayStatics::GetPlayerController(world, 0) : nullptr;
	if (!pc) return camera;

	SDK::FVector  camLoc{};
	SDK::FRotator camRot{};
	pc->GetPlayerViewPoint(&camLoc, &camRot);

	SDK::AActor*       viewTarget = pc->GetViewTarget();
	const SDK::FVector target     = viewTarget ? viewTarget->K2_GetActorLocation() : camLoc;

	camera.valid    = true;
	camera.x        = target.X;
	camera.y        = target.Y;
	camera.z        = target.Z;
	camera.camX     = camLoc.X;
	camera.camY     = camLoc.Y;
	camera.camZ     = camLoc.Z;
	camera.pitchDeg = camRot.Pitch;
	camera.yawDeg   = camRot.Yaw;
	camera.rollDeg  = camRot.Roll;

	// The camera manager's field of view is the horizontal one, in degrees.
	SDK::APlayerCameraManager* manager = SDK::UGameplayStatics::GetPlayerCameraManager(world, 0);
	const float                fov     = manager ? manager->GetFOVAngle() : 0.0f;
	camera.fovDeg                      = fov > 1.0f && fov < 179.0f ? fov : 0.0;

#if defined(GOTOITEM_HAS_UI)
	SamplePilot(pc, camera);
#endif
	return camera;
}

/// The tracker's source lookup by kind: items from the sources, the map's entries and ore from the
/// map scan, places from the places list. An unknown kind gives an empty list.
static void ProvideSources(uint32_t kind, const std::string& key, std::vector<GoToItemState::SourceData>& out)
{
	switch (kind)
	{
		case GOTO_KIND_ITEM: GoToItemSources::CopySources(key, out); break;
		case GOTO_KIND_MAP:
		case GOTO_KIND_ORE: GoToItemMapScan::CopySources(kind, key, out); break;
		case GOTO_KIND_PLACE: GoToItemPlaces::CopySources(key, out); break;
		default: out.clear(); break;
	}
}

/// @return True for a map entry or ore target whose switch is off. The other kinds are never switched off as a whole.
static bool IsKindSwitchedOff(uint32_t kind)
{
	return (kind == GOTO_KIND_MAP || kind == GOTO_KIND_ORE) && !GoToItemMapScanLogic::KindSwitchedOn(kind);
}

/// @return The shown name of a target, from the part that owns its kind; empty for an unknown kind.
static std::string ProvideName(uint32_t kind, const std::string& key)
{
	switch (kind)
	{
		case GOTO_KIND_ITEM: return GoToItemCatalog::DisplayName(key);
		case GOTO_KIND_MAP:
		case GOTO_KIND_ORE: return GoToItemMapScan::DisplayName(kind, key);
		case GOTO_KIND_PLACE: return GoToItemPlaces::DisplayName(key);
		default: return std::string();
	}
}

/// @return The image id of a target's icon, or 0 when it has none or the kind is unknown.
static uint32_t ProvideIcon(uint32_t kind, const std::string& key)
{
	switch (kind)
	{
		case GOTO_KIND_ITEM: return GoToItemIcons::ItemIcon(g_self, key);
		case GOTO_KIND_MAP:
		case GOTO_KIND_ORE: return GoToItemMapScan::IconId(kind, key);
		case GOTO_KIND_PLACE: return GoToItemPlaces::IconId(key);
		default: return 0;
	}
}

// Where the player was looking from on this tick, for the browse distances.
// Game thread only; set in OnTick before the state's tick that reads it.
static GoToItemState::Camera g_camera;

/// Whether "hide locations in fog" applies now: the setting is on and the fog can be read. The
/// nearest distance in the browse list then leaves out fogged locations, as the tracking does.
static bool HidingFogged()
{
	return GoToItemState::Instance().HideFogged() && GoToItemFog::Readable();
}

/// Removes the sources whose position is in fog.
static void DropFogged(std::vector<GoToItemState::SourceData>& sources)
{
	sources.erase(
		std::remove_if(sources.begin(), sources.end(), [](const GoToItemState::SourceData& s) { return GoToItemFog::IsFogged(s.x, s.y); }),
		sources.end());
}

/// Fills the rows of the search window: the catalog's items that have a shown name, then the map
/// scan's categories. The state asks at most once a second, while the window is open or an API
/// caller keeps asking. Every distance comes from one pass over the sources and one over each map category, never one per
/// row. A row keeps its default distance when the camera sample is not valid or, for an item, no
/// source is known (a joined client only has the sources of the items it tracks).
///
/// @param out Cleared, then filled.
/// @pre Game thread; g_camera holds this tick's sample.
static void ProvideBrowseRows(std::vector<GoToItemState::BrowseRow>& out)
{
	out.clear();
	const GoToItemState::Camera& at         = g_camera;
	const bool                   hideFogged = HidingFogged();

	std::vector<GoToItemCatalog::Item> items;
	GoToItemCatalog::State             catalogState;
	GoToItemCatalog::CopyAll(items, catalogState);

	// A joined client only has the sources of the items it tracks; the rest stay unknown.
	std::map<std::string, float, GoToItem::NameLess> nearest;
	if (at.valid && !items.empty())
	{
		std::vector<GoToItemSources::LocalItemSources> all;
		GoToItemSources::CopyAllSources(all);
		for (GoToItemSources::LocalItemSources& item : all)
		{
			if (hideFogged) DropFogged(item.sources);
			nearest[item.itemKey] = GoToItemSources::NearestMeters(item.sources, at.x, at.y, at.z);
		}
	}

	out.reserve(items.size());
	for (const GoToItemCatalog::Item& item : items)
	{
		if (!item.hasShownName) continue;
		GoToItemState::BrowseRow row;
		row.kind         = GOTO_KIND_ITEM;
		row.key          = item.key;
		row.name         = item.displayName;
		row.hint         = item.hint;
		row.iconId       = ProvideIcon(GOTO_KIND_ITEM, item.key);
		const auto found = nearest.find(item.key);
		if (found != nearest.end()) row.nearestMeters = found->second;
		out.push_back(std::move(row));
	}

	std::vector<GoToItemMapScan::Category> categories;
	GoToItemMapScan::CopyCategories(categories);
	std::vector<GoToItemState::SourceData> places;
	for (const GoToItemMapScan::Category& category : categories)
	{
		GoToItemState::BrowseRow row;
		row.kind   = category.kind;
		row.key    = category.key;
		row.name   = category.name;
		row.iconId = category.iconId;
		if (at.valid)
		{
			GoToItemMapScan::CopySources(category.kind, category.key, places);
			if (hideFogged) DropFogged(places);
			row.nearestMeters = GoToItemSources::NearestMeters(places, at.x, at.y, at.z);
		}
		out.push_back(std::move(row));
	}
}

/// @return True when `world` is not null and its name is the game's own world, not a menu.
static bool InGameWorld(SDK::UWorld* world)
{
	return world && GoToItemMapScanLogic::IsGameWorldName(world->GetName());
}

// The plugin as a whole is off while no declared group is on: no work and no
// requests then. The loader may also cut the hooks meanwhile, so nothing here
// relies on events seen during the off time; coming back resyncs from the world.
static GoToItemSources::ResyncGate g_resyncGate;

// Whether the last tick was on, for the on-to-off edge. Game thread only.
static bool g_wasOn = false;

#if defined(GOTOITEM_HAS_UI)
// Whether the last tick ran the map scan, for the in-game-to-out edge. Game thread only.
static bool g_mapScanRan = false;
#endif

// Set when a world loaded and its tag is not yet sent: the net mode was still Unknown,
// or the session name was still empty. Game thread only.
static bool g_worldPending = false;
// How long the tick has waited for it, and how long it waits before giving up.
static float    g_worldWaited     = 0.0f;
constexpr float kWorldWaitSeconds = 10.0f;

static void SubmitWorld(SDK::UWorld* world);
static void SubmitUnknownWorld();

/// One engine tick: re-reads the module switches on a server and logs each change, finishes a pending world tag, runs the resync gate and the parts, samples the
/// camera, ticks the state and saves what changed. While no feature group is on it still handles the
/// pending world tag and the resync gate, then only releases the map scan's changes once and lets the pins
/// and map marks clear themselves.
///
/// @param deltaSeconds Seconds since the last tick.
/// @pre Game thread.
static void OnTick(float deltaSeconds)
{
	GoToItemModules::ApplyEdges();

	SDK::UWorld* world = PluginSdkRuntime::GetWorld();

	if (g_worldPending && InGameWorld(world))
	{
		g_worldWaited += deltaSeconds;
		if (g_worldWaited > kWorldWaitSeconds)
		{
			LOG_WARN("The world could not be told apart after %.0f s; its map targets are not tagged", kWorldWaitSeconds);
			SubmitUnknownWorld();
		}
		else
			SubmitWorld(world);
	}

	const bool on = GoToItemFields::AnyFeatureOn();
	if (g_resyncGate.Update(on, InGameWorld(world)))
	{
		GoToItemSources::Resync();
		GoToItemCatalog::Resync();
		GoToItemNet::Resync();
	}
	if (!on)
	{
#if defined(GOTOITEM_HAS_UI)
		// Once, on the way off: put back what the map scan changed in the game. Then the
		// pins and the map marks, which clear themselves while off, still run.
		if (g_wasOn) GoToItemMapScan::Release(world);
		GoToItemPins::Tick(world, deltaSeconds);
		GoToItemMapMarks::Tick(world, deltaSeconds);
#endif
		g_wasOn = false;
		return;
	}
	g_wasOn = true;

	GoToItemSources::Tick(world, deltaSeconds);
	GoToItemCatalog::Tick(world, deltaSeconds);

	GoToItemState::State& state = GoToItemState::Instance();
#if defined(GOTOITEM_HAS_UI)
	GoToItemMapScan::SetWanted(state.BrowseWanted());
	// Only in the game's own world: the main menu's player controller is a smaller class,
	// and its memory is not the game's. On the way out, put the map flag back once.
	if (InGameWorld(world))
	{
		GoToItemMapScan::Tick(world, deltaSeconds);
		GoToItemPlaces::Tick(world, deltaSeconds);
		g_mapScanRan = true;
	}
	else if (g_mapScanRan)
	{
		GoToItemMapScan::Release(world);
		g_mapScanRan = false;
	}
#endif

	GoToItemState::Provider provider;
	provider.GetSources     = &ProvideSources;
	provider.DisplayName    = &ProvideName;
	provider.IconId         = &ProvideIcon;
	provider.CopyBrowseRows = &ProvideBrowseRows;
	provider.FogReadable    = &GoToItemFog::Readable;
	provider.IsFogged       = &GoToItemFog::IsFogged;
	provider.FogBegin       = &GoToItemFog::BeginTick;
	provider.FogEnd         = &GoToItemFog::EndTick;
	provider.IsSwitchedOff  = &IsKindSwitchedOff;
	g_camera                = SampleCamera(world);
	GoToItemFog::BeginTick();
	state.Tick(g_camera, provider);
	GoToItemFog::EndTick();

	// After the state, so a request carries the set as it is this frame.
	GoToItemNet::Tick(deltaSeconds);

	// Written on change only, never per frame.
	GoToItemState::PersistData persist;
	if (state.ConsumePersist(persist)) GoToItemConfig::Save(persist);

#if defined(GOTOITEM_HAS_UI)
	GoToItemPins::Tick(world, deltaSeconds);
	GoToItemMapMarks::Tick(world, deltaSeconds);
#endif
}

#if defined(GOTOITEM_HAS_UI)
// ---------------------------------------------------------------------------
// Overlay (render thread)
// ---------------------------------------------------------------------------

// One invisible widget runs every frame so the pins and the map marks can draw
// on the screen. It takes no input and has no background.
static WidgetHandle     g_overlayWidget = nullptr;
static PluginWidgetDesc g_overlayDesc   = {};

/// Draws the screen pins and the map marks.
///
/// @note Render thread.
static void RenderOverlay(IModLoaderImGui* imgui)
{
	GoToItemPins::Render(imgui);
	GoToItemMapMarks::Render(imgui);
}

/// Registers the invisible full-time widget that calls RenderOverlay(). Nothing happens without UI
/// hooks.
static void RegisterOverlay(IPluginSelf* self)
{
	if (!self || !self->hooks || !self->hooks->UI) return;

	constexpr int            kWindowFlagAlwaysAutoResize = 1 << 6;
	static PluginWindowHints hints = { 0.0f,
	                                   0.0f,
	                                   0.0f,
	                                   0.0f,
	                                   0.0f,
	                                   0.0f,
	                                   0,
	                                   0,
	                                   PluginWindowFlags_NoTitleBar | PluginWindowFlags_NoResize | PluginWindowFlags_NoMove |
	                                       PluginWindowFlags_NoScrollbar | PluginWindowFlags_NoBackground |
	                                       PluginWindowFlags_NoSavedSettings | PluginWindowFlags_NoMouseInputs |
	                                       kWindowFlagAlwaysAutoResize };

	g_overlayDesc.name        = "##GoToItemOverlay";
	g_overlayDesc.renderFn    = &RenderOverlay;
	g_overlayDesc.windowHints = &hints;
	g_overlayWidget           = self->hooks->UI->RegisterWidget(&g_overlayDesc);
	if (g_overlayWidget) self->hooks->UI->SetWidgetVisible(g_overlayWidget, true);
}

/// Hides and unregisters the overlay widget, if one is registered.
static void UnregisterOverlay(IPluginSelf* self)
{
	if (g_overlayWidget && self && self->hooks && self->hooks->UI)
	{
		self->hooks->UI->SetWidgetVisible(g_overlayWidget, false);
		self->hooks->UI->UnregisterWidget(g_overlayWidget);
	}
	g_overlayWidget = nullptr;
}
#endif

// ---------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------

/// @return Host for standalone, listen server or dedicated server, Client for a joined client, and
///         Unresolved when the loader cannot say yet or at all.
static GoToItemState::WorldRole CurrentWorldRole()
{
	IPluginHooks* hooks = GetHooks();
	if (!hooks || !hooks->NetMode || !hooks->NetMode->GetNetMode) return GoToItemState::WorldRole::Unresolved;
	switch (hooks->NetMode->GetNetMode())
	{
		case EPluginNetMode::Standalone:
		case EPluginNetMode::ListenServer:
		case EPluginNetMode::DedicatedServer: return GoToItemState::WorldRole::Host;
		case EPluginNetMode::Client: return GoToItemState::WorldRole::Client;
		default: return GoToItemState::WorldRole::Unresolved;
	}
}

/// Tells the state which world loaded, from the session name the game keeps on its game instance. The
/// tag is empty (world not known) when the row is missing or this process is a client (its session
/// name is its own, not the server's). While the net mode is Unknown, or a host's name is still empty,
/// nothing is sent: the tick asks again, until the 10 s give-up. A client sends the empty tag at once.
///
/// @pre Game thread.
static void SubmitWorld(SDK::UWorld* world)
{
	std::string tag;
	if (GoToItemFields::World.On())
	{
		const GoToItemState::WorldRole role = CurrentWorldRole();
		std::string                    sessionName;
		if (role == GoToItemState::WorldRole::Host)
		{
			const SDK::UGameInstance* instance = SDK::UGameplayStatics::GetGameInstance(world);
			const SDK::FString*       name     = instance ? GoToItemFields::WorldRows::SessionName.In(instance) : nullptr;
			if (name) sessionName = name->ToString();
		}
		if (!GoToItemState::LoadedWorldTag(role, sessionName, tag))
		{
			g_worldPending = true;
			return;
		}
	}
	g_worldPending = false;

	GoToItemState::Command setWorld;
	setWorld.type    = GoToItemState::CommandType::SetWorld;
	setWorld.itemKey = tag;
	GoToItemState::Instance().Submit(setWorld);
}

/// The wait ran out: the world stays unknown. The empty tag drops nothing, and clears the tag of the
/// world before so a target tracked now is not filed under it.
static void SubmitUnknownWorld()
{
	g_worldPending = false;
	GoToItemState::Command setWorld;
	setWorld.type = GoToItemState::CommandType::SetWorld;
	GoToItemState::Instance().Submit(setWorld);
}

/// A save finished loading: sources and picks from the previous world are gone, and so are the map
/// targets that belong to another world. A load outside the game's own world is ignored. PluginInit()
/// also calls it, in case the event fired before the plugin registered.
static void OnExperienceLoadComplete()
{
	SDK::UWorld* world = PluginSdkRuntime::GetWorld();
	if (!InGameWorld(world))
	{
		LOG_DEBUG("OnExperienceLoadComplete: ignored (not in ChimeraMain map)");
		g_worldPending = false;
		return;
	}

	GoToItemSources::OnSessionLoaded();
	GoToItemCatalog::OnSessionLoaded();
	GoToItemNet::OnSessionLoaded();
#if defined(GOTOITEM_HAS_UI)
	GoToItemMapScan::OnSessionLoaded();
	GoToItemPlaces::OnSessionLoaded();
#endif
	GoToItemState::Instance().ResetPicks();

	g_worldWaited = 0.0f;
	SubmitWorld(world);
}

extern "C"
{

	/// The plugin's identity for the loader.
	__declspec(dllexport) PluginInfo* GetPluginInfo()
	{
		return &s_pluginInfo;
	}

	/// Which other releases this one exchanges packets with. A loader that does not know the export
	/// never asks for it.
	__declspec(dllexport) const PluginWireInfo* GetPluginWireInfo()
	{
		return &GoToItemNet::kWireInfo;
	}

	/// Resolves what the parts need from the game. It runs after GetPluginInfo() and before PluginInit(),
	/// and is the only context in which the loader lets a plugin pattern scan. Resolve here, install from
	/// PluginInit(): self->hooks is null for the duration of this event.
	__declspec(dllexport) void OnPluginLoadHooks(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		g_self = self;
		GoToItemFields::DeclareFeatures(self, scanner);
		GoToItemSources::ResolvePatterns(self, scanner);
#if defined(GOTOITEM_HAS_UI)
		GoToItemFields::ResolvePilot(self, scanner);
		GoToItemFields::ResolveMapMarks(self, scanner);
		GoToItemFields::ResolveMapTargets(self, scanner);
		GoToItemFields::ResolveMapLists(self, scanner);
		GoToItemFields::ResolveOre(self, scanner);
		GoToItemFields::ResolveFog(self, scanner);
#endif
		GoToItemFields::ResolveCatalog(self, scanner);
		GoToItemFields::ResolveWorld(self, scanner);
	}

	/// Starts the parts, registers the tick and world-load callbacks and opens the mod API. A plugin
	/// disabled in its config returns true without starting anything.
	__declspec(dllexport) bool PluginInit(IPluginSelf* self)
	{
		// First, before any early return: off its game build the loader refuses a
		// plugin whose PluginInit did not take the globals.
		PluginSdkRuntime::Init(self->hooks);

		g_self = self;

		LOG_INFO("Plugin initializing (%s build)...", kBuildFlavour);

		GoToItemConfig::Initialize(self);
		if (!GoToItemConfig::IsEnabled())
		{
			LOG_WARN("Plugin is disabled in config file");
			return true; // Loads but does not activate; the API stays unavailable
		}

		// The feature switches, before any part starts.
		GoToItemModules::Init(self);

		// Tracked items and colours from the last run, before anything can ask.
		GoToItemConfig::Load(GoToItemState::Instance());
		GoToItemConfig::RegisterLive(self);

		GoToItemSources::Init(self);
		GoToItemCatalog::Init(self);
		GoToItemNet::Init(self);
#if defined(GOTOITEM_HAS_UI)
		GoToItemMapScan::Init(self);
		GoToItemPlaces::Init(self);
		GoToItemPins::Init(self);
		GoToItemMapMarks::Init(self);
		GoToItemWindow::Init(self);
		RegisterOverlay(self);
#endif

		if (self->hooks->Engine) self->hooks->Engine->RegisterOnTick(&OnTick);
		if (self->hooks->World) self->hooks->World->RegisterOnExperienceLoadComplete(&OnExperienceLoadComplete);

		GoToItemApiImpl::SetFeatureProbe(&GoToItemFields::AnyFeatureOn);
		GoToItemApiImpl::SetActive(true);

		// Hot-reload: the load-complete event may have fired before we registered.
		OnExperienceLoadComplete();

		LOG_INFO("Plugin initialized successfully");
		return true;
	}

	/// Closes the mod API first, so no caller is inside while the parts come down, then unhooks, shuts the
	/// parts down and resets the state.
	__declspec(dllexport) void PluginShutdown()
	{
		LOG_INFO("Plugin shutting down...");

		// The API goes first: new calls return at once, and calls already inside wait
		// (briefly) to finish, before any part comes down.
		if (!GoToItemApiImpl::Close(200)) LOG_WARN("An API call was still running after 200 ms; shutting down anyway");

		IPluginSelf* self = g_self;
		GoToItemConfig::UnregisterLive(self);
		if (self && self->hooks)
		{
			if (self->hooks->Engine) self->hooks->Engine->UnregisterOnTick(&OnTick);
			if (self->hooks->World) self->hooks->World->UnregisterOnExperienceLoadComplete(&OnExperienceLoadComplete);
		}

		// Shutdown also runs at process exit and, on older loaders, on the render
		// thread, where a UObject must not be touched. Each part is told which.
		const bool onGameThread =
			self && self->hooks && self->hooks->Engine && self->hooks->Engine->IsGameThread && self->hooks->Engine->IsGameThread();
		if (!onGameThread) LOG_DEBUG("Shutdown is not on the game thread: parts leave UObjects alone");

#if defined(GOTOITEM_HAS_UI)
		UnregisterOverlay(self);
		GoToItemWindow::Shutdown(self, onGameThread);
		GoToItemMapMarks::Shutdown(self, onGameThread);
		GoToItemPins::Shutdown(self, onGameThread);
		GoToItemPlaces::Shutdown(self, onGameThread);
		GoToItemMapScan::Shutdown(self, onGameThread);
#endif
		GoToItemNet::Shutdown(self);
		GoToItemCatalog::Shutdown(self, onGameThread);
		GoToItemSources::Shutdown(self, onGameThread);

		GoToItemState::Instance().Reset();
		GoToItemModules::Shutdown();
		g_self = nullptr;
	}

} // extern "C"