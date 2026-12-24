/// @file
/// Item icons for the mod. It asks the loader's image library for an item's image id once per item
/// key and keeps the answer. The window, the screen pins and the map marks all draw the same icons,
/// so they share this one cache. Any thread.

#pragma once

#include "plugin_interface.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace GoToItemIcons
{
	namespace detail
	{
		/// The mutex that guards Cache().
		///
		/// @return The one mutex for the whole plugin. It lives until the module unloads.
		inline std::mutex& Lock()
		{
			static std::mutex lock;
			return lock;
		}

		/// The image ids already asked for, by item key. A stored 0 means the item has no icon and is not
		/// asked for again.
		///
		/// @return The one cache for the whole plugin.
		/// @note Hold Lock() while touching it.
		inline std::unordered_map<std::string, uint32_t>& Cache()
		{
			static std::unordered_map<std::string, uint32_t> cache;
			return cache;
		}
	}

	/// The loader's image id for an item. The first call for a key asks the loader and keeps the answer,
	/// including 0. Any thread.
	///
	/// @param self    The plugin's own handle, used to reach the loader's image library.
	/// @param itemKey The item's key, as ItemKeyOf() makes it.
	/// @return The image id, or 0 when `self` is null, the loader has no image library or the item has
	///         no icon. A 0 for a missing library is not cached.
	inline uint32_t ItemIcon(const IPluginSelf* self, const std::string& itemKey)
	{
		IPluginHooks*  hooks  = self ? self->hooks : nullptr;
		IPluginImages* images = hooks ? hooks->Images : nullptr;
		if (!images || !images->Item) return 0;

		std::lock_guard<std::mutex> lock(detail::Lock());
		auto                        it = detail::Cache().find(itemKey);
		if (it != detail::Cache().end()) return it->second;
		const uint32_t id = images->Item(self, itemKey.c_str());
		detail::Cache().emplace(itemKey, id);
		return id;
	}

	/// Forgets every cached id, so the next ItemIcon() call for a key asks the loader again. Any thread.
	inline void Clear()
	{
		std::lock_guard<std::mutex> lock(detail::Lock());
		detail::Cache().clear();
	}
}
