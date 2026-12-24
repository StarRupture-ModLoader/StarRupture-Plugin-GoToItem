/// @file
/// The screen locators of gotoitem_pins.h. Tick (game thread) copies the camera and one marker per arrow out of the state's snapshot
/// into a buffer under a mutex; Render (render thread) copies them out, projects each and draws it. No UObject is read here. The server
/// build gets empty functions.

#include "gotoitem_pins.h"

#if !defined(MODLOADER_SERVER_BUILD)

#include "Engine_classes.hpp"
#include "gotoitem_fields.h"
#include "gotoitem_modules_pure.h"
#include "gotoitem_pins_math.h"
#include "gotoitem_pins_plan.h"
#include "gotoitem_state.h"
#include "plugin_interface.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace GoToItemPins
{
	namespace
	{
		/// One locator ready to project: the spot of a picked or the nearest source, and how to draw it.
		struct Marker
		{
			double        x = 0.0, y = 0.0, z = 0.0; ///< World units (cm).
			uint32_t      colorRgba = 0;             ///< 0xAARRGGBB.
			PluginImageId icon      = 0;             ///< 0 = the disc shows the letter.
			std::string   letter;
			float         meters = -1.0f;
		};

		// The locators hide while any game menu is up, so they never cover a screen
		// the player is using.
		constexpr uint64_t kHideStates = PLUGIN_UI_ANY_MENU | PLUGIN_UI_PAUSE_MENU;

		IPluginSelf*      s_self = nullptr;
		std::atomic<bool> s_menuOpen{ false };
		std::atomic<int>  s_trackerPercent{ GoToItemPinsMath::kTrackerPercentDefault };

		// Tick writes, Render reads. The pose is the camera as Tick sampled it.
		std::mutex             s_mutex;
		bool                   s_haveFrame = false;
		GoToItemPinsMath::Pose s_pose;
		std::vector<Marker>    s_markers;
		std::vector<Marker>    s_scratch; // Tick only
		std::vector<Marker>    s_frame;   // Render only

		/// UI state callback: notes whether a menu that hides the locators is up.
		void OnUIState(uint64_t, uint64_t newState, void*)
		{
			s_menuOpen.store((newState & kHideStates) != 0, std::memory_order_relaxed);
		}

		/// The image library of these hooks, or null.
		IPluginImages* ImagesOf(const IPluginHooks* hooks)
		{
			return hooks ? hooks->Images : nullptr;
		}

		/// The image library of the initialised plugin, or null.
		IPluginImages* Images()
		{
			return s_self ? ImagesOf(s_self->hooks) : nullptr;
		}

		/// Appends one marker per arrow the target gets (see ForEachArrow), all in the target's colour. Stops at kMaxTrackers markers;
		/// the state already caps the trackers, so that check is only a guard.
		void AddMarkers(const GoToItemState::ItemView& item, std::vector<Marker>& out)
		{
			const std::string letter = GoToItemPinsMath::FirstLetter(item.displayName.empty() ? item.itemKey : item.displayName);
			ForEachArrow(item,
			             [&](double x, double y, double z, float meters)
			             {
							 if (out.size() >= static_cast<size_t>(GoToItemState::kMaxTrackers)) return;
							 Marker m;
							 m.x         = x;
							 m.y         = y;
							 m.z         = z;
							 m.colorRgba = item.colorRgba;
							 m.icon      = item.iconId;
							 m.letter    = letter;
							 m.meters    = meters;
							 out.push_back(std::move(m));
						 });
		}
	}

	void Init(IPluginSelf* self)
	{
		s_self = self;
		if (!self || !self->hooks) return;
		if (IPluginImages* images = ImagesOf(self->hooks)) images->UseSets(self, PLUGIN_IMAGE_SET_ITEMS);
		if (self->hooks->GameMenu) self->hooks->GameMenu->RegisterOnUIStateChanged(kHideStates, &OnUIState, nullptr);
	}

	void Shutdown(IPluginSelf* self, bool)
	{
		if (self && self->hooks && self->hooks->GameMenu) self->hooks->GameMenu->UnregisterOnUIStateChanged(&OnUIState, nullptr);
		s_menuOpen.store(false, std::memory_order_relaxed);
		{
			std::lock_guard<std::mutex> lock(s_mutex);
			s_haveFrame = false;
			s_markers.clear();
		}
		s_self = nullptr;
	}

	void Tick(SDK::UWorld*, float)
	{
		// Tick's scratch list: after the swap below it holds last tick's locators, so
		// its storage is reused and a tick allocates nothing once the list has grown.
		std::vector<Marker>& markers = s_scratch;
		markers.clear();
		GoToItemPinsMath::Pose pose;
		bool                   haveFrame = false;

		// Off (switched off, a host denied it, or nothing resolved): nothing to draw.
		const bool on = GoToItemModules::EffectiveOn(GoToItemModules::Id::Locators, GoToItemFields::AnyFeatureOn());
		const std::shared_ptr<const GoToItemState::Snapshot> snapshot = on ? GoToItemState::Instance().GetSnapshot() : nullptr;
		if (snapshot && snapshot->camera.valid && snapshot->camera.fovDeg > 0.0)
		{
			const GoToItemState::Camera& cam = snapshot->camera;
			pose.x                           = cam.camX;
			pose.y                           = cam.camY;
			pose.z                           = cam.camZ;
			pose.pitchDeg                    = cam.pitchDeg;
			pose.yawDeg                      = cam.yawDeg;
			pose.rollDeg                     = cam.rollDeg;
			pose.fovDeg                      = cam.fovDeg;
			for (const GoToItemState::ItemView& item : snapshot->tracked)
				AddMarkers(item, markers);
			haveFrame = true;
		}

		std::lock_guard<std::mutex> lock(s_mutex);
		s_haveFrame = haveFrame;
		s_pose      = pose;
		s_markers.swap(markers);
	}

	void SetTrackerPercent(int percent)
	{
		s_trackerPercent.store(GoToItemPinsMath::ClampTrackerPercent(percent), std::memory_order_relaxed);
	}

	void Render(IModLoaderImGui* imgui)
	{
		// Off (switched off, a host denied it, or nothing resolved): draw nothing, even a last frame.
		if (!imgui || s_menuOpen.load(std::memory_order_relaxed)) return;
		if (!GoToItemModules::EffectiveOn(GoToItemModules::Id::Locators, GoToItemFields::AnyFeatureOn())) return;

		// Copied into the render thread's own list, which keeps its storage between frames.
		GoToItemPinsMath::Pose pose;
		std::vector<Marker>&   markers = s_frame;
		{
			std::lock_guard<std::mutex> lock(s_mutex);
			if (!s_haveFrame || s_markers.empty()) return;
			pose    = s_pose;
			markers = s_markers;
		}

		float width = 0.0f, height = 0.0f;
		imgui->GetDisplaySize(&width, &height);
		// The foreground list sits above every ImGui window, so other mods' windows never cover a locator.
		const PluginDrawList dl = imgui->GetForegroundDrawList();
		if (!dl) return;

		IPluginImages* images = Images();
		// The whole locator follows the tracker size: every part comes from the scaled font size.
		const float                     fontSize  = imgui->GetFontSize();
		const float                     textScale = GoToItemPinsMath::TrackerScale(s_trackerPercent.load(std::memory_order_relaxed));
		const GoToItemPinsMath::Metrics metrics   = GoToItemPinsMath::MetricsFor(fontSize * textScale);

		for (const Marker& m : markers)
		{
			char label[32];
			GoToItemPinsMath::FormatDistance(m.meters, label, sizeof(label));
			float tw = 0.0f, th = 0.0f;
			if (label[0])
			{
				imgui->CalcTextSize(label, &tw, &th, false, -1.0f);
				tw *= textScale;
				th *= textScale;
			}

			const GoToItemPinsMath::Layout layout = GoToItemPinsMath::Locate(pose, m.x, m.y, m.z, width, height, metrics, tw, th);
			if (!layout.valid) continue;
			DrawLocator(imgui, dl, images, layout, metrics, m.colorRgba, m.icon, m.letter, label, tw, th);
		}
	}
}

#else

namespace GoToItemPins
{
	void Init(IPluginSelf*) {}
	void Shutdown(IPluginSelf*, bool) {}
	void Tick(SDK::UWorld*, float) {}
	void Render(IModLoaderImGui*) {}
	void SetTrackerPercent(int) {}
}

#endif
