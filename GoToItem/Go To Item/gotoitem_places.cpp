/// @file
/// Wires the PlaceBook in gotoitem_places.h to the tracked state, where a place is a target, and on the client to
/// the game: each tick re-resolves the actors the places follow.
/// An actor is followed by an ObjectRef (the SDK's slot, class and flags check, the same helper BetterDrone uses).
/// It is bound inside Track from the caller's object index and checked again every tick. The SDK cannot check the
/// caller's serial number (FWeakObjectPtr::Get ignores it and most objects never get one), so the index is the
/// identity until the reference is bound. A UObject pointer is kept past the tick only inside an ObjectRef, which
/// checks it before every use.

#include "gotoitem_places.h"
#include "gotoitem_icons.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#if !defined(MODLOADER_SERVER_BUILD)
#include "gotoitem_fields.h"

#include "Engine_classes.hpp"
#include "object_ref.h"
#endif

#include <windows.h>

namespace GoToItemPlaces
{
	namespace
	{
		/// A new key seed for this DLL load. It is counted in a process environment variable, which survives a
		/// RELOAD (the DLL's statics do not), so a key a caller kept across a RELOAD is never handed out again. A
		/// new process starts over, and so do its callers.
		uint32_t LoadSeed()
		{
			char previous[16] = {};
			GetEnvironmentVariableA("GOTOITEM_PLACE_SEED", previous, sizeof(previous));
			const uint32_t seed = NextSeed(previous);
			SetEnvironmentVariableA("GOTOITEM_PLACE_SEED", std::to_string(seed).c_str());
			return seed;
		}

		/// The one book of open places, seeded on first use.
		PlaceBook& Book()
		{
			static PlaceBook book(LoadSeed());
			return book;
		}

		AliasBook g_aliases;

		IPluginSelf* g_self = nullptr;

		/// Asks the state to untrack a closed place's target.
		void SubmitClose(uint64_t key)
		{
			GoToItemState::Command command;
			command.type    = GoToItemState::CommandType::Untrack;
			command.kind    = GOTO_KIND_PLACE;
			command.itemKey = std::to_string(key);
			GoToItemState::Instance().Submit(command);
		}

		/// Empties the book and untracks every place that was in it.
		void CloseAll()
		{
			std::vector<uint64_t> closed;
			g_aliases.Clear();
			Book().Clear(&closed);
			for (uint64_t key : closed)
				SubmitClose(key);
		}

#if !defined(MODLOADER_SERVER_BUILD)
		// Game thread only.
		std::unordered_map<uint64_t, ObjectRef<SDK::AActor>> g_refs;

		/// The position of the place's actor, through its object reference.
		/// @return False when the place has no reference or the actor is gone.
		/// @note Game thread only.
		bool ResolveActor(const Place& place, double& x, double& y, double& z)
		{
			auto         it    = g_refs.find(place.key);
			SDK::AActor* actor = it != g_refs.end() ? it->second.Get() : nullptr;
			if (!actor) return false;
			const SDK::FVector at = actor->K2_GetActorLocation();
			x                     = at.X;
			y                     = at.Y;
			z                     = at.Z;
			return true;
		}

		/// Makes an object reference for the caller's index when it holds a live actor now. The SDK does not expose
		/// the object table's serial number, so the index, read while the caller's call is running, is the
		/// identity.
		/// @return False when the index holds no live actor.
		/// @note Game thread only.
		bool BindActor(int32_t index, ObjectRef<SDK::AActor>& out)
		{
			if (index < 0 || !SDK::UObject::GObjects) return false;
			SDK::UObject* obj = SDK::UObject::GObjects->GetByIndex(index);
			if (!obj || !obj->IsA(SDK::AActor::StaticClass())) return false;
			out.Set(static_cast<SDK::AActor*>(obj));
			return out.Get() != nullptr;
		}
#endif
	}

	/// See gotoitem_places.h.
	void Init(IPluginSelf* self)
	{
		g_self = self;
	}

	/// Touches no UObject, so it is safe on any thread: dropping a reference only forgets it.
	void Shutdown(IPluginSelf*, bool)
	{
		CloseAll();
#if !defined(MODLOADER_SERVER_BUILD)
		g_refs.clear();
#endif
		g_self = nullptr;
	}

