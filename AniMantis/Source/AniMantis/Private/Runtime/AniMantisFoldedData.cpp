// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Runtime/AniMantisFoldedData.h"

#include "Algo/Sort.h"
#include "AniMantisLog.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Animation/AnimNode_Inertialization.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/ExposedValueHandler.h"
#include "Misc/Crc.h"
#include "Misc/EngineVersion.h"
#include "Runtime/Launch/Resources/Version.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AniMantisFoldedData)

namespace AniMantisFoldedPrivate
{
	// Access to private engine members without touching engine code: naming a private member in an explicit template
	// instantiation is allowed ([temp.spec.general]), and the friend function it defines hands the pointer-to-member out.
	template <typename Tag, typename Tag::Type Member>
	struct TExpose
	{
		friend typename Tag::Type Get(Tag) { return Member; }
	};

	struct FNodeDataTag { using Type = const FAnimNodeData* FAnimNode_Base::*; friend Type Get(FNodeDataTag); };
	struct FEntriesTag { using Type = TArray<uint32> FAnimNodeData::*; friend Type Get(FEntriesTag); };
	struct FClassTag { using Type = TScriptInterface<IAnimClassInterface> FAnimNodeData::*; friend Type Get(FClassTag); };
	struct FNodeIndexTag { using Type = int32 FAnimNodeData::*; friend Type Get(FNodeIndexTag); };
	struct FHandlersTag { using Type = TArray<FExposedValueHandler> FAnimSubsystem_Base::*; friend Type Get(FHandlersTag); };

	template struct TExpose<FNodeDataTag, &FAnimNode_Base::NodeData>;
	template struct TExpose<FEntriesTag, &FAnimNodeData::Entries>;
	template struct TExpose<FClassTag, &FAnimNodeData::AnimClassInterface>;
	template struct TExpose<FNodeIndexTag, &FAnimNodeData::NodeIndex>;
	template struct TExpose<FHandlersTag, &FAnimSubsystem_Base::ExposedValueHandlers>;

	struct FTableRow
	{
		const TCHAR* Name;
		int32 Index;
	};

	struct FIndexTag { using Type = int32 (IAnimClassInterface::*)(const UScriptStruct*, FName) const; friend Type Get(FIndexTag); };
	struct FCountTag { using Type = int32 (IAnimClassInterface::*)(const UScriptStruct*) const; friend Type Get(FCountTag); };
	template struct TExpose<FIndexTag, &IAnimClassInterface::GetAnimNodePropertyIndex>;
	template struct TExpose<FCountTag, &IAnimClassInterface::GetAnimNodePropertyCount>;

	struct FTable
	{
		const TCHAR* StructPath;
		int32 Count;
		TConstArrayView<FTableRow> Rows;
		/** UAniMantisFoldedData::NonEditorFingerprint of the struct on the engine the rows were checked on (0: not recorded). */
		uint32 Fingerprint;
		/** ENGINE_PATCH_VERSION the rows were checked on. */
		int32 VerifiedPatch;
	};

