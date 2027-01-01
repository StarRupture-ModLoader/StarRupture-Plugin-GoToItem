/// @file
/// The game side of the sources declared in gotoitem_sources.h: the craft hook,
/// the base core lookup, the standing and receiver reads and the sweep.
///
/// The craft hook, the base core lookup and the Mass accessors follow Production
/// Viewer's, so both plugins name a base core the same way and find the same
/// ones. The base cores only name the machines that make an item. The hook goes
/// in through the loader's hook broker, which chains it with the other plugin's
/// hook on the same function.

#include "gotoitem_sources.h"
#include "gotoitem_fields.h"
#include "gotoitem_itemkey.h"
#include "gotoitem_craft_queue.h"
#include "gotoitem_recipes.h"
#include "Plugin Core/Helpers/plugin_helpers.h"

#include "Basic.hpp"
#include "CoreUObject_classes.hpp"
#include "Engine_classes.hpp"
#include "Chimera_classes.hpp"
#include "Chimera_structs.hpp"
#include "AuCrafting_classes.hpp"
#include "AuItems_classes.hpp"
#include "MassSignals_classes.hpp"
#include "plugin_map.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <unordered_map>

namespace GoToItemSources
{
	namespace
	{
		namespace Rows = GoToItemFields::SourceRows;

		// Patterns for the loader's map keys; shipped builds read the map and
		// pass none (PLUGIN_MAP_PATTERN), key-source builds pass these.
		constexpr const char* kGetMassEntitySubsystemPattern =
			"48 89 5C 24 ?? 57 48 83 EC ?? 48 8D B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 80 3D ?? ?? ?? ?? ?? 48 8B D8 74 ?? "
			"48 85 C0 74 ?? 48 8B C8 E8 ?? ?? ?? ?? EB ?? 48 85 DB 74 ?? E8 ?? ?? ?? ?? 48 85 C0 74 ?? 48 8D 50 ?? "
			"48 63 40 ?? 3B 43 ?? 7F ?? 48 8B C8 48 8B 43 ?? ?? ?? ?? ?? 74 ?? 33 DB 48 8B D3 48 8B CF 48 8B 5C 24 ?? "
			"48 83 C4 ?? 5F E9 ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 4C 89 4C 24 ?? 4C 89 44 24";
		// Call sites: the loader follows the E8 rel32 at the given offset to the function.
		constexpr const char* kCraftingFragmentStaticStructPattern =
			"48 8B 7F 38 E8 ?? ?? ?? ?? 48 8B 55 67 4C 8B C0 48 8B CF E8 ?? ?? ?? ??";
		constexpr int32_t     kCraftingFragmentStaticStructFollowAt = 4;
		constexpr const char* kGetFragmentDataPtrPattern = "48 89 5C 24 ?? 48 89 74 24 ?? 48 89 54 24 ?? 57 48 83 EC 30 49 8B F0 48 "
														   "8B DA 48 8B F9 E8 ?? ?? ?? ?? 84 C0 75 ?? 8B 44 24 ?? 4C 8D 0D ?? ?? ?? "
														   "?? 89 44 24 ?? 48 8D 15 ?? ?? ?? ?? 41 B8 4A 07 00 00 89 5C 24 ?? 48 8D "
														   "0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 74 ?? 90 CC 0F B6 47 ?? 48 8D 57 ?? "
														   "4C 8D 05 ?? ?? ?? ?? C6 44 24 ?? ?? 48 8D 4C 24 ?? ?? ?? ?? ?? 41 FF D0 "
														   "8B D3 ?? ?? ?? 4C 8B 41 ?? 48 8B C8 41 FF D0 48 8B F8 48 85 C0 75 ?? 4C "
														   "8D 0D ?? ?? ?? ?? 41 B8 14 07 00 00";
		constexpr const char* kSignalEntityPattern       = "48 89 5C 24 ?? 4C 89 44 24 ?? 57 48 83 EC ?? 48 8B DA 48 8B F9 45 85 C0";
		constexpr const char* kGetBaseCoresRangedBuildingPattern =
			"48 89 5C 24 ?? 48 89 6C 24 ?? 56 57 41 56 48 83 EC ?? 65 48 8B 04 25 ?? ?? ?? ?? 48 8B FA";
		constexpr const char* kReplicationHelperCtorPattern =
			"48 89 5C 24 ?? 48 89 6C 24 ?? 48 89 74 24 ?? 57 48 83 EC ?? 33 ED C7 41 ?? ?? ?? ?? ?? ?? ?? 48 8B F9";
		// The start of FCrMassPersistentEntityID::GetHandle.
		constexpr const char* kGetPersistentHandlePattern =
			"48 89 5C 24 08 57 48 83 EC 30 83 39 FF 49 8B C0 48 8B DA 48 8B F9 74 ?? 48 85 C0 75 ??";
#if defined(MODLOADER_SERVER_BUILD)
		constexpr const char* kGetCustomNamePattern =
			"48 89 5C 24 ?? 48 89 6C 24 ?? 48 89 74 24 ?? 57 48 83 EC ?? 49 8B F9 49 8B D8 48 8B EA 48 8B F1 E8 ?? ?? ?? ?? ?? ?? ?? 4C 8D 44 24";
#else
		constexpr const char* kGetCustomNamePattern =
			"48 89 5C 24 ?? 48 89 6C 24 ?? 48 89 74 24 ?? 57 48 83 EC ?? 49 8B E9 49 8B D8 48 8B FA 48 8B F1 E8 ?? ?? ?? ?? 48 8B C8 E8";
#endif

		// Mirrors the engine's FMassEntityHandle: 8 bytes, passed by value in one
		// register under the x64 calling convention.
		struct MassEntityHandle
		{
			uint32_t Index;
			uint32_t SerialNumber;
		};

		// TArray<FCrGridEntityHandle, TSizedDefaultAllocator<32>>: 32-bit Num/Max.
		// Zero-initialized before the game's query appends to it.
		struct GridHandleArray
		{
			void*   Data;
			int32_t ArrayNum;
			int32_t ArrayMax;
		};
		static_assert(sizeof(GridHandleArray) == 16);

		using StaticStructFn           = SDK::UScriptStruct* (*)();
		using GetFragmentDataPtrFn     = void* (*)(void* entityManager, MassEntityHandle entity, const SDK::UScriptStruct* fragmentType);
		using SignalEntityFn           = void(__fastcall*)(SDK::UMassSignalSubsystem*, SDK::FName, MassEntityHandle);
		using GetMassEntitySubsystemFn = void*(__fastcall*)(SDK::UWorld*);
		using IsEntityValidFn          = bool(__fastcall*)(const void* entityManager, MassEntityHandle entity);
		using GetBaseCoresFn = void(__fastcall*)(SDK::UCrBaseCoreSubsystem*, MassEntityHandle building, GridHandleArray* outBaseCores,
		                                         bool functionalBaseCoresOnly);
		using ReplicationHelperCtorFn = void(__fastcall*)(void* self, MassEntityHandle entity, const SDK::UObject* worldContext);
		using GetCustomNameFn = SDK::FString*(__fastcall*)(SDK::UCrBuildingCustomNameSubsystem * self, SDK::FString* result, void* entity,
		                                                   bool* outIsDefaultName);

