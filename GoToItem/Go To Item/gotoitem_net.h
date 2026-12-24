#pragma once

/// @file
/// Multiplayer: a client has no craft data of its own, so the server (a dedicated server or a listen host) sends it the
/// sources of the items it tracks.
///
/// client -> server: the tracked item keys, whenever the tracked set changes
/// server -> client: each item's sources, when they change and on a slow timer
///
/// The wire format and the pure logic are in gotoitem_net_packets.h. A client connected to a server without this plugin
/// gets no answer.
///
/// Init, OnSessionLoaded, Resync and Tick are for the game thread; Shutdown may run on any. Packet
/// handlers run on the game thread too, but the shared data is guarded all the same.

struct IPluginSelf;

namespace GoToItemNet
{
	/// Registers the packet handlers and the player-left hook. A client build also registers the handler for the server's
	/// answers; the request handler is registered by both builds, since a listen host is a client build with authority.
	/// Without a network channel it logs a warning and the feed stays off.
	/// @param self The plugin; its hooks supply the network channel.
	void Init(IPluginSelf* self);
	/// Unregisters the handlers and hooks and forgets the session: role, requests and the server's player list. Touches no
	/// UObject, so it is safe at process exit or off the game thread.
	/// @param self The same plugin that was passed to Init.
	void Shutdown(IPluginSelf* self);

	/// A save finished loading: forgets every request and answer, and resolves the role again. Nothing is sent or answered
	/// until this (or Resync) has run.
	void OnSessionLoaded();

	/// The plugin was off and is on again with a game world loaded: resolves the role again, makes a client send its
	/// tracked set again and makes a server send every list again on its next tick.
	/// @note Game thread only.
	void Resync();

	/// Runs the feed: resolves the role, then answers requests (server) or sends them (client). Does nothing while the
	/// plugin is off or before a world has loaded.
	/// @param deltaSeconds Time since the last tick, in seconds.
	/// @note Game thread only.
	void Tick(float deltaSeconds);

	/// True while this process is a client of a server. Its sources are then the server's, and one the server has not
	/// reported yet may still arrive. False until the role is resolved.
	/// @note Any thread.
	bool IsRemoteClient();

	/// True on a client whose server has never answered a request, about 15 s after the first one with the link ready: the
	/// server has no Go to Item, has it turned off, or runs a different version of it. Cleared by any packet from the server,
	/// a session load and a resync.
	/// @note Any thread.
	bool ServerNeedsGoToItem();
}