	// FAnimNodeStructData(Struct) as an editor build computes it (all properties, editor-only ones included, ordered by
	// offset), for the folded properties AniMantis supplies (every FoldProperty of the struct). Non-editor builds have no
	// editor-only properties to compute it from, and prefer the layout the cook captured; this table is the fallback for
	// builds without cooked graph assets, used only on the exact patch it was checked on and with the fingerprint.
	// AniMantis.Runtime.FoldedLayoutMatchesTheEditor compares these rows with the editor on each engine and prints the
	// fingerprint to record.
#if ENGINE_MINOR_VERSION == 9
	static const FTableRow GMotionMatchingRows[] = {
		{TEXT("BlendParameters"), 18}, {TEXT("BlendParametersDeltaThreshold"), 19}, {TEXT("GroupName"), 20},
		{TEXT("GroupRole"), 21}, {TEXT("bOverridePositionWhenJoiningSyncGroupAsLeader"), 22},
		{TEXT("BlendspaceUpdateMode"), 23}, {TEXT("Method"), 24}, {TEXT("bIgnoreForRelevancyTest"), 25},
		{TEXT("OnMotionMatchingStateUpdated"), 49}};
	static constexpr int32 GMotionMatchingCount = 50;
	static constexpr uint32 GMotionMatchingFingerprint = 0x55c764adu; // 5.9.0
	static constexpr int32 GMotionMatchingPatch = 0;
#elif ENGINE_MINOR_VERSION == 8
	static const FTableRow GMotionMatchingRows[] = {
		{TEXT("BlendParameters"), 18}, {TEXT("BlendParametersDeltaThreshold"), 19}, {TEXT("GroupName"), 20},
		{TEXT("GroupRole"), 21}, {TEXT("bOverridePositionWhenJoiningSyncGroupAsLeader"), 22},
		{TEXT("BlendspaceUpdateMode"), 23}, {TEXT("Method"), 24}, {TEXT("bIgnoreForRelevancyTest"), 25},
		{TEXT("OnMotionMatchingStateUpdated"), 49}};
	static constexpr int32 GMotionMatchingCount = 50;
	static constexpr uint32 GMotionMatchingFingerprint = 0x55c764adu; // 5.8.4
	static constexpr int32 GMotionMatchingPatch = 4;
#elif ENGINE_MINOR_VERSION == 7
	static const FTableRow GMotionMatchingRows[] = {
		{TEXT("BlendParameters"), 18}, {TEXT("BlendParametersDeltaThreshold"), 19}, {TEXT("GroupName"), 20},
		{TEXT("GroupRole"), 21}, {TEXT("bOverridePositionWhenJoiningSyncGroupAsLeader"), 22},
		{TEXT("BlendspaceUpdateMode"), 23}, {TEXT("Method"), 24}, {TEXT("bIgnoreForRelevancyTest"), 25},
		{TEXT("OnMotionMatchingStateUpdated"), 48}};
	static constexpr int32 GMotionMatchingCount = 49;
	static constexpr uint32 GMotionMatchingFingerprint = 0xca0349fdu; // 5.7.4
	static constexpr int32 GMotionMatchingPatch = 4;
#elif ENGINE_MINOR_VERSION == 6
	static const FTableRow GMotionMatchingRows[] = {
		{TEXT("BlendParameters"), 18}, {TEXT("BlendParametersDeltaThreshold"), 19}, {TEXT("GroupName"), 20},
		{TEXT("GroupRole"), 21}, {TEXT("bOverridePositionWhenJoiningSyncGroupAsLeader"), 22},
		{TEXT("BlendspaceUpdateMode"), 23}, {TEXT("Method"), 24}, {TEXT("bIgnoreForRelevancyTest"), 25},
		{TEXT("OnMotionMatchingStateUpdated"), 42}};
	static constexpr int32 GMotionMatchingCount = 43;
	static constexpr uint32 GMotionMatchingFingerprint = 0xe5bb993au; // 5.6.1
	static constexpr int32 GMotionMatchingPatch = 1;
#else
	// An engine these rows were not checked on: run AniMantis.Runtime.FoldedLayoutMatchesTheEditor in its editor and
	// add its rows here. Until then cooked motion matching refuses to attach (the editor computes the layout itself).
	static const FTableRow GMotionMatchingRows[] = {{TEXT("BlendParameters"), INDEX_NONE}};
	static constexpr int32 GMotionMatchingCount = INDEX_NONE;
	static constexpr uint32 GMotionMatchingFingerprint = 0u;
	static constexpr int32 GMotionMatchingPatch = INDEX_NONE;
#endif

	static const FTable GTables[] = {
		{TEXT("/Script/PoseSearch.AnimNode_MotionMatching"), GMotionMatchingCount, GMotionMatchingRows, GMotionMatchingFingerprint, GMotionMatchingPatch},
	};

	const FTable* FindTable(const UScriptStruct& Struct)
	{
		const FString Path = Struct.GetPathName();
		for (const FTable& Table : GTables)
		{
			if (Path == Table.StructPath && Table.Count > 0)
			{
				return &Table;
			}
		}
		return nullptr;
	}

	/** Tests: force the non-editor path in the editor, and pretend the running struct has another fingerprint (or the
	 *  engine another patch). */
	bool GForceTable = false;
	TOptional<uint32> GFingerprintOverride;
	TOptional<int32> GPatchOverride;

