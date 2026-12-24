#pragma once

// Wire format and the pure logic of the multiplayer feed: a client tells the
// server which items it tracks, the server answers with where each is made.
// No SDK or UObject types in here, so it can be unit-tested outside the game.
//
// The loader routes a packet on the plugin name plus typeid(T).name(), so these
// types never meet another plugin's, and the Client and Server DLL builds must
// agree on the layouts byte for byte. Bump kSchemaVersion whenever a field
// changes size, order or meaning; a receiver drops a version it does not know.
//
// Packets are fixed-size POD (the loader sends sizeof(T)), so a list is a fixed
// array plus a count, and the sources of one item may span several packets.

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
	constexpr uint8_t kSchemaVersion = 2;

	// Capacities include the null terminator. An item key has the room the API
	// gives it, so every key it accepts reaches the server whole; a source name is
	// cut at a character boundary.
	constexpr int kItemKeyChars    = GOTOITEM_KEY_CHARS;
	constexpr int kSourceNameChars = 48;
	constexpr int kMaxRequestItems = GOTOITEM_MAX_TRACKED_ITEMS;
	constexpr int kMaxSources      = GOTOITEM_MAX_SOURCES_PER_ITEM;

	// Sized so a payload stays well under the loader's 1400-byte limit (packets
	// travel base64-encoded inside a gameplay RPC).
	constexpr int kSourcesPerPacket = 6;

#pragma pack(push, 1)

	// Client -> server: the items this player tracks, in order. Sent whenever the
	// set changes. The requestId is the client's; the server echoes it so the
	// client can tell an answer to the current set from one to an older set.
	// picks[i] is the source the player picked for item i (0 for none): the server
	// keeps it in the list even when it is not among the nearest.
	struct GtiRequestPacket
	{
		uint8_t  schemaVersion;
		uint8_t  count; // keys in use
		uint16_t reserved;
		uint32_t requestId;
		uint64_t picks[kMaxRequestItems];
		char     keys[kMaxRequestItems][kItemKeyChars]; // an empty key is skipped
	};

	// Server -> client: the sources of one requested item. A list longer than one
	// packet holds is split; every packet says how many sources there are in all
	// and where its own start, so the client applies the list once it is whole.
	// total 0 is an item the server knows no source of (the client forgets its own).
	struct GtiSourcesPacket
	{
		uint8_t  schemaVersion;
		uint8_t  itemIndex; // position in the request's keys
		uint8_t  total;     // sources of the item in all
		uint8_t  first;     // index of entries[0] within them
		uint8_t  count;     // entries in use
		uint8_t  reserved[3];
		uint32_t requestId; // the request this answers
		uint32_t setId;     // one number per send of the item; a new one replaces the old

		struct Entry
		{
			uint64_t key;     // the machine's key
			float    x, y, z; // world position, cm
			float    outputPerMinute;
			char     name[kSourceNameChars];
		} entries[kSourcesPerPacket];
	};

