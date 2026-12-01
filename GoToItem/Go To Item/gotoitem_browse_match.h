#pragma once
// How the search list picks and orders its rows, for the window and for the API's
// SearchRows alike, so both show the same rows in the same order. Plain C++, no
// ImGui and no game types.

#include "plugin_go_to_item.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace GoToItemBrowseMatch
{
	inline std::string ToLower(const std::string& text)
	{
		// ASCII letters only: bytes of a multi-byte character are left as they are, whatever
		// locale the process has set.
		std::string out(text);
		for (char& c : out)
		{
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
		}
		return out;
	}

	// The dim word after a name: "Point of interest", "Building", "Ore" and so on.
	// Empty for an item. `key` is the target key (see plugin_go_to_item.h).
	inline std::string KindHint(uint32_t kind, const std::string& key)
	{
		if (kind == GOTO_KIND_ORE)
			return "Ore";
		if (kind != GOTO_KIND_MAP)
			return std::string();
		if (key.rfind("poi.", 0) == 0)
			return "Point of interest";
		if (key.rfind("building.", 0) == 0)
			return "Building";
		if (key.rfind("foundable.", 0) == 0)
			return "Discovery";
		if (key == "pin")
			return "Map pin";
		if (key == "player")
			return "Player";
		return "Map";
	}

	// The dim text after a name: the stations that make an item, or the kind's word
	// for a map entry or ore.
	inline std::string RowHint(uint32_t kind, const std::string& key, const std::string& stations)
	{
		return stations.empty() ? KindHint(kind, key) : stations;
	}

	// Map entries first, then ore, then the items; the window opens on the places and
	// the items come by search.
	inline uint32_t Rank(uint32_t kind)
	{
		return kind == GOTO_KIND_ITEM ? 3u : kind;
	}

	// The order the list shows: by Rank, then by lower-case name, then by key. `Row`
	// has `kind`, `lowerName` and `key`.
	template <class Row>
	bool Before(const Row& a, const Row& b)
	{
		if (a.kind != b.kind)
			return Rank(a.kind) < Rank(b.kind);
		return a.lowerName != b.lowerName ? a.lowerName < b.lowerName : a.key < b.key;
	}

	template <class Row>
	void SortRows(std::vector<Row>& rows)
	{
		std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return Before(a, b); });
	}

	// How well a row fits a search, best first. A row's tier is the weakest of its
	// words' tiers; kNoMatch means the row is left out.
	enum Tier : uint8_t
	{
		kNoMatch = 0,
		kNameIs = 1,           // the name is the word
		kNameStarts = 2,       // the name starts with it
		kWordStarts = 3,       // a word of the name starts with it ("Pressure Tank" for "tank")
		kInsideWord = 4,       // it sits inside a word of the name ("Radiation" for "ion")
		kHintOnly = 5,         // only the stations or the kind's word hold it
		kTierCount = 6,
	};

	// A letter or digit, or a byte of a multi-byte character: part of a word. Every
	// other byte (space, '-', '(', '#', '/', ',', '.') ends one.
	inline bool IsWordByte(char c)
	{
		const unsigned char u = static_cast<unsigned char>(c);
		return (u >= '0' && u <= '9') || (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || u >= 0x80;
	}

	// The tier of one non-empty word against a lower-case name and hint.
	inline uint8_t WordTier(const std::string& lowerName, const std::string& lowerHint, const std::string& word)
	{
		if (lowerName == word)
			return kNameIs;
		size_t at = lowerName.find(word);
		if (at != std::string::npos)
		{
			if (at == 0)
				return kNameStarts;
			for (size_t p = at; p != std::string::npos; p = lowerName.find(word, p + 1))
			{
				if (!IsWordByte(lowerName[p - 1]))
					return kWordStarts;
			}
			return kInsideWord;
		}
		return lowerHint.find(word) != std::string::npos ? kHintOnly : kNoMatch;
	}

	// A search text as its words (split at spaces and tabs), ready for TierOf.
	struct Query
	{
		std::string              whole;   // the lower-case text as typed
		std::vector<std::string> words;

		explicit Query(const std::string& lowerTerm) : whole(lowerTerm)
		{
			size_t start = std::string::npos;
			for (size_t i = 0; i <= whole.size(); ++i)
			{
				const bool gap = i == whole.size() || whole[i] == ' ' || whole[i] == '\t';
				if (!gap && start == std::string::npos)
					start = i;
				else if (gap && start != std::string::npos)
				{
					words.push_back(whole.substr(start, i - start));
					start = std::string::npos;
				}
			}
		}
	};

	// The tier of a row for a query, kNoMatch when it does not match. Every word has to
	// match the name or the hint ("ti bar" finds "Titanium Bar"); the row sits at its
	// weakest word. The text as one string counts too, so whatever the plain "name or
	// hint holds the text" check found still matches. An empty query matches every row.
	inline uint8_t TierOf(const std::string& lowerName, const std::string& lowerHint, const Query& query)
	{
		if (query.whole.empty())
			return kNameIs;
		const uint8_t whole = WordTier(lowerName, lowerHint, query.whole);
		if (query.words.size() == 1 && query.words[0] == query.whole)
			return whole;
		uint8_t weakest = query.words.empty() ? kNoMatch : kNameIs;
		for (const std::string& word : query.words)
		{
			const uint8_t tier = WordTier(lowerName, lowerHint, word);
			if (tier == kNoMatch)
			{
				weakest = kNoMatch;
				break;
			}
			weakest = (std::max)(weakest, tier);
		}
		if (whole == kNoMatch || weakest == kNoMatch)
			return whole == kNoMatch ? weakest : whole;
		return (std::min)(whole, weakest);
	}

	// The indexes of the rows that match and that `keep(row)` accepts, best tier first
	// and in the rows' own order within a tier. One pass over the rows plus one over the
	// hits, so the window and SearchRows ask it the same way and get the same order.
	// `Row` has `lowerName` and `lowerHint`.
	template <class Row, class Keep>
	std::vector<uint32_t> RankedHits(const std::vector<Row>& rows, const std::string& lowerTerm, Keep keep)
	{
		const Query query(lowerTerm);
		std::vector<uint8_t> tiers(rows.size(), kNoMatch);
		uint32_t counts[kTierCount] = {};
		for (size_t i = 0; i < rows.size(); ++i)
		{
			if (keep(rows[i]))
				tiers[i] = TierOf(rows[i].lowerName, rows[i].lowerHint, query);
			++counts[tiers[i]];
		}
		uint32_t next[kTierCount] = {};
		for (uint32_t t = kNameIs + 1; t < kTierCount; ++t)
			next[t] = next[t - 1] + counts[t - 1];
		std::vector<uint32_t> hits(rows.size() - counts[kNoMatch]);
		for (size_t i = 0; i < rows.size(); ++i)
		{
			if (tiers[i] != kNoMatch)
				hits[next[tiers[i]]++] = static_cast<uint32_t>(i);
		}
		return hits;
	}
}
