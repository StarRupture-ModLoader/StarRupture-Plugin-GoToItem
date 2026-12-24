/// @file
/// The functions the plugin DLL exports to the loader. They are defined in plugin.cpp.

#pragma once

#include <windows.h>
#include "plugin_interface.h"

extern "C"
{
	/// @return The plugin's name, version, interface and target. The loader does not own it.
	__declspec(dllexport) PluginInfo* GetPluginInfo();
	/// Resolves patterns and version map entries. It is the only point where the loader lets a plugin
	/// pattern scan, and it runs before PluginInit().
	///
	/// @param self    The plugin's handle, kept until PluginShutdown().
	/// @param scanner The loader's scanner, for this call only.
	__declspec(dllexport) void OnPluginLoadHooks(IPluginSelf* self, IPluginHookScanner* scanner);
	/// Starts the plugin: loads the saved state, hooks the tick and the world load, and opens the mod API.
	///
	/// @param self The plugin's handle, kept until PluginShutdown(). Must not be null.
	/// @return Always true. A plugin disabled in its config loads but stays inactive.
	__declspec(dllexport) bool PluginInit(IPluginSelf* self);
	/// Closes the mod API, unhooks and shuts every part down. It also runs at process exit and, on older
	/// loaders, on the render thread, so parts touch no UObject unless this is the game thread.
	__declspec(dllexport) void PluginShutdown();
}