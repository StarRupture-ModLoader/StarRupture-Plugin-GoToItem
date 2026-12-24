#pragma once

/// @file
/// Every game value Go to Item reads, taken from the loader's version map (see plugin_map.h) and grouped by the part of the mod
/// that needs it.
///
/// Each group is a PluginMap::Feature. A key the loader cannot resolve on a game build turns off only the groups that list it;
/// the rest keeps running. Call DeclareFeatures() before resolving any key, so a miss lands on a group and not on the plugin.
/// The Resolve functions belong in the plugin's load hooks, one call each. Client-only groups and rows are left out of the server
/// build.

#include "plugin_interface.h"
#include "Engine_classes.hpp"
#include "Chimera_classes.hpp"
#include "Chimera_structs.hpp"
#include "MassCommon_structs.hpp"
#include "MassEntity_structs.hpp"
#include "MassSignals_classes.hpp"
#include "AuItems_structs.hpp"
#include "AuCrafting_parameters.hpp"
#include "plugin_map.h"
#include "gotoitem_map_overlay.h"
#include "Plugin Core/Helpers/plugin_helpers.h"
#include "AuItems_classes.hpp"
#include "AuCrafting_classes.hpp"
#include "AuActorPlacement_classes.hpp"
#include "MassSpawner_classes.hpp"
#include "ChimeraUI_classes.hpp"

#include <cstdint>
#include <iterator>
#include <new>
#include <vector>

/// A version map row for a member of an SDK class, typed as that member.
#define GOTOITEM_FIELD(Class, Member) SR_FIELD(decltype(SDK::Class::Member), Class, Member, 0)

namespace GoToItemFields
{
	/// Catalog rows: an item data asset's unique name, its localized name and its type (blueprint items are unlock tokens, not things a
	/// base makes).
	inline auto UniqueItemName = GOTOITEM_FIELD(UAuItemDataBase, UniqueItemName);
	inline auto ItemName       = GOTOITEM_FIELD(UAuItemDataBase, ItemName);
	inline auto UIItemType     = GOTOITEM_FIELD(UAuItemDataBase, UIItemType);

	using PluginMap::KeysOf;
	using PluginMap::ValueOr;

	/// Whether a call that sets a function's FunctionFlags may go ahead.
	///
	/// The flag is shared by every caller of the function, so it is only flipped on the game thread, where nothing else calls the
	/// function at the same time.
	/// @return true on the game thread, and also when the loader cannot tell the thread (such a loader has only ever run these calls
	/// from the tick)
	inline bool MayFlipFunctionFlags()
	{
		IPluginHooks* hooks = GetHooks();
		if (!hooks || !hooks->Engine || !hooks->Engine->IsGameThread) return true;
		return hooks->Engine->IsGameThread();
	}

	/// The rows the sources part reads, under the names Production Viewer uses for the same game values, so the loader's map already
	/// holds them.
	namespace SourceRows
	{
		inline auto CraftingSelectedRecipe = GOTOITEM_FIELD(FCrCraftingFragment, SelectedRecipe);
		inline auto CraftingCurrentRecipe  = GOTOITEM_FIELD(FCrCraftingFragment, CurrentRecipe);

		/// The item stack a recipe's GetOutputItem returns. The game fills it, so the call gets a block of the size the running build
		/// reflects.
		inline auto ItemStackData        = GOTOITEM_FIELD(FAuSimpleItem, ItemDataBase);
		inline auto ItemStackSize        = SR_SIZE(FAuSimpleItem);
		inline auto OutputItemParamsSize = SR_PARAMS_SIZE(AuItemRecipeData, GetOutputItem);
		inline auto OutputItemReturn     = SR_PARAM(AuItemRecipeData, GetOutputItem, ReturnValue);

		/// The game's constructor fills a buffer of the helper's size on the running build; the name subsystem reads it back.
		inline auto ReplicationHelperSize = SR_SIZE(FCrMassEntityReplicationHelper);

		/// The transform a Mass entity's FTransformFragment holds. Reflected.
		inline auto TransformFragmentTransform = GOTOITEM_FIELD(FTransformFragment, Transform);

		using PluginMap::SharedRef;

		/// FCrGridEntityHandle's two members sit in a struct the SDK keeps as padding. The rows below are CL-127004's, the build this
		/// plugin was compiled against; every other build comes from the loader's map.
		inline auto GridEntityHandle = PluginField<uint64_t>{ { "FCrGridEntityHandle::EntityHandle", "FCrGridEntityHandle", "EntityHandle",
		                                                        PLUGIN_FIELD_NATIVE, sizeof(uint64_t), 0x0 } };
		inline auto GridEntityData   = PluginField<SharedRef>{ { "FCrGridEntityHandle::Data", "FCrGridEntityHandle", "Data",
		                                                         PLUGIN_FIELD_NATIVE, sizeof(SharedRef), 0x8 } };
		/// Stepped through as an array element, at the size the running game reflects.
		inline auto GridEntityHandleSize = SR_SIZE(FCrGridEntityHandle);

		/// An FTransform's translation. The engine's struct keeps it in a SIMD register, 0x20 bytes in the PDB, while the reflected
		/// member is the 0x18-byte FVector, so it is a native row at the size the plugin reads.
		inline auto TransformTranslation = PluginField<SDK::FVector>{ { "FTransform::Translation", "FTransform", "Translation",
		                                                                PLUGIN_FIELD_NATIVE, sizeof(SDK::FVector), 0x20 } };

		inline const PluginFieldCandidate kGridEntityHandleRows[] = {
			{ 127004, 0x0, static_cast<uint32_t>(sizeof(uint64_t)), 0, nullptr },
		};
		inline const PluginFieldCandidate kGridEntityDataRows[] = {
			{ 127004, 0x8, static_cast<uint32_t>(sizeof(SharedRef)), 0, nullptr },
		};
		inline const PluginFieldCandidate kTransformTranslationRows[] = {
			{ 127004, 0x20, static_cast<uint32_t>(sizeof(SDK::FVector)), 0, nullptr },
		};

