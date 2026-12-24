#pragma once

// The loader's image id for an item: asked once per item key and kept. The
// window, the screen pins and the map marks all draw the same icons, so they
// share one cache. Any thread.

#include "plugin_interface.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace GoToItemIcons
{
	namespace detail
	{
		inline std::mutex& Lock()
		{
			static std::mutex lock;
			return lock;
		}

		inline std::unordered_map<std::string, uint32_t>& Cache()
		{
			static std::unordered_map<std::string, uint32_t> cache;
			return cache;
		}
	}

	// 0 when the loader has no image library or the item has no icon.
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

	inline void Clear()
	{
		std::lock_guard<std::mutex> lock(detail::Lock());
		detail::Cache().clear();
	}
}