		using GetPersistentHandleFn = MassEntityHandle*(__fastcall*)(void* persistentId, MassEntityHandle* out,
		                                                             const SDK::UObject* worldContext);

		StaticStructFn           g_craftingFragmentStaticStruct = nullptr;
		GetFragmentDataPtrFn     g_getFragmentDataPtr           = nullptr;
		GetMassEntitySubsystemFn g_getMassEntitySubsystem       = nullptr;
		IsEntityValidFn          g_isEntityValid                = nullptr;
		GetBaseCoresFn           g_getBaseCores                 = nullptr;
		ReplicationHelperCtorFn  g_replicationHelperCtor        = nullptr;
		GetCustomNameFn          g_getCustomName                = nullptr;
		GetPersistentHandleFn    g_getPersistentHandle          = nullptr;
		uintptr_t                g_signalEntityAddr             = 0;

		SignalEntityFn                    g_originalSignalEntity = nullptr;
		GoToItemSources::SignalNameFilter g_signalFilter;
		HookHandle                        g_signalEntityHook = nullptr;

		// Crafters are stationary, but bases get built, deconstructed and renamed,
		// so a crafter's base cores are asked again after a while.
		constexpr std::chrono::seconds kBuildingCacheTtl{ 60 };
		// An empty answer may only mean the base cores are not ready yet after a load,
		// so it is asked again sooner.
		constexpr std::chrono::seconds kBuildingEmptyTtl{ 5 };
		constexpr float                kSweepIntervalSeconds = 5.0f;

		enum Role
		{
			RoleUnresolved = 0,
			RoleLocal      = 1,
			RoleClient     = 2
		};

		struct CachedBuilding
		{
			std::vector<uint64_t>                 bases;
			std::chrono::steady_clock::time_point resolvedAt;
		};

		std::mutex                                   g_mutex; // guards the store and the building cache
		SourceStore                                  g_store{ &GoToItemRecipes::StationOfRecipe };
		CraftQueue                                   g_craftQueue; // crafts the hook saw, read on the tick (has its own lock)
		bool                                         g_craftWorldMismatchWarned = false; // tick only; once per session
		constexpr size_t                             kCraftsPerTick             = 16; // each may ask the game for the crafter's base cores
		std::unordered_map<uint64_t, CachedBuilding> g_buildings;                     // key: packed crafter handle
		std::atomic<int>                             g_role{ RoleUnresolved };
		std::atomic<bool>                            g_worldReady{ false };
		float                                        g_sweepTimer = 0.0f;
		OnOffEdge                                    g_groupEdge; // this part's own group, which a host can switch alone

		/// @return true when the address is in the user-mode address range. A range check
		/// only; it does not prove the memory is readable.
		bool LooksLikeValidPointer(const void* ptr)
		{
			const auto addr = reinterpret_cast<uintptr_t>(ptr);
			return addr > 0x10000 && addr < 0x0000800000000000ULL;
		}

		// --- Mass accessors -------------------------------------------------

		/// @return the world's Mass entity manager, null when it cannot be found.
		/// @pre Game thread. Do not keep the pointer past this tick.
		void* ResolveEntityManager(SDK::UWorld* world)
		{
			if (!world || !g_getMassEntitySubsystem) return nullptr;
			void* subsystem = g_getMassEntitySubsystem(world);
			return subsystem ? PluginMap::MassEntityManagerOf(subsystem) : nullptr;
		}

		/// Reads an entity's world location from its FTransformFragment, without
		/// touching any actor, so it works for a base core far from the player. Refuses
		/// a handle whose entity is gone when the loader's map has the validity check.
		///
		/// @param[out] out world units (cm); set only on success.
		/// @return false when the location cannot be read.
		/// @pre Game thread.
		bool GetEntityLocation(SDK::UWorld* world, MassEntityHandle entity, SDK::FVector& out)
		{
			if (!g_getFragmentDataPtr) return false;
			void* entityManager = ResolveEntityManager(world);
			if (!entityManager) return false;

			// InternalGetFragmentDataPtr does not compare the serial in a shipping
			// build, so a demolished entity's handle must be refused here.
			if (g_isEntityValid && !g_isEntityValid(entityManager, entity)) return false;

			static SDK::UScriptStruct* s_transformFragment = nullptr;
			if (!s_transformFragment)
			{
				s_transformFragment = SDK::UObject::FindObjectFast<SDK::UScriptStruct>("TransformFragment");
				if (!s_transformFragment) return false;
			}

			const void* fragment = g_getFragmentDataPtr(entityManager, entity, s_transformFragment);
			if (!fragment) return false;
			const SDK::FVector* translation = Rows::TransformTranslation.In(Rows::TransformFragmentTransform.In(fragment));
			if (!translation) return false;
			out = *translation;
			return true;
		}

		// --- Base cores -----------------------------------------------------

		// The engine's TSharedPtr reference controller: the vtable, then the strong
		// and weak counts.
		struct SharedReferenceController
		{
			void**        vtable;
			volatile LONG strongCount;
			volatile LONG weakCount;
		};

		/// @return true when the elements of the game's base core query have the layout
		/// ReleaseGridHandleRef is written for (GridHandleLayoutPinned), from the sizes
		/// and offsets the loader reports on the running build.
		bool BaseCoreLayoutPinned()
		{
			return GridHandleLayoutPinned(Rows::GridEntityHandleSize.resolvedSize, Rows::GridEntityHandle.offset,
			                              Rows::GridEntityHandle.resolvedSize, Rows::GridEntityData.offset,
			                              Rows::GridEntityData.resolvedSize);
		}

		/// Frees memory the game's allocator handed out (a query's array, a name's
		/// text), through the loader's bridge, never the CRT.
		///
		/// @param block may be null, which does nothing.
		/// @return false when the allocator is not available; the block is then left,
		/// once logged.
		bool FreeEngineBlock(void* block)
		{
			if (!block) return true;
			IPluginHooks* hooks = GetHooks();
			if (hooks && hooks->Memory && hooks->Memory->IsAllocatorAvailable())
			{
				hooks->Memory->Free(block);
				return true;
			}

			static std::atomic<bool> s_warned{ false };
			if (!s_warned.exchange(true)) LOG_WARN("Sources: engine allocator unavailable, leaking memory the game handed out");
			return false;
		}

		/// Releases one strong reference on a returned FCrGridEntityHandle's
		/// TSharedPtr controller, as the epilogue of the game's own callers of
		/// GetBaseCoresRangedBuilding does: vtable[0] destroys the object, vtable[1]
		/// the controller. The array holds the sole owning reference per element.
		/// What does not read as a live controller is left alone: one leaked
		/// reference, not a corrupted object.
		///
		/// @pre BaseCoreLayoutPinned returned true.
		void ReleaseGridHandleRef(void* refController)
		{
			if (!refController || !LooksLikeValidPointer(refController)) return;

			auto* controller = static_cast<SharedReferenceController*>(refController);
			if (!LooksLikeValidPointer(controller->vtable) || controller->strongCount < 1 || controller->weakCount < 1) return;
			void* destroyObject     = controller->vtable[0];
			void* destroyController = controller->vtable[1];
			if (!LooksLikeValidPointer(destroyObject) || !LooksLikeValidPointer(destroyController)) return;

			if (InterlockedDecrement(&controller->strongCount) == 0)
			{
				reinterpret_cast<void(__fastcall*)(void*)>(destroyObject)(refController);

				if (InterlockedDecrement(&controller->weakCount) == 0)
					reinterpret_cast<void(__fastcall*)(void*, int64_t)>(destroyController)(refController, 1);
			}
		}