		/// Asks the loader for the data rows of the sources group (GoToItemSources::ResolvePatterns() resolves its functions).
		/// @return false when any did not resolve; the loader has then recorded the failure against the sources group
		inline bool Resolve(IPluginSelf* self, IPluginHookScanner* scanner)
		{
			bool all = PluginMap::IsResolved(UniqueItemName) || PluginMap::ResolveField(scanner, self, UniqueItemName);
			all      = PluginMap::ResolveFields(scanner, self, CraftingSelectedRecipe, CraftingCurrentRecipe, ItemStackData, ItemStackSize,
			                                    OutputItemParamsSize, OutputItemReturn, ReplicationHelperSize, TransformFragmentTransform,
			                                    GridEntityHandleSize) &&
			           all;
			all      = PluginMap::ResolveMassSignalWorld(scanner, self) && all;
			all      = PluginMap::ResolveMassEntityManager(scanner, self) && all;
			all      = PluginMap::ResolveField(scanner, self, GridEntityHandle, kGridEntityHandleRows,
			                                   static_cast<uint32_t>(std::size(kGridEntityHandleRows))) &&
			           all;
			all      = PluginMap::ResolveField(scanner, self, GridEntityData, kGridEntityDataRows,
			                                   static_cast<uint32_t>(std::size(kGridEntityDataRows))) &&
			           all;
			all      = PluginMap::ResolveField(scanner, self, TransformTranslation, kTransformTranslationRows,
			                                   static_cast<uint32_t>(std::size(kTransformTranslationRows))) &&
			           all;
			return all;
		}
	}

	/// Finding the machines that make an item: the craft hook, the base core lookup and the Mass locations. Without one of its rows
	/// finding where items are made is off, and
	/// Cargo Receivers and full or idle machines are no longer listed either.
	inline PluginMap::Feature Sources{
		"sources",
		"Finding where items are made",
		KeysOf("UWorld::GetSubsystem<UMassEntitySubsystem>", "FCrCraftingFragment::StaticStruct",
		       "FMassEntityManager::InternalGetFragmentDataPtr", "UMassSignalSubsystem::SignalEntity", "FMassEntityManager::IsEntityValid",
		       "UCrBaseCoreSubsystem::GetBaseCoresRangedBuilding", "FCrMassEntityReplicationHelper::FCrMassEntityReplicationHelper",
		       "UCrBuildingCustomNameSubsystem::GetBuildingCustomNameByReplicationHelper", UniqueItemName,
		       SourceRows::CraftingSelectedRecipe, SourceRows::CraftingCurrentRecipe, SourceRows::ItemStackData, SourceRows::ItemStackSize,
		       SourceRows::OutputItemParamsSize, SourceRows::OutputItemReturn, SourceRows::ReplicationHelperSize,
		       SourceRows::TransformFragmentTransform, SourceRows::GridEntityHandle, SourceRows::GridEntityData,
		       SourceRows::GridEntityHandleSize, SourceRows::TransformTranslation, PluginMap::MassEntityManagerField,
		       PluginMap::MassSignalWorldField()),
		{}
	};

	/// The list of all items with their names and icons. Without one of its rows there is no item list.
	inline PluginMap::Feature Catalog{ "catalog", "The item list", PluginMap::KeysOf(UniqueItemName, ItemName, UIItemType), {} };

	/// The crafting stations that make each item, for the grey text under an item's name. Rows as Codex has them (same keys), so the
	/// loader's map already holds them; the item stack and GetOutputItem rows are the sources part's. Without one of them the items
	/// still list and only the station text is missing, so this group is not part of AnyFeatureOn(): it adds nothing Go to Item could
	/// run on.
	namespace RecipeRows
	{
		/// Rows that take any size: only their own members are read.
		inline auto EntityType =
			PluginField<decltype(SDK::UAuActorPlacementData::EntityType)>{ SR_FIELD_ANY_SIZE(UAuActorPlacementData, EntityType, 0) };
		inline auto CraftingParameters = PluginField<decltype(SDK::UCrBuildingCraftingTrait::CraftingParameters)>{ SR_FIELD_ANY_SIZE(
			UCrBuildingCraftingTrait, CraftingParameters, 0) };

		inline auto BuildingType      = GOTOITEM_FIELD(UCrBuildingData, Type);
		inline auto BuildingName      = GOTOITEM_FIELD(UCrBuildingData, BuildingName);
		inline auto LinkedCollections = GOTOITEM_FIELD(UCrItemRecipeCollectionSubsystem, LinkedCollections);
		inline auto Recipes           = GOTOITEM_FIELD(UCrItemRecipeCollection, Recipes);
		inline auto LinkedList        = GOTOITEM_FIELD(FNestedItemRecipeCollectionArray, Collections);
		inline auto EntityConfigPtr   = GOTOITEM_FIELD(FAuAPMassSpawnedEntityType, EntityConfigPtr);
		inline auto EntityConfigRef   = GOTOITEM_FIELD(FAuAPMassSpawnedEntityType, EntityConfig);
		inline auto RecipeCollection  = GOTOITEM_FIELD(FCrCraftingParameters, RecipeCollection);

		/// Stepped through as the value of the linked-collections map, at the size the running game reflects.
		inline auto NestedCollectionsSize = SR_SIZE(FNestedItemRecipeCollectionArray);
	}

	/// The group for the station text under an item's name. Its rows are described at RecipeRows.
	inline PluginMap::Feature Recipes{
		"recipes",
		"Where items are made",
		KeysOf(UniqueItemName, ItemName, UIItemType, RecipeRows::EntityType, RecipeRows::CraftingParameters, RecipeRows::BuildingType,
		       RecipeRows::BuildingName, RecipeRows::LinkedCollections, RecipeRows::Recipes, RecipeRows::LinkedList,
		       RecipeRows::EntityConfigPtr, RecipeRows::EntityConfigRef, RecipeRows::RecipeCollection, RecipeRows::NestedCollectionsSize,
		       SourceRows::ItemStackData, SourceRows::ItemStackSize, SourceRows::OutputItemParamsSize, SourceRows::OutputItemReturn),
		{}
	};