	/** CheckedTableLayout's decisions (game thread). */
	struct FDecision
	{
		TArray<FName> Names;
		TArray<int32> Indices;
		int32 Count = 0;
		FString Why;
		bool bOk = false;
	};
	TMap<const UScriptStruct*, FDecision> GDecisions;

	/** Layouts captured at cook (RegisterCookedLayouts), by struct path: game thread. */
	struct FCooked
	{
		FAniMantisFoldedLayoutRecord Record;
		FString From;
	};
	TMap<FString, FCooked> GCooked;

	/** Looks Names up in a cooked record; false (with a reason) when one is missing or a FoldProperty is not supplied. */
	bool RecordLayout(const FCooked& Cooked, const TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutWhy)
	{
		const FAniMantisFoldedLayoutRecord& Record = Cooked.Record;
		for (const FName Fold : Record.FoldNames)
		{
			if (!Names.Contains(Fold))
			{
				OutWhy = FString::Printf(TEXT("the cooked layout (%s) has folded property %s, which AniMantis does not supply"), *Cooked.From, *Fold.ToString());
				return false;
			}
		}
		OutIndices.Reset();
		for (const FName Name : Names)
		{
			const int32 At = Record.Names.IndexOfByKey(Name);
			if (At == INDEX_NONE || !Record.Indices.IsValidIndex(At) || Record.Indices[At] < 0 || Record.Indices[At] >= Record.Count)
			{
				OutWhy = FString::Printf(TEXT("the cooked layout (%s) has no property %s"), *Cooked.From, *Name.ToString());
				return false;
			}
			OutIndices.Add(Record.Indices[At]);
		}
		OutCount = Record.Count;
		return true;
	}

	/** Indices of Names in a loaded AnimBlueprint class that folds this struct (the engine's own data, serialized at
	 *  cook): authoritative where one exists. False when no loaded class has the struct or one lacks a name. */
	bool LoadedClassLayout(const UScriptStruct& Struct, const TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutClass)
	{
		for (TObjectIterator<UAnimBlueprintGeneratedClass> It; It; ++It)
		{
			const IAnimClassInterface* Interface = IAnimClassInterface::GetFromClass(*It);
			if (!Interface || (Interface->*Get(FCountTag()))(&Struct) <= 0)
			{
				continue;
			}
			OutIndices.Reset();
			for (const FName Name : Names)
			{
				const int32 Index = (Interface->*Get(FIndexTag()))(&Struct, Name);
				if (Index == INDEX_NONE)
				{
					return false;
				}
				OutIndices.Add(Index);
			}
			OutCount = (Interface->*Get(FCountTag()))(&Struct);
			OutClass = It->GetPathName();
			return true;
		}
		return false;
	}
}

uint32 UAniMantisFoldedData::NonEditorFingerprint(const UScriptStruct& Struct)
{
	// The properties a non-editor build has (editor-only ones skipped): name and C++ type, in TFieldIterator order (the
	// declaration order, the struct's own fields before its bases'). A field added, removed, retyped or moved changes
	// it. Offsets are left out: they differ between editor and game builds (bit fields pack differently without the
	// editor-only members between them). An editor-only change is invisible here: that is why the table also needs its
	// exact patch.
	uint32 Hash = 0;
	for (TFieldIterator<FProperty> It(&Struct); It; ++It)
	{
		if (!It->HasAnyPropertyFlags(CPF_EditorOnly))
		{
			const FString Entry = It->GetName() + TEXT(":") + It->GetCPPType();
			Hash = FCrc::StrCrc32(*Entry, Hash);
		}
	}
	return Hash;
}

bool UAniMantisFoldedData::RecordedFingerprint(const UScriptStruct& Struct, uint32& OutFingerprint, int32& OutVerifiedPatch)
{
	const AniMantisFoldedPrivate::FTable* Table = AniMantisFoldedPrivate::FindTable(Struct);
	if (!Table)
	{
		return false;
	}
	OutFingerprint = Table->Fingerprint;
	OutVerifiedPatch = Table->VerifiedPatch;
	return true;
}