		/// @return true when both functions needed to read a base name were found.
		bool CanReadNames()
		{
			return g_replicationHelperCtor && g_getCustomName;
		}

		/// Reads a base core's player-assigned name from its entity handle, through the
		/// game's custom-name subsystem: no actor involved.
		///
		/// @param[out] out the name, empty when the player gave it none.
		/// @return false when the name could not be read at all.
		/// @pre Game thread.
		bool ReadBaseName(SDK::UWorld* world, MassEntityHandle handle, std::string& out)
		{
			out.clear();
			if (!world || !CanReadNames()) return false;

			auto* nameSystem = static_cast<SDK::UCrBuildingCustomNameSubsystem*>(
				SDK::USubsystemBlueprintLibrary::GetWorldSubsystem(world, SDK::UCrBuildingCustomNameSubsystem::StaticClass()));
			if (!nameSystem) return false;

			PluginMap::StructBuffer helper(Rows::ReplicationHelperSize);
			if (!helper) return false;
			// The helper holds only plain members (ids and an entity handle, no
			// destructor in the game's own code), so the buffer needs no destroy call.
			g_replicationHelperCtor(helper.Data(), handle, static_cast<const SDK::UObject*>(world));

			bool         isDefaultName = true;
			SDK::FString result{};
			g_getCustomName(nameSystem, &result, helper.Data(), &isDefaultName);

			if (!isDefaultName) out = result.ToString();
			// The game fills result by value, so its text is an engine allocation (or null
			// when empty, which the free skips), with or without a name.
			FreeEngineBlock(result.CStr());
			return true;
		}

		/// Runs the game's containment query: which base cores' areas hold the building.
		/// Each base core found is stored with its location and name while its handle
		/// is known to be fresh. Takes g_mutex.
		///
		/// @return the keys of the base cores whose location could be read.
		/// @pre Game thread, BaseCoreLayoutPinned and g_getBaseCores set.
		std::vector<uint64_t> QueryBaseCores(SDK::UWorld* world, MassEntityHandle building)
		{
			std::vector<uint64_t> keys;

			auto* subsystem = static_cast<SDK::UCrBaseCoreSubsystem*>(
				SDK::USubsystemBlueprintLibrary::GetWorldSubsystem(world, SDK::UCrBaseCoreSubsystem::StaticClass()));
			if (!subsystem) return keys;

			GridHandleArray out{};
			g_getBaseCores(subsystem, building, &out, /*functionalBaseCoresOnly*/ false);

			std::vector<MassEntityHandle> handles;
			for (int32_t i = 0; i < out.ArrayNum; ++i)
			{
				const uint8_t*         element    = PluginMap::ElementAt(out.Data, out.ArrayNum, i, Rows::GridEntityHandleSize);
				const uint64_t*        handleBits = Rows::GridEntityHandle.In(element);
				const Rows::SharedRef* data       = Rows::GridEntityData.In(element);
				if (handleBits)
				{
					MassEntityHandle handle{};
					static_assert(sizeof(handle) == sizeof(*handleBits));
					std::memcpy(&handle, handleBits, sizeof(handle));
					handles.push_back(handle);
				}
				if (data) ReleaseGridHandleRef(data->Controller);
			}

			// The buffer came from the engine's allocator.
			FreeEngineBlock(out.Data);

			for (const MassEntityHandle& handle : handles)
			{
				SDK::FVector location{};
				if (!GetEntityLocation(world, handle, location)) continue;
				const uint64_t key = PackHandle(handle.Index, handle.SerialNumber);
				std::string    name;
				const bool     nameRead = ReadBaseName(world, handle, name);
				{
					std::lock_guard<std::mutex> lock(g_mutex);
					g_store.SetBase(key, location.X, location.Y, location.Z, name, nameRead);
				}
				keys.push_back(key);
			}
			return keys;
		}

		/// The base cores around a building, from the cache while the entry is fresh,
		/// else from a new query. An empty answer is kept for a shorter time.
		///
		/// @return their keys; empty when there are none, the query function is missing
		/// or the layout differs on this build (logged once).
		/// @pre Game thread.
		std::vector<uint64_t> BasesForBuilding(SDK::UWorld* world, MassEntityHandle building)
		{
			if (!g_getBaseCores) return {};

			// Without the known layout the query's elements cannot be stepped through
			// or released safely, so the game is not asked.
			if (!BaseCoreLayoutPinned())
			{
				static std::atomic<bool> s_warned{ false };
				if (!s_warned.exchange(true)) LOG_WARN("Sources: base core layout differs on this build; base names and sources are off");
				return {};
			}

			const uint64_t buildingKey = PackHandle(building.Index, building.SerialNumber);
			const auto     now         = std::chrono::steady_clock::now();
			{
				std::lock_guard<std::mutex> lock(g_mutex);
				auto                        it = g_buildings.find(buildingKey);
				if (it != g_buildings.end() &&
				    now - it->second.resolvedAt < (it->second.bases.empty() ? kBuildingEmptyTtl : kBuildingCacheTtl))
					return it->second.bases;
			}

			std::vector<uint64_t> bases = QueryBaseCores(world, building);

			std::lock_guard<std::mutex> lock(g_mutex);
			g_buildings[buildingKey] = CachedBuilding{ bases, now };
			return bases;
		}

		// --- Craft completion -----------------------------------------------

		/// The crafter finished a craft: it now makes the item, and the base cores
		/// around it only name it. Records nothing when the recipe, output, location or
		/// a base core is missing.
		///
		/// @pre Game thread. The fragment is only good for this tick.
		void OnCraftComplete(const SDK::FCrCraftingFragment* fragment, SDK::UWorld* world, MassEntityHandle crafter)
		{
			SDK::UCrItemRecipeData* currentRecipe =
				GoToItemFields::ValueOr<SDK::UCrItemRecipeData*>(Rows::CraftingCurrentRecipe, fragment, nullptr);
			SDK::UCrItemRecipeData* recipe =
				currentRecipe ? currentRecipe
				              : GoToItemFields::ValueOr<SDK::UCrItemRecipeData*>(Rows::CraftingSelectedRecipe, fragment, nullptr);
			if (!recipe || !LooksLikeValidPointer(recipe)) return;

			const std::vector<uint64_t> bases = BasesForBuilding(world, crafter);
			if (bases.empty()) return;

			SDK::UAuItemDataBase* output = GoToItemRecipes::OutputItemOf(recipe);
			if (!output) return;
			const std::string itemKey = GoToItem::ItemKeyOf(output);
			if (itemKey.empty()) return;

			SDK::FVector location{};
			if (!GetEntityLocation(world, crafter, location)) return;

			// A base the sweep dropped can still sit in a cached crafter entry; the
			// store skips it.
			std::lock_guard<std::mutex> lock(g_mutex);
			g_store.NoteCraft(itemKey, PackHandle(crafter.Index, crafter.SerialNumber), location.X, location.Y, location.Z,
			                  recipe->GetFullName(), bases);
		}

