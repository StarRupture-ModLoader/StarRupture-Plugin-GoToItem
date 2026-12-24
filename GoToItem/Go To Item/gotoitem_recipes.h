#pragma once

/// @file
/// Which crafting stations make each item, for the grey text under an item's name
/// in the search ("Furnace (Tier 1)"). Built once per session from the crafting
/// buildings' recipe collections, a few buildings per tick, on the game thread
/// (Begin, Step, OutputItemOf). The naming and joining below is plain data and
/// has no game types, so a test can run it outside the game.

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace SDK
{
	class UObject;
	class UAuItemDataBase;
}

namespace GoToItemRecipes
{
	/// One recipe of a building and the item it makes. recipeId is the recipe's full
	/// name: the same recipe listed by two tiers of one building is one recipe.
	struct RecipeOutput
	{
		std::string recipeId;
		std::string itemKey;
	};

	/// A crafting building and what its recipe collections hold.
	struct Crafter
	{
		std::string               assetName;   // "BD_CrafterTier2"
		std::string               displayName; // the building's localized name
		std::vector<RecipeOutput> recipes;
	};

	/// @return s with the ASCII letters lower-cased, by the C locale.
	inline std::string ToLowerAscii(std::string s)
	{
		std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return s;
	}

	/// Splits a building asset name into a tier-independent key and a tier:
	///   BD_Crafter -> bd_crafter, 1    BD_CrafterTier2 -> bd_crafter, 2
	///   BD_Crafter_Variant -> bd_crafter, 1    BD_Something_T3 -> bd_something, 3
	///
	/// @param[out] outKey the name without its variant and tier parts, lower-cased.
	/// @param[out] outTier the tier, 1 when the name has none.
	inline void ParseBuildingAssetName(const std::string& assetName, std::string& outKey, int& outTier)
	{
		static const std::regex kVariantSuffix(R"(_?variants?$)", std::regex::icase);
		// Case-sensitive: asset names are PascalCase, and this must not match inside
		// words like "Frontier".
		static const std::regex kTierWord(R"(_?Tier_?(\d*))");
		// For a name the game spells in another case this run; it needs an
		// underscore or a number, so a plain "Frontier" is not a tier.
		static const std::regex kTierAnyCase(R"((?:_Tier_?(\d*)|Tier_?(\d+))(?=_|$))", std::regex::icase);
		static const std::regex kTierShort(R"(_T(\d+)(?=_|$))", std::regex::icase);

		std::string key  = std::regex_replace(assetName, kVariantSuffix, "");
		int         tier = 1;

		std::smatch match;
		if (std::regex_search(key, match, kTierWord) || std::regex_search(key, match, kTierAnyCase) ||
		    std::regex_search(key, match, kTierShort))
		{
			const auto& digits = match.size() > 2 && match[2].matched ? match[2] : match[1];
			if (digits.matched && digits.length() > 0) tier = (std::max)(1, std::atoi(digits.str().c_str()));
			key = match.prefix().str() + match.suffix().str();
		}

		outKey  = ToLowerAscii(key);
		outTier = tier;
	}

	/// "Fabricator T2" / "Fabricator Tier 2" / "Fabricator Mk.2" / "Fabricator II" ->
	/// "Fabricator". Used when a group has no tier-1 building to take the name from.
	///
	/// @return the name unchanged when stripping would leave it empty.
	inline std::string StripTierFromDisplayName(const std::string& name)
	{
		static const std::regex kTierSuffix(R"((\s+|\s*[\(\[]\s*)(tier|t|mk\.?|mark)\s*\d+\s*[\)\]]?\s*$|\s+(ii|iii|iv)\s*$)",
		                                    std::regex::icase);
		std::string             stripped = std::regex_replace(name, kTierSuffix, "");
		return stripped.empty() ? name : stripped;
	}

	/// Which station makes each recipe, and how a station is written: the shared
	/// part of StationsByItem and StationsByRecipe.
	struct StationChoice
	{
		struct Station
		{
			std::string group;
			int         tier = 1;
		};
		struct Best
		{
			Station     station;
			std::string itemKey;
		};

		std::unordered_map<std::string, Best> bestOf; // by recipe id and item key
		// Every station (group, tier) that lists a recipe, by recipe id.
		std::unordered_map<std::string, std::set<std::pair<std::string, int>>> allOfRecipe;
		std::map<std::string, std::set<int>>                                   tiersOfGroup;

		/// @return "Name (Tier N)" for a building with more than one tier, the plain name otherwise.
		std::string Text(const Station& station) const
		{
			auto it = tiersOfGroup.find(station.group);
			return it != tiersOfGroup.end() && it->second.size() > 1 ? station.group + " (Tier " + std::to_string(station.tier) + ")"
			                                                         : station.group;
		}
	};

