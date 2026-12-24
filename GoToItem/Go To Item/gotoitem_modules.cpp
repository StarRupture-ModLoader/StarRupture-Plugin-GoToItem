/// @file
/// Reads the module switches from the config and logs their changes (gotoitem_modules.h).

#include "gotoitem_modules.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include <cstring>
#if defined(MODLOADER_SERVER_BUILD)
#include <chrono>
#endif

namespace GoToItemModules
{
	static IPluginSelf* g_self = nullptr;

	// Which switches were on as of the last ApplyEdges(). Game thread only once the tick runs.
	static std::array<bool, kCount> g_applied{};

#if defined(MODLOADER_SERVER_BUILD)
	static constexpr std::chrono::seconds        kRereadPeriod{ 1 };
	static std::chrono::steady_clock::time_point g_nextReread;
#endif

	/// @return True when this build has the module.
	static bool InThisBuild(const Info& module)
	{
#if defined(MODLOADER_SERVER_BUILD)
		return module.onServer;
#else
		static_cast<void>(module);
		return true;
#endif
	}

	/// Stores every switch this build has from the config. A few lookups, so never call it per frame.
	static void Read()
	{
		if (!g_self) return;
		for (const Info& module : kModules)
			if (InThisBuild(module)) SetOn(module.id, g_self->config->ReadBool(g_self, kSection, module.key, module.byDefault));
	}

	/// Reads the switches and marks them as applied.
	void Init(IPluginSelf* self)
	{
		g_self = self;
		Read();
		for (const Info& module : kModules)
			g_applied[static_cast<size_t>(module.id)] = On(module.id);
	}

	/// Stores the switch of the module with this key, in any case.
	void OnConfigChanged(const char* key, bool on)
	{
		for (const Info& module : kModules)
			if (InThisBuild(module) && _stricmp(key, module.key) == 0) SetOn(module.id, on);
	}

	/// Re-reads on a server, and logs each switch change.
	void ApplyEdges()
	{
#if defined(MODLOADER_SERVER_BUILD)
		const auto now = std::chrono::steady_clock::now();
		if (now >= g_nextReread)
		{
			Read();
			g_nextReread = now + kRereadPeriod;
		}
#endif
		for (const Info& module : kModules)
		{
			bool&      applied = g_applied[static_cast<size_t>(module.id)];
			const Edge edge    = EdgeFor(On(module.id), applied);
			if (edge == Edge::None) continue;
			applied = edge == Edge::Enable;
			LOG_DEBUG("%s turned %s", module.key, applied ? "on" : "off");
		}
	}

	/// Resets the switches to the table's defaults.
	void Shutdown()
	{
		for (const Info& module : kModules)
			SetOn(module.id, module.byDefault);
		g_applied = {};
		g_self    = nullptr;
	}
}
