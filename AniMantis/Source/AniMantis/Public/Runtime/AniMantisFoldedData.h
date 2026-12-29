// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimClassInterface.h"
#include "Animation/AnimNodeData.h"
#include "Animation/AnimSubsystem_Base.h"
#include "UObject/Object.h"

#include "AniMantisFoldedData.generated.h"

struct FAnimNode_Base;

/**
 * The folded data layout of one stock node struct as the engine computed it (FAnimNodeStructData: every property,
 * editor-only ones included, ordered by offset), captured by the editor at cook (UAniMantisGraphAsset::ModifyCook) and
 * stored in cooked graph assets. A game build uses it only on the exact engine version that captured it.
 */
USTRUCT()
struct FAniMantisFoldedLayoutRecord
{
	GENERATED_BODY()

	/** /Script/<Module>.<Struct>. */
	UPROPERTY()
	FString StructPath;

	/** FEngineVersion::Current().ToString() of the editor that captured it (major.minor.patch-changelist+branch). */
	UPROPERTY()
	FString EngineVersion;

	/** Every property of the struct and its folded data index. */
	UPROPERTY()
	TArray<FName> Names;

	UPROPERTY()
	TArray<int32> Indices;

	/** FAnimNodeStructData::GetNumProperties. */
	UPROPERTY()
	int32 Count = 0;

	/** The properties marked FoldProperty: a node attached with folded data must supply each of them. */
	UPROPERTY()
	TArray<FName> FoldNames;
};

/**
 * Folded ("constant") data for stock anim nodes that live outside an AnimBlueprint.
 *
 * Some stock nodes read part of their settings through GET_ANIM_NODE_DATA, which in an AnimBlueprint resolves into the
 * generated class's sparse data. In editor builds a node without data falls back to its own (editor-only) members; in
 * cooked builds it asserts. This object stands in for the generated class: it gives a node an FAnimNodeData whose
 * entries point at values the caller owns, so the same stock node runs in the editor and in a cooked game.
 *
 * Property indices must match the engine's scheme (FAnimNodeStructData: properties ordered by offset, editor-only ones
 * included), because GET_ANIM_NODE_DATA caches the index per call site for the whole process and real AnimBlueprints
 * share it. Editor builds compute it (and check that every FoldProperty of the struct is supplied). Game builds take,
 * in order: a loaded AnimBlueprint that folds the struct (the engine's own data); the layout the cook captured into
 * cooked graph assets, on the exact engine version that cooked it; the compiled-in table, on the exact engine patch it
 * was checked on and with the recorded fingerprint. Anything else refuses motion matching (no guessed index).
 *
 * Built on the game thread; read from anim workers afterwards (immutable once nodes are attached).
 */
UCLASS(Transient, MinimalAPI)
class UAniMantisFoldedData : public UObject, public IAnimClassInterface
{
	GENERATED_BODY()

public:
	/** Folded values of one node: property name and a pointer to a value of the property's type (owned by the caller). */
	using FValues = TArray<TPair<FName, const void*>, TInlineAllocator<16>>;

	/**
	 * Points Node's folded data at Values. False (with a reason) when the struct's layout is unknown or unverified in this
	 * build: the node then stays without folded data and the caller must not run it (motion matching refuses the graph).
	 */
	ANIMANTIS_API bool Attach(FAnimNode_Base& Node, const UScriptStruct& Struct, const FValues& Values, FString& OutWhy);

	/** The index and the property count the engine uses for a struct's folded data; false when unknown in this build. */
	static ANIMANTIS_API bool EngineLayout(const UScriptStruct& Struct, TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount);
	static ANIMANTIS_API bool EngineLayout(const UScriptStruct& Struct, TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutWhy);

	/** The compiled-in table used by non-editor builds (for the layout test); false when the struct has none. */
	static ANIMANTIS_API bool TableLayout(const UScriptStruct& Struct, TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount);

	/**
	 * Non-editor builds, in order: a loaded AnimBlueprint folding the struct (wins; a cooked record or the table must
	 * agree with it); a cooked record (RegisterCookedLayouts) of this exact engine version; the compiled-in table when
	 * the engine patch is the one it was checked on and the struct's NonEditorFingerprint equals the recorded one.
	 * Names must cover every FoldProperty the record (or the table) lists. Anything else refuses.
	 */
	static ANIMANTIS_API bool CheckedTableLayout(const UScriptStruct& Struct, TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutWhy);

