// Unit test for the multiplayer packets and feed logic (gotoitem_net_packets), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\net_test.cpp "GoToItem\Go To Item\gotoitem_state.cpp" /Fe:net_test.exe && net_test.exe

#include "gotoitem_net_packets.h"
#include "gotoitem_wire.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace GoToItemNet;
using GoToItemState::SourceData;

static int g_fail = 0;
#define CHECK(cond)                                                                                                                        \
	do                                                                                                                                     \
	{                                                                                                                                      \
		if (!(cond))                                                                                                                       \
		{                                                                                                                                  \
			++g_fail;                                                                                                                      \
			std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                                                            \
		}                                                                                                                                  \
	} while (0)

static SourceData Src(uint64_t key, double x, const char* name = "", float output = -1.0f)
{
	SourceData s;
	s.key             = key;
	s.x               = x;
	s.y               = x * 2.0;
	s.z               = x * 3.0;
	s.name            = name;
	s.outputPerMinute = output;
	return s;
}

static std::vector<SourceData> Many(int n)
{
	std::vector<SourceData> list;
	for (int i = 1; i <= n; ++i)
		list.push_back(Src(1000 + i, i * 100.0, "Base"));
	return list;
}

// Sends every packet through a client's assembler; true when the last completed the item.
static bool Deliver(SourceAssembler& assembler, const std::vector<GtiSourcesPacket>& packets, size_t itemCount, size_t& index,
                    std::vector<SourceData>& list)
{
	bool done = false;
	for (const GtiSourcesPacket& p : packets)
		done = assembler.Accept(p, itemCount, index, list);
	return done;
}

