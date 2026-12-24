/// @file
/// How the mod names an item. The catalog, the recipes, the sources and the map scan all key items
/// with ItemKeyOf(), so a key made in one place matches the others.

#pragma once

#include "gotoitem_fields.h"
#include "gotoitem_names.h"

#include <string>

namespace GoToItem
{
	/// The key for an item: its unique name, or its asset name (the class name without the trailing
	/// "_C") where the unique name is empty or "None". Ammo and the blueprint items have no unique name,
	/// and the asset name tells them apart. It is the same for the default object and for an instance.
	///
	/// @param item The item data asset or its default object. It may be null.
	/// @return The key, or an empty string when `item` is null or has no usable name or class. The key
	///         is a copy, so it stays valid after the object is gone.
	/// @pre Game thread: it reads the UObject.
	inline std::string ItemKeyOf(const SDK::UAuItemDataBase* item)
	{
		const SDK::FName* name = GoToItemFields::UniqueItemName.In(static_cast<const void*>(item));
		std::string       key  = name ? name->ToString() : std::string();
		if (!key.empty() && key != "None") return key;

		key = item && item->Class ? item->Class->GetName() : std::string();
		if (key.size() > 2 && GoToItem::SameName(key.substr(key.size() - 2), "_C")) key.resize(key.size() - 2);
		return key;
	}
}