	/** Hash of the struct's non-editor properties (name and C++ type, in TFieldIterator order): what a game build sees. */
	static ANIMANTIS_API uint32 NonEditorFingerprint(const UScriptStruct& Struct);
	/** The fingerprint (0: not recorded) and engine patch the compiled-in table was checked on; false without a table. */
	static ANIMANTIS_API bool RecordedFingerprint(const UScriptStruct& Struct, uint32& OutFingerprint, int32& OutVerifiedPatch);
	/** The decision CheckedTableLayout makes about the compiled-in table (separate for the specs): the exact patch the
	 *  table was checked on and the recorded fingerprint, both required. */
	static ANIMANTIS_API bool CheckTable(uint32 Actual, uint32 Recorded, int32 Patch, int32 VerifiedPatch, FString& OutWhy);
	/** Specs: make the editor take the non-editor path, optionally with another running fingerprint and engine patch. */
	static ANIMANTIS_API void SetTableOverridesForTest(bool bForceTable, TOptional<uint32> Fingerprint, TOptional<int32> Patch = {});

	/** The stock node structs AniMantis attaches folded data to (those the cook captures). */
	static ANIMANTIS_API TArray<const UScriptStruct*> FoldedStructs();
	/** Editor: the engine's layout of Struct and its FoldProperty names, stamped with this engine's version. */
	static ANIMANTIS_API bool CaptureLayout(const UScriptStruct& Struct, FAniMantisFoldedLayoutRecord& OutRecord);
	/** Editor: the names of Struct's properties marked FoldProperty (empty without metadata). */
	static ANIMANTIS_API TArray<FName> FoldPropertyNames(const UScriptStruct& Struct);
	/**
	 * Game thread: layouts a cook captured (cooked graph assets register theirs on load). A record from another engine
	 * version is ignored with a warning; returns how many were accepted. Drops earlier refusals so they are re-decided.
	 */
	static ANIMANTIS_API int32 RegisterCookedLayouts(TConstArrayView<FAniMantisFoldedLayoutRecord> Records, const FString& From);
	/** Specs: forget every registered cooked layout. */
	static ANIMANTIS_API void ResetCookedLayoutsForTest();
	/** Specs: whether Node has folded data attached (false after a refusal: nothing will read through it). */
	static ANIMANTIS_API bool HasNodeDataForTest(const FAnimNode_Base& Node);