	/// The Cargo Receivers: the game's package list names each one with the item it is set to receive and where it stands. Rows as
	/// WAILA has them (same keys), so the loader's map already holds them. The entries are stepped through at the size the running
	/// game reflects, and a receiver's entity is the persistent id inside its replication helper, turned into a handle by the game's
	/// own function. Its own group: without a row only the receivers are off.
	namespace ReceiverRows
	{
		inline auto Replicator       = GOTOITEM_FIELD(ACrGameStateBase, PackageTransportReplicator);
		inline auto SendersContainer = GOTOITEM_FIELD(ACrPackageTransportReplicator, SenderReceiversContainer);
		inline auto Entries          = GOTOITEM_FIELD(FCrSenderReceiversContainer, AllSenderReceiversData);
		inline auto IsSender         = GOTOITEM_FIELD(FCrSenderReceiverData, bIsSender);
		inline auto Location         = GOTOITEM_FIELD(FCrSenderReceiverData, Location);
		inline auto ItemType         = GOTOITEM_FIELD(FCrSenderReceiverData, ItemType);
		inline auto Entity           = GOTOITEM_FIELD(FCrSenderReceiverData, Entity);
		inline auto EntrySize        = SR_SIZE(FCrSenderReceiverData);

		/// The connections between senders and receivers, for the receiver whose entry names no item: its connection holds the item.
		inline auto ConnectionsContainer = GOTOITEM_FIELD(ACrPackageTransportReplicator, ConnectionsContainer);
		inline auto Connections          = GOTOITEM_FIELD(FCrPackageTransportConnectionsContainer, ConnectionsData);
		inline auto ConnectionReceiver   = GOTOITEM_FIELD(FCrPackageTransportConnectionData, Receiver);
		inline auto ConnectionItem       = GOTOITEM_FIELD(FCrPackageTransportConnectionData, Item);
		inline auto ConnectionSize       = SR_SIZE(FCrPackageTransportConnectionData);

		inline auto HelperNetId      = GOTOITEM_FIELD(FCrMassEntityReplicationHelper, NetID);
		inline auto HelperEntity     = GOTOITEM_FIELD(FCrMassEntityReplicationHelper, Entity);
		inline auto PersistentIdSize = SR_SIZE(FCrMassPersistentEntityID);
		inline auto EntityHandleSize = SR_SIZE_CHECK(FMassEntityHandle);

		inline constexpr const char* kGetHandleKey = "FCrMassPersistentEntityID::GetHandle";
	}

	/// Cargo Receivers as locations. Without one of its rows no receiver is listed.
	/// Not part of AnyFeatureOn(): it adds locations to items and nothing Go to Item could run on.
	inline PluginMap::Feature Receivers{
		"receivers",
		"Cargo Receivers as locations",
		KeysOf(ReceiverRows::kGetHandleKey, ReceiverRows::Replicator, ReceiverRows::SendersContainer, ReceiverRows::Entries,
		       ReceiverRows::IsSender, ReceiverRows::Location, ReceiverRows::ItemType, ReceiverRows::Entity, ReceiverRows::EntrySize,
		       ReceiverRows::ConnectionsContainer, ReceiverRows::Connections, ReceiverRows::ConnectionReceiver,
		       ReceiverRows::ConnectionItem, ReceiverRows::ConnectionSize, ReceiverRows::HelperNetId, ReceiverRows::HelperEntity,
		       SourceRows::ReplicationHelperSize, ReceiverRows::PersistentIdSize, ReceiverRows::EntityHandleSize),
		{}
	};

	/// Asks the loader for the receiver rows; a miss turns the receivers off only. The helper's size is the sources part's row,
	/// asked again only when that part did not get it.
	/// @return false when a row did not resolve
	inline bool ResolveReceivers(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		bool all = PluginMap::ResolveFields(scanner, self, ReceiverRows::Replicator, ReceiverRows::SendersContainer, ReceiverRows::Entries,
		                                    ReceiverRows::IsSender, ReceiverRows::Location, ReceiverRows::ItemType, ReceiverRows::Entity,
		                                    ReceiverRows::EntrySize, ReceiverRows::ConnectionsContainer, ReceiverRows::Connections,
		                                    ReceiverRows::ConnectionReceiver, ReceiverRows::ConnectionItem, ReceiverRows::ConnectionSize,
		                                    ReceiverRows::HelperNetId, ReceiverRows::HelperEntity, ReceiverRows::PersistentIdSize,
		                                    ReceiverRows::EntityHandleSize);
		if (!PluginMap::IsResolved(SourceRows::ReplicationHelperSize))
			all = PluginMap::ResolveField(scanner, self, SourceRows::ReplicationHelperSize) && all;
		return all;
	}

	/// Marks on the game's full map: the rows of the SDK map overlay helper, which places a world point on the open map. Nothing of
	/// our own is added. Without one of them nothing is drawn on the full map.
	inline PluginMap::Feature MapMarks{ "mapmarks", "Marks on the full map", GoToItemMapOverlay::KeysWith(), {} };

	/// Asks the loader for the map overlay rows. Call after DeclareFeatures(); a miss turns off the map marks only.
	/// @return false when a row did not resolve
	inline bool ResolveMapMarks(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		return GoToItemMapOverlay::Resolve(self, scanner);
	}