		/// The hook on UMassSignalSubsystem::SignalEntity. Calls the game first, then
		/// queues the crafter when the signal is a finished craft.
		///
		/// @note May run on any thread, so it reads only the subsystem's world pointer
		/// and calls no UObject function.
		void __fastcall HookedSignalEntity(SDK::UMassSignalSubsystem* self, SDK::FName signalName, MassEntityHandle entity)
		{
			if (g_originalSignalEntity) g_originalSignalEntity(self, signalName, entity);

			// A client only simulates the crafters the engine streamed in around it,
			// so what it found would be a fraction of a base; the server's list is
			// its only source. A server rule can also turn the group off after the
			// hook went in; the game's own call above has already run.
			if (!self || g_role.load(std::memory_order_relaxed) == RoleClient || !GoToItemFields::Sources.On()) return;

			// Mass signals every entity state change, so the name is compared as its
			// 64-bit FName; the text is built only for a name not seen before.
			uint64_t signalId = 0;
			static_assert(sizeof(signalId) == sizeof(signalName), "FName is the 8-byte index and number");
			std::memcpy(&signalId, &signalName, sizeof(signalId));
			if (!g_signalFilter.Matches(signalId, [&] { return GoToItem::SameName(signalName.ToString(), "CraftingItemComplete"); }))
				return;

			// This may not be the game thread, so no game object is read or called
			// from here: the crafter's handle is queued and the tick reads the rest.
			// The world is only a number to compare with the tick's world; it is never
			// followed.
			g_craftQueue.Push(entity.Index, entity.SerialNumber, reinterpret_cast<uintptr_t>(PluginMap::MassSignalWorldOf(self)));
		}

		/// Reads up to kCraftsPerTick of the crafts the hook queued. The crafter is
		/// looked up again by its handle, since only a handle outlives the signal: a
		/// handle from another world, or whose entity is gone, is skipped. On a client
		/// the queue is just cleared.
		///
		/// @param world this tick's world.
		/// @pre Game thread.
		void DrainCrafts(SDK::UWorld* world)
		{
			if (g_role.load(std::memory_order_relaxed) == RoleClient)
			{
				g_craftQueue.Clear();
				return;
			}

			void* entityManager = nullptr;
			g_craftQueue.Drain(kCraftsPerTick,
			                   [&](const CraftEvent& event)
			                   {
								   if (event.worldKey != reinterpret_cast<uintptr_t>(world))
								   {
									   if (!g_craftWorldMismatchWarned)
									   {
										   g_craftWorldMismatchWarned = true;
										   LOG_WARN("Sources: dropped a craft seen in another world; its item gets no known source");
									   }
									   return;
								   }
								   if (!entityManager) entityManager = ResolveEntityManager(world);
								   if (!entityManager || !g_isEntityValid || !g_craftingFragmentStaticStruct || !g_getFragmentDataPtr)
									   return;

								   const MassEntityHandle crafter{ event.index, event.serial };
								   if (!g_isEntityValid(entityManager, crafter)) return;
								   const auto* fragment = static_cast<const SDK::FCrCraftingFragment*>(
									   g_getFragmentDataPtr(entityManager, crafter, g_craftingFragmentStaticStruct()));
								   if (fragment) OnCraftComplete(fragment, world, crafter);
							   });
		}

		// --- Standing sources -------------------------------------------------

		// A machine that is full, idle or stalled finishes no craft, so the hook never
		// names it. Every 30 seconds the crafters are listed with a Mass query, and the
		// tick reads a few of them at a time: what their recipe makes and what their
		// output holds. Game thread only; only handles are kept between ticks.
		constexpr size_t kStandingPerTick         = 32;
		constexpr float  kStandingIntervalSeconds = 30.0f;

		std::vector<uint64_t> g_standingPending;                // packed handles of the pass in progress
		std::vector<uint64_t> g_standingWithOutput;             // sorted: those of them that also have an inventory
		float                 g_standingTimer          = 0.0f;  // seconds since the last pass began
		bool                  g_standingDue            = true;  // the next pass starts at once
		bool                  g_standingOpen           = false; // a pass is in progress
		bool                  g_standingWasOn          = false;
		bool                  g_standingLogged         = false; // the pass line went out at INFO this session
		bool                  g_standingNoTagsWarned   = false;
		size_t                g_standingMachines       = 0; // this pass: machines that make or hold something
		size_t                g_standingOutputMachines = 0; // this pass: of those, machines whose output was read
		std::set<std::string> g_standingItems;              // this pass: the items they make or hold

		/// Drops any standing pass in progress and makes the next one start at once.
		/// The stored sources stay.
		void ResetStanding()
		{
			g_standingPending.clear();
			g_standingWithOutput.clear();
			g_standingTimer          = 0.0f;
			g_standingDue            = true;
			g_standingOpen           = false;
			g_standingMachines       = 0;
			g_standingOutputMachines = 0;
			g_standingItems.clear();
		}

		/// Lists the crafters of the world: every entity with a crafting tag and a
		/// transform. A machine swaps the processor tag for the idle one when it has
		/// nothing to do, so both are asked and the handles joined.
		///
		/// @param withInventory also require an inventory fragment, so it lists only
		/// the entities whose output can be read.
		/// @param[out] out packed handles, sorted, without repeats.
		/// @return false when neither crafting tag is found (logged once).
		/// @pre Game thread.
		bool QueryCrafters(SDK::UWorld* world, bool withInventory, std::vector<uint64_t>& out)
		{
			static SDK::UScriptStruct* s_processorTag = nullptr;
			static SDK::UScriptStruct* s_idleTag      = nullptr;
			if (!s_processorTag) s_processorTag = SDK::UObject::FindObjectFast<SDK::UScriptStruct>("CrMassCraftingProcessorTag");
			if (!s_idleTag) s_idleTag = SDK::UObject::FindObjectFast<SDK::UScriptStruct>("CrMassCraftingIdleTag");
			if (!s_processorTag && !s_idleTag)
			{
				if (!g_standingNoTagsWarned)
				{
					g_standingNoTagsWarned = true;
					LOG_WARN("Sources: no crafting tag found; full and idle machines are not listed");
				}
				return false;
			}

			out.clear();
			for (const SDK::UScriptStruct* tag : { s_processorTag, s_idleTag })
			{
				void*                                          manager = nullptr;
				std::vector<GoToItemFields::MassQuery::Handle> handles;
				if (!tag || !GoToItemFields::MassQuery::Run(world, tag, withInventory, manager, handles)) continue;
				for (const auto& handle : handles)
					out.push_back(PackHandle(handle.Index, handle.Serial));
			}
			std::sort(out.begin(), out.end());
			out.erase(std::unique(out.begin(), out.end()), out.end());
			return true;
		}

