#pragma once

#include <string>
#include <string.h>

// Unreal names ignore case but keep the spelling that was registered first,
// which can differ between runs and between a server and its clients. Engine
// names, and keys that hold one, are compared with these.
namespace GoToItem
{
	inline bool SameName(const std::string& a, const std::string& b)
	{
		return _stricmp(a.c_str(), b.c_str()) == 0;
	}

	// For a std::map or std::set keyed by such a name.
	struct NameLess
	{
		bool operator()(const std::string& a, const std::string& b) const
		{
			return _stricmp(a.c_str(), b.c_str()) < 0;
		}
	};
}