	/// Asks the loader for the Catalog rows, and for the Recipes rows after them; a miss turns that group off only. The sources part
	/// resolves the item stack and GetOutputItem rows first, so they are asked again only when it did not get them.
	inline void ResolveCatalog(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		PluginMap::ResolveFields(scanner, self, UniqueItemName, ItemName, UIItemType);
		PluginMap::ResolveFields(scanner, self, RecipeRows::EntityType, RecipeRows::CraftingParameters, RecipeRows::BuildingType,
		                         RecipeRows::BuildingName, RecipeRows::LinkedCollections, RecipeRows::Recipes, RecipeRows::LinkedList,
		                         RecipeRows::EntityConfigPtr, RecipeRows::EntityConfigRef, RecipeRows::RecipeCollection,
		                         RecipeRows::NestedCollectionsSize);
		for (PluginFieldSpec* row :
		     { static_cast<PluginFieldSpec*>(&SourceRows::ItemStackData), static_cast<PluginFieldSpec*>(&SourceRows::ItemStackSize),
		       static_cast<PluginFieldSpec*>(&SourceRows::OutputItemParamsSize),
		       static_cast<PluginFieldSpec*>(&SourceRows::OutputItemReturn) })
		{
			if (!PluginMap::IsResolved(*row)) PluginMap::ResolveField(scanner, self, *row);
		}
	}

	/// Whether the player is piloting the building drone and where the drone is, for the screen pins. Rows as BetterDrone has them
	/// (same keys). The pins need no rows of their own: without these the pins still work on foot and only the drone pose is off.
	inline auto PlayerCharacter = GOTOITEM_FIELD(ACrPlayerControllerBase, CrChar);
	inline auto PilotStatus     = GOTOITEM_FIELD(ACrCharacterPlayerBase, Status);
	inline auto PilotDrone      = GOTOITEM_FIELD(ACrCharacterPlayerBase, BuildingDrone);

	/// Pins while piloting the drone. See PlayerCharacter above.
	inline PluginMap::Feature Pilot{
		"pilot", "Pins while piloting the drone", PluginMap::KeysOf(PlayerCharacter, PilotStatus, PilotDrone), {}
	};

	/// Asks the loader for the pilot rows; a miss turns off the drone pose only.
	/// @return false when a row did not resolve
	inline bool ResolvePilot(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		return PluginMap::ResolveFields(scanner, self, PlayerCharacter, PilotStatus, PilotDrone);
	}

	/// The Mass query behind the ore scan and the standing sources: every entity of the loaded world that carries a tag and a
	/// transform (and, when asked, an inventory). One set of rows, resolved once, for both parts and for the client and server builds
	/// alike.
	namespace MassQuery
	{
		/// The game's FMassEntityHandle as two plain numbers.
		struct Handle
		{
			uint32_t Index;
			uint32_t Serial;
		};
		static_assert(sizeof(Handle) == 8, "an FMassEntityHandle is two uint32");
		/// TArray<FMassEntityHandle>: pointer, then 32-bit count and capacity.
		struct HandleArray
		{
			Handle* Data;
			int32_t Num;
			int32_t Max;
		};
		static_assert(sizeof(HandleArray) == 16, "a TArray is 16 bytes");

		using GetSubsystemFn   = void* (*)(SDK::UWorld*);
		using QueryCtorFn      = void* (*)(void* query, const void* managerRef);
		using QueryDtorFn      = void (*)(void* query);
		using AddRequirementFn = void* (*)(void* requirements, SDK::EMassFragmentAccess access, SDK::EMassFragmentPresence presence);
		using AddTagFn         = void (*)(void* requirements, const SDK::UScriptStruct* tag, SDK::EMassFragmentPresence presence);
		using MatchingFn       = HandleArray* (*)(void* query, HandleArray* out);
		using FragmentPtrFn    = void* (*)(void* entityManager, Handle entity, const SDK::UScriptStruct* fragmentType);
		using FreeFn           = void (*)(void* memory);

		inline GetSubsystemFn   GetSubsystem = nullptr;
		inline QueryCtorFn      QueryCtor    = nullptr;
		inline QueryDtorFn      QueryDtor    = nullptr;
		inline AddRequirementFn AddTransform = nullptr;
		inline AddRequirementFn AddInventory = nullptr;
		inline AddTagFn         AddTag       = nullptr;
		inline MatchingFn       Matching     = nullptr;
		inline FragmentPtrFn    FragmentPtr  = nullptr;
		inline FreeFn           Free         = nullptr;

		/// The query's size is the live one: the loader's map has no row for it on every build.
		inline auto QuerySize = SR_SIZE(FMassEntityQuery);

		/// No world holds this many entities of one tag.
		inline constexpr int32_t kMaxHandles = 1 << 20;

		/// Asks the loader for the query's rows, once however many parts ask.
		/// A miss is recorded against the groups that list the key; the pointers stay null.
		/// @return true when every row resolved except the optional inventory requirement; later calls return the first answer
		inline bool Resolve(IPluginSelf* self, IPluginHookScanner* scanner)
		{
			static bool s_done   = false;
			static bool s_result = false;
			if (s_done) return s_result;
			s_done = true;

			bool all     = PluginMap::ResolveFields(scanner, self, QuerySize);
			GetSubsystem = PluginMap::FunctionAs<GetSubsystemFn>(scanner, self, "UWorld::GetSubsystem<UMassEntitySubsystem>", nullptr);
			QueryCtor    = PluginMap::FunctionAs<QueryCtorFn>(scanner, self, "FMassEntityQuery::FMassEntityQuery", nullptr);
			QueryDtor    = PluginMap::FunctionAs<QueryDtorFn>(scanner, self, "FMassEntityQuery::~FMassEntityQuery", nullptr);
			AddTransform = PluginMap::FunctionAs<AddRequirementFn>(
				scanner, self, "FMassFragmentRequirements::AddRequirement<FTransformFragment>", nullptr);
			AddInventory = PluginMap::FunctionAs<AddRequirementFn>(
				scanner, self, "FMassFragmentRequirements::AddRequirement<FCrInventoryFragment>", nullptr);
			AddTag      = PluginMap::FunctionAs<AddTagFn>(scanner, self, "FMassFragmentRequirements::AddTagRequirement", nullptr);
			Matching    = PluginMap::FunctionAs<MatchingFn>(scanner, self, "FMassEntityQuery::GetMatchingEntityHandles", nullptr);
			FragmentPtr = PluginMap::FunctionAs<FragmentPtrFn>(scanner, self, "FMassEntityManager::InternalGetFragmentDataPtr", nullptr);
			Free        = PluginMap::FunctionAs<FreeFn>(scanner, self, "FMemory::Free", nullptr);
			s_result    = all && GetSubsystem && QueryCtor && QueryDtor && AddTransform && AddTag && Matching && FragmentPtr && Free;
			return s_result;
		}