bool UAniMantisFoldedData::CheckTable(const uint32 Actual, const uint32 Recorded, const int32 Patch, const int32 VerifiedPatch, FString& OutWhy)
{
	// An engine patch may add or move an editor-only field (indices shift, the non-editor fingerprint does not
	// see it), so the table holds only on the patch it was checked on.
	if (Patch != VerifiedPatch)
	{
		OutWhy = FString::Printf(TEXT("the compiled-in folded layout was checked on patch %d, this engine is patch %d (cook graph assets on this engine: the cook captures its layout)"), VerifiedPatch, Patch);
		return false;
	}
	if (Recorded == 0u)
	{
		OutWhy = TEXT("the compiled-in folded layout has no recorded fingerprint (run AniMantis.Runtime.FoldedLayoutMatchesTheEditor and record it)");
		return false;
	}
	if (Actual != Recorded)
	{
		OutWhy = FString::Printf(TEXT("the struct's fields differ from the ones its folded layout was checked on (fingerprint %08x, recorded %08x)"), Actual, Recorded);
		return false;
	}
	return true;
}

void UAniMantisFoldedData::SetTableOverridesForTest(const bool bForceTable, const TOptional<uint32> Fingerprint, const TOptional<int32> Patch)
{
	AniMantisFoldedPrivate::GForceTable = bForceTable;
	AniMantisFoldedPrivate::GFingerprintOverride = Fingerprint;
	AniMantisFoldedPrivate::GPatchOverride = Patch;
	AniMantisFoldedPrivate::GDecisions.Reset();
}

TArray<const UScriptStruct*> UAniMantisFoldedData::FoldedStructs()
{
	TArray<const UScriptStruct*> Structs;
	for (const AniMantisFoldedPrivate::FTable& Table : AniMantisFoldedPrivate::GTables)
	{
		if (const UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, Table.StructPath))
		{
			Structs.Add(Struct);
		}
	}
	// `inertialize kind: inertialization` attaches folded data to the stock node too (AniMantisGraphInstance). It has no
	// compiled-in table, so a cooked game needs the cook's capture: without it the layout came only from a loaded
	// AnimBlueprint that happened to hold an Inertialization node, and a game with no such AnimBlueprint refused the node.
	Structs.AddUnique(FAnimNode_Inertialization::StaticStruct());
	return Structs;
}

TArray<FName> UAniMantisFoldedData::FoldPropertyNames(const UScriptStruct& Struct)
{
	TArray<FName> Names;
#if WITH_METADATA
	static const FName NAME_FoldProperty(TEXT("FoldProperty"));
	for (TFieldIterator<FProperty> It(&Struct); It; ++It)
	{
		// FAnimNode_Base's own folded properties (the initial update / become relevant / update functions) are read only
		// when FAnimNodeData::Flags says the function is bound; AniMantis's data binds none.
		if (It->HasMetaData(NAME_FoldProperty) && It->GetOwnerStruct() != FAnimNode_Base::StaticStruct())
		{
			Names.Add(It->GetFName());
		}
	}
#endif
	return Names;
}

bool UAniMantisFoldedData::CaptureLayout(const UScriptStruct& Struct, FAniMantisFoldedLayoutRecord& OutRecord)
{
#if WITH_EDITORONLY_DATA
	const FAnimNodeStructData Data(&Struct);
	OutRecord = FAniMantisFoldedLayoutRecord();
	OutRecord.StructPath = Struct.GetPathName();
	OutRecord.EngineVersion = FEngineVersion::Current().ToString();
	for (TFieldIterator<FProperty> It(&Struct); It; ++It)
	{
		OutRecord.Names.Add(It->GetFName());
		OutRecord.Indices.Add(Data.GetPropertyIndex(It->GetFName()));
	}
	OutRecord.Count = Data.GetNumProperties();
	OutRecord.FoldNames = FoldPropertyNames(Struct);
	// A struct with a compiled-in table must show its FoldProperty names (metadata present); one without folded properties
	// of its own (5.8's Inertialization) still needs its property count for the node data AniMantis attaches.
	return OutRecord.Count > 0 && (!OutRecord.FoldNames.IsEmpty() || !AniMantisFoldedPrivate::FindTable(Struct));
#else
	return false;
#endif
}