		/// Reads what one crafter makes (its current recipe, else its selected one) and
		/// what its output container holds, as item keys.
		///
		/// @param readOutput read the inventory fragment; set only for a handle the
		/// inventory query returned, which has it.
		/// @param[out] itemKeys appended to; may repeat a key.
		/// @param[out] recipeId the recipe's full name, set only when the recipe gives an item.
		/// @param[out] noRecipe set when the machine has neither a current nor a selected recipe.
		/// @return false when the crafting fragment could not be read.
		/// @pre Game thread, with a valid entity and the fragment functions found.
		bool ReadStandingItems(void* entityManager, MassEntityHandle crafter, bool readOutput, std::vector<std::string>& itemKeys,
		                       std::string& recipeId, bool& noRecipe)
		{
			static SDK::UScriptStruct* s_inventory = nullptr;
			if (!s_inventory) s_inventory = SDK::UObject::FindObjectFast<SDK::UScriptStruct>("CrInventoryFragment");

			const auto* crafting = static_cast<const SDK::FCrCraftingFragment*>(
				g_getFragmentDataPtr(entityManager, crafter, g_craftingFragmentStaticStruct()));
			if (!crafting) return false;

			SDK::UCrItemRecipeData* recipe =
				GoToItemFields::ValueOr<SDK::UCrItemRecipeData*>(Rows::CraftingCurrentRecipe, crafting, nullptr);
			if (!recipe) recipe = GoToItemFields::ValueOr<SDK::UCrItemRecipeData*>(Rows::CraftingSelectedRecipe, crafting, nullptr);
			noRecipe = !recipe;
			if (recipe && LooksLikeValidPointer(recipe) && SDK::UKismetSystemLibrary::IsValid(recipe))
			{
				SDK::UAuItemDataBase* output = GoToItemRecipes::OutputItemOf(recipe);
				const std::string     key    = output ? GoToItem::ItemKeyOf(output) : std::string();
				if (!key.empty())
				{
					itemKeys.push_back(key);
					recipeId = recipe->GetFullName();
				}
			}

			// A machine holds the item in its main container, the one WAILA reads for a
			// storage next to the input one.
			constexpr int32_t kMaxSlots = 1 << 12;
			const void*       inventory = readOutput && s_inventory ? g_getFragmentDataPtr(entityManager, crafter, s_inventory) : nullptr;
			const auto*       container = inventory ? GoToItemFields::StandingRows::InventoryMain.In(inventory) : nullptr;
			const auto*       slots     = container ? GoToItemFields::StandingRows::ContainerItems.In(container) : nullptr;
			if (slots && slots->Num() > 0 && slots->Num() <= kMaxSlots)
			{
				for (int32_t i = 0; i < slots->Num(); ++i)
				{
					const uint8_t* slot = PluginMap::ElementAt(*slots, i, GoToItemFields::StandingRows::SlotSize);
					if (!slot || GoToItemFields::ValueOr<bool>(GoToItemFields::StandingRows::SlotDisabled, slot, false)) continue;
					const void* simple = GoToItemFields::StandingRows::SlotItem.In(slot);
					if (!simple || GoToItemFields::ValueOr<int32_t>(GoToItemFields::StandingRows::ItemCount, simple, 0) <= 0) continue;
					SDK::UAuItemDataBase* item = GoToItemFields::ValueOr<SDK::UAuItemDataBase*>(Rows::ItemStackData, simple, nullptr);
					if (!item || !LooksLikeValidPointer(item) || !SDK::UKismetSystemLibrary::IsValid(item)) continue;
					const std::string key = GoToItem::ItemKeyOf(item);
					if (!key.empty()) itemKeys.push_back(key);
				}
			}
			return true;
		}

		/// Closes a pass and logs its counts, at INFO for the first pass of the session
		/// that found a machine.
		void FinishStandingPass()
		{
			g_standingOpen = false;
			// The one INFO line goes to the first pass that found a machine, so it is not
			// spent on a pass that ran before the base cores were ready.
			if (!g_standingLogged && g_standingMachines > 0)
			{
				g_standingLogged = true;
				LOG_INFO("Sources: %zu machines (%zu with an output), %zu items from recipes and outputs", g_standingMachines,
				         g_standingOutputMachines, g_standingItems.size());
			}
			else
				LOG_DEBUG("Sources: %zu machines (%zu with an output), %zu items from recipes and outputs", g_standingMachines,
				          g_standingOutputMachines, g_standingItems.size());
		}

		/// Runs the standing pass. A pass lists the crafters, then reads
		/// kStandingPerTick of them each tick; the next pass starts
		/// kStandingIntervalSeconds after the last one finished reading. Each machine's
		/// list replaces its last one, so an item it no longer makes or holds drops
		/// out; a demolished machine drops through Sweep. When the group goes off the
		/// standing lists are cleared.
		///
		/// @param deltaSeconds time since the last tick.
		/// @pre Game thread.
		void SeedStanding(SDK::UWorld* world, float deltaSeconds)
		{
			const bool on = g_role.load(std::memory_order_relaxed) == RoleLocal && GoToItemFields::Standing.On() && g_isEntityValid &&
			                g_craftingFragmentStaticStruct && g_getFragmentDataPtr;
			if (!on)
			{
				if (g_standingWasOn)
				{
					g_standingWasOn = false;
					ResetStanding();
					std::lock_guard<std::mutex> lock(g_mutex);
					g_store.ClearStanding();
				}
				return;
			}
			g_standingWasOn = true;

			if (g_standingPending.empty())
			{
				if (g_standingOpen) FinishStandingPass();
				g_standingTimer += deltaSeconds;
				if (!g_standingDue && g_standingTimer < kStandingIntervalSeconds) return;
				g_standingDue   = false;
				g_standingTimer = 0.0f;
				// Every crafter gets its recipe read; the output only on those that
				// also have an inventory fragment.
				if (!QueryCrafters(world, false, g_standingPending))
				{
					g_standingPending.clear();
					return;
				}
				if (!QueryCrafters(world, true, g_standingWithOutput)) g_standingWithOutput.clear();
				g_standingOpen           = true;
				g_standingMachines       = 0;
				g_standingOutputMachines = 0;
				g_standingItems.clear();
				if (g_standingPending.empty()) return;
			}

			void* entityManager = ResolveEntityManager(world);
			if (!entityManager) return;
			for (uint64_t key : GoToItemSources::TakeSlice(g_standingPending, kStandingPerTick))
			{
				const MassEntityHandle crafter{ HandleIndex(key), HandleSerial(key) };
				if (!g_isEntityValid(entityManager, crafter)) continue;
				std::vector<std::string> itemKeys;
				std::string              recipeId;
				bool                     noRecipe   = false;
				const bool               readOutput = std::binary_search(g_standingWithOutput.begin(), g_standingWithOutput.end(), key);
				if (!ReadStandingItems(entityManager, crafter, readOutput, itemKeys, recipeId, noRecipe)) continue;
				{
					std::lock_guard<std::mutex> lock(g_mutex);
					g_store.NoteRecipe(key, noRecipe);
				}
				if (itemKeys.empty())
				{
					// Nothing to add: no base or location is needed to drop its old list.
					std::lock_guard<std::mutex> lock(g_mutex);
					g_store.DropStanding(key);
					continue;
				}
				SDK::FVector location{};
				if (!GetEntityLocation(world, crafter, location)) continue;
				const std::vector<uint64_t> bases = BasesForBuilding(world, crafter);
				if (bases.empty()) continue;

				bool kept;
				{
					std::lock_guard<std::mutex> lock(g_mutex);
					kept = g_store.SetStanding(key, location.X, location.Y, location.Z, recipeId, itemKeys, bases);
				}
				if (kept && !itemKeys.empty())
				{
					++g_standingMachines;
					if (readOutput) ++g_standingOutputMachines;
					g_standingItems.insert(itemKeys.begin(), itemKeys.end());
				}
			}
		}