		/// Lists every entity that has the tag and a transform (and an inventory when asked).
		///
		/// Nothing is kept past the call except the handles, which the caller re-checks before reading.
		/// @param world the loaded world
		/// @param tag the Mass tag the entities carry
		/// @param withInventory also require an inventory fragment
		/// @param[out] manager the entity manager the handles belong to, or null
		/// @param[out] out the handles; emptied first
		/// @return false when a row is missing or there is no manager; out is then empty
		/// @pre game thread
		inline bool Run(SDK::UWorld* world, const SDK::UScriptStruct* tag, bool withInventory, void*& manager, std::vector<Handle>& out)
		{
			out.clear();
			manager = nullptr;
			if (!world || !tag || !GetSubsystem || !QueryCtor || !QueryDtor || !AddTransform || !AddTag || !Matching || !FragmentPtr ||
			    !Free || QuerySize.resolvedSize == 0 || (withInventory && !AddInventory))
				return false;

			void*                       subsystem  = GetSubsystem(world);
			const PluginMap::SharedRef* managerRef = subsystem ? PluginMap::MassEntityManagerField.In(subsystem) : nullptr;
			manager                                = managerRef ? managerRef->Object : nullptr;
			if (!manager) return false;

			// The query lives for this call: built, run and destroyed here, in memory the
			// size of the running build's FMassEntityQuery (over-aligned, which is always safe).
			constexpr std::align_val_t kQueryAlign{ 16 };
			void*                      query = ::operator new(QuerySize.resolvedSize, kQueryAlign);
			QueryCtor(query, managerRef);
			AddTransform(query, SDK::EMassFragmentAccess::ReadOnly, SDK::EMassFragmentPresence::All);
			if (withInventory) AddInventory(query, SDK::EMassFragmentAccess::ReadOnly, SDK::EMassFragmentPresence::All);
			AddTag(query, tag, SDK::EMassFragmentPresence::All);

			HandleArray handles = {};
			Matching(query, &handles);
			QueryDtor(query);
			::operator delete(query, kQueryAlign);

			if (handles.Num >= 0 && handles.Max >= handles.Num && handles.Num <= kMaxHandles && (handles.Num == 0 || handles.Data))
				out.assign(handles.Data, handles.Data + handles.Num);
			// The array is the game's allocation: freed with the game's allocator.
			if (handles.Data) Free(handles.Data);
			return true;
		}
	}

	/// Machines that make or hold an item without finishing a craft (full, idle or stalled): found by a Mass query over the crafter
	/// tags, read on the game thread. A miss turns off only this extra; the craft hook keeps working. Not part of AnyFeatureOn(): it
	/// adds nothing Go to Item could run on.
	namespace StandingRows
	{
		inline auto InventoryMain  = GOTOITEM_FIELD(FCrInventoryFragment, MainInventoryContainer);
		inline auto ContainerItems = GOTOITEM_FIELD(FCrItemsStorageContainer, Items);
		inline auto SlotItem       = GOTOITEM_FIELD(FCrStorageItem, Item);
		inline auto SlotDisabled   = GOTOITEM_FIELD(FCrStorageItem, bIsDisabled);
		inline auto ItemCount      = GOTOITEM_FIELD(FAuSimpleItem, Count);
		/// A slot is stepped through at the size the running game reflects.
		inline auto SlotSize = SR_SIZE(FCrStorageItem);
	}

	/// The group for machines that are full or idle. Its rows are described at StandingRows.
	inline PluginMap::Feature Standing{
		"standing",
		"Machines that are full or idle",
		KeysOf("UWorld::GetSubsystem<UMassEntitySubsystem>", "FMassEntityQuery::FMassEntityQuery", "FMassEntityQuery::~FMassEntityQuery",
		       "FMassEntityQuery::GetMatchingEntityHandles", "FMassFragmentRequirements::AddRequirement<FTransformFragment>",
		       "FMassFragmentRequirements::AddRequirement<FCrInventoryFragment>", "FMassFragmentRequirements::AddTagRequirement",
		       "FMassEntityManager::InternalGetFragmentDataPtr", "FMassEntityManager::IsEntityValid", "FCrCraftingFragment::StaticStruct",
		       "FMemory::Free", MassQuery::QuerySize, StandingRows::InventoryMain, StandingRows::ContainerItems, StandingRows::SlotItem,
		       StandingRows::SlotDisabled, StandingRows::ItemCount, StandingRows::SlotSize, SourceRows::ItemStackData,
		       SourceRows::TransformFragmentTransform, SourceRows::TransformTranslation, PluginMap::MassEntityManagerField),
		{}
	};

	/// Asks the loader for the standing rows; a miss turns this extra off only.
	/// @return false when a row of StandingRows or of the Mass query did not resolve
	inline bool ResolveStanding(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		bool all = MassQuery::Resolve(self, scanner);
		return PluginMap::ResolveFields(scanner, self, StandingRows::InventoryMain, StandingRows::ContainerItems, StandingRows::SlotItem,
		                                StandingRows::SlotDisabled, StandingRows::ItemCount, StandingRows::SlotSize) &&
		       all;
	}

#if !defined(MODLOADER_SERVER_BUILD)
	/// What the game map has entries for, and the ore nodes. Rows as Compass has them (same keys), so the loader's map already holds
	/// them. Reflected members need no row; the four struct sizes are checked because the lists are stepped through at the compiled
	/// size. bMapMenuOpen is a native byte with no row of ours: the loader's map has it for every client build, and a build without it
	/// turns the group off.
	namespace MapRows
	{
		inline auto MapMenuHelper         = GOTOITEM_FIELD(ACrGameStateBase, MapMenuDataReplicationHelper);
		inline auto PlayerPersonalMarkers = GOTOITEM_FIELD(ACrGameStateBase, PlayerPersonalMarkers);

