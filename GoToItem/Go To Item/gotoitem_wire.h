/// @file
/// What Go To Item tells the loader about its packets, so that a client and a server on different
/// releases can still exchange them.

#pragma once

#include "gotoitem_net_packets.h"
#include "plugin_interface.h"

namespace GoToItemNet
{
	/// Released versions whose packets match this build's, ';' separated. The loader compares whole
	/// version strings, and a release reports its tag, "v" included. When the layout changes, raise
	/// kSchemaVersion and remove them.
	constexpr const char* kCompatibleVersions = "v0.1.1";

	/// What the GetPluginWireInfo export hands the loader. Releases that declare the same wire id are
	/// compatible without being listed.
	inline const PluginWireInfo kWireInfo = { kSchemaVersion, kCompatibleVersions };
}
