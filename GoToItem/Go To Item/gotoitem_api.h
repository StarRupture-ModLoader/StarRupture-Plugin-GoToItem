/// @file
/// The plugin's side of plugin_go_to_item.h. It serves the function table other mods get through
/// GoToItem_GetApi, and lets the plugin open and close that table. The table's contract, including
/// every result code, is in plugin_go_to_item.h.
/// Changes queue for the game tick through GoToItemState, and readers use the latest snapshot. Every
/// entry but TrackPlace uses only thread-safe parts. TrackPlace reads a game object, so it must run on
/// the game thread, and plugin_go_to_item.h tells callers to use the whole table from there.
/// ListSources and ListTargetSources also read the fog for a target that is not tracked, which they do
/// on the game thread only; elsewhere they give that list unfiltered.

#pragma once

#include "plugin_go_to_item.h"

namespace GoToItemApiImpl
{
	/// Opens or closes the table. While closed, GoToItem_GetApi returns null, calls that return a
	/// result code give GOTO_NOT_READY (IsTracked gives 0), and count and value calls give 0
	/// (ResultToString still works).
	/// The table is open only while the plugin is initialised and enabled, so a caller sees
	/// "not there" rather than a half-started plugin.
	void SetActive(bool active);

	/// Sets the question "is Go to Item on right now?". While it answers false every call (version 1
	/// to 3) that returns a result code gives GOTO_OFF and changes nothing; the count and value calls
	/// give 0.
	/// @param anyFeatureOn Set once, before SetActive(true). Null (the default) means on. It is called
	/// from whichever thread makes the API call, so it must read only thread-safe flags.
	void SetFeatureProbe(bool (*anyFeatureOn)());

	/// Shuts the table: from now on every entry that returns a result code answers GOTO_NOT_READY (see
	/// SetActive). Then waits
	/// for calls already inside to finish. For plugin shutdown.
	/// @param waitMs The longest to wait, in milliseconds.
	/// @return True when no call is left inside; false when the wait ran out.
	bool Close(unsigned waitMs);

	/// Marks the calls this thread makes through the table as Go to Item's own while it lives, so the
	/// PublicApi switch, which is about other mods, does not refuse them. Everything else that can
	/// refuse a call still does. Scopes nest.
	/// @note Any thread; other threads are not affected.
	class InternalScope
	{
	public:
		/// Enters the scope.
		InternalScope();
		/// Leaves the scope.
		~InternalScope();
		InternalScope(const InternalScope&)            = delete;
		InternalScope& operator=(const InternalScope&) = delete;
	};
}

/// The exported entry other mods call (name GOTOITEM_EXPORT_NAME).
/// @param wantedVersion The oldest API version the caller can work with, from 1. Pass 1 and check
/// newer members with GOTOITEM_HAS: a version newer than this plugin's gets null.
/// @return The one function table, or null when the version is 0 or newer than
/// GOTOITEM_API_VERSION, or the table is closed (plugin not ready, disabled or shutting down). It
/// stays non-null while Go to Item is only turned off by its features or its PublicApi switch; the
/// calls then answer GOTO_OFF.
/// @note Call the table from the game thread only, and take it again for each use, because a reload
/// frees this DLL (see plugin_go_to_item.h). TrackPlace reads a game object, so calling it off the
/// game thread is unsafe.
extern "C" __declspec(dllexport) const GoToItemApi* GoToItem_GetApi(uint32_t wantedVersion);