		inline auto BuildingsContainer = GOTOITEM_FIELD(ACrMapMenuDataReplicationHelper, BuildingsMarkerDataContainer);
		inline auto FoundableContainer = GOTOITEM_FIELD(ACrMapMenuDataReplicationHelper, FoundableMarkerDataContainer);
		inline auto PlayersContainer   = GOTOITEM_FIELD(ACrMapMenuDataReplicationHelper, PlayersMarkerDataContainer);
		inline auto BuildingsData      = GOTOITEM_FIELD(FBuildingsMarkerDataContainer, BuildingsMarkerData);
		inline auto FoundableData      = GOTOITEM_FIELD(FFoundableMarkerDataContainer, FoundableMarkerData);
		inline auto PlayersData        = GOTOITEM_FIELD(FPlayersMarkerDataContainer, PlayersMarkerData);

		inline auto BuildingLocation   = GOTOITEM_FIELD(FBuildingMarkerDataFastArrayItem, Location);
		inline auto BuildingUniqueName = GOTOITEM_FIELD(FBuildingMarkerDataFastArrayItem, BuildingUniqueName);
		inline auto FoundableLocation  = GOTOITEM_FIELD(FFoundableMarkerDataFastArrayItem, Location);
		inline auto FoundableType      = GOTOITEM_FIELD(FFoundableMarkerDataFastArrayItem, FoundableType);
		inline auto PlayerName         = GOTOITEM_FIELD(FPlayerMarkerDataFastArrayItem, Player);
		inline auto PlayerLocation     = GOTOITEM_FIELD(FPlayerMarkerDataFastArrayItem, Location);
		inline auto PinPosition        = GOTOITEM_FIELD(FCrPlayerPersonalMarkerData, MarkerPosition);
		inline auto PinPlayerName      = GOTOITEM_FIELD(FCrPlayerPersonalMarkerData, PlayerName);

		inline auto BuildingItemSize  = SR_SIZE_CHECK(FBuildingMarkerDataFastArrayItem);
		inline auto FoundableItemSize = SR_SIZE_CHECK(FFoundableMarkerDataFastArrayItem);
		inline auto PlayerItemSize    = SR_SIZE_CHECK(FPlayerMarkerDataFastArrayItem);
		inline auto PinItemSize       = SR_SIZE_CHECK(FCrPlayerPersonalMarkerData);

		inline auto PoiState          = GOTOITEM_FIELD(ACrPointOfInterestMarkerActor, PointOfInterestState);
		inline auto PoiType           = GOTOITEM_FIELD(ACrPointOfInterestMarkerActor, PointOfInterestType);
		inline auto PoiGuid           = GOTOITEM_FIELD(ACrPointOfInterestMarkerActor, Guid);
		inline auto PoiUnknownName    = GOTOITEM_FIELD(ACrPointOfInterestMarkerActor, UnknownPointOfInterestName);
		inline auto PoiDiscoveredName = GOTOITEM_FIELD(ACrPointOfInterestMarkerActor, DiscoveredPointOfInterestName);

		/// UCrMapManuSubsystem::UpdateMapMenuData tests it on each player controller and only then fills the lists. Native, no built
		/// offset: the loader's rows give it.
		inline auto MapMenuOpen = PluginField<uint8_t>{ { "ACrPlayerControllerBase::bMapMenuOpen", "ACrPlayerControllerBase",
		                                                  "bMapMenuOpen", PLUGIN_FIELD_NATIVE, sizeof(uint8_t), -1 } };

		/// The game's own category assets, for the icons and names of the map entries. Reached through the map settings' soft pointers,
		/// which hold the asset only once the game has loaded it.
		inline auto DevPlayerCategory      = GOTOITEM_FIELD(UCrMapMenuDevSettings, PlayerMarkerCateroryData);
		inline auto DevPersonalCategory    = GOTOITEM_FIELD(UCrMapMenuDevSettings, PersonalMarkerCateroryData);
		inline auto DevBuildingCategories  = GOTOITEM_FIELD(UCrMapMenuDevSettings, BuildingUniqueNameMarkerCateroryData);
		inline auto DevFoundableCategories = GOTOITEM_FIELD(UCrMapMenuDevSettings, FoundableTypeMarkerCategoryData);
		inline auto DevPoiCategories       = GOTOITEM_FIELD(UCrMapMenuDevSettings, PointOfInterestTypeMarkerCategoryData);
		inline auto CategoryIcon           = GOTOITEM_FIELD(UCrMapMenuCategoryData, Icon);
		inline auto CategoryName           = GOTOITEM_FIELD(UCrMapMenuCategoryData, MarkerName);
		inline auto BrushResource          = GOTOITEM_FIELD(FSlateBrush, ResourceObject);
	}

	/// The resource an ore actor holds; the only row of the Ore group.
	inline auto OreResource = GOTOITEM_FIELD(ACrOreActor, Resource);

	/// The points of interest and the other players. Without a row here they are off and no MAP target can be tracked, including the
	/// building, foundable and pin entries, which MapLists only lists.
	inline PluginMap::Feature MapTargets{ "maptargets",
	                                      "Things the game map shows",
	                                      KeysOf(MapRows::MapMenuHelper, MapRows::PlayersContainer, MapRows::PlayersData,
		                                         MapRows::PlayerName, MapRows::PlayerLocation, MapRows::PlayerItemSize, MapRows::PoiState,
		                                         MapRows::PoiType, MapRows::PoiGuid, MapRows::PoiUnknownName, MapRows::PoiDiscoveredName),
	                                      {} };