	// IAnimClassInterface: only the folded data and the exposed-inputs subsystem are real; the rest is empty.
	virtual const TArray<FBakedAnimationStateMachine>& GetBakedStateMachines() const override { return Empty<FBakedAnimationStateMachine>(); }
	virtual const TArray<FAnimNotifyEvent>& GetAnimNotifies() const override { return Empty<FAnimNotifyEvent>(); }
	virtual const TArray<FStructProperty*>& GetAnimNodeProperties() const override { return Empty<FStructProperty*>(); }
	virtual const TArray<FStructProperty*>& GetLinkedAnimGraphNodeProperties() const override { return Empty<FStructProperty*>(); }
	virtual const TArray<FStructProperty*>& GetLinkedAnimLayerNodeProperties() const override { return Empty<FStructProperty*>(); }
	virtual const TArray<FStructProperty*>& GetPreUpdateNodeProperties() const override { return Empty<FStructProperty*>(); }
	virtual const TArray<FStructProperty*>& GetDynamicResetNodeProperties() const override { return Empty<FStructProperty*>(); }
	virtual const TArray<FStructProperty*>& GetStateMachineNodeProperties() const override { return Empty<FStructProperty*>(); }
	virtual const TArray<FStructProperty*>& GetInitializationNodeProperties() const override { return Empty<FStructProperty*>(); }
	virtual const TArray<FName>& GetSyncGroupNames() const override { return Empty<FName>(); }
	virtual const TMap<FName, FCachedPoseIndices>& GetOrderedSavedPoseNodeIndicesMap() const override { return EmptyMap<FCachedPoseIndices>(); }
	virtual const TArray<FAnimBlueprintFunction>& GetAnimBlueprintFunctions() const override { return Empty<FAnimBlueprintFunction>(); }
	virtual const TMap<FName, FGraphAssetPlayerInformation>& GetGraphAssetPlayerInformation() const override { return EmptyMap<FGraphAssetPlayerInformation>(); }
	virtual const TMap<FName, FAnimGraphBlendOptions>& GetGraphBlendOptions() const override { return EmptyMap<FAnimGraphBlendOptions>(); }
	virtual USkeleton* GetTargetSkeleton() const override { return nullptr; }
	virtual int32 GetSyncGroupIndex(FName SyncGroupName) const override { return INDEX_NONE; }
	virtual void ForEachSubsystem(TFunctionRef<EAnimSubsystemEnumeration(const FAnimSubsystemContext&)> InFunction) const override {}
	virtual void ForEachSubsystem(UObject* InObject, TFunctionRef<EAnimSubsystemEnumeration(const FAnimSubsystemInstanceContext&)> InFunction) const override {}
	virtual const FAnimSubsystem* FindSubsystem(UScriptStruct* InSubsystemType) const override;

protected:
	virtual const TArray<FBakedAnimationStateMachine>& GetBakedStateMachines_Direct() const override { return Empty<FBakedAnimationStateMachine>(); }
	virtual const TArray<FAnimNotifyEvent>& GetAnimNotifies_Direct() const override { return Empty<FAnimNotifyEvent>(); }
	virtual const TArray<FName>& GetSyncGroupNames_Direct() const override { return Empty<FName>(); }
	virtual const TMap<FName, FCachedPoseIndices>& GetOrderedSavedPoseNodeIndicesMap_Direct() const override { return EmptyMap<FCachedPoseIndices>(); }
	virtual const TMap<FName, FGraphAssetPlayerInformation>& GetGraphAssetPlayerInformation_Direct() const override { return EmptyMap<FGraphAssetPlayerInformation>(); }
	virtual const TMap<FName, FAnimGraphBlendOptions>& GetGraphBlendOptions_Direct() const override { return EmptyMap<FAnimGraphBlendOptions>(); }
	virtual const void* GetConstantNodeValueRaw(int32 InIndex) const override;
	virtual const void* GetMutableNodeValueRaw(int32 InIndex, const UObject* InObject) const override { return nullptr; }
	virtual const FAnimBlueprintMutableData* GetMutableNodeData(const UObject* InObject) const override { return nullptr; }
	virtual FAnimBlueprintMutableData* GetMutableNodeData(UObject* InObject) const override { return nullptr; }
	virtual const void* GetConstantNodeData() const override { return nullptr; }
	virtual TArrayView<const FAnimNodeData> GetNodeData() const override { return {}; }
	virtual int32 GetAnimNodePropertyIndex(const UScriptStruct* InNodeType, FName InPropertyName) const override;
	virtual int32 GetAnimNodePropertyCount(const UScriptStruct* InNodeType) const override;
#if WITH_EDITORONLY_DATA
	virtual bool IsDataLayoutValid() const override { return true; }
#endif

private:
	/** CheckedTableLayout's decision, uncached. */
	static bool DecideTableLayout(const UScriptStruct& Struct, TConstArrayView<FName> Names, TArray<int32>& OutIndices, int32& OutCount, FString& OutWhy);
	template <typename T> static const TArray<T>& Empty() { static const TArray<T> None; return None; }
	template <typename T> static const TMap<FName, T>& EmptyMap() { static const TMap<FName, T> None; return None; }

	struct FLayout
	{
		TMap<FName, int32> Indices;
		int32 Count = 0;
	};

	/** One per attached node (stable addresses: the node keeps a pointer). */
	TArray<TUniquePtr<FAnimNodeData>> NodeData;
	/** Entry index -> value. */
	TArray<const void*> Values;
	TMap<const UScriptStruct*, FLayout> Layouts;
	/** The exposed-inputs subsystem a node with data reaches in GetEvaluateGraphExposedInputs: one empty handler. */
	FAnimSubsystem_Base Subsystem;
};
