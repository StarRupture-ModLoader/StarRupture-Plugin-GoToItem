#pragma once

// Multiplayer: a client has no craft data of its own, so the server (a dedicated
// server or a listen host) sends it the sources of the items it tracks.
//
//   client -> server  the tracked item keys, whenever the tracked set changes
//   server -> client  each item's sources, when they change and on a slow timer
//
// The wire format and the pure logic are in gotoitem_net_packets.h. A client
// connected to a server without this plugin simply gets no answer.
//
// Game thread: Init, Shutdown, OnSessionLoaded, Tick. Packet handlers run on the
// game thread too, but the shared data is guarded all the same.

struct IPluginSelf;

namespace GoToItemNet
{
	void Init(IPluginSelf* self);
	void Shutdown(IPluginSelf* self);

	// A save finished loading: the role and every link to a peer is asked again.
	void OnSessionLoaded();

	// The plugin was off and is on again, with a game world loaded (game thread):
	// the role is asked again, a client sends its tracked set to the server again
	// and a server sends every list again.
	void Resync();

	// Does nothing while the plugin is off.
	void Tick(float deltaSeconds);

	// True while this process is a client of a server: its sources are the
	// server's, and a source the server has not reported yet may still arrive.
	// Any thread.
	bool IsRemoteClient();

	// True on a client whose server has never answered a request, about 15 s after
	// the first one with the link ready: the server has no Go to Item (or has it
	// turned off). Cleared by any packet from the server, a session load and a
	// resync. Any thread.
	bool ServerNeedsGoToItem();
}