	/// Closes every place; see gotoitem_places.h.
	void OnSessionLoaded()
	{
		CloseAll();
#if !defined(MODLOADER_SERVER_BUILD)
		g_refs.clear();
#endif
	}

	/// Updates the followed positions, then drops the references of places that have closed.
	void Tick(SDK::UWorld* world, float)
	{
#if !defined(MODLOADER_SERVER_BUILD)
		if (!world) return;
		if (Book().Count() == 0)
		{
			g_refs.clear();
			return;
		}

		Book().Update(&ResolveActor);

		for (auto it = g_refs.begin(); it != g_refs.end();)
			it = Book().Known(it->first) ? std::next(it) : g_refs.erase(it);
#else
		(void)world;
#endif
	}

	/// The state takes the key first; the place opens in the book only when the state accepts it.
	int32_t Track(const GoToPlace& place, uint64_t* outKey)
	{
		if (outKey) *outKey = 0;
#if defined(MODLOADER_SERVER_BUILD)
		(void)place;
		return GOTO_UNKNOWN_TARGET;
#else
		// The state takes the key first; the place opens only when it accepts.
		if (!GoToItemState::Instance().HasRoom()) return GOTO_TRACKED_LIMIT;
		Place opened;
		if (!Book().Prepare(place, opened)) return GOTO_NOT_READY;

		// Followed by an object reference built now, while the caller's index is live. An
		// index that is not a live actor leaves a fixed point at the coordinates.
		ObjectRef<SDK::AActor> actorRef;
		const bool             follows = BindActor(opened.actorIndex, actorRef);
		if (!follows) opened.actorIndex = -1;

		GoToItemState::Command command;
		command.type         = GoToItemState::CommandType::Track;
		command.kind         = GOTO_KIND_PLACE;
		command.itemKey      = std::to_string(opened.key);
		const int32_t result = GoToItemState::Instance().Submit(command);
		if (result < 0) return result;
		if (follows) g_refs.emplace(opened.key, actorRef);
		Book().Insert(opened);
		if (outKey) *outKey = opened.key;
		return result;
#endif
	}

	/// See gotoitem_places.h.
	uint64_t AddAlias(const std::string& name, const std::string& itemKey, uint64_t machineKey,
	                  GoToItemState::ClickEffect done)
	{
		const char* verb = "tracked";
		if (done == GoToItemState::ClickEffect::Tick) verb = "ticked";
		if (done == GoToItemState::ClickEffect::Untick) verb = "unticked";
		if (done == GoToItemState::ClickEffect::Remove) verb = "untracked";
		LOG_INFO("Place \"%s\": %s \"%s\"", name.c_str(), verb, itemKey.c_str());
		return g_aliases.Add(itemKey, machineKey,
		                     []
		                     {
			                     // A key from the places' own counter, so it never collides with an open place.
			                     Place unused;
			                     return Book().Prepare(GoToPlace{}, unused) ? unused.key : uint64_t(0);
		                     });
	}

	/// See gotoitem_places.h.
	bool FindAlias(uint64_t placeKey, AliasBook::Alias& out)
	{
		return g_aliases.Find(placeKey, out);
	}

	/// See gotoitem_places.h.
	int32_t Untrack(uint64_t placeKey)
	{
		if (!Book().Remove(placeKey)) return GOTO_UNKNOWN_TARGET;
		SubmitClose(placeKey);
		return GOTO_OK;
	}

	/// False for a key that is not decimal text.
	bool Known(const std::string& key)
	{
		uint64_t k = 0;
		return ParseKey(key, k) && Book().Known(k);
	}

	/// Empty for a key that is not decimal text or not open.
	void CopySources(const std::string& key, std::vector<GoToItemState::SourceData>& out)
	{
		out.clear();
		uint64_t k = 0;
		if (ParseKey(key, k)) Book().CopySources(k, out);
	}

	/// Empty for a key that is not decimal text or not open.
	std::string DisplayName(const std::string& key)
	{
		uint64_t k = 0;
		Place    p;
		return ParseKey(key, k) && Book().Get(k, p) ? p.name : std::string();
	}

	/// 0 for a key that is not an open place with an icon item.
	uint32_t IconId(const std::string& key)
	{
		uint64_t k = 0;
		Place    p;
		if (!ParseKey(key, k) || !Book().Get(k, p) || p.iconItemKey.empty()) return 0;
		return GoToItemIcons::ItemIcon(g_self, p.iconItemKey);
	}
}
