// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisGraphAsset.h"
#include "AniMantisGraphComponent.h"
#include "AniMantisLog.h"
#include "AniMantisSettings.h"
#include "Animation/AnimInstance.h"
#include "Compiler/AniMantisCompiler.h"
#include "UObject/UnrealType.h"

/**
 * LinkAnimClassLayers on an AniMantis instance (UAniMantisAnimInstance overrides it) goes through the project's
 * layer rules: the class gameplay links names AniMantis layer graphs, and its defaults supply their clips.
 */
namespace AniMantisLayerRulesPrivate
{
	/** The most derived rule whose LayerClass is Class or a parent of it. */
	const FAniMantisLayerRule* FindRule(const UClass& Class)
	{
		const FAniMantisLayerRule* Best = nullptr;
		int32 BestDepth = -1;
		for (const FAniMantisLayerRule& Rule : GetDefault<UAniMantisSettings>()->LayerRules)
		{
			const UClass* RuleClass = Rule.LayerClass.LoadSynchronous();
			if (!RuleClass || !Class.IsChildOf(RuleClass))
			{
				continue;
			}
			int32 Depth = 0;
			for (const UClass* Each = RuleClass; Each; Each = Each->GetSuperClass())
			{
				++Depth;
			}
			if (Depth > BestDepth)
			{
				Best = &Rule;
				BestDepth = Depth;
			}
		}
		return Best;
	}

	/** A property of Struct by name, or by the display name a Blueprint struct member is authored with. */
	FProperty* FindByName(const UStruct& Struct, const FString& Name)
	{
		for (TFieldIterator<FProperty> It(&Struct); It; ++It)
		{
			if (It->GetName() == Name || It->GetAuthoredName() == Name)
			{
				return *It;
			}
		}
		return nullptr;
	}

	/** The object at Path ("A.B", "A[2].B") from Container of type Struct; null when the path holds no object. */
	UObject* Resolve(const UStruct& Struct, const void* Container, const FString& Path)
	{
		TArray<FString> Segments;
		Path.ParseIntoArray(Segments, TEXT("."));
		const UStruct* Type = &Struct;
		const void* Data = Container;
		for (int32 Index = 0; Index < Segments.Num(); ++Index)
		{
			FString Name = Segments[Index];
			int32 Element = INDEX_NONE;
			if (int32 Open; Name.FindChar(TEXT('['), Open) && Name.EndsWith(TEXT("]")))
			{
				Element = FCString::Atoi(*Name.Mid(Open + 1));
				Name.LeftInline(Open);
			}
			const FProperty* Property = Type ? FindByName(*Type, Name) : nullptr;
			if (!Property)
			{
				return nullptr;
			}
			const void* Value = Property->ContainerPtrToValuePtr<void>(Data);
			if (Element != INDEX_NONE)
			{
				const FArrayProperty* Array = CastField<FArrayProperty>(Property);
				if (!Array)
				{
					return nullptr;
				}
				FScriptArrayHelper Helper(Array, Value);
				if (!Helper.IsValidIndex(Element))
				{
					return nullptr;
				}
				Property = Array->Inner;
				Value = Helper.GetRawPtr(Element);
			}
			const bool bLast = Index + 1 == Segments.Num();
			if (const FObjectPropertyBase* Object = CastField<FObjectPropertyBase>(Property); Object && bLast)
			{
				return Object->GetObjectPropertyValue(Value);
			}
			const FStructProperty* Inner = CastField<FStructProperty>(Property);
			if (!Inner || bLast)
			{
				return nullptr;
			}
			Type = Inner->Struct;
			// Value already points at the struct: the next segment reads inside it.
			Data = Value;
		}
		return nullptr;
	}