int32 UAniMantisFoldedData::RegisterCookedLayouts(const TConstArrayView<FAniMantisFoldedLayoutRecord> Records, const FString& From)
{
	using namespace AniMantisFoldedPrivate;
	check(IsInGameThread());
	const FString Current = FEngineVersion::Current().ToString();
	int32 Accepted = 0;
	for (const FAniMantisFoldedLayoutRecord& Record : Records)
	{
		if (Record.EngineVersion != Current)
		{
			// Captured by another engine build: its indices say nothing about this one.
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: %s carries the folded layout of %s from engine %s, this is %s: ignored (re-cook)"),
				*From, *Record.StructPath, *Record.EngineVersion, *Current);
			continue;
		}
		if (Record.Names.Num() != Record.Indices.Num() || Record.Count <= 0)
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: %s carries a malformed folded layout of %s: ignored"), *From, *Record.StructPath);
			continue;
		}
		FCooked& Cooked = GCooked.FindOrAdd(Record.StructPath);
		if (Cooked.Record.Count > 0 && (Cooked.Record.Names != Record.Names || Cooked.Record.Indices != Record.Indices || Cooked.Record.Count != Record.Count))
		{
			UE_LOG(LogAniMantis, Warning, TEXT("AniMantis: %s and %s carry different folded layouts of %s on the same engine: keeping the first"),
				*Cooked.From, *From, *Record.StructPath);
			continue;
		}
		if (Cooked.Record.Count == 0)
		{
			Cooked.Record = Record;
			Cooked.From = From;
		}
		++Accepted;
	}
	if (Accepted > 0)
	{
		// Refusals made before this record arrived are decided again; accepted layouts stay (their indices are in use).
		for (auto It = GDecisions.CreateIterator(); It; ++It)
		{
			if (!It->Value.bOk)
			{
				It.RemoveCurrent();
			}
		}
	}
	return Accepted;
}

void UAniMantisFoldedData::ResetCookedLayoutsForTest()
{
	AniMantisFoldedPrivate::GCooked.Reset();
	AniMantisFoldedPrivate::GDecisions.Reset();
}

bool UAniMantisFoldedData::HasNodeDataForTest(const FAnimNode_Base& Node)
{
	return Node.*Get(AniMantisFoldedPrivate::FNodeDataTag()) != nullptr;
}

bool UAniMantisFoldedData::CheckedTableLayout(const UScriptStruct& Struct, const TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutWhy)
{
	using namespace AniMantisFoldedPrivate;
	check(IsInGameThread());
	// Decided once per struct and name list (the class scan is not for every spawned matcher).
	TMap<const UScriptStruct*, FDecision>& Decisions = GDecisions;
	if (const FDecision* Known = Decisions.Find(&Struct); Known && Known->Names == Names)
	{
		OutIndices = Known->Indices;
		OutCount = Known->Count;
		OutWhy = Known->Why;
		return Known->bOk;
	}
	FDecision& Decision = Decisions.Add(&Struct);
	Decision.Names = TArray<FName>(Names);
	Decision.bOk = DecideTableLayout(Struct, Names, Decision.Indices, Decision.Count, Decision.Why);
	OutIndices = Decision.Indices;
	OutCount = Decision.Count;
	OutWhy = Decision.Why;
	return Decision.bOk;
}

