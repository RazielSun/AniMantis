// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Animation/AnimBlueprint.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "AnimStateNodeBase.h"
#include "AnimStateTransitionNode.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraphUtilities.h"
#include "Engine/Blueprint.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/UObjectHash.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogAniMantisExport, Log, All);

/**
 * AniMantis.ExportAnimBlueprint: an AnimBlueprint as text, the reading material for porting it to an AniMantis graph.
 * Per AnimBlueprint a folder with
 *  - _summary.txt: parent class, interfaces (anim layer interfaces), template / target skeleton, variables, and the
 *    class defaults that differ from the parent class's (a layer class's child is often only these: its clips);
 *  - one .t3d per graph (AnimGraph, state machines, states, transition rules, layer and thread-safe functions, event
 *    graph): the nodes as the editor copies them (every node's settings and pin links).
 */
namespace AniMantisAnimBlueprintExport
{
	FString FileNameOf(const FString& GraphPath)
	{
		FString Name = GraphPath;
		for (TCHAR& Char : Name)
		{
			if (!FChar::IsAlnum(Char) && Char != TEXT('_') && Char != TEXT('-'))
			{
				Char = TEXT('_');
			}
		}
		return Name.Right(180) + TEXT(".t3d");
	}

	/** The graph's path below the blueprint (outer chain of graphs and nodes), e.g. AnimGraph.Locomotion.Idle. */
	FString GraphPathOf(const UEdGraph& Graph, const UObject& Blueprint)
	{
		TArray<FString> Parts;
		for (const UObject* Object = &Graph; Object && Object != &Blueprint; Object = Object->GetOuter())
		{
			const UEdGraph* Each = Cast<UEdGraph>(Object);
			if (!Each)
			{
				continue;
			}
			// A transition rule graph is named "Transition" whatever its states: name it by them.
			const UAnimStateTransitionNode* Transition = Cast<UAnimStateTransitionNode>(Each->GetOuter());
			const UAnimStateNodeBase* From = Transition ? Transition->GetPreviousState() : nullptr;
			const UAnimStateNodeBase* To = Transition ? Transition->GetNextState() : nullptr;
			Parts.Insert(From && To ? FString::Printf(TEXT("Transition_%s_to_%s"), *From->GetStateName(), *To->GetStateName()) : Each->GetName(), 0);
		}
		return FString::Join(Parts, TEXT("."));
	}

	FString PropertyValue(const FProperty& Property, const void* Container)
	{
		FString Value;
		Property.ExportTextItem_Direct(Value, Property.ContainerPtrToValuePtr<void>(Container), nullptr, nullptr, PPF_None);
		return Value;
	}

	void Summary(const UBlueprint& Blueprint, TArray<FString>& Lines)
	{
		const UAnimBlueprint* Anim = Cast<UAnimBlueprint>(&Blueprint);
		Lines.Add(FString::Printf(TEXT("%s %s"), Anim ? TEXT("AnimBlueprint") : TEXT("Blueprint"), *Blueprint.GetPathName()));
		Lines.Add(FString::Printf(TEXT("Parent %s"), Blueprint.ParentClass ? *Blueprint.ParentClass->GetPathName() : TEXT("none")));
		if (Anim)
		{
			Lines.Add(FString::Printf(TEXT("TargetSkeleton %s"), Anim->TargetSkeleton ? *Anim->TargetSkeleton->GetPathName() : TEXT("none (template)")));
		}
		for (const FBPInterfaceDescription& Interface : Blueprint.ImplementedInterfaces)
		{
			Lines.Add(FString::Printf(TEXT("Interface %s"), Interface.Interface ? *Interface.Interface->GetPathName() : TEXT("?")));
		}
		Lines.Add(TEXT(""));
		Lines.Add(TEXT("== Variables (name: type = default)"));
		const UClass* Generated = Blueprint.GeneratedClass;
		const UObject* Defaults = Generated ? Generated->GetDefaultObject() : nullptr;
		for (const FBPVariableDescription& Variable : Blueprint.NewVariables)
		{
			const FProperty* Property = Generated ? Generated->FindPropertyByName(Variable.VarName) : nullptr;
			Lines.Add(FString::Printf(TEXT("%s: %s = %s"), *Variable.VarName.ToString(), *Variable.VarType.PinCategory.ToString(),
				Property && Defaults ? *PropertyValue(*Property, Defaults) : *Variable.DefaultValue));
		}
		Lines.Add(TEXT(""));
		Lines.Add(TEXT("== Class defaults that differ from the parent class"));
		const UClass* Super = Generated ? Generated->GetSuperClass() : nullptr;
		const UObject* SuperDefaults = Super ? Super->GetDefaultObject() : nullptr;
		if (Defaults && SuperDefaults)
		{
			for (TFieldIterator<FProperty> It(Super); It; ++It)
			{
				const FProperty& Property = **It;
				if (!Property.HasAnyPropertyFlags(CPF_Transient) && !Property.Identical_InContainer(Defaults, SuperDefaults))
				{
					Lines.Add(FString::Printf(TEXT("%s = %s"), *Property.GetName(), *PropertyValue(Property, Defaults)));
				}
			}
		}
		Lines.Add(TEXT(""));
		Lines.Add(TEXT("== Graphs (nodes)"));
	}

