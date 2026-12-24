#pragma once

/// @file
/// The feature modules: their ids, config keys and defaults, the switch each
/// player sets and the decision of when a module turns on or off. No game types,
/// so it can be unit-tested outside the game.

#include <array>
#include <atomic>
#include <cstddef>

namespace GoToItemModules
{
	/// A part of the plugin that has its own on/off setting.
	enum class Id
	{
		Locators,         ///< On-screen markers for tracked locations.
		MapMarks,         ///< Tracked targets on the map, and Ctrl+click.
		CargoReceivers,   ///< Cargo Receivers set to receive an item.
		StandingMachines, ///< Machines that are full, idle or stalled.
		MapEntries,       ///< Scanned lists and points of interest.
		OreDeposits,      ///< Ore deposits.
		PublicApi,        ///< Calls from other mods.
	};

	/// What describes one module.
	struct Info
	{
		Id          id;
		const char* key;       ///< Config key in kSection.
		bool        byDefault; ///< The setting when the config has none.
		bool        onServer;  ///< Whether the server build has this module.
	};

	/// The config section of every module key.
	inline constexpr const char* kSection = "Features";

	/// The number of modules.
	inline constexpr size_t kCount = 7;

	/// Every module, in Id order.
	inline constexpr std::array<Info, kCount> kModules{ {
		{ Id::Locators, "Locators", true, false },
		{ Id::MapMarks, "MapMarks", true, false },
		{ Id::CargoReceivers, "CargoReceivers", true, true },
		{ Id::StandingMachines, "StandingMachines", true, true },
		{ Id::MapEntries, "MapEntries", true, false },
		{ Id::OreDeposits, "OreDeposits", true, false },
		{ Id::PublicApi, "PublicApi", true, true },
	} };

	/// The config key of a module.
	/// @note Pure.
	inline constexpr const char* KeyOf(Id id)
	{
		return kModules[static_cast<size_t>(id)].key;
	}

	/// Each module's user switch, in Id order, starting at its default. A config
	/// change may write it from any thread.
	inline std::array<std::atomic<bool>, kCount> g_switches{
		kModules[0].byDefault, kModules[1].byDefault, kModules[2].byDefault, kModules[3].byDefault,
		kModules[4].byDefault, kModules[5].byDefault, kModules[6].byDefault,
	};

	/// Tells whether the player's switch for a module is on. It says nothing about
	/// whether this game version supports the module.
	/// @note Any thread.
	inline bool On(Id id)
	{
		return g_switches[static_cast<size_t>(id)].load();
	}

	/// Stores the player's switch for a module.
	/// @note Any thread.
	inline void SetOn(Id id, bool on)
	{
		g_switches[static_cast<size_t>(id)].store(on);
	}

	/// Tells whether a module's part runs: the player's switch is on and the
	/// game version supports it. A switch only turns things off, so it never
	/// stands in for a missing version map row.
	/// @param supported The answer of the version map check the caller makes.
	/// @note Any thread.
	inline bool EffectiveOn(Id id, bool supported)
	{
		return supported && On(id);
	}

	/// What a module does at the start of a tick.
	enum class Edge
	{
		None,    ///< Stay as it is.
		Enable,  ///< Off to on.
		Disable, ///< On to off.
	};

	/// The edge a module takes.
	/// @param want The player's switch.
	/// @param on Whether the module is on now.
	/// @note Pure.
	inline Edge EdgeFor(bool want, bool on)
	{
		if (want == on) return Edge::None;
		return want ? Edge::Enable : Edge::Disable;
	}
}
