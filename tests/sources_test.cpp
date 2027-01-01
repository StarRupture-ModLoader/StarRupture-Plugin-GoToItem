// Unit test for the source cache (gotoitem_sources_store), outside the game.
// Build and run from a VS x64 developer prompt, in the repository root:
//   cl /nologo /std:c++20 /EHsc /W3 /I<PluginSDK>\include /I"GoToItem\Go To Item" tests\sources_test.cpp "GoToItem\Go To Item\gotoitem_state.cpp" /Fe:sources_test.exe && sources_test.exe

#include "gotoitem_recipes.h"
#include "gotoitem_sources_store.h"

#include <cstdio>
#include <map>

using namespace GoToItemSources;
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

// The station text by recipe id. In these tests a recipe id is its own station
// text, except the ones the table below holds back, like the scan not being done.
static std::map<std::string, std::string> g_late;
static bool                               g_scanDone = true;
static std::string                        StationOf(const std::string& recipeId)
{
	auto late = g_late.find(recipeId);
	if (late != g_late.end()) return g_scanDone ? late->second : std::string();
	return recipeId;
}

static bool HasKey(const std::vector<SourceData>& list, uint64_t key)
{
	for (const SourceData& s : list)
		if (s.key == key) return true;
	return false;
}

// The items a store knows a local source for, through its public CopyLocal.
static std::vector<std::string> LocalKeys(const SourceStore& store)
{
	std::vector<LocalItemSources> items;
	store.CopyLocal(items);
	std::vector<std::string> keys;
	for (const LocalItemSources& item : items)
		keys.push_back(item.itemKey);
	return keys;
}

