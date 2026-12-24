/// @file
/// The multiplayer feed on the loader's network channel. Resolves whether this process is a client or a server, then on the
/// server answers requests with item sources from GoToItemSources, and on the client asks for them and hands the answers
/// back. The wire format and the decisions are in gotoitem_net_packets.h.

#include "gotoitem_net.h"
#include "gotoitem_fields.h"
#include "gotoitem_net_packets.h"
#include "gotoitem_sources.h"
#include "gotoitem_state.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include "Engine_classes.hpp"
#include "plugin_interface.h"
#include "plugin_map.h"
#include "plugin_network_helpers.h"

#include <atomic>
#include <mutex>
#include <set>
#include <typeinfo>

namespace GoToItemNet
{
	namespace
	{
		// How often the server looks for changed lists, how often it sends every
		// list again whether it changed or not (a dropped packet heals), and how
		// often a client asks again while the server has not answered (a server
		// without this plugin never will, so this is slow).
		constexpr float kCheckSeconds  = 3.0f;
		constexpr float kResendSeconds = 30.0f;
		constexpr float kRetrySeconds  = 30.0f;

		// A process that reads Standalone may become a listen host within the same
		// world, so that answer is asked again now and then.
		constexpr float kRoleRecheckSeconds = 5.0f;

		enum Role : int
		{
			RoleUnresolved = 0,
			RoleStandalone = 1,
			RoleClient     = 2,
			RoleServer     = 3
		};

		std::atomic<int>  g_role{ RoleUnresolved };
		std::atomic<bool> g_sessionLoaded{ false };

		// Each proof of life is logged at INFO once per session, so a log shows that a
		// request reached the server and an answer reached the client.
		std::atomic<bool> g_loggedRequest{ false };
		std::atomic<bool> g_loggedSend{ false };
		std::atomic<bool> g_loggedAnswer{ false };
		/// Lets the once-per-session INFO lines be logged again.
		void ResetLoggedOnce()
		{
			g_loggedRequest.store(false, std::memory_order_relaxed);
			g_loggedSend.store(false, std::memory_order_relaxed);
			g_loggedAnswer.store(false, std::memory_order_relaxed);
		}
		float g_roleTimer = 0.0f;

		PluginNetworkMessageCallback       g_sourcesHandler       = nullptr;
		PluginNetworkServerMessageCallback g_requestHandler       = nullptr;
		bool                               g_playerLeftRegistered = false;

		// ---- Server -----------------------------------------------------------

		std::mutex g_feedMutex;
		ServerFeed g_feed;
		float      g_checkTimer  = 0.0f;
		float      g_resendTimer = 0.0f;

		/// Server: takes a client's request and stores it for the next tick to answer. A request in another schema version
		/// is logged and ignored.
		/// @param sender The client's player controller, kept only as a key.
		void OnRequest(void* sender, const GtiRequestPacket& packet)
		{
			uint32_t                 requestId = 0;
			std::vector<std::string> keys;
			std::vector<uint64_t>    picks;
			if (!DecodeRequest(packet, requestId, keys, picks))
			{
				LOG_DEBUG("Net: ignored a request in schema version %u (this build reads %u)", static_cast<unsigned>(packet.schemaVersion),
				          static_cast<unsigned>(kSchemaVersion));
				return;
			}
			if (!keys.empty() && !g_loggedRequest.exchange(true)) LOG_INFO("Net: a client asked for item sources");
			std::lock_guard<std::mutex> lock(g_feedMutex);
			g_feed.SetRequest(sender, requestId, keys, picks);
		}

		/// Server: drops the request of a player who is leaving.
		void OnPlayerLeft(void* exitingController)
		{
			std::lock_guard<std::mutex> lock(g_feedMutex);
			g_feed.RemovePlayer(exitingController);
		}

		/// Lists every player controller the game has right now, with where its pawn is. Fetched on the tick that sends, so
		/// a controller that is gone is never written to, whether or not the player-left hook ran. The pointers must not be
		/// kept past that tick.
		/// @return False when there is no world to ask.
		/// @note Game thread only.
		bool ListLivePlayers(std::vector<ServerFeed::LivePlayer>& out)
		{
			SDK::UWorld* world = PluginSdkRuntime::GetWorld();
			if (!world) return false;
			constexpr int kMaxPlayers = 64;
			for (int i = 0; i < kMaxPlayers; ++i)
			{
				SDK::APlayerController* pc = SDK::UGameplayStatics::GetPlayerController(world, i);
				if (!pc) break;
				ServerFeed::LivePlayer live;
				live.player = pc;
				if (SDK::APawn* pawn = pc->K2_GetPawn())
				{
					const SDK::FVector at = pawn->K2_GetActorLocation();
					live.position.valid   = true;
					live.position.x       = at.X;
					live.position.y       = at.Y;
					live.position.z       = at.Z;
				}
				out.push_back(live);
			}
			return true;
		}