bool UAniMantisFoldedData::DecideTableLayout(const UScriptStruct& Struct, const TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutWhy)
{
	using namespace AniMantisFoldedPrivate;
	// A loaded AnimBlueprint folding the struct carries the engine's own indices: they win (the other sources must agree).
	TArray<int32> Loaded;
	int32 LoadedCount = 0;
	FString LoadedClass;
	const bool bLoaded = !GForceTable && LoadedClassLayout(Struct, Names, Loaded, LoadedCount, LoadedClass);

	// The layout the cook captured on this exact engine (RegisterCookedLayouts refused other versions).
	if (const FCooked* Cooked = GCooked.Find(Struct.GetPathName()))
	{
		if (!RecordLayout(*Cooked, Names, OutIndices, OutCount, OutWhy))
		{
			return false;
		}
		if (bLoaded && (Loaded != OutIndices || LoadedCount != OutCount))
		{
			OutWhy = FString::Printf(TEXT("the cooked folded layout (%s) disagrees with %s"), *Cooked->From, *LoadedClass);
			return false;
		}
		return true;
	}

	TArray<int32> TableIndices;
	int32 TableCount = 0;
	const FTable* Table = FindTable(Struct);
	if (!Table || !TableLayout(Struct, Names, TableIndices, TableCount))
	{
		if (bLoaded)
		{
			OutIndices = MoveTemp(Loaded);
			OutCount = LoadedCount;
			return true;
		}
		OutWhy = TEXT("no folded layout captured by the cook and no compiled-in one for these properties");
		return false;
	}
	// The table's rows are every FoldProperty of the struct on the patch it was checked on: all of them are needed.
	for (const FTableRow& Row : Table->Rows)
	{
		if (!Names.Contains(FName(Row.Name)))
		{
			OutWhy = FString::Printf(TEXT("folded property %s is not supplied"), Row.Name);
			return false;
		}
	}
	if (bLoaded)
	{
		if (Loaded != TableIndices || LoadedCount != TableCount)
		{
			OutWhy = FString::Printf(TEXT("the compiled-in folded layout disagrees with %s"), *LoadedClass);
			return false;
		}
		OutIndices = MoveTemp(TableIndices);
		OutCount = TableCount;
		return true;
	}
	const uint32 Actual = GFingerprintOverride.IsSet() ? GFingerprintOverride.GetValue() : NonEditorFingerprint(Struct);
	const int32 Patch = GPatchOverride.IsSet() ? GPatchOverride.GetValue() : ENGINE_PATCH_VERSION;
	if (!CheckTable(Actual, Table->Fingerprint, Patch, Table->VerifiedPatch, OutWhy))
	{
		return false;
	}
	OutIndices = MoveTemp(TableIndices);
	OutCount = TableCount;
	return true;
}

bool UAniMantisFoldedData::TableLayout(const UScriptStruct& Struct, const TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount)
{
	using namespace AniMantisFoldedPrivate;
	const FTable* Table = FindTable(Struct);
	if (!Table)
	{
		return false;
	}
	OutIndices.Reset();
	for (const FName Name : Names)
	{
		const FTableRow* Row = Table->Rows.FindByPredicate([Name](const FTableRow& Candidate) { return Name == FName(Candidate.Name); });
		if (!Row || Row->Index < 0 || Row->Index >= Table->Count)
		{
			return false;
		}
		OutIndices.Add(Row->Index);
	}
	OutCount = Table->Count;
	return true;
}

bool UAniMantisFoldedData::EngineLayout(const UScriptStruct& Struct, const TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount)
{
	FString Why;
	return EngineLayout(Struct, Names, OutIndices, OutCount, Why);
}

bool UAniMantisFoldedData::EngineLayout(const UScriptStruct& Struct, const TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutWhy)
{
#if WITH_EDITORONLY_DATA
	if (AniMantisFoldedPrivate::GForceTable)
	{
		return CheckedTableLayout(Struct, Names, OutIndices, OutCount, OutWhy);
	}
	// Every FoldProperty must be supplied: the engine reads them all through GET_ANIM_NODE_DATA, and a name the layout
	// does not know has no index to hand out (a new FoldProperty in an engine update refuses, it does not crash).
	for (const FName Fold : FoldPropertyNames(Struct))
	{
		if (!Names.Contains(Fold))
		{
			OutWhy = FString::Printf(TEXT("folded property %s is not supplied"), *Fold.ToString());
			return false;
		}
	}
	// The engine's own computation; the editor has every property to compute it from.
	const FAnimNodeStructData Data(&Struct);
	OutIndices.Reset();
	for (const FName Name : Names)
	{
		const int32 Index = Data.GetPropertyIndex(Name);
		if (Index == INDEX_NONE)
		{
			OutWhy = FString::Printf(TEXT("the struct has no property %s"), *Name.ToString());
			return false;
		}
		OutIndices.Add(Index);
	}
	OutCount = Data.GetNumProperties();
	return true;
#else
	return CheckedTableLayout(Struct, Names, OutIndices, OutCount, OutWhy);
#endif
}