	int32 Export(UBlueprint& Blueprint, const FString& OutRoot)
	{
		const FString Folder = OutRoot / Blueprint.GetName();
		IFileManager::Get().DeleteDirectory(*Folder, false, true);
		TArray<FString> Lines;
		Summary(Blueprint, Lines);
		TArray<UEdGraph*> Graphs;
		Blueprint.GetAllGraphs(Graphs);
		int32 Written = 0;
		TSet<FString> Used;
		for (const UEdGraph* Graph : Graphs)
		{
			if (!Graph)
			{
				continue;
			}
			FString Path = GraphPathOf(*Graph, Blueprint);
			for (int32 Suffix = 2; Used.Contains(FileNameOf(Path)); ++Suffix)
			{
				Path = GraphPathOf(*Graph, Blueprint) + FString::Printf(TEXT("_%d"), Suffix);
			}
			Used.Add(FileNameOf(Path));
			TSet<UObject*> Nodes;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node)
				{
					Nodes.Add(Node);
				}
			}
			Lines.Add(FString::Printf(TEXT("%s (%d) -> %s"), *Path, Nodes.Num(), *FileNameOf(Path)));
			FString Text;
			FEdGraphUtilities::ExportNodesToText(Nodes, Text);
			Written += FFileHelper::SaveStringToFile(Text, *(Folder / FileNameOf(Path)), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ? 1 : 0;
		}
		FFileHelper::SaveStringToFile(FString::Join(Lines, TEXT("\n")) + TEXT("\n"), *(Folder / TEXT("_summary.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		UE_LOG(LogAniMantisExport, Display, TEXT("ExportAnimBlueprint %s: %d graphs -> %s"), *Blueprint.GetPathName(), Written, *Folder);
		return Written;
	}

	/** Arguments: object paths, or folders ending in '/' (every AnimBlueprint below), and out=<dir>. */
	void Command(const TArray<FString>& Args)
	{
		FString OutRoot = FPaths::ProjectSavedDir() / TEXT("AniMantis/AnimBlueprints");
		TArray<FString> Paths;
		for (const FString& Arg : Args)
		{
			if (Arg.StartsWith(TEXT("out=")))
			{
				OutRoot = Arg.Mid(4);
				continue;
			}
			if (!Arg.EndsWith(TEXT("/")))
			{
				Paths.Add(Arg);
				continue;
			}
			IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
			Registry.SearchAllAssets(true);
			FARFilter Filter;
			Filter.PackagePaths.Add(FName(*Arg.LeftChop(1)));
			Filter.bRecursivePaths = true;
			Filter.ClassPaths.Add(UAnimBlueprint::StaticClass()->GetClassPathName());
			TArray<FAssetData> Assets;
			Registry.GetAssets(Filter, Assets);
			for (const FAssetData& Asset : Assets)
			{
				Paths.Add(Asset.GetObjectPathString());
			}
		}
		if (Paths.IsEmpty())
		{
			UE_LOG(LogAniMantisExport, Warning, TEXT("AniMantis.ExportAnimBlueprint <object path | /Game/folder/ ...> [out=<dir>]"));
			return;
		}
		OutRoot = FPaths::ConvertRelativePathToFull(OutRoot);
		int32 Done = 0;
		for (const FString& Path : Paths)
		{
			// Any Blueprint (a character, a component that drives the AnimBlueprint), not only AnimBlueprints.
			if (UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Path))
			{
				Export(*Blueprint, OutRoot);
				++Done;
			}
			else
			{
				UE_LOG(LogAniMantisExport, Warning, TEXT("ExportAnimBlueprint: %s is not a Blueprint"), *Path);
			}
		}
		UE_LOG(LogAniMantisExport, Display, TEXT("ExportAnimBlueprint: %d of %d exported under %s"), Done, Paths.Num(), *OutRoot);
	}

	/** AniMantis.ExportObject: every property of an asset (and of the objects it owns) as text. Chooser tables, pose search
	 *  databases and schemas: what an AnimBlueprint's functions select from. */
	void ExportObjectCommand(const TArray<FString>& Args)
	{
		FString OutRoot = FPaths::ProjectSavedDir() / TEXT("AniMantis/Objects");
		for (const FString& Arg : Args)
		{
			if (Arg.StartsWith(TEXT("out=")))
			{
				OutRoot = Arg.Mid(4);
			}
		}
		OutRoot = FPaths::ConvertRelativePathToFull(OutRoot);
		int32 Done = 0;
		for (const FString& Arg : Args)
		{
			if (Arg.StartsWith(TEXT("out=")))
			{
				continue;
			}
			UObject* Object = LoadObject<UObject>(nullptr, *Arg);
			if (!Object)
			{
				UE_LOG(LogAniMantisExport, Warning, TEXT("ExportObject: %s does not load"), *Arg);
				continue;
			}
			TArray<FString> Lines;
			TArray<UObject*> Objects = {Object};
			ForEachObjectWithOuter(Object, [&Objects](UObject* Inner) { Objects.Add(Inner); });
			for (const UObject* Each : Objects)
			{
				Lines.Add(FString::Printf(TEXT("== %s (%s)"), *Each->GetPathName(), *Each->GetClass()->GetName()));
				for (TFieldIterator<FProperty> It(Each->GetClass()); It; ++It)
				{
					if (!It->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated))
					{
						Lines.Add(FString::Printf(TEXT("%s = %s"), *It->GetName(), *PropertyValue(**It, Each)));
					}
				}
			}
			const FString File = OutRoot / (Object->GetName() + TEXT(".txt"));
			FFileHelper::SaveStringToFile(FString::Join(Lines, TEXT("\n")) + TEXT("\n"), *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
			UE_LOG(LogAniMantisExport, Display, TEXT("ExportObject %s: %d objects -> %s"), *Object->GetPathName(), Objects.Num(), *File);
			++Done;
		}
	}

	FAutoConsoleCommand GObjectCommand(TEXT("AniMantis.ExportObject"),
		TEXT("<object path ...> [out=<dir>]: every property of the assets and their subobjects as text (chooser tables, databases; "
			"default Saved/AniMantis/Objects)."),
		FConsoleCommandWithArgsDelegate::CreateStatic(&ExportObjectCommand));

	FAutoConsoleCommand GCommand(TEXT("AniMantis.ExportAnimBlueprint"),
		TEXT("<object path | /Game/folder/ ...> [out=<dir>]: AnimBlueprints as text for porting (summary + one .t3d per graph; "
			"default Saved/AniMantis/AnimBlueprints)."),
		FConsoleCommandWithArgsDelegate::CreateStatic(&Command));
}