		/// Server: when a request is waiting or a check or resend is due, collects what to send and sends it. The feed lock
		/// is released before the packets go out.
		/// @note Game thread only.
		void TickServer(float deltaSeconds)
		{
			IPluginSelf*  self  = GetSelf();
			IPluginHooks* hooks = GetHooks();
			if (!self || !hooks || !hooks->Network) return;

			g_checkTimer += deltaSeconds;
			g_resendTimer += deltaSeconds;
			const bool check  = g_checkTimer >= kCheckSeconds;
			const bool resend = g_resendTimer >= kResendSeconds;
			if (check) g_checkTimer = 0.0f;
			if (resend) g_resendTimer = 0.0f;

			std::vector<ServerFeed::Outgoing> out;
			{
				std::lock_guard<std::mutex> lock(g_feedMutex);
				if (g_feed.Empty() || (!g_feed.AnyDirty() && !check && !resend)) return;
				std::vector<ServerFeed::LivePlayer> live;
				if (!ListLivePlayers(live)) return; // no world to ask: keep what we have until there is one
				std::vector<GoToItemSources::LocalItemSources> local;
				GoToItemSources::CopyLocalSources(local);
				g_feed.Collect(local, live, check, resend, out);
			}

			for (const ServerFeed::Outgoing& o : out)
				Network::SendPacketToPlayer(hooks, self, o.player, o.packet);
			if (!out.empty())
			{
				if (!g_loggedSend.exchange(true)) LOG_INFO("Net: sent item sources to a client");
				LOG_DEBUG("Net: sent %zu source packet(s)", out.size());
			}
		}

		// ---- Client -----------------------------------------------------------

		std::mutex                                g_clientMutex;
		std::vector<std::string>                  g_sentKeys;  // the keys of the request under way, by index
		std::vector<uint64_t>                     g_sentPicks; // the picked source of each
		uint32_t                                  g_requestId = 0;
		bool                                      g_answered  = false;
		float                                     g_sinceSend = 0.0f;
		bool                                      g_wasReady  = false;
		SourceAssembler                           g_assembler;
		ServerSilenceWatch                        g_silence;               // under g_clientMutex
		std::atomic<bool>                         g_serverSilent{ false }; // mirrors g_silence.Silent(); written only under g_clientMutex
		std::set<std::string, GoToItem::NameLess> g_heldKeys;              // the items we hold a server answer for
		size_t                                    g_windowOffset = 0;      // game thread: where the next window of keys starts
		float                                     g_rotateTimer  = 0.0f;
		size_t                                    g_pickTurn     = 0; // game thread: which pick of each item the request names

		/// Client: takes one packet of a server answer. Any packet proves the server has the plugin; one for an older
		/// request or another schema is then ignored. A completed list replaces that item's remote sources.
		void OnSources(const GtiSourcesPacket& packet)
		{
			if (g_role.load(std::memory_order_relaxed) != RoleClient) return;
			if (!g_loggedAnswer.exchange(true)) LOG_INFO("Net: the server answered");

			std::string                            key;
			std::vector<GoToItemState::SourceData> list;
			{
				std::lock_guard<std::mutex> lock(g_clientMutex);
				// Any packet from the server's plugin proves it is there, even one this
				// client discards as stale or in another schema.
				g_silence.OnReply();
				g_serverSilent.store(false, std::memory_order_relaxed);
				if (packet.schemaVersion != kSchemaVersion || packet.requestId != g_requestId) return;
				size_t index = 0;
				if (!g_assembler.Accept(packet, g_sentKeys.size(), index, list)) return;
				key        = g_sentKeys[index];
				g_answered = true;
				if (!key.empty()) g_heldKeys.insert(key);
			}
			if (!key.empty()) GoToItemSources::SetRemoteSources(key, list);
		}

		/// Client: asks the server for the sources of one window of the tracked items, and forgets what the server said
		/// about items no longer tracked.
		/// @param tracked Every tracked item key.
		/// @param keys The keys this request names; empty stops the server's feed.
		/// @param picks Picked source per key.
		void SendRequest(const std::vector<std::string>& tracked, const std::vector<std::string>& keys, const std::vector<uint64_t>& picks)
		{
			IPluginSelf*  self  = GetSelf();
			IPluginHooks* hooks = GetHooks();
			if (!self || !hooks || !hooks->Network) return;

			std::vector<std::string> dropped;
			GtiRequestPacket         packet;
			{
				std::lock_guard<std::mutex> lock(g_clientMutex);
				for (auto it = g_heldKeys.begin(); it != g_heldKeys.end();)
				{
					if (std::none_of(tracked.begin(), tracked.end(), [&](const std::string& key) { return GoToItem::SameName(key, *it); }))
					{
						dropped.push_back(*it);
						it = g_heldKeys.erase(it);
					}
					else
						++it;
				}
				g_sentKeys  = keys;
				g_sentPicks = picks;
				g_answered  = false;
				g_sinceSend = 0.0f;
				g_assembler.Reset();
				g_silence.OnRequestSent(!keys.empty());
				EncodeRequest(++g_requestId, keys, picks, packet);
			}

			for (const std::string& key : dropped)
			{
				if (!key.empty()) GoToItemSources::SetRemoteSources(key, {});
			}
			Network::SendPacketToServer(hooks, self, packet);
			LOG_DEBUG("Net: asked the server for the sources of %zu item(s)", keys.size());
		}