int main()
{
	// Key packing: (SerialNumber << 32) | Index, the same as Production Viewer's baseKey.
	{
		CHECK(PackHandle(5, 7) == ((uint64_t(7) << 32) | 5));
		CHECK(PackHandle(0xFFFFFFFFu, 0xFFFFFFFFu) == 0xFFFFFFFFFFFFFFFFull);
		CHECK(HandleIndex(PackHandle(5, 7)) == 5);
		CHECK(HandleSerial(PackHandle(5, 7)) == 7);
		CHECK(PackHandle(0, 0) == 0);
	}

	const uint64_t              baseA    = PackHandle(10, 1);
	const uint64_t              baseB    = PackHandle(11, 1);
	const uint64_t              machine1 = PackHandle(20, 1);
	const uint64_t              machine2 = PackHandle(21, 1);
	const uint64_t              machine3 = PackHandle(22, 4);
	const std::vector<uint64_t> inA{ baseA };

	// A craft in a machine makes the machine a source, at its own place, not the base's.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 100.0, 200.0, 300.0, "Alpha");
		CHECK(store.NoteCraft("Iron", machine1, 110.0, 220.0, 330.0, "Smelter", inA));
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1);
		CHECK(out[0].key == machine1 && out[0].x == 110.0 && out[0].y == 220.0 && out[0].z == 330.0);
		CHECK(out[0].name == "Smelter, Alpha" && !out[0].remote);
		CHECK(out[0].outputPerMinute == -1.0f);

		store.CopySources("Copper", out);
		CHECK(out.empty());
	}

	// HasSource agrees with CopySources: a machine that is still known, or any server report.
	{
		SourceStore store(StationOf);
		CHECK(!store.HasSource("Iron"));
		CHECK(!store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA));
		CHECK(!store.HasSource("Iron")); // the base was never resolved
		store.SetBase(baseA, 0, 0, 0, "A");
		CHECK(store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA));
		CHECK(store.HasSource("Iron") && !store.HasSource("Copper"));
		store.DropMachine(machine1);
		CHECK(!store.HasSource("Iron"));
		SourceData remote;
		remote.key = baseB;
		store.SetRemote("Iron", { remote });
		CHECK(store.HasSource("Iron"));
		store.SetRemote("Iron", {});
		CHECK(!store.HasSource("Iron"));
	}

	// Two machines in one base are two sources, each at its own place; the same
	// machine twice is one.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "A");
		store.NoteCraft("Iron", machine1, 10, 0, 0, "Smelter", inA);
		store.NoteCraft("Iron", machine1, 10, 0, 0, "Smelter", inA);
		store.NoteCraft("Iron", machine2, 500, 0, 0, "Smelter", inA);
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 2 && HasKey(out, machine1) && HasKey(out, machine2));
		CHECK(!HasKey(out, baseA));
		for (const SourceData& s : out)
			CHECK(s.name == "Smelter, A" && (s.key == machine1 ? s.x == 10 : s.x == 500));
	}

	// One machine that makes two items is a source of both, each under its own station.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "A");
		store.NoteCraft("Iron", machine1, 1, 2, 3, "Smelter (Tier 1)", inA);
		store.NoteCraft("Plate", machine1, 1, 2, 3, "Smelter", inA);
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].name == "Smelter (Tier 1), A");
		store.CopySources("Plate", out);
		CHECK(out.size() == 1 && out[0].name == "Smelter, A");
	}

	// A named base is appended to the machine's name; an unnamed one never shows.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "Alpha");
		store.SetBase(baseB, 1000, 0, 0, "");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "Compounder (Tier 1)", { baseA });
		store.NoteCraft("Iron", machine2, 1000, 0, 0, "Compounder (Tier 1)", { baseB });
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 2);
		for (const SourceData& s : out)
		{
			CHECK(s.key == machine1 ? s.name == "Compounder (Tier 1), Alpha" : s.name == "Compounder (Tier 1)");
			CHECK(s.name.find("Unnamed") == std::string::npos);
		}

		// Naming the base later shows at once; clearing the name takes it off again.
		CHECK(store.Rename(baseB, "Beta"));
		store.CopySources("Iron", out);
		for (const SourceData& s : out)
			CHECK(s.key != machine2 || s.name == "Compounder (Tier 1), Beta");
		CHECK(store.Rename(baseB, ""));
		store.CopySources("Iron", out);
		for (const SourceData& s : out)
			CHECK(s.key != machine2 || s.name == "Compounder (Tier 1)");
	}

	// Name fallbacks: station, then base name, then "Machine".
	{
		CHECK(MachineLabel("Smelter", "Alpha") == "Smelter, Alpha");
		CHECK(MachineLabel("Smelter", "") == "Smelter");
		CHECK(MachineLabel("", "Alpha") == "Alpha");
		CHECK(MachineLabel("", "") == "Machine");

		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "Alpha");
		store.SetBase(baseB, 1000, 0, 0, "");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "", { baseA });    // no station name found
		store.NoteCraft("Iron", machine2, 1000, 0, 0, "", { baseB }); // no station, unnamed base
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 2);
		for (const SourceData& s : out)
			CHECK(s.key == machine1 ? s.name == "Alpha" : s.name == "Machine");
	}

	// With overlapping base areas the nearest known core names the machine; a core
	// the store does not know is skipped, even if it is nearer.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "West");
		store.SetBase(baseB, 900, 0, 0, "East");
		store.NoteCraft("Iron", machine1, 800, 0, 0, "S", { baseA, baseB });
		store.NoteCraft("Iron", machine2, 100, 0, 0, "S", { baseB, baseA }); // order does not matter
		const uint64_t unknown = PackHandle(77, 1);
		store.NoteCraft("Iron", machine3, 880, 0, 0, "S", { unknown, baseA }); // only baseA is known
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 3);
		for (const SourceData& s : out)
			CHECK(s.key == machine1 ? s.name == "S, East" : s.name == "S, West");

		// The nearest core going away leaves the machine a source, with no base name.
		store.DropBase(baseB);
		store.CopySources("Iron", out);
		CHECK(out.size() == 3);
		for (const SourceData& s : out)
			CHECK(s.key == machine1 ? s.name == "S" : s.name == "S, West");
	}

	// Empty keys and the invalid handle are ignored.
	{
		SourceStore store(StationOf);
		store.SetBase(0, 1, 2, 3, "Nope");
		CHECK(!store.NoteCraft("", machine1, 0, 0, 0, "S", inA));
		CHECK(!store.NoteCraft("Iron", 0, 0, 0, 0, "S", inA));
		CHECK(store.BaseKeys().empty() && store.MachineKeys().empty());
		std::vector<LocalItemSources> local;
		store.CopyLocal(local);
		CHECK(local.empty());
	}

	// A craft with no known base gives no source and records nothing.
	{
		SourceStore store(StationOf);
		CHECK(!store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA));
		CHECK(!store.NoteCraft("Iron", machine1, 0, 0, 0, "S", {}));
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.empty());
		CHECK(store.MachineKeys().empty());
	}

	// Sweep: a demolished machine stops being a source of every item, the others stay.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "A");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA);
		store.NoteCraft("Iron", machine2, 5, 0, 0, "S", inA);
		store.NoteCraft("Plate", machine1, 0, 0, 0, "S", inA);
		CHECK(store.MachineKeys().size() == 2);
		store.DropMachine(machine1);

		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].key == machine2);
		store.CopySources("Plate", out);
		CHECK(out.empty());
		CHECK(!store.HasSource("Plate"));
		CHECK(store.MachineKeys().size() == 1);
		CHECK(store.BaseKeys().size() == 1); // the base is not the machine's to drop
		store.DropMachine(machine1);         // twice is harmless
		store.DropMachine(machine3);         // so is one never seen

		std::vector<LocalItemSources> local;
		store.CopyLocal(local);
		CHECK(local.size() == 1 && local[0].itemKey == "Iron");
	}

	// Sweep: a demolished base keeps its machines as sources, with no base name;
	// the base itself is gone.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "A");
		store.SetBase(baseB, 1, 1, 1, "B");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA);
		store.NoteCraft("Iron", machine2, 1, 1, 1, "S", { baseB });
		store.DropBase(baseA);

		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 2);
		for (const SourceData& s : out)
			CHECK(s.key == machine1 ? s.name == "S" : s.name == "S, B");
		CHECK(store.BaseKeys().size() == 1);

		CHECK(store.BaseKeys().size() == 1 && store.BaseKeys()[0] == baseB);
		store.DropBase(baseA); // twice is harmless
	}

	// A rename shows; an unknown base or the same name changes nothing.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "Old");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA);
		CHECK(store.Rename(baseA, "New"));
		CHECK(!store.Rename(baseA, "New"));
		CHECK(!store.Rename(baseB, "Other"));
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].name == "S, New");
	}

	// A craft that finished before the station scan did still gets the station text
	// once the scan has ended: it is looked up when the list is built.
	{
		g_late["Recipe_Late"] = "Compounder";
		g_scanDone            = false;
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "Alpha");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "Recipe_Late", inA);
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].name == "Alpha");
		g_scanDone = true;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].name == "Compounder, Alpha");
	}

	// A name that could not be read does not erase the name a base already has.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "Alpha");
		store.SetBase(baseA, 1, 0, 0, "", false);
		store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA);
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].name == "S, Alpha");
	}

	// Remote sources: flagged remote, replaced by the next report, forgotten when
	// empty; a local source wins over a remote one under the same key.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "Local");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA);

		SourceData same;
		same.key  = machine1;
		same.name = "FromServer";
		SourceData other;
		other.key  = PackHandle(99, 3);
		other.name = "Far";
		store.SetRemote("Iron", { same, other });

		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 2);
		CHECK(out[0].key == machine1 && out[0].name == "S, Local" && !out[0].remote);
		CHECK(out[1].key == other.key && out[1].remote);

		store.SetRemote("Iron", { other });
		store.CopySources("Iron", out);
		CHECK(out.size() == 2);

		store.SetRemote("Iron", {});
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && !out[0].remote);

		// Remote sources alone, with nothing local.
		store.SetRemote("Copper", { other });
		store.CopySources("Copper", out);
		CHECK(out.size() == 1 && out[0].remote);
	}

	// What the network layer sends: local sources only, never the remote ones.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 5, 6, 7, "A");
		store.NoteCraft("Iron", machine1, 5, 6, 7, "S", inA);
		store.NoteCraft("Plate", machine1, 5, 6, 7, "S", inA);
		SourceData remoteSrc;
		remoteSrc.key = PackHandle(99, 3);
		store.SetRemote("Copper", { remoteSrc });

		std::vector<LocalItemSources> local;
		store.CopyLocal(local);
		CHECK(local.size() == 2);
		for (const LocalItemSources& item : local)
		{
			CHECK(item.itemKey == "Iron" || item.itemKey == "Plate");
			CHECK(item.sources.size() == 1 && item.sources[0].key == machine1 && !item.sources[0].remote);
		}
	}

	// Clear forgets everything; ClearLocal keeps what the server reported.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 0, 0, 0, "A");
		store.NoteCraft("Iron", machine1, 0, 0, 0, "S", inA);
		SourceData remoteSrc;
		remoteSrc.key = PackHandle(99, 3);
		store.SetRemote("Iron", { remoteSrc });

		store.ClearLocal();
		CHECK(store.MachineKeys().empty() && store.BaseKeys().empty());
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].remote);

		store.Clear();
		store.CopySources("Iron", out);
		CHECK(out.empty());
	}

	// CopyAll: every item with a source, local and remote, in one pass; the same
	// lists as CopySources, so a row's distance matches the tracked item's.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 100, 0, 0, "A");
		store.SetBase(baseB, 300, 400, 0, "B");
		store.NoteCraft("Iron", machine1, 100, 0, 0, "S", { baseA });
		store.NoteCraft("Iron", machine2, 300, 400, 0, "S", { baseB });
		store.NoteCraft("Plate", machine2, 300, 400, 0, "S", { baseB });
		SourceData remoteSrc;
		remoteSrc.key = PackHandle(99, 3);
		remoteSrc.x   = 50;
		store.SetRemote("Gear", { remoteSrc });
		store.SetRemote("Iron", { remoteSrc });

		std::vector<LocalItemSources> all;
		store.CopyAll(all);
		CHECK(all.size() == 3);
		for (const LocalItemSources& item : all)
		{
			std::vector<SourceData> one;
			store.CopySources(item.itemKey, one);
			CHECK(item.sources.size() == one.size());
			CHECK(item.itemKey != "Iron" || item.sources.size() == 3);
			CHECK(item.itemKey != "Gear" || (item.sources.size() == 1 && item.sources[0].remote));
		}

		SourceStore empty;
		empty.CopyAll(all);
		CHECK(all.empty());
	}

	// What a crafted recipe's machine is called: the tier shows only when it is certain.
	{
		using GoToItemRecipes::Crafter;
		using GoToItemRecipes::RecipeOutput;
		auto crafter = [](const char* asset, const char* name, std::vector<RecipeOutput> recipes)
		{
			Crafter c;
			c.assetName   = asset;
			c.displayName = name;
			c.recipes     = std::move(recipes);
			return c;
		};
		auto text = [](const std::unordered_map<std::string, std::string>& m, const char* recipe)
		{
			auto it = m.find(recipe);
			return it != m.end() ? it->second : std::string("<none>");
		};

		const std::vector<Crafter> crafters{
			crafter("BD_Compounder", "Compounder", { { "R_OnlyTier1", "Plate" }, { "R_BothTiers", "Gear" }, { "R_TwoBuildings", "Bolt" } }),
			crafter("BD_CompounderTier2", "Compounder Tier 2", { { "R_OnlyTier2", "Wire" }, { "R_BothTiers", "Gear" } }),
			crafter("BD_Furnace", "Furnace", { { "R_Furnace", "Ingot" }, { "R_TwoBuildings", "Bolt" } }),
		};
		const auto byRecipe = GoToItemRecipes::StationsByRecipe(crafters);

		// One tier makes it: the tier is certain, in either tier, and as the window writes it.
		CHECK(text(byRecipe, "R_OnlyTier1") == "Compounder (Tier 1)");
		CHECK(text(byRecipe, "R_OnlyTier2") == "Compounder (Tier 2)");
		// Several tiers make it: the machine could be any, so the name stands alone.
		CHECK(text(byRecipe, "R_BothTiers") == "Compounder");
		// A building with one tier never shows a tier.
		CHECK(text(byRecipe, "R_Furnace") == "Furnace");
		// Two buildings make it: neither can be confirmed, so nothing.
		CHECK(text(byRecipe, "R_TwoBuildings") == "<none>");
		CHECK(text(byRecipe, "R_Unknown") == "<none>");
		CHECK(GoToItemRecipes::StationsByRecipe({}).empty());
	}

	// NearestMeters: 3D, world units are centimetres, -1 when there is none.
	{
		std::vector<SourceData> list;
		CHECK(NearestMeters(list, 0, 0, 0) == -1.0f);
		SourceData farSrc, nearSrc;
		farSrc.x  = 3000;
		farSrc.y  = 4000; // 5000 cm
		nearSrc.x = 100;
		nearSrc.y = 0;
		nearSrc.z = 0;
		list      = { farSrc, nearSrc };
		CHECK(NearestMeters(list, 0, 0, 0) == 1.0f);
		CHECK(NearestMeters({ farSrc }, 0, 0, 0) == 50.0f);
		nearSrc.z = 200;
		CHECK(NearestMeters({ nearSrc }, 100, 0, 0) == 2.0f);
	}

	// Off and on: only a return after being off is a change.
	{
		OnOffEdge edge;
		CHECK(edge.Update(true) == OnOffEdge::Change::None);
		CHECK(edge.Update(false) == OnOffEdge::Change::TurnedOff);
		CHECK(edge.Update(false) == OnOffEdge::Change::None);
		CHECK(edge.Update(true) == OnOffEdge::Change::TurnedOn);
		CHECK(edge.Update(true) == OnOffEdge::Change::None);
	}

	// The whole-plugin resync fires once, on the first on tick with a world.
	{
		ResyncGate gate;
		CHECK(!gate.Update(true, true)); // never off: nothing to resync
		CHECK(!gate.Update(false, true));
		CHECK(!gate.Update(false, true));
		CHECK(gate.Update(true, true));  // back on
		CHECK(!gate.Update(true, true)); // once
		CHECK(!gate.Update(false, true));
		CHECK(!gate.Update(true, false)); // back on at the main menu: waits
		CHECK(!gate.Update(true, false));
		CHECK(gate.Update(true, true)); // first tick in a world
		CHECK(!gate.Update(true, true));
		CHECK(!gate.Update(false, false)); // off again before a world: still waits
		CHECK(!gate.Update(false, true));
		CHECK(gate.Update(true, true));
	}

	// Cargo Receivers: a source of the item each is set to receive, in the same
	// lists as the machines, labelled like them.
	{
		SourceStore    store(&StationOf);
		const uint64_t receiverA   = PackHandle(300, 1);
		const uint64_t receiverB   = PackHandle(301, 1);
		const uint64_t receiverFar = PackHandle(302, 1);
		const uint64_t machineKey  = PackHandle(310, 1);

		store.SetBase(baseA, 0.0, 0.0, 0.0, "Alpha");
		store.SetBase(baseB, 100000.0, 0.0, 0.0, "");

		SourceStore::ReceiverNote a;
		a.key      = receiverA;
		a.itemKey  = "Helium3";
		a.x        = 100.0;
		a.baseKeys = { baseA, baseB };
		SourceStore::ReceiverNote b;
		b.key      = receiverB;
		b.itemKey  = "Helium3";
		b.x        = 99900.0;
		b.baseKeys = { baseB };
		SourceStore::ReceiverNote lone;
		lone.key     = receiverFar;
		lone.itemKey = "Helium3";
		lone.x       = 500000.0; // no known base
		store.SetReceivers({ a, b, lone });

		std::vector<SourceData> list;
		store.CopySources("Helium3", list);
		CHECK(list.size() == 3);
		CHECK(store.HasSource("Helium3"));
		CHECK(!store.HasSource("Iron"));
		for (const SourceData& s : list)
		{
			if (s.key == receiverA) CHECK(s.name == "Cargo Receiver, Alpha" && s.x == 100.0);
			if (s.key == receiverB) CHECK(s.name == "Cargo Receiver"); // its base has no name
			if (s.key == receiverFar) CHECK(s.name == "Cargo Receiver");
		}

		// Beside the machines of the same item: both kinds in one list.
		store.NoteCraft("Helium3", machineKey, 0.0, 0.0, 0.0, "Furnace", { baseA });
		store.CopySources("Helium3", list);
		CHECK(list.size() == 4);
		CHECK(HasKey(list, machineKey) && HasKey(list, receiverA));

		// The multiplayer path and the lists of every item see them too.
		std::vector<LocalItemSources> local, all;
		store.CopyLocal(local);
		store.CopyAll(all);
		CHECK(local.size() == 1 && local[0].itemKey == "Helium3" && local[0].sources.size() == 4);
		CHECK(all.size() == 1 && all[0].sources.size() == 4);

		// A receiver that is not in the next list drops out; one now set to another
		// item moves.
		SourceStore::ReceiverNote moved = a;
		moved.itemKey                   = "Iron";
		store.SetReceivers({ moved, b });
		store.CopySources("Helium3", list);
		CHECK(list.size() == 2 && HasKey(list, machineKey) && HasKey(list, receiverB));
		store.CopySources("Iron", list);
		CHECK(list.size() == 1 && list[0].key == receiverA);

		// No item (the caller falls back to the connection's item first) or no key: skipped.
		SourceStore::ReceiverNote noItem = a;
		noItem.itemKey.clear();
		SourceStore::ReceiverNote noKey = a;
		noKey.key                       = 0;
		store.SetReceivers({ noItem, noKey });
		store.CopySources("Iron", list);
		CHECK(list.empty() && !store.HasSource("Iron") && store.HasSource("Helium3")); // the machine stays

		// A rename or a demolished base shows on the receiver's label.
		store.SetReceivers({ a });
		store.Rename(baseA, "Beta");
		store.CopySources("Helium3", list);
		CHECK(list.size() == 2);
		for (const SourceData& s : list)
			if (s.key == receiverA) CHECK(s.name == "Cargo Receiver, Beta");
		store.DropBase(baseA);
		store.CopySources("Helium3", list);
		for (const SourceData& s : list)
			if (s.key == receiverA) CHECK(s.name == "Cargo Receiver");

		// A client keeps none of its own; the server's list replaces them.
		store.ClearLocal();
		store.CopySources("Helium3", list);
		CHECK(list.empty());
		store.SetReceivers({ a });
		store.Clear();
		CHECK(!store.HasSource("Helium3"));
	}

	// Standing sources: what a machine makes or holds right now, whether it runs or not.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 100.0, 200.0, 300.0, "Alpha");
		std::vector<SourceData> out;

		// SetStanding adds the items, at the machine's own place.
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", { "Iron", "Copper" }, inA));
		CHECK(store.HasSource("Iron"));
		CHECK(store.HasSource("Copper"));
		CHECK(!store.HasSource("Gold"));
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].key == machine1 && out[0].x == 110.0 && out[0].y == 220.0);
		CHECK(LocalKeys(store) == (std::vector<std::string>{ "Copper", "Iron" }));

		// Without a known base core nothing changes.
		CHECK(!store.SetStanding(machine2, 1.0, 2.0, 3.0, "Smelter", { "Gold" }, {}));
		CHECK(!store.SetStanding(machine2, 1.0, 2.0, 3.0, "Smelter", { "Gold" }, { baseB }));
		CHECK(!store.HasSource("Gold"));

		// A second list replaces the first: the item it left out drops.
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", { "Copper", "Gold" }, inA));
		CHECK(!store.HasSource("Iron"));
		CHECK(store.HasSource("Copper"));
		CHECK(store.HasSource("Gold"));
		store.CopySources("Iron", out);
		CHECK(out.empty());
		CHECK(LocalKeys(store) == (std::vector<std::string>{ "Copper", "Gold" }));

		// An empty list leaves the machine with no standing items.
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", {}, inA));
		CHECK(!store.HasSource("Copper"));
		CHECK(!store.HasSource("Gold"));
		CHECK(LocalKeys(store).empty());
	}

	// A machine that reads empty loses its standing items without a base or location,
	// and keeps the items from a finished craft.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 100.0, 200.0, 300.0, "Alpha");
		CHECK(store.NoteCraft("Iron", machine1, 110.0, 220.0, 330.0, "Smelter", inA));
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", { "Copper" }, inA));
		CHECK(store.SetStanding(machine2, 120.0, 230.0, 340.0, "Smelter", { "Gold" }, inA));
		store.DropStanding(machine1);
		CHECK(store.HasSource("Iron"));
		CHECK(!store.HasSource("Copper"));
		CHECK(store.HasSource("Gold"));
		store.DropStanding(machine2);
		CHECK(!store.HasSource("Gold"));
		CHECK(LocalKeys(store) == (std::vector<std::string>{ "Iron" }));
		store.DropStanding(machine3); // a machine never seen: nothing happens
		CHECK(store.HasSource("Iron"));
	}

	// A craft's items survive the standing list, which only replaces its own.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 100.0, 200.0, 300.0, "Alpha");
		CHECK(store.NoteCraft("Iron", machine1, 110.0, 220.0, 330.0, "Smelter", inA));
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", { "Copper" }, inA));
		CHECK(store.HasSource("Iron"));
		CHECK(store.HasSource("Copper"));
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", { "Gold" }, inA));
		CHECK(store.HasSource("Iron"));
		CHECK(!store.HasSource("Copper"));
		CHECK(store.HasSource("Gold"));
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", {}, inA));
		CHECK(store.HasSource("Iron"));
		CHECK(!store.HasSource("Gold"));
		std::vector<SourceData> out;
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].key == machine1);

		// ClearStanding drops every standing item and keeps the craft's.
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", { "Copper" }, inA));
		CHECK(store.SetStanding(machine2, 120.0, 230.0, 340.0, "Smelter", { "Gold" }, inA));
		store.ClearStanding();
		CHECK(!store.HasSource("Copper"));
		CHECK(!store.HasSource("Gold"));
		CHECK(store.HasSource("Iron"));
		store.CopySources("Iron", out);
		CHECK(out.size() == 1 && out[0].key == machine1 && out[0].x == 110.0);
		CHECK(LocalKeys(store) == (std::vector<std::string>{ "Iron" }));
	}

	// DropMachine clears a machine's standing items and its craft items, and no other's.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 100.0, 200.0, 300.0, "Alpha");
		CHECK(store.NoteCraft("Iron", machine1, 110.0, 220.0, 330.0, "Smelter", inA));
		CHECK(store.SetStanding(machine1, 110.0, 220.0, 330.0, "Smelter", { "Copper" }, inA));
		CHECK(store.SetStanding(machine2, 120.0, 230.0, 340.0, "Smelter", { "Copper", "Gold" }, inA));
		store.DropMachine(machine1);
		CHECK(!store.HasSource("Iron"));
		CHECK(store.HasSource("Copper"));
		CHECK(store.HasSource("Gold"));
		std::vector<SourceData> out;
		store.CopySources("Copper", out);
		CHECK(out.size() == 1 && out[0].key == machine2);
		store.DropMachine(machine2);
		CHECK(!store.HasSource("Copper"));
		CHECK(!store.HasSource("Gold"));
		CHECK(LocalKeys(store).empty());
	}

	// TakeSlice takes at most N from the front, in order, and empties the list.
	{
		std::vector<uint64_t>       pending{ 5, 3, 9, 1, 7 };
		const std::vector<uint64_t> first = TakeSlice(pending, 2);
		CHECK(first == (std::vector<uint64_t>{ 5, 3 }));
		CHECK(pending == (std::vector<uint64_t>{ 9, 1, 7 }));
		const std::vector<uint64_t> second = TakeSlice(pending, 2);
		CHECK(second == (std::vector<uint64_t>{ 9, 1 }));
		const std::vector<uint64_t> last = TakeSlice(pending, 32);
		CHECK(last == (std::vector<uint64_t>{ 7 }));
		CHECK(pending.empty());
		CHECK(TakeSlice(pending, 2).empty());
		std::vector<uint64_t> some{ 1, 2 };
		CHECK(TakeSlice(some, 0).empty());
		CHECK(some.size() == 2);
	}

	// The base core layout the reference release is written for: only that one
	// passes, and any member off by one, or never resolved, does not.
	{
		CHECK(GridHandleLayoutPinned(0x18, 0x0, 0x8, 0x8, 0x10));
		CHECK(!GridHandleLayoutPinned(0x20, 0x0, 0x8, 0x8, 0x10));
		CHECK(!GridHandleLayoutPinned(0x18, 0x8, 0x8, 0x10, 0x10));
		CHECK(!GridHandleLayoutPinned(0x18, 0x0, 0x4, 0x8, 0x10));
		CHECK(!GridHandleLayoutPinned(0x18, 0x0, 0x8, 0x10, 0x10));
		CHECK(!GridHandleLayoutPinned(0x18, 0x0, 0x8, 0x8, 0x8));
		CHECK(!GridHandleLayoutPinned(0, -1, 0, -1, 0));
	}

	// A machine's product: its recipe's first item, else a finished craft's, else a receiver's; else none.
	{
		SourceStore store(StationOf);
		store.SetBase(baseA, 100.0, 200.0, 300.0, "Alpha");
		CHECK(store.SetStanding(machine1, 100.0, 0.0, 0.0, "Smelter", { "Iron", "Slag" }, inA));
		CHECK(store.ProductOf(machine1) == "Iron");
		CHECK(store.NoteCraft("Copper", machine2, 500.0, 0.0, 0.0, "Press", inA));
		CHECK(store.ProductOf(machine2) == "Copper");
		SourceStore::ReceiverNote note;
		note.key     = machine3;
		note.itemKey = "Helium3";
		note.x       = 900.0;
		store.SetReceivers({ note });
		CHECK(store.ProductOf(machine3) == "Helium3");
		CHECK(store.ProductOf(PackHandle(99, 1)).empty());
		// An output the machine only holds is not its product.
		store.SetStanding(PackHandle(30, 1), 0.0, 0.0, 0.0, "", { "Gold" }, inA);
		CHECK(store.ProductOf(PackHandle(30, 1)).empty());
		// A cleared recipe leaves no product, whatever the machine crafted before.
		store.NoteRecipe(machine2, true);
		CHECK(store.ProductOf(machine2).empty());
		store.NoteRecipe(machine2, false);
		CHECK(store.ProductOf(machine2) == "Copper");

		// The source near a point: within reach, of that product only, the nearer of two.
		CHECK(store.SourceNear("Iron", 300.0, 0.0, 0.0, 300.0) == machine1);
		CHECK(store.SourceNear("Iron", 401.0, 0.0, 0.0, 300.0) == 0);
		CHECK(store.SourceNear("Slag", 100.0, 0.0, 0.0, 300.0) == 0);
		CHECK(store.SourceNear("Gold", 0.0, 0.0, 0.0, 300.0) == 0);
		CHECK(store.SetStanding(PackHandle(31, 1), 300.0, 0.0, 0.0, "Smelter", { "Iron" }, inA));
		CHECK(store.SourceNear("Iron", 250.0, 0.0, 0.0, 300.0) == PackHandle(31, 1));
		CHECK(store.SourceNear("Iron", 120.0, 0.0, 0.0, 300.0) == machine1);
	}

	std::printf(g_fail ? "FAILED: %d check(s)\n" : "sources_test: all checks passed\n", g_fail);
	return g_fail ? 1 : 0;
}