#pragma pack(pop)

	// ---- Text ------------------------------------------------------------------

	// Copies up to size-1 bytes, never leaving half a UTF-8 character at the end.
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

	inline std::string ReadText(const char* src, size_t size)
	{
		size_t n = 0;
		while (n < size && src[n] != '\0')
			++n;
		return std::string(src, n);
	}

	// ---- Request -----------------------------------------------------------------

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

	// False when the packet is not a version this build reads.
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

	// Where a player is, for choosing which sources to send; cm.
	struct Position
	{
		bool   valid = false;
		double x = 0.0, y = 0.0, z = 0.0;
	};

	// What one item's list looks like on the wire: no more than kMaxSources, the
	// ones nearest `from` plus the player's pick, then by key (so the same sources
	// give the same list every time). Without a position the lowest keys stay.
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

	// FNV-1a over everything a client would show; changes when the list does.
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

	// The packets that carry one item's list (already prepared): at least one, so
	// an empty list is still an answer.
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

	// What the server keeps per player and what it sends: one pass of Collect
	// decides, per player, which items go out.
	//
	// A request makes the player dirty: everything is sent on the next Collect.
	// After that an item goes out only when its list changed, and every item goes
	// out again when `resend` is set (the slow safety net). The caller holds one
	// lock around calls; a player is only a key here and is never dereferenced.
	class ServerFeed
	{
	public:
		struct Outgoing
		{
			void*            player = nullptr;
			GtiSourcesPacket packet;
		};

		// A player the game still has, and where it is. The feed never reads or
		// writes through `player`; only the caller does, on the tick it listed it.
		struct LivePlayer
		{
			void*    player = nullptr;
			Position position;
		};

		// A new request replaces the player's last one (an empty one stops the feed).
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

		void RemovePlayer(void* player) { m_players.erase(player); }
		void Clear() { m_players.clear(); }
		bool Empty() const { return m_players.empty(); }

		bool AnyDirty() const
		{
			return std::any_of(m_players.begin(), m_players.end(), [](const auto& entry) { return entry.second.dirty; });
		}

		// `local` is what this process found itself; `live` is every player the
		// game has right now, and a player not in it is forgotten before anything
		// is sent, so a packet never goes to a controller that has gone.
		// `checkChanged` looks at the players that are not dirty; `resend` sends
		// them everything.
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
		struct Player
		{
			uint32_t                 requestId = 0;
			uint32_t                 setId     = 0;
			std::vector<std::string> keys;
			std::vector<uint64_t>    picks;
			Position                 position; // the last one the game gave
			std::vector<uint64_t>    lastHash;
			std::vector<bool>        sent;
			bool                     dirty = false;
		};

		std::map<void*, Player> m_players;
	};

	// ---- Sources: client side ----------------------------------------------------

	// Whether a client sends its tracked set now: when the set or a pick changed
	// since the last send, when a link has just opened, when the silence watch asks
	// for its one early retry (`earlyRetryDue`), or when the server has not answered
	// for `retrySeconds`. `sinceSend` counts the time since the last send while
	// nothing changed. After the plugin was off the sent set is forgotten (empty), so
	// a tracked set is sent again and an empty one needs nothing.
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

	// How long a client waits for any reply to its first request before it tells the
	// player the server has no Go to Item. A server with the plugin answers every
	// request on its next tick, an empty list included (EncodeSources always makes
	// a packet), so this is long past a slow link and far short of the retry.
	constexpr float kServerSilentSeconds = 15.0f;

	// The most one tick adds to the clock. A hitch (alt-tab, level streaming) of the
	// whole bound must not trip it before a reply that is already queued is read.
	constexpr float kServerSilentMaxStep = 1.0f;

	// How long after a request that nothing has answered yet a client sends it once
	// more, so a request the server dropped (it was still loading its session) gets a
	// second try inside kServerSilentSeconds instead of at the slow retry.
	constexpr float kEarlyRetrySeconds = 8.0f;

	// Whether the server of a client has never answered. Silence alone decides it,
	// and only while the link is ready: the first request starts the clock, a packet
	// of any kind from the server (even one this client discards as stale) ends it
	// for good until the next Reset. A server with the plugin answers every request
	// at once, so it never reaches the bound; a server without it drops every one.
	// While nothing has ever answered and the flag is not set, it also asks for one
	// early retry of the request (EarlyRetryDue), once per session.
	class ServerSilenceWatch
	{
	public:
		// A new session, a resync or a lost link: forget everything.
		void Reset()
		{
			m_requested    = false;
			m_replied      = false;
			m_silent       = false;
			m_earlyUsed    = false;
			m_waited       = 0.0f;
			m_sinceRequest = 0.0f;
		}

		// A request went out. The server answers only a request that names items (an
		// empty one just stops its feed), so an empty one starts no clock and stops
		// one that is running.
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

		// True once the last request has waited kEarlyRetrySeconds with nothing ever
		// heard from the server and the flag not set; false after the retry went out
		// (OnRequestSent), after any reply and after the flag.
		bool EarlyRetryDue() const
		{
			return m_requested && !m_replied && !m_silent && !m_earlyUsed && m_sinceRequest >= kEarlyRetrySeconds;
		}

		// A packet from the server's Go to Item, whatever it says.
		void OnReply()
		{
			m_replied = true;
			m_silent  = false;
		}

		// Call each tick. A link that is not ready never counts. True on the call
		// that sets the flag, once.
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

		bool Silent() const { return m_silent; }

	private:
		bool  m_requested    = false;
		bool  m_replied      = false;
		bool  m_silent       = false;
		bool  m_earlyUsed    = false;
		float m_waited       = 0.0f;
		float m_sinceRequest = 0.0f; // time since the last request while nothing has answered
	};

	// How often a client with more item keys than one request holds moves on to the
	// next window of keys.
	constexpr float kRequestRotateSeconds = 3.0f;

	// The keys one request carries. With kMaxRequestItems or fewer it is all of them;
	// with more it is the window of kMaxRequestItems that starts at `offset` (wrapping),
	// so the whole set is asked for over several requests. The server keeps only the
	// last request of a player, and the client keeps the last answer for each key.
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

	// The one pick of an item that a request names. The server keeps a single picked
	// source per item, so with several picks each takes a turn, one per rotation, in key
	// order. The choice never depends on what the server sent back: that made it flip
	// between a near and a far pick on every answer. 0 without picks.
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

	// The offset of the window after the one at `offset`; 0 when one request holds all.
	inline size_t NextRequestOffset(size_t offset, size_t total)
	{
		if (total <= static_cast<size_t>(kMaxRequestItems)) return 0;
		return (offset + kMaxRequestItems) % total;
	}

	// Puts the packets of one item back together. A list is handed over only when
	// whole, so a half-received one never replaces a good one. A packet for an
	// older send of the item than the one under way is dropped; a newer one starts
	// over.
	class SourceAssembler
	{
	public:
		// Forget everything under way (a new request makes every old answer stale).
		void Reset() { m_items.clear(); }

		// True when `packet` completed an item: its index and list are filled in.
		// Entries of a packet that does not make sense are ignored as a whole.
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
		struct Partial
		{
			bool                                   started = false;
			bool                                   done    = false;
			uint32_t                               setId   = 0;
			int                                    total   = 0;
			std::vector<bool>                      got;
			std::vector<GoToItemState::SourceData> list;
		};

		std::map<int, Partial> m_items;
	};
}