		// --- Session role and sweep -----------------------------------------

		/// Finds out whether this process is a client. The net mode only resolves once
		/// an actor exists, so it is asked again until it answers. Crafts seen before it
		/// did are thrown away if it turns out to be a client: they would sit under the
		/// server's list.
		///
		/// @pre Game thread.
		void ResolveRole()
		{
			if (g_role.load(std::memory_order_relaxed) != RoleUnresolved) return;
			IPluginHooks* hooks = GetHooks();
			if (!hooks || !hooks->NetMode) return;

			const EPluginNetMode mode = hooks->NetMode->GetNetMode();
			if (mode == EPluginNetMode::Unknown) return;

			if (mode == EPluginNetMode::Client)
			{
				std::lock_guard<std::mutex> lock(g_mutex);
				g_store.ClearLocal();
				g_buildings.clear();
				g_role.store(RoleClient, std::memory_order_relaxed);
			}
			else
				g_role.store(RoleLocal, std::memory_order_relaxed);
		}

		/// Drops the machines and base cores whose entity is gone (one validity check
		/// each), and reads the names of the remaining base cores again, once per base
		/// however many machines it holds, so a rename shows without waiting for a
		/// craft. Does nothing on a client, whose keys belong to the server's Mass
		/// world.
		///
		/// @pre Game thread.
		void Sweep(SDK::UWorld* world)
		{
			if (!world || !g_isEntityValid || g_role.load(std::memory_order_relaxed) == RoleClient) return;
			void* entityManager = ResolveEntityManager(world);
			if (!entityManager) return;

			std::vector<uint64_t> baseKeys, machineKeys;
			{
				std::lock_guard<std::mutex> lock(g_mutex);
				baseKeys    = g_store.BaseKeys();
				machineKeys = g_store.MachineKeys();
			}

			auto alive = [&](uint64_t key)
			{ return g_isEntityValid(entityManager, MassEntityHandle{ HandleIndex(key), HandleSerial(key) }); };

			std::vector<uint64_t> lostMachines, lostBases;
			for (uint64_t key : machineKeys)
			{
				if (!alive(key)) lostMachines.push_back(key);
			}

			std::vector<std::pair<uint64_t, std::string>> names;
			for (uint64_t key : baseKeys)
			{
				std::string name;
				if (!alive(key))
					lostBases.push_back(key);
				else if (ReadBaseName(world, MassEntityHandle{ HandleIndex(key), HandleSerial(key) }, name))
					names.emplace_back(key, std::move(name));
			}

			std::lock_guard<std::mutex> lock(g_mutex);
			for (uint64_t key : lostMachines)
			{
				g_store.DropMachine(key);
				g_buildings.erase(key);
			}
			for (uint64_t key : lostBases)
				g_store.DropBase(key);
			if (!lostBases.empty()) g_buildings.clear(); // the crafters' base lists may name a dropped base

			for (const auto& [key, name] : names)
				g_store.Rename(key, name);
		}

		// --- Cargo Receivers ------------------------------------------------

		namespace RecvRows = GoToItemFields::ReceiverRows;

		/// Finds the entity a replication helper names. Its persistent id's cached
		/// handle is usually empty, so the id is turned into a handle by the game's own
		/// lookup, on a copy so the game's data stays as it was.
		///
		/// @return false when there is none; out is then unchanged.
		/// @pre Game thread.
		bool HelperEntityOf(SDK::UWorld* world, const uint8_t* helper, MassEntityHandle& out)
		{
			const int32_t  offset = RecvRows::HelperEntity.offset;
			const uint32_t idSize = RecvRows::PersistentIdSize.resolvedSize;
			uint8_t        copy[32]{};
			if (!helper || !g_getPersistentHandle || offset < 0 || idSize == 0 || idSize > sizeof(copy) ||
			    static_cast<uint32_t>(offset) + idSize > Rows::ReplicationHelperSize.resolvedSize)
				return false;
			std::memcpy(copy, helper + offset, idSize);

			MassEntityHandle handle{};
			g_getPersistentHandle(copy, &handle, static_cast<const SDK::UObject*>(world));
			if (static_cast<int32_t>(handle.Index) <= 0) return false;
			out = handle;
			return true;
		}

		/// @return true when two replication helpers name the same building: the same
		/// net id or the same persistent id, as the game's own package lookups compare
		/// them.
		bool SameHelper(const uint8_t* a, const uint8_t* b)
		{
			constexpr uint32_t kDword       = sizeof(uint32_t);
			const int32_t      netOffset    = RecvRows::HelperNetId.offset;
			const int32_t      entityOffset = RecvRows::HelperEntity.offset;
			const uint32_t     size         = Rows::ReplicationHelperSize.resolvedSize;
			if (!a || !b || netOffset < 0 || entityOffset < 0 || static_cast<uint32_t>(netOffset) + kDword > size ||
			    static_cast<uint32_t>(entityOffset) + kDword > size)
				return false;

			auto dword = [](const uint8_t* at)
			{
				uint32_t v;
				std::memcpy(&v, at, sizeof(v));
				return v;
			};
			const uint32_t netA = dword(a + netOffset), netB = dword(b + netOffset);
			const uint32_t entityA = dword(a + entityOffset), entityB = dword(b + entityOffset);
			return (netA != 0 && netA == netB) || (entityA != 0xFFFFFFFFu && entityA == entityB);
		}

		/// The item a receiver is set to receive when its own entry names none: the one
		/// on the connection that delivers to it.
		///
		/// @return null when there is none. Do not keep the pointer past this tick.
		/// @pre Game thread.
		SDK::UCrItemDataBase* ConnectionItemOf(const SDK::TArray<SDK::FCrPackageTransportConnectionData>* connections,
		                                       const uint8_t*                                             receiverHelper)
		{
			if (!connections) return nullptr;
			for (int32_t i = 0; i < connections->Num(); ++i)
			{
				const uint8_t* entry = PluginMap::ElementAt(*connections, i, RecvRows::ConnectionSize);
				if (!entry || !SameHelper(reinterpret_cast<const uint8_t*>(RecvRows::ConnectionReceiver.In(entry)), receiverHelper))
					continue;
				auto* item = GoToItemFields::ValueOr<SDK::UCrItemDataBase*>(RecvRows::ConnectionItem, entry, nullptr);
				if (item && SDK::UKismetSystemLibrary::IsValid(item)) return item;
			}
			return nullptr;
		}

