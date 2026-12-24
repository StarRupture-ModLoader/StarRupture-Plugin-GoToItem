/// @file
/// Shorthand for the loader's handle: its hooks, its config and its logger, for the .cpp files.

#pragma once

#include "plugin_interface.h"

/// The plugin's handle from the loader, defined in plugin.cpp.
///
/// @return The handle, or null before OnPluginLoadHooks() or PluginInit() and after PluginShutdown().
IPluginSelf* GetSelf();

/// @return The loader's hook tables, or null when there is no handle.
inline IPluginHooks* GetHooks()
{
	auto* s = GetSelf();
	return s ? s->hooks : nullptr;
}
/// @return The loader's config interface, or null when there is no handle.
inline IPluginConfig* GetConfig()
{
	auto* s = GetSelf();
	return s ? s->config : nullptr;
}

/// The LOG_ macros write a printf-style line to the loader's log at their level. They do nothing when
/// there is no handle.
#define LOG_TRACE(format, ...)                                                                                                             \
	if (auto s = GetSelf()) s->logger->Trace(s, format, ##__VA_ARGS__)
#define LOG_DEBUG(format, ...)                                                                                                             \
	if (auto s = GetSelf()) s->logger->Debug(s, format, ##__VA_ARGS__)
#define LOG_INFO(format, ...)                                                                                                              \
	if (auto s = GetSelf()) s->logger->Info(s, format, ##__VA_ARGS__)
#define LOG_WARN(format, ...)                                                                                                              \
	if (auto s = GetSelf()) s->logger->Warn(s, format, ##__VA_ARGS__)
#define LOG_ERROR(format, ...)                                                                                                             \
	if (auto s = GetSelf()) s->logger->Error(s, format, ##__VA_ARGS__)
