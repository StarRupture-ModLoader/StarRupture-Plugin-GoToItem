/// @file
/// Case-blind comparison of Unreal names. Unreal names ignore case but keep the spelling that was
/// registered first, which can differ between runs and between a server and its clients. The mod
/// compares engine names, and keys that hold one, with these.

#pragma once

#include <string>
#include <string.h>

namespace GoToItem
{
	/// Whether two names are the same, ignoring case. Any thread.
	///
	/// @return True when `a` and `b` match apart from letter case.
	inline bool SameName(const std::string& a, const std::string& b)
	{
		return _stricmp(a.c_str(), b.c_str()) == 0;
	}

	/// Orders names ignoring case, for a std::map or std::set keyed by them. Keys that differ only in
	/// case count as the same key.
	struct NameLess
	{
		/// @return True when `a` sorts before `b`, ignoring case.
		bool operator()(const std::string& a, const std::string& b) const { return _stricmp(a.c_str(), b.c_str()) < 0; }
	};
}