		/// The loader reports a struct's raw size, so a stride is used only when it is a
		/// multiple of 8 and reaches the end of the last member read, taken from the
		/// members' resolved offsets and sizes on this build.
		///
		/// @return true when both the entry and connection strides pass.
		bool ReceiverStridesOk()
		{
			auto end = [](const PluginFieldSpec& member)
			{ return member.offset < 0 ? UINT32_MAX : static_cast<uint32_t>(member.offset) + member.resolvedSize; };
			auto           ok = [](uint32_t stride, uint32_t reach) { return stride % 8 == 0 && stride >= reach; };
			const uint32_t entryReach =
				std::max({ end(RecvRows::IsSender), end(RecvRows::Location), end(RecvRows::ItemType), end(RecvRows::Entity) });
			const uint32_t connectionReach = std::max(end(RecvRows::ConnectionReceiver), end(RecvRows::ConnectionItem));
			return ok(RecvRows::EntrySize.resolvedSize, entryReach) && ok(RecvRows::ConnectionSize.resolvedSize, connectionReach);
		}

		/// Reads every Cargo Receiver the game's package list holds (bIsSender off),
		/// with the item it is set to receive. Reads what the game replicates, no
		/// receiver actor, so a receiver far from the player counts; no game pointer is
		/// kept.
		///
		/// @param[out] notes appended to; left empty when the list cannot be read.
		/// @pre Game thread.
		void ReadReceivers(SDK::UWorld* world, std::vector<SourceStore::ReceiverNote>& notes)
		{
			// A garbage count would loop on junk; no world holds this many receivers.
			constexpr int32_t kMaxEntries = 1 << 16;
			if (!ReceiverStridesOk()) return;
			if (!world || !GoToItemFields::Receivers.On() || !g_getPersistentHandle) return;
			auto* gameState = world->GameState ? static_cast<SDK::ACrGameStateBase*>(world->GameState) : nullptr;
			if (!gameState || !gameState->IsA(SDK::ACrGameStateBase::StaticClass())) return;
			auto* replicator = GoToItemFields::ValueOr<SDK::ACrPackageTransportReplicator*>(RecvRows::Replicator, gameState, nullptr);
			if (!replicator || !SDK::UKismetSystemLibrary::IsValid(replicator)) return;

			const auto* entries = RecvRows::Entries.In(RecvRows::SendersContainer.In(replicator));
			if (!entries || entries->Num() < 0 || entries->Num() > kMaxEntries) return;
			const auto* connections = RecvRows::Connections.In(RecvRows::ConnectionsContainer.In(replicator));
			if (connections && (connections->Num() < 0 || connections->Num() > kMaxEntries)) connections = nullptr;

			for (int32_t i = 0; i < entries->Num(); ++i)
			{
				const uint8_t* entry = PluginMap::ElementAt(*entries, i, RecvRows::EntrySize);
				if (!entry) continue;
				const SDK::FVector* location = RecvRows::Location.In(entry);
				if (!location || GoToItemFields::ValueOr<bool>(RecvRows::IsSender, entry, true)) continue;

				const auto*      helper = reinterpret_cast<const uint8_t*>(RecvRows::Entity.In(entry));
				MassEntityHandle handle{};
				if (!HelperEntityOf(world, helper, handle)) continue;

				SDK::UCrItemDataBase* item = GoToItemFields::ValueOr<SDK::UCrItemDataBase*>(RecvRows::ItemType, entry, nullptr);
				if (!item || !SDK::UKismetSystemLibrary::IsValid(item)) item = ConnectionItemOf(connections, helper);
				if (!item) continue;

				SourceStore::ReceiverNote note;
				note.itemKey = GoToItem::ItemKeyOf(item);
				if (note.itemKey.empty()) continue;
				note.key      = PackHandle(handle.Index, handle.SerialNumber);
				note.x        = location->X;
				note.y        = location->Y;
				note.z        = location->Z;
				note.baseKeys = BasesForBuilding(world, handle);
				notes.push_back(std::move(note));
			}
		}

		/// Replaces the stored receivers with what the game lists now, so a removed
		/// receiver drops out, and so do all of them when the data goes away or the
		/// group is switched off. Does nothing unless this process is local.
		///
		/// @pre Game thread.
		void RefreshReceivers(SDK::UWorld* world)
		{
			if (g_role.load(std::memory_order_relaxed) != RoleLocal) return;
			std::vector<SourceStore::ReceiverNote> notes;
			ReadReceivers(world, notes);
			std::lock_guard<std::mutex> lock(g_mutex);
			g_store.SetReceivers(notes);
		}
	}

	// ------------------------------------------------------------------------

	void ResolvePatterns(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		if (!self || !scanner) return;

		// Every miss lands on the sources group (see DeclareFeatures), which turns
		// the group off; the rest of the plugin keeps running.
		Rows::Resolve(self, scanner);

		constexpr uint32_t kOptional = PLUGIN_SCAN_FLAG_OPTIONAL;
		constexpr uint32_t kFollow   = PLUGIN_SCAN_FLAG_OPTIONAL | PLUGIN_SCAN_FLAG_FOLLOW_REL32;

		g_getMassEntitySubsystem = reinterpret_cast<GetMassEntitySubsystemFn>(
			PluginMap::Function(scanner, self, "UWorld::GetSubsystem<UMassEntitySubsystem>",
			                    PLUGIN_MAP_PATTERN(kGetMassEntitySubsystemPattern), PLUGIN_SCAN_FUNCTION_START, kOptional));
		g_craftingFragmentStaticStruct = reinterpret_cast<StaticStructFn>(PluginMap::Function(
			scanner, self, "FCrCraftingFragment::StaticStruct", PLUGIN_MAP_PATTERN(kCraftingFragmentStaticStructPattern),
			PLUGIN_SCAN_FUNCTION_START, kFollow, 0, kCraftingFragmentStaticStructFollowAt));
		g_getFragmentDataPtr           = reinterpret_cast<GetFragmentDataPtrFn>(
			PluginMap::Function(scanner, self, "FMassEntityManager::InternalGetFragmentDataPtr",
			                    PLUGIN_MAP_PATTERN(kGetFragmentDataPtrPattern), PLUGIN_SCAN_FUNCTION_START, kOptional));
		g_signalEntityAddr = PluginMap::Function(scanner, self, "UMassSignalSubsystem::SignalEntity",
		                                         PLUGIN_MAP_PATTERN(kSignalEntityPattern), PLUGIN_SCAN_FUNCTION_START, kOptional);
		g_getBaseCores     = reinterpret_cast<GetBaseCoresFn>(
			PluginMap::Function(scanner, self, "UCrBaseCoreSubsystem::GetBaseCoresRangedBuilding",
			                    PLUGIN_MAP_PATTERN(kGetBaseCoresRangedBuildingPattern), PLUGIN_SCAN_FUNCTION_START, kOptional));
		g_replicationHelperCtor = reinterpret_cast<ReplicationHelperCtorFn>(
			PluginMap::Function(scanner, self, "FCrMassEntityReplicationHelper::FCrMassEntityReplicationHelper",
			                    PLUGIN_MAP_PATTERN(kReplicationHelperCtorPattern), PLUGIN_SCAN_FUNCTION_START, kOptional));
		g_getCustomName = reinterpret_cast<GetCustomNameFn>(
			PluginMap::Function(scanner, self, "UCrBuildingCustomNameSubsystem::GetBuildingCustomNameByReplicationHelper",
			                    PLUGIN_MAP_PATTERN(kGetCustomNamePattern), PLUGIN_SCAN_FUNCTION_START, kOptional));

		// The receivers' own group (see DeclareFeatures): a miss turns off only them.
		GoToItemFields::ResolveReceivers(self, scanner);
		// The standing sources' group: a miss turns off only them.
		GoToItemFields::ResolveStanding(self, scanner);
		g_getPersistentHandle = reinterpret_cast<GetPersistentHandleFn>(
			PluginMap::Function(scanner, self, GoToItemFields::ReceiverRows::kGetHandleKey, PLUGIN_MAP_PATTERN(kGetPersistentHandlePattern),
			                    PLUGIN_SCAN_FUNCTION_START, kOptional));

		// The loader's map row only, no pattern of our own: without it a demolished
		// machine or base core is not noticed, and a cached handle is never read again.
		g_isEntityValid = reinterpret_cast<IsEntityValidFn>(
			PluginMap::Function(scanner, self, "FMassEntityManager::IsEntityValid", nullptr, PLUGIN_SCAN_FUNCTION_START, kOptional));
	}