int main()
{
	// What the loader is told: the layout's number, and the released versions that share it, written
	// as those releases report themselves.
	{
		CHECK(kWireInfo.wireId == kSchemaVersion && kWireInfo.wireId != 0);
		CHECK(std::strcmp(kWireInfo.acceptVersions, "v0.1.1") == 0);
	}

	// Layouts the two builds must agree on, and the loader's payload limit.
	{
		CHECK(sizeof(GtiRequestPacket) == 8 + kMaxRequestItems * (8 + kItemKeyChars));
		CHECK(sizeof(GtiSourcesPacket) == 16 + kSourcesPerPacket * (8 + 16 + kSourceNameChars));
		CHECK(sizeof(GtiRequestPacket) < 1400 && sizeof(GtiSourcesPacket) < 1400);
	}

	// Request: encode and decode, the version byte, the caps.
	{
		GtiRequestPacket packet;
		EncodeRequest(42, { "Iron_Ingot", "Copper_Plate" }, { 0, 77 }, packet);
		CHECK(packet.schemaVersion == kSchemaVersion && packet.count == 2);
		uint32_t                 id = 0;
		std::vector<std::string> keys;
		std::vector<uint64_t>    picks;
		CHECK(DecodeRequest(packet, id, keys, picks));
		CHECK(id == 42 && keys.size() == 2 && keys[0] == "Iron_Ingot" && keys[1] == "Copper_Plate");
		CHECK(picks.size() == 2 && picks[0] == 0 && picks[1] == 77);

		// A pick that is not in the client's list yet is what goes in the request, so
		// the server includes that base.
		EncodeRequest(43, { "Iron_Ingot" }, { 900 }, packet);
		CHECK(DecodeRequest(packet, id, keys, picks) && picks.size() == 1 && picks[0] == 900);
		EncodeRequest(42, { "Iron_Ingot", "Copper_Plate" }, { 0, 77 }, packet);

		packet.schemaVersion = kSchemaVersion + 1;
		CHECK(!DecodeRequest(packet, id, keys, picks));

		// More than the cap: the rest is dropped.
		std::vector<std::string> nine;
		for (int i = 0; i < 9; ++i)
			nine.push_back("Item" + std::to_string(i));
		EncodeRequest(1, nine, {}, packet);
		CHECK(DecodeRequest(packet, id, keys, picks) && keys.size() == kMaxRequestItems && keys.back() == "Item6");

		// The longest key the API accepts round-trips whole.
		const std::string longest(GOTOITEM_KEY_CHARS - 1, 'k');
		EncodeRequest(1, { longest, "Fits" }, {}, packet);
		CHECK(DecodeRequest(packet, id, keys, picks) && keys.size() == 2 && keys[0] == longest && keys[1] == "Fits");

		// A packet with an overlong count or no terminator is read safely.
		GtiRequestPacket bad;
		std::memset(&bad, 'x', sizeof(bad));
		bad.schemaVersion = kSchemaVersion;
		bad.count         = 200;
		CHECK(DecodeRequest(bad, id, keys, picks) && keys.size() == kMaxRequestItems && keys[0].size() == kItemKeyChars);
	}

	// Request windows: all keys when they fit, else kMaxRequestItems at a time, wrapping.
	{
		std::vector<std::string> keys, outKeys;
		std::vector<uint64_t>    picks, outPicks;

		// Few keys: all of them, in order, whatever the offset.
		for (int i = 0; i < 3; ++i)
		{
			keys.push_back("K" + std::to_string(i));
			picks.push_back(static_cast<uint64_t>(100 + i));
		}
		RequestWindow(keys, picks, 5, outKeys, outPicks);
		CHECK(outKeys == keys && outPicks == picks);
		CHECK(NextRequestOffset(0, 3) == 0 && NextRequestOffset(4, 3) == 0);
		RequestWindow({}, {}, 0, outKeys, outPicks);
		CHECK(outKeys.empty() && outPicks.empty());

		// Exactly a full request is one window.
		keys.clear();
		picks.clear();
		for (int i = 0; i < kMaxRequestItems; ++i)
		{
			keys.push_back("K" + std::to_string(i));
			picks.push_back(static_cast<uint64_t>(100 + i));
		}
		RequestWindow(keys, picks, 3, outKeys, outPicks);
		CHECK(outKeys == keys && NextRequestOffset(0, keys.size()) == 0);

		// 64 keys: windows of 7 that wrap and between them cover every key.
		keys.clear();
		picks.clear();
		for (int i = 0; i < 64; ++i)
		{
			keys.push_back("K" + std::to_string(i));
			picks.push_back(i % 5 == 0 ? static_cast<uint64_t>(1000 + i) : 0);
		}
		size_t           offset = 0;
		std::vector<int> covered(64, 0);
		for (int step = 0; step < 64; ++step)
		{
			RequestWindow(keys, picks, offset, outKeys, outPicks);
			CHECK(outKeys.size() == static_cast<size_t>(kMaxRequestItems) && outPicks.size() == outKeys.size());
			CHECK(outKeys[0] == keys[offset]);
			for (size_t i = 0; i < outKeys.size(); ++i)
			{
				const size_t at = (offset + i) % 64;
				CHECK(outKeys[i] == keys[at] && outPicks[i] == picks[at]); // each key keeps its own pick
				++covered[at];
			}
			offset = NextRequestOffset(offset, keys.size());
			CHECK(offset < 64);
		}
		CHECK(std::all_of(covered.begin(), covered.end(), [](int n) { return n > 0; }));
		// The window at the end wraps to the start.
		RequestWindow(keys, picks, 62, outKeys, outPicks);
		CHECK(outKeys[0] == "K62" && outKeys[1] == "K63" && outKeys[2] == "K0" && outKeys[6] == "K4");
		CHECK(NextRequestOffset(62, 64) == (62 + kMaxRequestItems) % 64);
		// An offset past the end is taken modulo, and fewer picks than keys read as 0.
		RequestWindow(keys, {}, 70, outKeys, outPicks);
		CHECK(outKeys[0] == "K6" && outPicks.size() == outKeys.size() && outPicks[0] == 0);
		// The window moves every 3 seconds: 64 keys are all covered in about half a minute.
		CHECK(kRequestRotateSeconds == 3.0f);
	}

	// The pick a request names: none without picks, and with several each takes a
	// turn in key order, whatever is listed, so the choice is stable between answers.
	{
		std::vector<GoToItemState::PickView> pickViews;
		CHECK(PickForRequest(pickViews, 0) == 0 && PickForRequest(pickViews, 5) == 0);
		GoToItemState::PickView nearPick, farPick;
		nearPick.key    = 9;
		nearPick.listed = true;
		farPick.key     = 4;
		farPick.listed  = false;
		pickViews       = { nearPick, farPick };
		CHECK(PickForRequest(pickViews, 0) == 4 && PickForRequest(pickViews, 1) == 9);
		CHECK(PickForRequest(pickViews, 2) == 4 && PickForRequest(pickViews, 3) == 9);
		// Listed or not, the answer for one turn is the same.
		pickViews[0].listed = false;
		pickViews[1].listed = true;
		CHECK(PickForRequest(pickViews, 0) == 4 && PickForRequest(pickViews, 1) == 9);
		pickViews = { nearPick };
		CHECK(PickForRequest(pickViews, 0) == 9 && PickForRequest(pickViews, 7) == 9);
	}

	// Text is cut at a character boundary.
	{
		char field[8];
		CopyText(field, sizeof(field), "abc");
		CHECK(ReadText(field, sizeof(field)) == "abc");
		CopyText(field, sizeof(field), "abcdefghij");
		CHECK(ReadText(field, sizeof(field)) == "abcdefg");
		CopyText(field, sizeof(field), "abcdef\xC3\xA9z"); // e-acute straddles the cut
		CHECK(ReadText(field, sizeof(field)) == "abcdef");
	}

	// Sources: one packet round trip keeps everything the client shows.
	{
		std::vector<GtiSourcesPacket> packets;
		EncodeSources(7, 1, 2, { Src(11, 100, "Alpha", 12.5f), Src(12, 200, "Beta") }, packets);
		CHECK(packets.size() == 1 && packets[0].total == 2 && packets[0].count == 2 && packets[0].itemIndex == 2);

		SourceAssembler         assembler;
		size_t                  index = 99;
		std::vector<SourceData> list;
		CHECK(Deliver(assembler, packets, 3, index, list));
		CHECK(index == 2 && list.size() == 2);
		CHECK(list[0].key == 11 && list[0].x == 100.0 && list[0].y == 200.0 && list[0].z == 300.0);
		CHECK(list[0].name == "Alpha" && list[0].outputPerMinute == 12.5f);
		CHECK(list[1].key == 12 && list[1].name == "Beta" && list[1].outputPerMinute == -1.0f);
		CHECK(!list[0].remote); // the client flags them when it stores them
	}

	// An empty list is still an answer; a long one is capped and split.
	{
		std::vector<GtiSourcesPacket> packets;
		EncodeSources(1, 1, 0, {}, packets);
		CHECK(packets.size() == 1 && packets[0].total == 0 && packets[0].count == 0);
		SourceAssembler         assembler;
		size_t                  index = 99;
		std::vector<SourceData> list  = { Src(1, 1) };
		CHECK(Deliver(assembler, packets, 1, index, list) && index == 0 && list.empty());

		packets.clear();
		std::vector<SourceData> twenty = Many(20);
		PrepareSources(twenty, Position(), 0);
		CHECK(twenty.size() == kMaxSources);
		EncodeSources(1, 2, 0, twenty, packets);
		CHECK(packets.size() == 3 && packets[0].count == 6 && packets[1].first == 6 && packets[2].first == 12 && packets[2].count == 4);
		CHECK(Deliver(assembler, packets, 1, index, list) && list.size() == 16 && list[15].key == 1016);
	}

	// A list over the cap keeps the sources nearest the player, and the player's pick.
	{
		Position at; // next to source 20 (the farthest from the origin)
		at.valid = true;
		at.x     = 2000.0;
		at.y     = 4000.0;
		at.z     = 6000.0;

		std::vector<SourceData> list = Many(20);
		PrepareSources(list, at, 0);
		CHECK(list.size() == kMaxSources);
		CHECK(list.front().key == 1005 && list.back().key == 1020); // 5..20, by key

		list = Many(20);
		PrepareSources(list, at, 1001); // picked, though the farthest
		CHECK(list.size() == kMaxSources);
		bool hasPick = false, hasNearest = false, hasFarthestOther = false;
		for (const SourceData& s : list)
		{
			hasPick |= s.key == 1001;
			hasNearest |= s.key == 1020;
			hasFarthestOther |= s.key == 1002;
		}
		CHECK(hasPick && hasNearest && !hasFarthestOther);
		CHECK(std::is_sorted(list.begin(), list.end(), [](const SourceData& a, const SourceData& b) { return a.key < b.key; }));

		list = Many(20);
		PrepareSources(list, Position(), 0); // no position: the lowest keys
		CHECK(list.size() == kMaxSources && list.front().key == 1001 && list.back().key == 1016);
	}

	// Assembler: whole lists only; out of order, repeats, older sends and bad packets.
	{
		std::vector<SourceData>       sixteen = Many(16);
		std::vector<GtiSourcesPacket> first, second;
		EncodeSources(1, 5, 0, sixteen, first);
		sixteen[0].name = "Renamed";
		EncodeSources(1, 6, 0, sixteen, second);

		SourceAssembler         assembler;
		size_t                  index = 0;
		std::vector<SourceData> list;
		// Packets of a send arrive in any order; nothing is handed over until whole.
		CHECK(!assembler.Accept(first[2], 1, index, list));
		CHECK(!assembler.Accept(first[0], 1, index, list));
		CHECK(!assembler.Accept(first[0], 1, index, list)); // a repeat adds nothing
		CHECK(assembler.Accept(first[1], 1, index, list) && list.size() == 16 && list[0].name == "Base");
		// A repeat of a finished send does not hand it over again.
		CHECK(!assembler.Accept(first[1], 1, index, list));

		// A newer send replaces a half-received older one; the older one's late
		// packets are dropped.
		SourceAssembler other;
		CHECK(!other.Accept(first[0], 1, index, list));
		CHECK(!other.Accept(second[0], 1, index, list));
		CHECK(!other.Accept(first[1], 1, index, list));
		CHECK(!other.Accept(second[1], 1, index, list));
		CHECK(other.Accept(second[2], 1, index, list) && list[0].name == "Renamed");

		// Bad packets: wrong version, item out of range, a run past the total.
		GtiSourcesPacket bad = first[0];
		SourceAssembler  fresh;
		bad.schemaVersion = kSchemaVersion + 1;
		CHECK(!fresh.Accept(bad, 1, index, list));
		bad           = first[0];
		bad.itemIndex = 3;
		CHECK(!fresh.Accept(bad, 3, index, list));
		bad       = first[0];
		bad.first = 14;
		CHECK(!fresh.Accept(bad, 1, index, list));
		bad       = first[0];
		bad.total = 200;
		CHECK(!fresh.Accept(bad, 1, index, list));
	}

	// The server feed: a request sends everything, then only what changed.
	{
		const std::vector<std::string>                 keys = { "Iron", "Copper", "Gold" };
		int                                            a = 0, b = 0;
		void*                                          playerA = &a;
		void*                                          playerB = &b;
		std::vector<GoToItemSources::LocalItemSources> local(2);
		local[0].itemKey = "Iron";
		local[0].sources = { Src(11, 100, "Alpha"), Src(12, 200, "Beta") };
		local[1].itemKey = "Copper";
		local[1].sources = { Src(13, 300, "Gamma") };

		std::vector<ServerFeed::LivePlayer> live(2);
		live[0].player = playerA;
		live[1].player = playerB;

		ServerFeed                        feed;
		std::vector<ServerFeed::Outgoing> out;
		CHECK(feed.Empty());
		feed.SetRequest(playerA, 9, keys, {});
		CHECK(feed.AnyDirty());

		// First pass: every requested item answers, the one with no source too.
		feed.Collect(local, live, false, false, out);
		CHECK(out.size() == 3 && !feed.AnyDirty());
		CHECK(out[0].player == playerA && out[0].packet.requestId == 9 && out[0].packet.itemIndex == 0 && out[0].packet.total == 2);
		CHECK(out[1].packet.itemIndex == 1 && out[1].packet.total == 1);
		CHECK(out[2].packet.itemIndex == 2 && out[2].packet.total == 0);

		// Nothing changed: nothing is sent, on a check or not.
		out.clear();
		feed.Collect(local, live, false, false, out);
		feed.Collect(local, live, true, false, out);
		CHECK(out.empty());

		// One list changes: only that item goes out, with a newer set id.
		local[1].sources.push_back(Src(14, 400, "Delta"));
		feed.Collect(local, live, true, false, out);
		CHECK(out.size() == 1 && out[0].packet.itemIndex == 1 && out[0].packet.total == 2);
		const uint32_t setId = out[0].packet.setId;

		// The slow timer sends everything again.
		out.clear();
		feed.Collect(local, live, false, true, out);
		CHECK(out.size() == 3 && out[1].packet.setId > setId);

		// Between checks a change waits for the next one.
		out.clear();
		local[0].sources.clear();
		feed.Collect(local, live, false, false, out);
		CHECK(out.empty());
		feed.Collect(local, live, true, false, out);
		CHECK(out.size() == 1 && out[0].packet.itemIndex == 0 && out[0].packet.total == 0);

		// A second player has its own state; a new request resets the first one's.
		out.clear();
		feed.SetRequest(playerB, 3, { "Copper" }, {});
		feed.Collect(local, live, true, false, out);
		CHECK(out.size() == 1 && out[0].player == playerB && out[0].packet.requestId == 3);
		out.clear();
		feed.SetRequest(playerA, 10, { "Copper" }, {});
		feed.Collect(local, live, false, false, out);
		CHECK(out.size() == 1 && out[0].player == playerA && out[0].packet.requestId == 10);

		// More than the cap per item: kMaxSources go out, the nearest to the player.
		out.clear();
		live[0].position.valid = true;
		live[0].position.x     = 2000.0;
		live[0].position.y     = 4000.0;
		live[0].position.z     = 6000.0;
		local[1].sources       = Many(20);
		feed.Collect(local, live, true, false, out);
		size_t sent       = 0;
		bool   farOneSent = false, nearOneSent = false;
		for (const auto& o : out)
		{
			if (o.player != playerA) continue;
			sent += o.packet.count;
			for (int i = 0; i < o.packet.count; ++i)
			{
				farOneSent |= o.packet.entries[i].key == 1001;
				nearOneSent |= o.packet.entries[i].key == 1020;
			}
		}
		CHECK(sent == kMaxSources && nearOneSent && !farOneSent);

		// A player the game no longer has is dropped before anything is sent to it,
		// with or without a player-left call.
		out.clear();
		live.erase(live.begin()); // playerA gone
		feed.SetRequest(playerB, 4, { "Copper" }, {});
		feed.Collect(local, live, true, true, out);
		CHECK(!out.empty());
		for (const auto& o : out)
			CHECK(o.player == playerB);
		feed.SetRequest(playerA, 5, { "Copper" }, {});
		out.clear();
		feed.Collect(local, live, true, true, out);
		for (const auto& o : out)
			CHECK(o.player != playerA);
		feed.SetRequest(playerA, 6, { "Copper" }, {}); // proves the player was forgotten, not kept
		CHECK(!feed.Empty());
		out.clear();
		feed.Collect(local, live, false, false, out);
		CHECK(out.empty());
		live.insert(live.begin(), ServerFeed::LivePlayer{ playerA, Position() });

		// A player that leaves, or an empty request, stops the feed.
		feed.RemovePlayer(playerB);
		feed.SetRequest(playerA, 11, {}, {});
		CHECK(feed.Empty());
		out.clear();
		feed.Collect(local, live, true, true, out);
		CHECK(out.empty());
	}

	// The change hash sees every field a client shows.
	{
		std::vector<SourceData> base = { Src(11, 100, "Alpha", 1.0f) };
		const uint64_t          h    = HashSources(base);
		CHECK(h == HashSources(base));
		auto changed    = base;
		changed[0].name = "Alphb";
		CHECK(HashSources(changed) != h);
		changed = base;
		changed[0].x += 1.0;
		CHECK(HashSources(changed) != h);
		changed                    = base;
		changed[0].outputPerMinute = 2.0f;
		CHECK(HashSources(changed) != h);
		changed = base;
		changed.push_back(Src(12, 1));
		CHECK(HashSources(changed) != h);
	}

	// The client's request is due when the tracked set changed, a link just
	// opened, or the server has been silent for the retry time. After the plugin
	// was off the sent set is forgotten, so a tracked set goes out again.
	{
		const std::vector<std::string> keys  = { "Iron", "Plate" };
		const std::vector<uint64_t>    picks = { 0, 7 };
		const std::vector<std::string> none;
		const std::vector<uint64_t>    noPicks;
		float                          since = 0.0f;

		CHECK(!ClientRequestDue(keys, picks, keys, picks, false, true, 1.0f, 30.0f, since, false));
		CHECK(ClientRequestDue(keys, picks, keys, picks, true, true, 1.0f, 30.0f, since, false)); // link just opened
		since = 0.0f;
		CHECK(ClientRequestDue(keys, { 0, 8 }, keys, picks, false, true, 1.0f, 30.0f, since, false));    // a pick changed
		CHECK(ClientRequestDue({ "Iron" }, { 0 }, keys, picks, false, true, 1.0f, 30.0f, since, false)); // the set changed

		// No answer yet: asked again only after the retry time.
		since = 0.0f;
		CHECK(!ClientRequestDue(keys, picks, keys, picks, false, false, 20.0f, 30.0f, since, false));
		CHECK(ClientRequestDue(keys, picks, keys, picks, false, false, 20.0f, 30.0f, since, false));

		// Forgotten sent set (resync): a tracked set is sent, an empty one is not.
		since = 0.0f;
		CHECK(ClientRequestDue(keys, picks, none, noPicks, false, true, 0.0f, 30.0f, since, false));
		CHECK(!ClientRequestDue(none, noPicks, none, noPicks, true, false, 100.0f, 30.0f, since, false));
	}

	// The silence watch: a ready link with a request and no reply past the bound sets
	// the flag once; any reply clears it for good; a reset (session load, resync)
	// clears it; a link that is not ready never sets it.
	{
		// A tick adds at most kServerSilentMaxStep; the frames below are whole seconds.
		auto wait = [](ServerSilenceWatch& watch, int seconds, bool ready = true)
		{
			bool set = false;
			for (int i = 0; i < seconds; ++i)
				set = watch.Tick(ready, 1.0f) || set;
			return set;
		};
		const int bound = static_cast<int>(kServerSilentSeconds);

		ServerSilenceWatch w;
		CHECK(!wait(w, 100) && !w.Silent()); // no request yet: nothing to wait for
		w.OnRequestSent(true);
		CHECK(!wait(w, bound - 1) && !w.Silent()); // inside the bound
		CHECK(w.Tick(true, 1.0f) && w.Silent());   // past it: set, on this call
		CHECK(!w.Tick(true, 1.0f) && w.Silent());  // once only
		w.OnReply();
		CHECK(!w.Silent()); // any reply clears it
		w.OnRequestSent(true);
		CHECK(!wait(w, 1000) && !w.Silent()); // and a server that has answered is never silent

		// A session load or a resync forgets it.
		w.Reset();
		w.OnRequestSent(true);
		CHECK(wait(w, bound) && w.Silent());
		w.Reset();
		CHECK(!w.Silent());
		CHECK(!wait(w, 1000)); // the request was forgotten too

		// Not ready: never set, and what was counted is dropped.
		ServerSilenceWatch n;
		n.OnRequestSent(true);
		CHECK(!wait(n, 1000, false) && !n.Silent());
		CHECK(!wait(n, bound - 1)); // the clock starts over with the link
		n.OnRequestSent(true);
		CHECK(!wait(n, 1));
		CHECK(wait(n, bound - 1));
		CHECK(!n.Tick(false, 1.0f) && !n.Silent()); // a lost link clears it

		// An empty request (nothing tracked) is never answered: it starts no clock and stops one.
		ServerSilenceWatch e;
		e.OnRequestSent(false);
		CHECK(!wait(e, 1000) && !e.Silent());
		e.OnRequestSent(true);
		CHECK(!wait(e, bound - 1));
		e.OnRequestSent(false);
		CHECK(!wait(e, 1000) && !e.Silent());

		// One long frame (alt-tab, a streaming hitch) is not a silent server: a reply
		// already queued is read before the next frame adds more.
		ServerSilenceWatch h;
		h.OnRequestSent(true);
		CHECK(!h.Tick(true, 60.0f) && !h.Silent());
		h.OnReply();
		CHECK(!wait(h, 1000) && !h.Silent());

		// The server's side of it: an item it knows no source of is still answered.
		std::vector<GtiSourcesPacket> empty;
		EncodeSources(1, 1, 0, {}, empty);
		CHECK(empty.size() == 1 && empty[0].total == 0 && empty[0].count == 0);
	}

	// The early retry: a request nothing has answered is sent once more after
	// kEarlyRetrySeconds, inside the silence bound; then the slow cadence.
	{
		const std::vector<std::string> keys  = { "Iron" };
		const std::vector<uint64_t>    picks = { 0 };
		const std::vector<std::string> none;
		const std::vector<uint64_t>    noPicks;

		// The call site's loop, one second a tick; `answerAt` is the tick a reply arrives
		// (0: never), `dropFirst` loses the first request. Counts the sends.
		struct Run
		{
			int              sends    = 0;
			int              silentAt = 0;
			std::vector<int> sentAt;
		};
		auto run = [&](int ticks, int answerAt, bool dropFirst, bool emptyRequest)
		{
			Run                      r;
			ServerSilenceWatch       watch;
			const auto&              k         = emptyRequest ? none : keys;
			const auto&              p         = emptyRequest ? noPicks : picks;
			std::vector<std::string> sentKeys  = k; // the first request goes out at tick 0
			std::vector<uint64_t>    sentPicks = p;
			bool                     answered  = false;
			float                    since     = 0.0f;
			watch.OnRequestSent(!emptyRequest);
			++r.sends;
			r.sentAt.push_back(0);
			bool firstDropped = dropFirst;
			for (int t = 1; t <= ticks; ++t)
			{
				if (watch.Tick(true, 1.0f) && r.silentAt == 0) r.silentAt = t;
				if (answerAt && t == answerAt && !firstDropped)
				{
					watch.OnReply();
					answered = true;
				}
				if (ClientRequestDue(k, p, sentKeys, sentPicks, false, answered, 1.0f, 30.0f, since, watch.EarlyRetryDue()))
				{
					since    = 0.0f;
					answered = false;
					watch.OnRequestSent(!emptyRequest);
					++r.sends;
					r.sentAt.push_back(t);
					firstDropped = false;
				}
			}
			return r;
		};

		// The first request is dropped, the retry at 8 s is answered at 9 s: never silent.
		Run a = run(200, 9, true, false);
		CHECK(a.silentAt == 0);
		CHECK(a.sentAt.size() >= 2 && a.sentAt[1] == static_cast<int>(kEarlyRetrySeconds));

		// A silent server: exactly one early retry, the flag at the bound, then the slow cadence.
		Run s = run(200, 0, false, false);
		CHECK(s.silentAt == static_cast<int>(kServerSilentSeconds));
		CHECK(s.sentAt.size() >= 3);
		CHECK(s.sentAt[1] == static_cast<int>(kEarlyRetrySeconds));
		CHECK(s.sentAt[2] == s.sentAt[1] + 30); // back to the 30 s cadence
		for (size_t i = 3; i < s.sentAt.size(); ++i)
			CHECK(s.sentAt[i] - s.sentAt[i - 1] == 30);

		// After an answer nothing is asked early: the request is not repeated at all.
		Run n = run(200, 2, false, false);
		CHECK(n.sentAt.size() == 1 && n.silentAt == 0);

		// An empty request starts no clock and no early retry.
		Run e = run(200, 0, false, true);
		CHECK(e.sentAt.size() == 1 && e.silentAt == 0);

		// The watch alone: due only inside the window, spent by the retry, gone with a reply or the flag.
		ServerSilenceWatch w;
		CHECK(!w.EarlyRetryDue());
		w.OnRequestSent(true);
		for (int i = 0; i < static_cast<int>(kEarlyRetrySeconds) - 1; ++i)
			w.Tick(true, 1.0f);
		CHECK(!w.EarlyRetryDue());
		w.Tick(true, 1.0f);
		CHECK(w.EarlyRetryDue());
		w.OnRequestSent(true);
		CHECK(!w.EarlyRetryDue());
		for (int i = 0; i < 100; ++i)
			w.Tick(true, 1.0f);
		CHECK(w.Silent() && !w.EarlyRetryDue()); // the flag ends it
		w.Reset();
		w.OnRequestSent(true);
		for (int i = 0; i < static_cast<int>(kEarlyRetrySeconds); ++i)
			w.Tick(true, 1.0f);
		CHECK(w.EarlyRetryDue());
		w.OnReply();
		CHECK(!w.EarlyRetryDue()); // a reply ends it
	}

	std::printf(g_fail ? "FAILED: %d check(s)\n" : "net_test: all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
