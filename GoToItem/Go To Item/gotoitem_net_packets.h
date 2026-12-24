#pragma once

/// @file
/// Wire format and the pure logic of the multiplayer feed: a client tells the server which items it tracks, the server
/// answers with where each is made. gotoitem_net.cpp connects it to the loader's network channel. No SDK or UObject types
/// in here, so it can be unit-tested outside the game.
///
/// The loader routes a packet on the plugin name plus typeid(T).name(), so these types never meet another plugin's, and the
/// Client and Server DLL builds must agree on the layouts byte for byte. Bump kSchemaVersion whenever a field changes size,
/// order or meaning; a receiver drops a version it does not know.
///
/// Packets are fixed-size POD (the loader sends sizeof(T)), so a list is a fixed array plus a count, and the sources of one
/// item may span several packets. The loader's typed receive helpers drop a packet whose size is not sizeof(T) before this
/// code sees it.

#include "gotoitem_names.h"
#include "gotoitem_sources_store.h"
#include "gotoitem_state.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace GoToItemNet
{
	/// Version of both packet layouts, carried in their first byte.
	constexpr uint8_t kSchemaVersion = 2;

	/// Bytes for one item key, null terminator included. It has the room the API gives a key, so every key the API accepts
	/// reaches the server whole.
	constexpr int kItemKeyChars    = GOTOITEM_KEY_CHARS;
	constexpr int kSourceNameChars = 48;                            ///< Bytes for a source name, null included; longer names are cut.
	constexpr int kMaxRequestItems = GOTOITEM_MAX_TRACKED_ITEMS;    ///< Item keys in one request.
	constexpr int kMaxSources      = GOTOITEM_MAX_SOURCES_PER_ITEM; ///< Sources of one item on the wire, over all its packets.

	/// Sources in one packet. Sized so a payload stays well under the loader's 1400-byte limit (packets travel
	/// base64-encoded inside a gameplay RPC).
	constexpr int kSourcesPerPacket = 6;

#pragma pack(push, 1)

	/// Client to server: the items this player tracks, in order. Sent by the client when the set it asks for changes (and
	/// on retry); read by the server, a dedicated server or a listen host.
	///
	/// A server running a different Go to Item version does not answer, even with the
	/// same kSchemaVersion: the loader passes plugin packets only between matching
	/// plugin versions, and Go to Item declares no other version compatible.
	/// DecodeRequest's schema check is a second guard for two builds that carry the
	/// same version string. The client sees silence.
	struct GtiRequestPacket
	{
		uint8_t  schemaVersion;                         ///< kSchemaVersion of the sender.
		uint8_t  count;                                 ///< Keys in use.
		uint16_t reserved;                              ///< Zero.
		uint32_t requestId;                             ///< The client's number for this request; the server echoes it.
		uint64_t picks[kMaxRequestItems];               ///< Source the player picked for item i, 0 for none; the server keeps it listed.
		char     keys[kMaxRequestItems][kItemKeyChars]; ///< Item keys; the server skips an empty one.
	};

	/// Server to client: the sources of one requested item. Sent by the server to the player who asked; read by that
	/// client. A list longer than one packet holds is split, and every packet says how many sources there are in all and
	/// where its own start, so the client applies the list once it is whole. A total of 0 is an item the server knows no
	/// source of, and the client forgets its own.
	///
	/// A client running a different Go to Item version is never sent this: the loader
	/// passes plugin packets only between matching plugin versions. For two builds
	/// with the same version string, a packet of another size is dropped, and a
	/// same-size packet of another schema only proves the server has Go to Item.
	struct GtiSourcesPacket
	{
		uint8_t  schemaVersion; ///< kSchemaVersion of the sender.
		uint8_t  itemIndex;     ///< Position in the request's keys.
		uint8_t  total;         ///< Sources of the item in all.
		uint8_t  first;         ///< Index of entries[0] within them.
		uint8_t  count;         ///< Entries in use.
		uint8_t  reserved[3];   ///< Zero.
		uint32_t requestId;     ///< The request this answers.
		uint32_t setId;         ///< One number per send of an item; a newer one replaces the older.

		/// One source on the wire.
		struct Entry
		{
			uint64_t key;                    ///< The machine's key.
			float    x, y, z;                ///< World position, cm.
			float    outputPerMinute;        ///< Items per minute, as SourceData carries it.
			char     name[kSourceNameChars]; ///< UTF-8; no null when it fills the array.
		} entries[kSourcesPerPacket];
	};

#pragma pack(pop)

	// ---- Text ------------------------------------------------------------------

	/// Writes text into a fixed field: zero-fills it, then copies up to size-1 bytes without leaving half a UTF-8 character
	/// at the end.
	/// @param dst The field to fill.
	/// @param size Bytes in the field; at least 1.
	inline void CopyText(char* dst, size_t size, const std::string& text)
	{
		std::memset(dst, 0, size);
		size_t n = (std::min)(text.size(), size - 1);
		if (n < text.size())
		{
			// The next byte is a continuation byte: this cut is inside a character.
			while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80)
				--n;
		}
		std::memcpy(dst, text.data(), n);
	}

	/// Reads a text field up to its first null, or all of it when it has none, so a packet without a terminator is never
	/// read past.
	/// @param size Bytes in the field.
	inline std::string ReadText(const char* src, size_t size)
	{
		size_t n = 0;
		while (n < size && src[n] != '\0')
			++n;
		return std::string(src, n);
	}

	// ---- Request -----------------------------------------------------------------

	/// Builds the request the client sends. Keys past kMaxRequestItems are left out, and a long key is cut.
	/// @param picks Picked source per key, by index; a key past its end gets 0.
	/// @param out Overwritten.
	inline void EncodeRequest(uint32_t requestId, const std::vector<std::string>& keys, const std::vector<uint64_t>& picks,
	                          GtiRequestPacket& out)
	{
		std::memset(&out, 0, sizeof(out));
		out.schemaVersion  = kSchemaVersion;
		out.requestId      = requestId;
		const size_t count = (std::min)(keys.size(), static_cast<size_t>(kMaxRequestItems));
		out.count          = static_cast<uint8_t>(count);
		for (size_t i = 0; i < count; ++i)
		{
			CopyText(out.keys[i], kItemKeyChars, keys[i]);
			if (i < picks.size()) out.picks[i] = picks[i];
		}
	}

	/// Reads a request on the server.
	/// @return False, leaving the outputs untouched, when the packet is not the schema version this build reads. Otherwise
	///   keys and picks have one entry per key in use (at most kMaxRequestItems), empty keys included.
	inline bool DecodeRequest(const GtiRequestPacket& packet, uint32_t& requestId, std::vector<std::string>& keys,
	                          std::vector<uint64_t>& picks)
	{
		if (packet.schemaVersion != kSchemaVersion) return false;
		requestId = packet.requestId;
		keys.clear();
		picks.clear();
		const int count = (std::min)(static_cast<int>(packet.count), kMaxRequestItems);
		for (int i = 0; i < count; ++i)
		{
			keys.push_back(ReadText(packet.keys[i], kItemKeyChars));
			picks.push_back(packet.picks[i]);
		}
		return true;
	}

	// ---- Sources: server side ----------------------------------------------------

	/// Where a player is, for choosing which sources to send; cm.
	struct Position
	{
		bool   valid = false; ///< False when the player has no pawn.
		double x = 0.0, y = 0.0, z = 0.0;
	};

	/// Cuts one item's list to what goes on the wire: at most kMaxSources, the ones nearest `from` plus the player's pick
	/// (which takes the farthest kept place), ordered by key so the same sources give the same list every time. Without a
	/// position the lowest keys stay.
	/// @param sources Edited in place.
	/// @param pickKey The player's pick, 0 for none.
	inline void PrepareSources(std::vector<GoToItemState::SourceData>& sources, const Position& from, uint64_t pickKey)
	{
		if (sources.size() > static_cast<size_t>(kMaxSources))
		{
			auto distance = [&from](const GoToItemState::SourceData& s)
			{
				const double dx = s.x - from.x, dy = s.y - from.y, dz = s.z - from.z;
				return dx * dx + dy * dy + dz * dz;
			};
			std::sort(sources.begin(), sources.end(),
			          [&](const GoToItemState::SourceData& a, const GoToItemState::SourceData& b)
			          {
						  if (from.valid && distance(a) != distance(b)) return distance(a) < distance(b);
						  return a.key < b.key;
					  });
			auto pick = std::find_if(sources.begin() + kMaxSources, sources.end(),
			                         [pickKey](const GoToItemState::SourceData& s) { return pickKey != 0 && s.key == pickKey; });
			if (pick != sources.end()) sources[kMaxSources - 1] = *pick;
			sources.resize(kMaxSources);
		}
		std::sort(sources.begin(), sources.end(),
		          [](const GoToItemState::SourceData& a, const GoToItemState::SourceData& b) { return a.key < b.key; });
	}

	/// FNV-1a over what a client would show (keys, positions as floats, output rates, names), so it changes when the list
	/// does. Order matters; PrepareSources fixes it.
	inline uint64_t HashSources(const std::vector<GoToItemState::SourceData>& sources)
	{
		uint64_t hash = 1469598103934665603ull;
		auto     mix  = [&hash](const void* data, size_t size)
		{
			const unsigned char* bytes = static_cast<const unsigned char*>(data);
			for (size_t i = 0; i < size; ++i)
			{
				hash ^= bytes[i];
				hash *= 1099511628211ull;
			}
		};
		for (const GoToItemState::SourceData& s : sources)
		{
			mix(&s.key, sizeof(s.key));
			const float pos[3] = { static_cast<float>(s.x), static_cast<float>(s.y), static_cast<float>(s.z) };
			mix(pos, sizeof(pos));
			mix(&s.outputPerMinute, sizeof(s.outputPerMinute));
			mix(s.name.data(), s.name.size());
			const char separator = '\0';
			mix(&separator, 1);
		}
		return hash;
	}

	/// Builds the packets that carry one item's list on the server: at least one, so an empty list is still an answer.
	/// @param sources Already through PrepareSources; entries past kMaxSources are left out.
	/// @param out Appended to, not cleared.
	inline void EncodeSources(uint32_t requestId, uint32_t setId, int itemIndex, const std::vector<GoToItemState::SourceData>& sources,
	                          std::vector<GtiSourcesPacket>& out)
	{
		const size_t total = (std::min)(sources.size(), static_cast<size_t>(kMaxSources));
		size_t       first = 0;
		do
		{
			GtiSourcesPacket packet;
			std::memset(&packet, 0, sizeof(packet));
			packet.schemaVersion = kSchemaVersion;
			packet.itemIndex     = static_cast<uint8_t>(itemIndex);
			packet.total         = static_cast<uint8_t>(total);
			packet.first         = static_cast<uint8_t>(first);
			packet.requestId     = requestId;
			packet.setId         = setId;
			const size_t count   = (std::min)(total - first, static_cast<size_t>(kSourcesPerPacket));
			packet.count         = static_cast<uint8_t>(count);
			for (size_t i = 0; i < count; ++i)
			{
				const GoToItemState::SourceData& s = sources[first + i];
				GtiSourcesPacket::Entry&         e = packet.entries[i];
				e.key                              = s.key;
				e.x                                = static_cast<float>(s.x);
				e.y                                = static_cast<float>(s.y);
				e.z                                = static_cast<float>(s.z);
				e.outputPerMinute                  = s.outputPerMinute;
				CopyText(e.name, kSourceNameChars, s.name);
			}
			out.push_back(packet);
			first += count;
		} while (first < total);
	}

	/// What the server keeps per player, and what it decides to send. One Collect pass picks, per player, which items go
	/// out.
	///
	/// A request makes the player dirty: everything is sent on the next Collect. After that an item goes out only when its
	/// list changed, and every item goes out again when `resend` is set (the slow safety net).
	///
	/// @note Not synchronised: the caller holds one lock around every call. A player is only a key here and is never
	///   dereferenced.
	class ServerFeed
	{
	public:
		/// One packet and the player it goes to.
		struct Outgoing
		{
			void*            player = nullptr; ///< Player controller to send to.
			GtiSourcesPacket packet;           ///< The packet to send.
		};

		/// A player the game still has, and where it is. The feed never reads or writes through `player`; only the caller
		/// does, on the tick it listed it.
		struct LivePlayer
		{
			void*    player = nullptr; ///< Player controller.
			Position position;         ///< Where its pawn is.
		};

		/// A new request replaces the player's last one and everything remembered for that player. An empty one stops the
		/// player's feed; a null player is ignored.
		/// @param picks Picked source per key; padded with 0 or cut to the number of keys.
		void SetRequest(void* player, uint32_t requestId, const std::vector<std::string>& keys, const std::vector<uint64_t>& picks)
		{
			if (!player) return;
			if (keys.empty())
			{
				m_players.erase(player);
				return;
			}
			Player& p   = m_players[player];
			p           = Player();
			p.requestId = requestId;
			p.keys      = keys;
			p.picks     = picks;
			p.picks.resize(keys.size(), 0);
			p.lastHash.assign(keys.size(), 0);
			p.sent.assign(keys.size(), false);
			p.dirty = true;
		}

		/// Forgets a player who left. Unknown players are ignored.
		void RemovePlayer(void* player) { m_players.erase(player); }
		/// Forgets every player.
		void Clear() { m_players.clear(); }
		/// True when no player has a request.
		bool Empty() const { return m_players.empty(); }

		/// True when a player has a request that no Collect has answered yet.
		bool AnyDirty() const
		{
			return std::any_of(m_players.begin(), m_players.end(), [](const auto& entry) { return entry.second.dirty; });
		}

		/// Decides what to send. A player not in `live` is forgotten before anything is sent, so a packet never goes to a
		/// controller that has gone. An item without a local source gets an empty list.
		/// @param local What this process found itself, one entry per item.
		/// @param live Every player the game has right now.
		/// @param checkChanged Also look at players that are not dirty, and send the lists that changed.
		/// @param resend Send every list to every player.
		/// @param out Appended to, not cleared.
		void Collect(const std::vector<GoToItemSources::LocalItemSources>& local, const std::vector<LivePlayer>& live, bool checkChanged,
		             bool resend, std::vector<Outgoing>& out)
		{
			for (auto it = m_players.begin(); it != m_players.end();)
			{
				const auto found = std::find_if(live.begin(), live.end(), [&](const LivePlayer& l) { return l.player == it->first; });
				if (found == live.end())
				{
					it = m_players.erase(it);
					continue;
				}
				if (found->position.valid) it->second.position = found->position;
				++it;
			}

			for (auto& entry : m_players)
			{
				Player& p = entry.second;
				if (!p.dirty && !checkChanged && !resend) continue;

				for (size_t i = 0; i < p.keys.size(); ++i)
				{
					if (p.keys[i].empty()) continue;

					std::vector<GoToItemState::SourceData> sources;
					for (const GoToItemSources::LocalItemSources& item : local)
					{
						if (GoToItem::SameName(item.itemKey, p.keys[i]))
						{
							sources = item.sources;
							break;
						}
					}
					PrepareSources(sources, p.position, p.picks[i]);
					const uint64_t hash = HashSources(sources);
					if (!p.dirty && !resend && p.sent[i] && hash == p.lastHash[i]) continue;

					p.lastHash[i] = hash;
					p.sent[i]     = true;
					std::vector<GtiSourcesPacket> packets;
					EncodeSources(p.requestId, ++p.setId, static_cast<int>(i), sources, packets);
					for (const GtiSourcesPacket& packet : packets)
					{
						Outgoing o;
						o.player = entry.first;
						o.packet = packet;
						out.push_back(o);
					}
				}
				p.dirty = false;
			}
		}

	private:
		/// What is remembered of one player's request.
		struct Player
		{
			uint32_t                 requestId = 0; ///< The client's request number, echoed back.
			uint32_t                 setId     = 0; ///< Counts the item sends of this request.
			std::vector<std::string> keys;          ///< Requested item keys.
			std::vector<uint64_t>    picks;         ///< Picked source per key, 0 for none.
			Position                 position;      ///< The last one the game gave.
			std::vector<uint64_t>    lastHash;      ///< HashSources of the list last sent, per key.
			std::vector<bool>        sent;          ///< Whether a list has gone out, per key.
			bool                     dirty = false; ///< Send everything on the next Collect.
		};

		std::map<void*, Player> m_players; ///< Keyed by the player's handle.
	};

	// ---- Sources: client side ----------------------------------------------------

	/// Whether a client sends its tracked set now: the set or a pick changed since the last send, a link has just opened,
	/// the silence watch asks for its one early retry, or the server has not answered for `retrySeconds`. After the plugin
	/// was off the sent set is forgotten (empty), so a tracked set is sent again and an empty one needs nothing.
	/// @param keys The keys to ask for now; `sentKeys` and `sentPicks` are those of the last request.
	/// @param becameReady The link to the server opened on this tick.
	/// @param answered A whole list has arrived for the last request.
	/// @param sinceSend Seconds since the last send while nothing changed. deltaSeconds is added to it here; the caller
	///   zeroes it on a send.
	inline bool ClientRequestDue(const std::vector<std::string>& keys, const std::vector<uint64_t>& picks,
	                             const std::vector<std::string>& sentKeys, const std::vector<uint64_t>& sentPicks, bool becameReady,
	                             bool answered, float deltaSeconds, float retrySeconds, float& sinceSend, bool earlyRetryDue)
	{
		if (keys != sentKeys || picks != sentPicks) return true;
		if (keys.empty()) return false;
		// A link that has just opened carries no request yet; one the server never
		// answered is tried again, slowly.
		sinceSend += deltaSeconds;
		return becameReady || earlyRetryDue || (!answered && sinceSend >= retrySeconds);
	}

	/// How long a client waits for any reply to its first request before it takes the server to have no matching Go to Item.
	/// A server with the same version of the plugin, turned on, answers every request
	/// on its next tick, an empty list included (EncodeSources always makes a
	/// packet), so this is long past a slow link and far short of the retry.
	constexpr float kServerSilentSeconds = 15.0f;

	/// The most one tick adds to the silence clock, in seconds. A hitch (alt-tab, level streaming) as long as the whole
	/// bound must not trip it before a queued reply is read.
	constexpr float kServerSilentMaxStep = 1.0f;

	/// How long after an unanswered request a client sends it once more, so one the server dropped (it was still loading
	/// its session) gets a second try inside kServerSilentSeconds instead of at the slow retry.
	constexpr float kEarlyRetrySeconds = 8.0f;

	/// Whether a client's server has never answered. Silence alone decides it, and only
	/// while the link is ready: the first request starts the clock, and a packet of any
	/// kind from the server (even one this client discards) stops it for good until the
	/// next Reset. A server with the same version of the plugin, turned on, answers
	/// every request at once, so it never reaches the bound; a server without the
	/// plugin, or with a different version of it, gives no answer. While nothing has
	/// ever answered and the flag is not set, it also asks for one early retry of the
	/// request (EarlyRetryDue), once per session.
	///
	/// @note Not synchronised: the caller guards it.
	class ServerSilenceWatch
	{
	public:
		/// A new session, a resync or a lost link: forget everything.
		void Reset()
		{
			m_requested    = false;
			m_replied      = false;
			m_silent       = false;
			m_earlyUsed    = false;
			m_waited       = 0.0f;
			m_sinceRequest = 0.0f;
		}

		/// Call when a request goes out. The server answers only a request that names items (an empty one just stops its
		/// feed), so an empty one starts no clock and stops one that is running, unless the flag is already set.
		/// @param namesItems The request has at least one key.
		void OnRequestSent(bool namesItems)
		{
			if (namesItems)
			{
				// The early retry is spent when it goes out, whatever sent it.
				if (EarlyRetryDue()) m_earlyUsed = true;
				m_requested    = true;
				m_sinceRequest = 0.0f;
				return;
			}
			if (!m_silent)
			{
				m_requested    = false;
				m_waited       = 0.0f;
				m_sinceRequest = 0.0f;
			}
		}

		/// True once the last request has waited kEarlyRetrySeconds with nothing ever heard from the server and the flag
		/// not set; false after the retry went out (OnRequestSent), after any reply and after the flag.
		bool EarlyRetryDue() const
		{
			return m_requested && !m_replied && !m_silent && !m_earlyUsed && m_sinceRequest >= kEarlyRetrySeconds;
		}

		/// A packet from the server's Go to Item, whatever it says. Clears the flag.
		void OnReply()
		{
			m_replied = true;
			m_silent  = false;
		}

		/// Call each tick. A link that is not ready never counts and resets the watch.
		/// @return True only on the call that sets the flag.
		bool Tick(bool linkReady, float deltaSeconds)
		{
			if (!linkReady)
			{
				Reset();
				return false;
			}
			if (!m_requested || m_replied || m_silent) return false;
			const float step = deltaSeconds < kServerSilentMaxStep ? deltaSeconds : kServerSilentMaxStep;
			m_waited += step;
			m_sinceRequest += step;
			if (m_waited < kServerSilentSeconds) return false;
			m_silent = true;
			return true;
		}

		/// True once the server has stayed silent past kServerSilentSeconds.
		bool Silent() const { return m_silent; }

	private:
		bool  m_requested    = false; ///< The first request has gone out.
		bool  m_replied      = false; ///< A packet from the server has arrived.
		bool  m_silent       = false; ///< The server has been silent past the bound.
		bool  m_earlyUsed    = false; ///< The one early retry has been asked for.
		float m_waited       = 0.0f;  ///< Seconds of silence counted.
		float m_sinceRequest = 0.0f;  ///< Seconds since the last request while nothing has answered.
	};

	/// How often, in seconds, a client's request moves on: to the next window of keys
	/// when it has more than one request holds, and to the next pick of an item that
	/// has several.
	constexpr float kRequestRotateSeconds = 3.0f;

	/// The keys one request carries. With kMaxRequestItems or fewer it is all of them; with more it is the window of
	/// kMaxRequestItems that starts at `offset` (wrapping), so the whole set is asked for over several requests. The server
	/// keeps only a player's last request, and the client keeps the last answer for each key.
	/// @param picks Pick per key; a key past its end gets 0.
	/// @param outKeys Replaced.
	/// @param outPicks Replaced.
	inline void RequestWindow(const std::vector<std::string>& keys, const std::vector<uint64_t>& picks, size_t offset,
	                          std::vector<std::string>& outKeys, std::vector<uint64_t>& outPicks)
	{
		outKeys.clear();
		outPicks.clear();
		const size_t total = keys.size();
		const size_t count = (std::min)(total, static_cast<size_t>(kMaxRequestItems));
		for (size_t i = 0; i < count; ++i)
		{
			const size_t at = total > static_cast<size_t>(kMaxRequestItems) ? (offset + i) % total : i;
			outKeys.push_back(keys[at]);
			outPicks.push_back(at < picks.size() ? picks[at] : 0);
		}
	}

	/// The one pick of an item that a request names. The server keeps a single picked source per item, so with several
	/// picks each takes a turn, one per rotation, in key order. The choice never depends on what the server sent back: that
	/// would flip between a near and a far pick on every answer.
	/// @return The pick's source key, 0 without picks.
	inline uint64_t PickForRequest(const std::vector<GoToItemState::PickView>& picks, size_t turn)
	{
		if (picks.empty()) return 0;
		std::vector<uint64_t> keys;
		keys.reserve(picks.size());
		for (const GoToItemState::PickView& pick : picks)
			keys.push_back(pick.key);
		std::sort(keys.begin(), keys.end());
		return keys[turn % keys.size()];
	}

	/// The offset of the window after the one at `offset`; 0 when one request holds all.
	inline size_t NextRequestOffset(size_t offset, size_t total)
	{
		if (total <= static_cast<size_t>(kMaxRequestItems)) return 0;
		return (offset + kMaxRequestItems) % total;
	}

	/// Puts the packets of one item back together on the client. A list is handed over only when whole, so a half-received
	/// one never replaces a good one. A packet of an older send of the item than the one under way is dropped; a newer one
	/// starts over.
	///
	/// @note Not synchronised: the caller guards it.
	class SourceAssembler
	{
	public:
		/// Forgets everything under way; a new request makes every old answer stale.
		void Reset() { m_items.clear(); }

		/// Takes one packet. The caller checks requestId first; this does not. A packet that does not make sense (another
		/// schema, an index or count out of range) is ignored as a whole, and a repeat of a finished send does not hand the
		/// list over again.
		/// @param itemCount Keys in the request being answered.
		/// @param itemIndex Set only when the call returns true.
		/// @param list Set only when the call returns true.
		/// @return True when this packet completed an item's list.
		bool Accept(const GtiSourcesPacket& packet, size_t itemCount, size_t& itemIndex, std::vector<GoToItemState::SourceData>& list)
		{
			if (packet.schemaVersion != kSchemaVersion) return false;
			if (packet.itemIndex >= itemCount || packet.total > kMaxSources || packet.count > kSourcesPerPacket ||
			    static_cast<int>(packet.first) + packet.count > packet.total)
				return false;

			Partial& item = m_items[packet.itemIndex];
			if (item.started)
			{
				const int32_t age = static_cast<int32_t>(packet.setId - item.setId);
				if (age < 0) return false;     // an older send than the one under way
				if (age > 0) item = Partial(); // a newer one: start over
			}
			if (!item.started)
			{
				item.started = true;
				item.setId   = packet.setId;
				item.total   = packet.total;
				item.got.assign(packet.total, false);
				item.list.assign(packet.total, GoToItemState::SourceData());
			}
			if (item.done || item.total != packet.total) return false;

			for (int i = 0; i < packet.count; ++i)
			{
				const size_t                   at = static_cast<size_t>(packet.first) + i;
				const GtiSourcesPacket::Entry& e  = packet.entries[i];
				GoToItemState::SourceData&     s  = item.list[at];
				s.key                             = e.key;
				s.x                               = e.x;
				s.y                               = e.y;
				s.z                               = e.z;
				s.outputPerMinute                 = e.outputPerMinute;
				s.name                            = ReadText(e.name, kSourceNameChars);
				item.got[at]                      = true;
			}

			if (std::find(item.got.begin(), item.got.end(), false) != item.got.end()) return false;

			itemIndex = packet.itemIndex;
			list      = std::move(item.list);
			// Kept as done under the same setId, so a repeat of the last packet of
			// a finished send does not hand the list over again.
			item.list.clear();
			item.done = true;
			return true;
		}

	private:
		/// One item's send being collected.
		struct Partial
		{
			bool                                   started = false; ///< A packet of this setId has arrived.
			bool                                   done    = false; ///< The list was handed over.
			uint32_t                               setId   = 0;     ///< The send being collected.
			int                                    total   = 0;     ///< Sources it announced.
			std::vector<bool>                      got;             ///< Which of them have arrived.
			std::vector<GoToItemState::SourceData> list;            ///< The sources so far, by index.
		};

		std::map<int, Partial> m_items; ///< Keyed by position in the request's keys.
	};
}