	void Init(IPluginSelf* self)
	{
		if (!FeatureOn())
		{
			LOG_WARN("Sources: off, the game update moved something it needs");
			return;
		}

		if (!self || !self->hooks || !self->hooks->Hooks || !g_signalEntityAddr)
		{
			LOG_WARN("Sources: craft hook unavailable, items will have no known source");
			return;
		}

		g_signalEntityHook = self->hooks->Hooks->Install(g_signalEntityAddr, reinterpret_cast<void*>(&HookedSignalEntity),
		                                                 reinterpret_cast<void**>(&g_originalSignalEntity));
		if (!g_signalEntityHook)
		{
			LOG_WARN("Sources: could not install the craft hook, items will have no known source");
			return;
		}

		LOG_INFO("Sources: craft hook installed");
	}

	void Shutdown(IPluginSelf* self, bool /*onGameThread*/)
	{
		// No UObject is held here, so this is the same on any thread.
		g_worldReady.store(false, std::memory_order_relaxed);
		if (g_signalEntityHook && self && self->hooks && self->hooks->Hooks) self->hooks->Hooks->Remove(g_signalEntityHook);
		g_signalEntityHook     = nullptr;
		g_originalSignalEntity = nullptr;

		g_getMassEntitySubsystem       = nullptr;
		g_craftingFragmentStaticStruct = nullptr;
		g_getFragmentDataPtr           = nullptr;
		g_getBaseCores                 = nullptr;
		g_replicationHelperCtor        = nullptr;
		g_getCustomName                = nullptr;
		g_getPersistentHandle          = nullptr;
		g_isEntityValid                = nullptr;
		g_signalEntityAddr             = 0;

		g_craftQueue.Clear();
		ResetStanding();
		g_standingLogged = false;
		std::lock_guard<std::mutex> lock(g_mutex);
		g_store.Clear();
		g_buildings.clear();
	}

	void OnSessionLoaded()
	{
		// Entity handles only hold for one session, so nothing carries over, and
		// the role is asked again.
		g_craftQueue.Clear();
		g_craftWorldMismatchWarned = false;
		ResetStanding();
		g_standingLogged = false;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_store.Clear();
			g_buildings.clear();
		}
		g_role.store(RoleUnresolved, std::memory_order_relaxed);
		g_sweepTimer = 0.0f;
	}

	void Tick(SDK::UWorld* world, float deltaSeconds)
	{
		const bool on = FeatureOn();
		if (g_groupEdge.Update(on) == OnOffEdge::Change::TurnedOn) Resync();
		if (!on) g_craftQueue.Clear();
		if (!world || !g_signalEntityHook || !on) return;

		g_worldReady.store(true, std::memory_order_relaxed);
		ResolveRole();
		DrainCrafts(world);
		SeedStanding(world, deltaSeconds);

		g_sweepTimer += deltaSeconds;
		if (g_sweepTimer < kSweepIntervalSeconds) return;
		g_sweepTimer = 0.0f;
		Sweep(world);
		RefreshReceivers(world);
	}

	void Resync()
	{
		g_sweepTimer = kSweepIntervalSeconds;
		ResetStanding();
	}

	bool FeatureOn()
	{
		return GoToItemFields::Sources.On();
	}

	bool WorldReady()
	{
		return g_worldReady.load(std::memory_order_relaxed);
	}

	bool TargetGroupOn(uint32_t kind)
	{
#if defined(MODLOADER_SERVER_BUILD)
		(void)kind;
		return false;
#else
		return kind == GOTO_KIND_MAP ? GoToItemFields::MapTargets.On() : kind == GOTO_KIND_ORE ? GoToItemFields::Ore.On() : false;
#endif
	}

	void CopySources(const std::string& itemKey, std::vector<GoToItemState::SourceData>& out)
	{
		out.clear();
		if (!FeatureOn()) return;
		std::lock_guard<std::mutex> lock(g_mutex);
		g_store.CopySources(itemKey, out);
	}

	bool HasSource(const std::string& itemKey)
	{
		if (!FeatureOn()) return false;
		std::lock_guard<std::mutex> lock(g_mutex);
		return g_store.HasSource(itemKey);
	}

	void CopyAllSources(std::vector<LocalItemSources>& out)
	{
		out.clear();
		if (!FeatureOn()) return;
		std::lock_guard<std::mutex> lock(g_mutex);
		g_store.CopyAll(out);
	}

	/// See gotoitem_sources.h.
	std::string ProductOf(uint64_t key)
	{
		if (!FeatureOn()) return std::string();
		std::lock_guard<std::mutex> lock(g_mutex);
		return g_store.ProductOf(key);
	}

	/// See gotoitem_sources.h.
	uint64_t SourceNear(const std::string& itemKey, double x, double y, double z, double maxCm)
	{
		if (!FeatureOn()) return 0;
		std::lock_guard<std::mutex> lock(g_mutex);
		return g_store.SourceNear(itemKey, x, y, z, maxCm);
	}

	void SetRemoteSources(const std::string& itemKey, const std::vector<GoToItemState::SourceData>& sources)
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		g_store.SetRemote(itemKey, sources);
	}

	void CopyLocalSources(std::vector<LocalItemSources>& out)
	{
		out.clear();
		if (g_role.load(std::memory_order_relaxed) == RoleClient) return;
		std::lock_guard<std::mutex> lock(g_mutex);
		g_store.CopyLocal(out);
	}
}