		/// Client: runs the silence watch, rotates the key window and picks, and sends a request when one is due.
		/// @note Game thread only.
		void TickClient(float deltaSeconds)
		{
			IPluginHooks* hooks = GetHooks();
			if (!hooks || !hooks->Network) return;

			// Nothing sent before the server has taken our manifest would arrive.
			const bool ready       = hooks->Network->IsServerReady();
			const bool becameReady = ready && !g_wasReady;
			g_wasReady             = ready;

			// A server that never answers its first request has no Go to Item.
			bool setSilent = false;
			{
				std::lock_guard<std::mutex> lock(g_clientMutex);
				setSilent = g_silence.Tick(ready, deltaSeconds);
				// A mirror of the watch, written only under the lock that guards it.
				g_serverSilent.store(g_silence.Silent(), std::memory_order_relaxed);
			}
			if (setSilent)
			{
				LOG_INFO("Net: the server did not answer; item locations need Go to Item on the server");
			}
			if (!ready) return;

			// Every few seconds the request moves on: to the next window of keys when more
			// are tracked than one request holds, and to the next pick of an item that has several.
			g_rotateTimer += deltaSeconds;
			const bool rotate = g_rotateTimer >= kRequestRotateSeconds;
			if (rotate)
			{
				g_rotateTimer = 0.0f;
				++g_pickTurn;
			}

			std::vector<std::string> tracked;
			std::vector<uint64_t>    trackedPicks;
			const auto               snapshot = GoToItemState::Instance().GetSnapshot();
			if (snapshot)
			{
				for (const GoToItemState::ItemView& item : snapshot->tracked)
				{
					// The server knows items only: a map target or a place is ours.
					if (item.kind != GOTO_KIND_ITEM) continue;
					tracked.push_back(item.itemKey);
					trackedPicks.push_back(PickForRequest(item.picks, g_pickTurn));
				}
			}

			if (tracked.size() > static_cast<size_t>(kMaxRequestItems))
			{
				if (rotate) g_windowOffset = NextRequestOffset(g_windowOffset, tracked.size());
				g_windowOffset %= tracked.size();
			}
			else
				g_windowOffset = 0;
			std::vector<std::string> keys;
			std::vector<uint64_t>    picks;
			RequestWindow(tracked, trackedPicks, g_windowOffset, keys, picks);

			bool send = false;
			{
				std::lock_guard<std::mutex> lock(g_clientMutex);
				send = ClientRequestDue(keys, picks, g_sentKeys, g_sentPicks, becameReady, g_answered, deltaSeconds, kRetrySeconds,
				                        g_sinceSend, g_silence.EarlyRetryDue());
			}
			if (send) SendRequest(tracked, keys, picks);
		}

		// ---- Role -------------------------------------------------------------

		/// Clears the server's player requests and the client's record of what it sent and heard. Source lists already
		/// handed to GoToItemSources stay. Leaves the role alone.
		void ForgetSession()
		{
			{
				std::lock_guard<std::mutex> lock(g_feedMutex);
				g_feed.Clear();
			}
			{
				std::lock_guard<std::mutex> lock(g_clientMutex);
				g_sentKeys.clear();
				g_sentPicks.clear();
				g_heldKeys.clear();
				g_answered  = false;
				g_sinceSend = 0.0f;
				g_assembler.Reset();
				g_silence.Reset();
				g_serverSilent.store(false, std::memory_order_relaxed);
			}
			g_wasReady    = false;
			g_checkTimer  = 0.0f;
			g_resendTimer = 0.0f;
			ResetLoggedOnce();
		}

		/// Removes the player-left hook if it was registered.
		void UnregisterPlayerLeft()
		{
			IPluginHooks* hooks = GetHooks();
			if (g_playerLeftRegistered && hooks && hooks->Players) hooks->Players->UnregisterOnPlayerLeft(&OnPlayerLeft);
			g_playerLeftRegistered = false;
		}