	/// The map menu's building, foundable and pin lists. They are filled only while bMapMenuOpen is set, so a missing row for it (or
	/// a list) turns off this group and leaves the POIs, players and ore working.
	inline PluginMap::Feature MapLists{
		"maplists",
		"Buildings, foundables and pins on the game map",
		KeysOf(MapRows::MapMenuHelper, MapRows::PlayerPersonalMarkers, MapRows::BuildingsContainer, MapRows::FoundableContainer,
		       MapRows::BuildingsData, MapRows::FoundableData, MapRows::BuildingLocation, MapRows::BuildingUniqueName,
		       MapRows::FoundableLocation, MapRows::FoundableType, MapRows::PinPosition, MapRows::PinPlayerName, MapRows::BuildingItemSize,
		       MapRows::FoundableItemSize, MapRows::PinItemSize, MapRows::MapMenuOpen),
		{}
	};

	/// The game's icons and names for the map categories; without them the entries keep their readable names and no icon.
	inline PluginMap::Feature MapIcons{ "mapicons",
	                                    "Icons for the map entries",
	                                    KeysOf(MapRows::DevPlayerCategory, MapRows::DevPersonalCategory, MapRows::DevBuildingCategories,
		                                       MapRows::DevFoundableCategories, MapRows::DevPoiCategories, MapRows::CategoryIcon,
		                                       MapRows::CategoryName, MapRows::BrushResource),
	                                    {} };

	/// Ore actors the world has loaded: the meteor chunks and the deposit actors the game has spawned around the players. Without its
	/// row these are not listed and ore targets cannot be tracked.
	inline PluginMap::Feature Ore{ "ore", "Ore actors in the loaded world", KeysOf(OreResource), {} };

	/// The ordinary ore deposits are Mass entities, which no actor scan sees. A query for the ones that carry the ore tag and a
	/// transform lists them across the loaded world (a client gets its replication bubble). A miss here turns off this extra only:
	/// the ore actors (see Ore) still list what they find.
	namespace OreMass
	{
		/// FMassOreInitData::Resource, reflected.
		inline auto Resource = GOTOITEM_FIELD(FMassOreInitData, Resource);

		/// The group for ore deposits across the loaded world. Its rows are described at OreMass.
		inline PluginMap::Feature Feature{
			"oremass",
			"Ore deposits across the loaded world",
			KeysOf("UWorld::GetSubsystem<UMassEntitySubsystem>", "FMassEntityQuery::FMassEntityQuery",
			       "FMassEntityQuery::~FMassEntityQuery", "FMassEntityQuery::GetMatchingEntityHandles",
			       "FMassFragmentRequirements::AddRequirement<FTransformFragment>", "FMassFragmentRequirements::AddTagRequirement",
			       "FMassEntityManager::InternalGetFragmentDataPtr", "FMemory::Free", Resource, MassQuery::QuerySize,
			       SourceRows::TransformFragmentTransform, SourceRows::TransformTranslation, PluginMap::MassEntityManagerField),
			{}
		};

		/// Asks the loader for every row; a miss turns this extra off only. The rows the sources group also uses are asked again only when
		/// it did not get them. The query's own rows are the shared MassQuery ones.
		/// @return false when a row did not resolve
		inline bool Resolve(IPluginSelf* self, IPluginHookScanner* scanner)
		{
			bool all = PluginMap::ResolveFields(scanner, self, Resource);
			if (!PluginMap::IsResolved(SourceRows::TransformFragmentTransform))
				all = PluginMap::ResolveField(scanner, self, SourceRows::TransformFragmentTransform) && all;
			if (!PluginMap::IsResolved(SourceRows::TransformTranslation))
				all = PluginMap::ResolveField(scanner, self, SourceRows::TransformTranslation, SourceRows::kTransformTranslationRows,
				                              static_cast<uint32_t>(std::size(SourceRows::kTransformTranslationRows))) &&
				      all;
			if (!PluginMap::IsResolved(PluginMap::MassEntityManagerField)) all = PluginMap::ResolveMassEntityManager(scanner, self) && all;

			return MassQuery::Resolve(self, scanner) && all;
		}
	}

	/// Asks the loader for the rows of the POIs, players and icons; a miss turns MapTargets off only (the icon rows turn off
	/// MapIcons only).
	/// @return false when a MapTargets row did not resolve; icon rows do not count
	inline bool ResolveMapTargets(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		PluginMap::ResolveFields(scanner, self, MapRows::DevPlayerCategory, MapRows::DevPersonalCategory, MapRows::DevBuildingCategories,
		                         MapRows::DevFoundableCategories, MapRows::DevPoiCategories, MapRows::CategoryIcon, MapRows::CategoryName,
		                         MapRows::BrushResource);
		return PluginMap::ResolveFields(scanner, self, MapRows::MapMenuHelper, MapRows::PlayersContainer, MapRows::PlayersData,
		                                MapRows::PlayerName, MapRows::PlayerLocation, MapRows::PlayerItemSize, MapRows::PoiState,
		                                MapRows::PoiType, MapRows::PoiGuid, MapRows::PoiUnknownName, MapRows::PoiDiscoveredName);
	}

	/// Asks the loader for the list rows; a miss turns MapLists off only.
	/// @return false when a row did not resolve
	inline bool ResolveMapLists(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		return PluginMap::ResolveFields(scanner, self, MapRows::MapMenuHelper, MapRows::PlayerPersonalMarkers, MapRows::BuildingsContainer,
		                                MapRows::FoundableContainer, MapRows::BuildingsData, MapRows::FoundableData,
		                                MapRows::BuildingLocation, MapRows::BuildingUniqueName, MapRows::FoundableLocation,
		                                MapRows::FoundableType, MapRows::PinPosition, MapRows::PinPlayerName, MapRows::BuildingItemSize,
		                                MapRows::FoundableItemSize, MapRows::PinItemSize, MapRows::MapMenuOpen);
	}

