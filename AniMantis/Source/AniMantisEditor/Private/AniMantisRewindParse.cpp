// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisRewindParse.h"

namespace AniMantisRewindPrivate
{
	FString Leaf(const FString& Path)
	{
		int32 Dot = INDEX_NONE;
		return Path.FindLastChar(TEXT('.'), Dot) ? Path.Mid(Dot + 1) : Path;
	}
}

bool AniMantisRewind::ParseFrame(TConstArrayView<FAniMantisTracedValue> Values, FAniMantisRewindFrame& Out)
{
	using namespace AniMantisRewindPrivate;
	// Children by parent index: the trace writes each property's id as its index in the update and points to its parent.
	TArray<TArray<int32>> Children;
	Children.SetNum(Values.Num());
	int32 Root = INDEX_NONE;
	for (int32 Index = 0; Index < Values.Num(); ++Index)
	{
		const int32 Parent = Values[Index].ParentId;
		if (Parent >= 0 && Parent < Values.Num() && Parent != Index)
		{
			Children[Parent].Add(Index);
		}
		else if (Root == INDEX_NONE && Leaf(Values[Index].Name) == TEXT("RewindTrace"))
		{
			Root = Index;
		}
	}
	if (Root == INDEX_NONE)
	{
		return false;
	}
	auto ChildNamed = [&](int32 Parent, const TCHAR* Name)
	{
		for (const int32 Child : Children[Parent])
		{
			if (Leaf(Values[Child].Name) == Name) { return Child; }
		}
		return int32(INDEX_NONE);
	};
	auto Fields = [&](int32 Element)
	{
		TMap<FString, FString> Out;
		for (const int32 Child : Children[Element]) { Out.Add(Leaf(Values[Child].Name), Values[Child].Value); }
		return Out;
	};
	auto IsTrue = [](const FString* Text) { return Text && (Text->Equals(TEXT("True"), ESearchCase::IgnoreCase) || *Text == TEXT("1")); };
	if (const int32 Machines = ChildNamed(Root, TEXT("Machines")); Machines != INDEX_NONE)
	{
		for (const int32 Element : Children[Machines])
		{
			const TMap<FString, FString> F = Fields(Element);
			FAniMantisRewindFrame::FMachine& M = Out.Machines.AddDefaulted_GetRef();
			M.Machine = F.FindRef(TEXT("Machine"));
			M.State = F.FindRef(TEXT("State"));
			M.StateWeight = FCString::Atof(*F.FindRef(TEXT("StateWeight")));
		}
	}
	if (const int32 Matches = ChildNamed(Root, TEXT("Matches")); Matches != INDEX_NONE)
	{
		for (const int32 Element : Children[Matches])
		{
			const TMap<FString, FString> F = Fields(Element);
			FAniMantisRewindFrame::FMatch& M = Out.Matches.AddDefaulted_GetRef();
			M.Node = F.FindRef(TEXT("Node"));
			M.Database = F.FindRef(TEXT("Database"));
			M.Clip = F.FindRef(TEXT("Clip"));
			M.Cost = FCString::Atof(*F.FindRef(TEXT("Cost")));
			M.bContinuing = IsTrue(F.Find(TEXT("bContinuing")));
		}
	}
	if (const int32 Weights = ChildNamed(Root, TEXT("NodeWeights")); Weights != INDEX_NONE)
	{
		// A map entry holds its key, then its value.
		for (const int32 Entry : Children[Weights])
		{
			if (Children[Entry].Num() >= 2)
			{
				Out.NodeWeights.Add(Values[Children[Entry][0]].Value, FCString::Atof(*Values[Children[Entry][1]].Value));
			}
		}
	}
	return true;
}