	/// Groups the crafters into stations. Each recipe and item gets one station: the
	/// lowest tier that lists it, then the group name that sorts first, even when
	/// different buildings list it. A group takes its tier-1 building's name.
	/// Crafters without recipes and recipes without an item key are ignored.
	inline StationChoice ChooseStations(const std::vector<Crafter>& crafters)
	{
		using Station = StationChoice::Station;
		StationChoice choice;

		struct Parsed
		{
			std::string    key;
			int            tier    = 1;
			const Crafter* crafter = nullptr;
		};
		std::vector<Parsed> parsed;
		for (const Crafter& crafter : crafters)
		{
			if (crafter.recipes.empty()) continue;
			Parsed p;
			p.crafter = &crafter;
			ParseBuildingAssetName(crafter.assetName, p.key, p.tier);
			parsed.push_back(std::move(p));
		}

		std::unordered_map<std::string, std::string> tierOneName;
		for (const Parsed& p : parsed)
		{
			if (p.tier == 1) tierOneName.emplace(p.key, p.crafter->displayName);
		}

		std::vector<Station> stationOf(parsed.size());
		for (size_t i = 0; i < parsed.size(); ++i)
		{
			auto it            = tierOneName.find(parsed[i].key);
			stationOf[i].group = it != tierOneName.end() ? it->second : StripTierFromDisplayName(parsed[i].crafter->displayName);
			stationOf[i].tier  = parsed[i].tier;
			choice.tiersOfGroup[stationOf[i].group].insert(parsed[i].tier);
		}

		for (size_t i = 0; i < parsed.size(); ++i)
		{
			for (const RecipeOutput& recipe : parsed[i].crafter->recipes)
			{
				if (recipe.itemKey.empty()) continue;
				const std::string id        = recipe.recipeId + '\n' + recipe.itemKey;
				auto              it        = choice.bestOf.find(id);
				const Station&    candidate = stationOf[i];
				choice.allOfRecipe[recipe.recipeId].insert({ candidate.group, candidate.tier });
				if (it == choice.bestOf.end())
					choice.bestOf.emplace(id, StationChoice::Best{ candidate, recipe.itemKey });
				else if (candidate.tier < it->second.station.tier ||
				         (candidate.tier == it->second.station.tier && candidate.group < it->second.station.group))
					it->second.station = candidate;
			}
		}
		return choice;
	}

	/// For every item some crafter makes: its stations joined with ", ", each as
	/// Codex shows it. An item with different recipes at two stations
	/// lists both, in name order.
	///
	/// @return the text by item key.
	inline std::unordered_map<std::string, std::string> StationsByItem(const std::vector<Crafter>& crafters)
	{
		const StationChoice choice = ChooseStations(crafters);

		std::unordered_map<std::string, std::set<std::pair<std::string, int>>> stationsOfItem;
		for (const auto& entry : choice.bestOf)
			stationsOfItem[entry.second.itemKey].insert({ entry.second.station.group, entry.second.station.tier });

		std::unordered_map<std::string, std::string> result;
		for (const auto& entry : stationsOfItem)
		{
			std::string text;
			for (const auto& station : entry.second)
			{
				if (!text.empty()) text += ", ";
				text += choice.Text({ station.first, station.second });
			}
			result.emplace(entry.first, std::move(text));
		}
		return result;
	}

	/// What a machine that crafted a recipe is called, by recipe id, and only what is
	/// certain of that machine: a recipe one station makes gives that station as
	/// StationsByItem writes it, tier included; a recipe several tiers of one
	/// building make gives the building's name with no tier, since the machine could
	/// be any of them. A recipe listed by more than one building gets no entry.
	inline std::unordered_map<std::string, std::string> StationsByRecipe(const std::vector<Crafter>& crafters)
	{
		const StationChoice                          choice = ChooseStations(crafters);
		std::unordered_map<std::string, std::string> result;
		for (const auto& entry : choice.allOfRecipe)
		{
			const std::set<std::pair<std::string, int>>& stations = entry.second;
			const std::string&                           group    = stations.begin()->first;
			const bool                                   oneBuilding =
				std::all_of(stations.begin(), stations.end(), [&](const auto& station) { return station.first == group; });
			if (!oneBuilding) continue;
			result.emplace(entry.first, stations.size() == 1 ? choice.Text({ group, stations.begin()->second }) : group);
		}
		return result;
	}

	// ---- The game side. Game thread unless noted; nothing is kept between ticks except plain data. ----

	/// Drops any scan in progress and its data. StationOfRecipe keeps the last
	/// finished result.
	///
	/// @pre Game thread.
	void Reset();
	/// Starts a scan: lists the building data assets.
	///
	/// @return false when the recipe output type does not match this game build, or
	/// the registry gave no buildings.
	/// @pre Game thread.
	bool Begin();
	/// Does a few buildings' share of the work.
	///
	/// @return true once the scan has ended, finished or not (see Result).
	/// @pre Game thread, after Begin returned true.
	bool Step();
	/// Takes the scan's result and publishes the station text by recipe for
	/// StationOfRecipe.
	///
	/// @param[out] out the stations text by item key.
	/// @return false when the game did not match what the scan reads; no text is
	/// then offered.
	/// @pre Step returned true. Game thread.
	bool Result(std::unordered_map<std::string, std::string>& out);

	/// The station a recipe is made at, written as the stations text writes it
	/// ("Compounder (Tier 1)").
	///
	/// @param recipeId the recipe's full name.
	/// @return empty until a scan has ended with a result, or when StationsByRecipe
	/// gives the recipe no entry.
	/// @note Any thread.
	std::string StationOfRecipe(const std::string& recipeId);

	/// The item data of the stack GetOutputItem returns for a recipe.
	///
	/// @return null when the recipe has no output, the call cannot be made on this
	/// game build or thread, or it fails. Do not keep the pointer past this tick.
	/// @pre Game thread.
	SDK::UAuItemDataBase* OutputItemOf(SDK::UObject* recipe);
}