	/// Asks the loader for the ore rows, both actor and Mass; a miss turns off only the group it belongs to.
	/// @return false when the ore actor row did not resolve; the Mass rows do not count
	inline bool ResolveOre(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		OreMass::Resolve(self, scanner);
		return PluginMap::ResolveFields(scanner, self, OreResource);
	}

	/// The player's fog of war, for "hide locations in fog": the local character's map data component holds the mask (FOWData, a
	/// TArray of segments the SDK keeps as padding, so a native row; the loader's map has it for every build), and the dev settings
	/// hold where the mask sits on the map and how it is cut up. Rows as MiniMap has them (same keys). Without one of them the option
	/// is greyed out and nothing is hidden. This group is not part of AnyFeatureOn(): it adds nothing Go to Item could run on.
	namespace FogRows
	{
		/// The segments' array header as it sits in memory: data, count, capacity.
		struct RawTArray
		{
			const void* Data = nullptr;
			int32_t     Num  = 0;
			int32_t     Max  = 0;
		};

		inline auto Character = GOTOITEM_FIELD(ACrPlayerControllerBase, CrChar);
		inline auto Component = GOTOITEM_FIELD(ACrCharacterPlayerBase, PlayerMapMenuDataComponent);
		inline auto Segments  = PluginField<RawTArray>{ { "UCrPlayerMapMenuDataComponent::FOWData", "UCrPlayerMapMenuDataComponent",
		                                                  "FOWData", PLUGIN_FIELD_NATIVE, sizeof(RawTArray), 0x100 } };
		inline const PluginFieldCandidate kSegmentsRows[] = {
			{ 127004, 0x100, static_cast<uint32_t>(sizeof(RawTArray)), 0, nullptr },
		};
		/// One segment is stepped through at the size the running game reflects.
		inline auto SegmentSize = SR_SIZE(FCrMapMenuFogOfWarSegmentData);
		inline auto Pivot       = GOTOITEM_FIELD(UCrMapMenuDevSettings, MapAreaPivotPoint);
		inline auto GridSize    = GOTOITEM_FIELD(UCrMapMenuDevSettings, FogOfWarSegmentsGridSize);
		inline auto TargetSize  = GOTOITEM_FIELD(UCrMapMenuDevSettings, FogOfWarRenderTargetSize);
	}

	/// The group for hiding locations in fog. Its rows are described at FogRows.
	inline PluginMap::Feature Fog{ "fog",
	                               "Hiding locations in fog",
	                               PluginMap::KeysOf(FogRows::Character, FogRows::Component, FogRows::Segments, FogRows::SegmentSize,
		                                             FogRows::Pivot, FogRows::GridSize, FogRows::TargetSize),
	                               {} };

	/// Asks the loader for the fog rows; a miss turns the option off only.
	/// @return false when a row did not resolve
	inline bool ResolveFog(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		bool all = PluginMap::ResolveFields(scanner, self, FogRows::Character, FogRows::Component, FogRows::SegmentSize, FogRows::Pivot,
		                                    FogRows::GridSize, FogRows::TargetSize);
		all      = PluginMap::ResolveField(scanner, self, FogRows::Segments, FogRows::kSegmentsRows,
		                                   static_cast<uint32_t>(std::size(FogRows::kSegmentsRows))) &&
		           all;
		return all;
	}
#endif

	/// The name of the running session, which tells one world from another (every world is the same map). Not part of
	/// AnyFeatureOn(): a miss only means tracked map targets are not tied to a world.
	namespace WorldRows
	{
		inline auto SessionName = PluginField<SDK::FString>{ { "UCrGameInstance::ServerSessionName", "UCrGameInstance", "ServerSessionName",
		                                                       PLUGIN_FIELD_NATIVE, sizeof(SDK::FString), 0x290 } };
		inline const PluginFieldCandidate kSessionNameRows[] = {
			{ 127004, 0x290, static_cast<uint32_t>(sizeof(SDK::FString)), 0, nullptr },
		};
	}

	/// The group for tying map targets to a world. See WorldRows.
	inline PluginMap::Feature World{ "world", "Tying map targets to a world", KeysOf(WorldRows::SessionName), {} };

	/// Asks the loader for the session name row.
	/// @return false when it did not resolve
	inline bool ResolveWorld(IPluginSelf* self, IPluginHookScanner* scanner)
	{
		return PluginMap::ResolveField(scanner, self, WorldRows::SessionName, WorldRows::kSessionNameRows,
		                               static_cast<uint32_t>(std::size(WorldRows::kSessionNameRows)));
	}

	/// Registers every group with the loader, so that a key it cannot resolve is counted against its group. Call before any Resolve
	/// function. The server build registers only the groups it has.
	inline void DeclareFeatures(IPluginSelf* self, IPluginHookScanner* scanner)
	{
#if defined(MODLOADER_SERVER_BUILD)
		PluginMap::DeclareFeatures(scanner, self, Sources, Catalog, Recipes, Receivers, Standing, World);
#else
		PluginMap::DeclareFeatures(scanner, self, Sources, Catalog, Recipes, Receivers, Standing, MapMarks, Pilot, MapTargets, MapLists,
		                           MapIcons, Ore, OreMass::Feature, Fog, World);
#endif
	}

	/// Whether at least one group that Go to Item can run on is on. When none is, Go to Item is off: the API answers GOTO_OFF and the
	/// parts do no work. A new group that the mod can run on goes in here too.
	/// @return true when at least one of those groups is on
	/// @pre any thread that can read the loader's feature flags
	inline bool AnyFeatureOn()
	{
#if defined(MODLOADER_SERVER_BUILD)
		return Sources.On() || Catalog.On();
#else
		return Sources.On() || Catalog.On() || MapMarks.On() || Pilot.On() || MapTargets.On() || MapLists.On() || Ore.On() ||
		       OreMass::Feature.On();
#endif
	}
}
