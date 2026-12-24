/// @file
/// The DLL's Windows entry point. The plugin's own start and stop are PluginInit() and
/// PluginShutdown() in plugin.cpp.

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

/// Turns off the per-thread notifications when the DLL loads and does nothing for the other reasons.
///
/// @return Always TRUE.
BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/)
{
	switch (reason)
	{
		case DLL_PROCESS_ATTACH: DisableThreadLibraryCalls(hModule); break;
		case DLL_PROCESS_DETACH:
		case DLL_THREAD_ATTACH:
		case DLL_THREAD_DETACH: break;
	}
	return TRUE;
}
