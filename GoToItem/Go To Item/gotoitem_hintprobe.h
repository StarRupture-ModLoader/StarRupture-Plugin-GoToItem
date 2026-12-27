/// @file
/// Temporary: logs the full map's hint bar once a session, to settle which keys the map already uses and where the
/// bar sits.
/// @note Client build only.
#pragma once

namespace SDK
{
	class UCrUW_MapMenu;
}

namespace GoToItemHintProbe
{
	/// Logs each of the game's map hints and the panels above them, once a session.
	/// @param map The open full map.
	/// @note Game thread only.
	void Run(SDK::UCrUW_MapMenu* map);
}