bool UAniMantisFoldedData::Attach(FAnimNode_Base& Node, const UScriptStruct& Struct, const FValues& InValues, FString& OutWhy)
{
	using namespace AniMantisFoldedPrivate;
	check(IsInGameThread());

	TArray<FName> Names;
	for (const TPair<FName, const void*>& Value : InValues)
	{
		Names.Add(Value.Key);
	}
	TArray<int32> Indices;
	int32 Count = 0;
	FString Why;
	if (!EngineLayout(Struct, Names, Indices, Count, Why))
	{
		// Refused, not guessed: GET_ANIM_NODE_DATA caches the index it gets for the whole process, so a wrong layout
		// would also corrupt every AnimBlueprint's node of this type.
		OutWhy = FString::Printf(TEXT("no verified folded data layout for %s in this build (engine %d.%d.%d): %s; motion matching is off for this graph"),
			*Struct.GetName(), ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION, ENGINE_PATCH_VERSION, *Why);
		return false;
	}

	FLayout& Layout = Layouts.FindOrAdd(&Struct);
	if (Layout.Count == 0)
	{
		Layout.Count = Count;
		for (int32 Index = 0; Index < Names.Num(); ++Index)
		{
			Layout.Indices.Add(Names[Index], Indices[Index]);
		}
	}

	TArray<FExposedValueHandler>& Handlers = Subsystem.*Get(FHandlersTag());
	if (Handlers.IsEmpty())
	{
		Handlers.AddDefaulted(); // GetEvaluateGraphExposedInputs reads handler [NodeIndex]: a default one does nothing
	}

	TUniquePtr<FAnimNodeData>& Data = NodeData.Add_GetRef(MakeUnique<FAnimNodeData>());
	TArray<uint32>& Entries = (*Data).*Get(FEntriesTag());
	Entries.Init(ANIM_NODE_DATA_INVALID_ENTRY, Count);
	for (int32 Index = 0; Index < Names.Num(); ++Index)
	{
		Entries[Indices[Index]] = static_cast<uint32>(Values.Add(InValues[Index].Value)); // constant (class) entries
	}
	(*Data).*Get(FClassTag()) = TScriptInterface<IAnimClassInterface>(this);
	(*Data).*Get(FNodeIndexTag()) = 0;
	Node.*Get(FNodeDataTag()) = Data.Get();
	return true;
}

const FAnimSubsystem* UAniMantisFoldedData::FindSubsystem(UScriptStruct* InSubsystemType) const
{
	return InSubsystemType == FAnimSubsystem_Base::StaticStruct() ? &Subsystem : nullptr;
}

const void* UAniMantisFoldedData::GetConstantNodeValueRaw(const int32 InIndex) const
{
	check(Values.IsValidIndex(InIndex));
	return Values[InIndex];
}

int32 UAniMantisFoldedData::GetAnimNodePropertyIndex(const UScriptStruct* InNodeType, const FName InPropertyName) const
{
	const FLayout* Layout = Layouts.Find(InNodeType);
	const int32* Index = Layout ? Layout->Indices.Find(InPropertyName) : nullptr;
	if (!Index)
	{
		// Unreachable: Attach refuses unless every FoldProperty of the struct is supplied (metadata in the editor, the
		// cooked record or the table's exact patch in a game build). No index is safe to hand out (the engine caches it
		// for every AnimBlueprint too), so stop with the reason rather than read through a null entry.
		UE_LOG(LogAniMantis, Fatal, TEXT("AniMantis: the engine read folded property %s.%s, which AniMantis does not supply; update UAniMantisFoldedData's table"),
			*GetNameSafe(InNodeType), *InPropertyName.ToString());
		return INDEX_NONE;
	}
	return *Index;
}

int32 UAniMantisFoldedData::GetAnimNodePropertyCount(const UScriptStruct* InNodeType) const
{
	const FLayout* Layout = Layouts.Find(InNodeType);
	return Layout ? Layout->Count : 0;
}