	/** A graph's definition through the shared compile cache (null when it does not compile). */
	FAniMantisDefinitionPtr DefinitionOf(const FString& GraphPath)
	{
		FAniMantisDiagnosticList Diagnostics;
		return UAniMantisGraphAsset::IsAssetPath(GraphPath)
			? UAniMantisGraphAsset::CompileCached(GraphPath, Diagnostics) : AniMantisCompiler::CompileFileCached(GraphPath, Diagnostics);
	}

	/** Resource ids a graph declares. */
	TSet<FName> ResourceIds(const FString& GraphPath)
	{
		TSet<FName> Ids;
		if (const FAniMantisDefinitionPtr Definition = DefinitionOf(GraphPath))
		{
			for (const FAniMantisResourceDesc& Resource : Definition->Resources)
			{
				Ids.Add(Resource.Id);
			}
		}
		return Ids;
	}
}

bool UAniMantisGraphComponent::LinkLayerClass(const TSubclassOf<UAnimInstance> Class)
{
	using namespace AniMantisLayerRulesPrivate;
	check(IsInGameThread());
	const FAniMantisLayerRule* Rule = Class ? FindRule(*Class.Get()) : nullptr;
	if (!Rule)
	{
		UE_LOG(LogAniMantis, Verbose, TEXT("AniMantis: no layer rule for %s"), *GetNameSafe(Class.Get()));
		return false;
	}
	const UObject* Defaults = Class->GetDefaultObject();
	bool bAll = true;
	for (const TPair<FName, FString>& Layer : Rule->Layers)
	{
		const TSet<FName> Ids = ResourceIds(Layer.Value);
		TMap<FName, UObject*> Resources;
		for (const TPair<FName, FString>& Resource : Rule->Resources)
		{
			if (UObject* Object = Ids.Contains(Resource.Key) ? Resolve(*Class.Get(), Defaults, Resource.Value) : nullptr)
			{
				Resources.Add(Resource.Key, Object);
			}
		}
		const bool bLinked = Resources.IsEmpty() ? LinkLayer(Layer.Key, Layer.Value) : LinkLayerWithResources(Layer.Key, Layer.Value, Resources);
		UE_LOG(LogAniMantis, Log, TEXT("AniMantis: %s links layer %s = %s (%d resources from its defaults)%s"), *Class->GetName(),
			*Layer.Key.ToString(), *Layer.Value, Resources.Num(), bLinked ? TEXT("") : TEXT(": FAILED"));
		if (bLinked)
		{
			LayerClassOwners.Add(Layer.Key, Class.Get());
		}
		bAll &= bLinked;
	}
	// Only a class whose layers all linked counts as linked (re-applied on adoption, the last linked class).
	LinkedLayerClasses.Remove(Class.Get());
	if (bAll)
	{
		LinkedLayerClasses.Add(Class.Get());
	}
	return bAll;
}

bool UAniMantisGraphComponent::UnlinkLayerClass(const TSubclassOf<UAnimInstance> Class)
{
	using namespace AniMantisLayerRulesPrivate;
	check(IsInGameThread());
	const FAniMantisLayerRule* Rule = Class ? FindRule(*Class.Get()) : nullptr;
	LinkedLayerClasses.Remove(Class.Get());
	if (!Rule)
	{
		return false;
	}
	bool bAll = true;
	for (const TPair<FName, FString>& Layer : Rule->Layers)
	{
		// Another class linked since, even with the same graph (rifle and shotgun share one): its link stays (
		// the graph path alone reset the other class's layer).
		const TWeakObjectPtr<UClass>* Owner = LayerClassOwners.Find(Layer.Key);
		if (Owner && Owner->Get() == Class.Get())
		{
			bAll &= ResetLayer(Layer.Key);
		}
	}
	return bAll;
}

UClass* UAniMantisGraphComponent::GetLastLinkedLayerClass() const
{
	for (int32 At = LinkedLayerClasses.Num() - 1; At >= 0; --At)
	{
		if (UClass* Class = LinkedLayerClasses[At].Get())
		{
			return Class;
		}
	}
	return nullptr;
}
