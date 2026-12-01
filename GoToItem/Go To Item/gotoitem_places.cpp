#include "gotoitem_places.h"
#include "gotoitem_icons.h"

#if !defined(MODLOADER_SERVER_BUILD)
#include "gotoitem_fields.h"

#include "Engine_classes.hpp"
#include "object_ref.h"
#endif

#include <windows.h>

// The list, the keys and the arrival and actor-gone rules are PlaceBook in the
// header. This file wires it to the state (a place is a target there) and, on the
// client, to the game: each tick re-resolves the actors the places follow and reads
// the player's pawn.
//
// An actor is followed by an ObjectRef (the SDK's slot + class + flags check, the
// same helper BetterDrone uses), bound on the first tick after Track from the
// caller's object index and re-validated every tick after. The SDK cannot check the
// caller's serial number (FWeakObjectPtr::Get ignores it and most objects never get
// one), so the index is the identity until the first tick binds it. No UObject
// pointer outlives the tick.

namespace GoToItemPlaces
{
	namespace
	{
		// One seed per DLL load, kept as a counter in a process environment variable: it
		// survives a RELOAD (the DLL's statics do not), so a key a caller kept across a
		// RELOAD is never handed out again. A new process starts over, and so do its callers.
		uint32_t LoadSeed()
		{
			char previous[16] = {};
			GetEnvironmentVariableA("GOTOITEM_PLACE_SEED", previous, sizeof(previous));
			const uint32_t seed = NextSeed(previous);
			SetEnvironmentVariableA("GOTOITEM_PLACE_SEED", std::to_string(seed).c_str());
			return seed;
		}

		PlaceBook& Book()
		{
			static PlaceBook book(LoadSeed());
			return book;
		}

		IPluginSelf* g_self = nullptr;

		void SubmitClose(uint64_t key)
		{
			GoToItemState::Command command;
			command.type = GoToItemState::CommandType::Untrack;
			command.kind = GOTO_KIND_PLACE;
			command.itemKey = std::to_string(key);
			GoToItemState::Instance().Submit(command);
		}

		void CloseAll()
		{
			std::vector<uint64_t> closed;
			Book().Clear(&closed);
			for (uint64_t key : closed)
				SubmitClose(key);
		}

#if !defined(MODLOADER_SERVER_BUILD)
		// Game thread only.
		std::unordered_map<uint64_t, ObjectRef<SDK::AActor>> g_refs;

		// The place's actor position from its object reference; false when it is gone.
		bool ResolveActor(const Place& place, double& x, double& y, double& z)
		{
			auto it = g_refs.find(place.key);
			SDK::AActor* actor = it != g_refs.end() ? it->second.Get() : nullptr;
			if (!actor)
				return false;
			const SDK::FVector at = actor->K2_GetActorLocation();
			x = at.X;
			y = at.Y;
			z = at.Z;
			return true;
		}

		// An object reference for the caller's index when it holds a live actor now. The
		// SDK does not expose the object table's serial number, so the index read in the
		// same tick the caller made the call is the identity.
		bool BindActor(int32_t index, ObjectRef<SDK::AActor>& out)
		{
			if (index < 0 || !SDK::UObject::GObjects)
				return false;
			SDK::UObject* obj = SDK::UObject::GObjects->GetByIndex(index);
			if (!obj || !obj->IsA(SDK::AActor::StaticClass()))
				return false;
			out.Set(static_cast<SDK::AActor*>(obj));
			return out.Get() != nullptr;
		}
#endif
	}

	void Init(IPluginSelf* self)
	{
		g_self = self;
	}

	void Shutdown(IPluginSelf*, bool)
	{
		CloseAll();
#if !defined(MODLOADER_SERVER_BUILD)
		g_refs.clear();
#endif
		g_self = nullptr;
	}

	void OnSessionLoaded()
	{
		CloseAll();
#if !defined(MODLOADER_SERVER_BUILD)
		g_refs.clear();
#endif
	}

	void Tick(SDK::UWorld* world, float)
	{
#if !defined(MODLOADER_SERVER_BUILD)
		if (!world)
			return;
		if (Book().Count() == 0)
		{
			g_refs.clear();
			return;
		}

		PlayerPos player;
		if (SDK::APlayerController* pc = SDK::UGameplayStatics::GetPlayerController(world, 0))
		{
			if (SDK::APawn* pawn = pc->K2_GetPawn())
			{
				const SDK::FVector at = pawn->K2_GetActorLocation();
				player.valid = true;
				player.x = at.X;
				player.y = at.Y;
				player.z = at.Z;
			}
		}

		for (uint64_t key : Book().Update(&ResolveActor, player))
			SubmitClose(key);

		for (auto it = g_refs.begin(); it != g_refs.end();)
			it = Book().Known(it->first) ? std::next(it) : g_refs.erase(it);
#else
		(void)world;
#endif
	}

	int32_t Track(const GoToPlace& place, uint64_t* outKey)
	{
		if (outKey)
			*outKey = 0;
#if defined(MODLOADER_SERVER_BUILD)
		(void)place;
		return GOTO_UNKNOWN_TARGET;
#else
		// The state holds the key before the place opens, so an arrival can never close a
		// key the state does not have yet.
		if (!GoToItemState::Instance().HasRoom())
			return GOTO_TRACKED_LIMIT;
		Place opened;
		if (!Book().Prepare(place, opened))
			return GOTO_NOT_READY;

		// Followed by an object reference built now, while the caller's index is live. An
		// index that is not a live actor leaves a fixed point at the coordinates.
		ObjectRef<SDK::AActor> actorRef;
		const bool follows = BindActor(opened.actorIndex, actorRef);
		if (!follows)
			opened.actorIndex = -1;

		GoToItemState::Command command;
		command.type = GoToItemState::CommandType::Track;
		command.kind = GOTO_KIND_PLACE;
		command.itemKey = std::to_string(opened.key);
		const int32_t result = GoToItemState::Instance().Submit(command);
		if (result < 0)
			return result;
		if (follows)
			g_refs.emplace(opened.key, actorRef);
		Book().Insert(opened);
		if (outKey)
			*outKey = opened.key;
		return result;
#endif
	}

	int32_t Untrack(uint64_t placeKey)
	{
		if (!Book().Remove(placeKey))
			return GOTO_UNKNOWN_TARGET;
		SubmitClose(placeKey);
		return GOTO_OK;
	}

	bool Known(const std::string& key)
	{
		uint64_t k = 0;
		return ParseKey(key, k) && Book().Known(k);
	}

	void CopySources(const std::string& key, std::vector<GoToItemState::SourceData>& out)
	{
		out.clear();
		uint64_t k = 0;
		if (ParseKey(key, k))
			Book().CopySources(k, out);
	}

	std::string DisplayName(const std::string& key)
	{
		uint64_t k = 0;
		Place p;
		return ParseKey(key, k) && Book().Get(k, p) ? p.name : std::string();
	}

	uint32_t IconId(const std::string& key)
	{
		uint64_t k = 0;
		Place p;
		if (!ParseKey(key, k) || !Book().Get(k, p) || p.iconItemKey.empty())
			return 0;
		return GoToItemIcons::ItemIcon(g_self, p.iconItemKey);
	}
}