		/// Finds out whether this process is a client, a server or alone; asks again until the game knows, and every few
		/// seconds while alone in case it starts hosting. A client or server answer is kept until the next session load or
		/// resync.
		/// @note Game thread only.
		void ResolveRole(float deltaSeconds)
		{
			const int role = g_role.load(std::memory_order_relaxed);
			if (role == RoleClient || role == RoleServer) return;
			g_roleTimer += deltaSeconds;
			if (role == RoleStandalone && g_roleTimer < kRoleRecheckSeconds) return;
			g_roleTimer = 0.0f;

			IPluginHooks* hooks = GetHooks();
			if (!hooks || !hooks->NetMode) return;

			switch (hooks->NetMode->GetNetMode())
			{
				case EPluginNetMode::Standalone: g_role.store(RoleStandalone, std::memory_order_relaxed); break;
				case EPluginNetMode::Client:
					g_role.store(RoleClient, std::memory_order_relaxed);
					LOG_INFO("Net: connected to a server, asking it for the sources of tracked items");
					break;
				case EPluginNetMode::DedicatedServer:
				case EPluginNetMode::ListenServer:
					g_role.store(RoleServer, std::memory_order_relaxed);
					LOG_INFO("Net: serving item sources to clients");
					break;
				default: break;
			}
		}
	}

	void Init(IPluginSelf* self)
	{
		IPluginHooks* hooks = self ? self->hooks : nullptr;
		if (!hooks || !hooks->Network)
		{
			LOG_WARN("Net: network channel unavailable, tracked items will have no sources on a client");
			return;
		}

		// Answering a request is an authority job, and a listen host is a client
		// build that holds authority, so both builds register this.
		g_requestHandler = Network::OnServerReceive<GtiRequestPacket>(hooks, self, &OnRequest);
		if (hooks->Players)
		{
			hooks->Players->RegisterOnPlayerLeft(&OnPlayerLeft);
			g_playerLeftRegistered = true;
		}
#if !defined(MODLOADER_SERVER_BUILD)
		g_sourcesHandler = Network::OnReceive<GtiSourcesPacket>(hooks, self, &OnSources);
#endif
	}

	void Shutdown(IPluginSelf* self)
	{
		UnregisterPlayerLeft();

		IPluginHooks* hooks = self ? self->hooks : nullptr;
		if (hooks && hooks->Network)
		{
			if (g_sourcesHandler) hooks->Network->UnregisterMessageHandler(self, typeid(GtiSourcesPacket).name(), g_sourcesHandler);
			if (g_requestHandler) hooks->Network->UnregisterServerMessageHandler(self, typeid(GtiRequestPacket).name(), g_requestHandler);
		}
		g_sourcesHandler = nullptr;
		g_requestHandler = nullptr;

		g_sessionLoaded.store(false, std::memory_order_relaxed);
		g_role.store(RoleUnresolved, std::memory_order_relaxed);
		ForgetSession();
	}

	void OnSessionLoaded()
	{
		ForgetSession();
		g_role.store(RoleUnresolved, std::memory_order_relaxed);
		g_roleTimer = 0.0f;
		g_sessionLoaded.store(true, std::memory_order_relaxed);
	}

	void Resync()
	{
		// Forget what was sent and answered: a client asks the server for its
		// tracked set again and the server sends every list again, in case
		// anything changed while no request or answer was going.
		{
			std::lock_guard<std::mutex> lock(g_clientMutex);
			g_sentKeys.clear();
			g_sentPicks.clear();
			g_answered  = false;
			g_sinceSend = 0.0f;
			g_assembler.Reset();
			g_silence.Reset();
			g_serverSilent.store(false, std::memory_order_relaxed);
		}
		g_wasReady    = false;
		g_checkTimer  = kCheckSeconds;
		g_resendTimer = kResendSeconds;
		ResetLoggedOnce();

		// The connection may have changed while off with no load event seen.
		g_role.store(RoleUnresolved, std::memory_order_relaxed);
		g_roleTimer = 0.0f;
		g_sessionLoaded.store(true, std::memory_order_relaxed);
	}

	void Tick(float deltaSeconds)
	{
		// Off: no request, no answer.
		if (!GoToItemFields::AnyFeatureOn()) return;

		// The net mode reads Standalone at the main menu, so nothing is asked of
		// it before a game world has loaded.
		if (!g_sessionLoaded.load(std::memory_order_relaxed) || !g_requestHandler) return;

		ResolveRole(deltaSeconds);
		switch (g_role.load(std::memory_order_relaxed))
		{
			case RoleServer: TickServer(deltaSeconds); break;
			case RoleClient: TickClient(deltaSeconds); break;
			default: break;
		}
	}

	bool IsRemoteClient()
	{
		return g_role.load(std::memory_order_relaxed) == RoleClient;
	}

	bool ServerNeedsGoToItem()
	{
		return g_serverSilent.load(std::memory_order_relaxed) && IsRemoteClient();
	}
}
