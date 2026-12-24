#pragma once

#include "gotoitem_fields.h"
#include "gotoitem_names.h"

#include <string>

namespace GoToItem
{
	// The key for an item: its unique name, or its asset name (the class name
	// without the trailing "_C") where the unique name is empty or unset. Ammo
	// and the blueprint items have none, and the asset name tells them apart.
	// It is the same for the default object and for an instance.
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
