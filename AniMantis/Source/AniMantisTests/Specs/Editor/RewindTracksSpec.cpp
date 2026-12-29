// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_EDITOR && WITH_AUTOMATION_TESTS

#include "AniMantisGraphComponent.h"
#include "AniMantisRewindParse.h"
#include "CQTest.h"

/**
 * The Rewind Debugger tracks read the component's RewindTrace back from the object properties trace. This spec
 * encodes a filled FAniMantisTrace the way the engine's ObjectPropertyTrace does (each value's id is its index, its
 * parent points to the struct, array or map entry above it, names are "."-joined paths; arrays of structs repeat the
 * array's name for the element) and requires AniMantisRewind::ParseFrame to give back the machines, matchers and
 * node weights.
 */
namespace FAniMantisRewindTracksSpecPrivate
{
	struct FEncoder
	{
		TArray<FAniMantisTracedValue> Values;

		int32 Add(int32 Parent, const FString& Name, const FString& Value)
		{
			Values.Add({ Parent, Name, Value });
			return Values.Num() - 1;
		}

		void Encode(const FProperty* Property, const void* Container, int32 Parent, const FString& Path, const FString& Key)
		{
			if (const FArrayProperty* Array = CastField<FArrayProperty>(Property))
			{
				FScriptArrayHelper_InContainer Helper(Array, Container);
				const FString ArrayPath = Path + TEXT(".") + Property->GetName();
				const int32 Root = Add(Parent, ArrayPath, FString::Printf(TEXT("{Num = %d}"), Helper.Num()));
				for (int32 Index = 0; Index < Helper.Num(); ++Index)
				{
					EncodeValue(Array->Inner, Helper.GetRawPtr(Index), Root, ArrayPath, FString::Printf(TEXT("[%d]"), Index));
				}
			}
			else if (const FMapProperty* Map = CastField<FMapProperty>(Property))
			{
				FScriptMapHelper_InContainer Helper(Map, Container);
				const FString MapPath = Path + TEXT(".") + Property->GetName();
				const int32 Root = Add(Parent, MapPath, FString::Printf(TEXT("{Num = %d}"), Helper.Num()));
				for (FScriptMapHelper::FIterator It(Helper); It; ++It)
				{
					const FString EntryPath = MapPath + FString::Printf(TEXT(".[%d]"), It.GetLogicalIndex());
					const int32 Entry = Add(Root, EntryPath, TEXT("{...}"));
					EncodeValue(Map->KeyProp, Helper.GetPairPtr(It), Entry, EntryPath, Map->KeyProp->GetName(), true);
					EncodeValue(Map->ValueProp, Helper.GetPairPtr(It), Entry, EntryPath, Map->ValueProp->GetName(), true);
				}
			}
			else
			{
				EncodeValue(Property, Container, Parent, Path, Key, true);
			}
		}

		/** A struct opens a level (named by the property); anything else is a leaf named by its key. */
		void EncodeValue(const FProperty* Property, const void* Data, int32 Parent, const FString& Path, const FString& Key, bool bInContainer = false)
		{
			const void* Value = bInContainer ? Property->ContainerPtrToValuePtr<void>(Data) : Data;
			if (const FStructProperty* Struct = CastField<FStructProperty>(Property))
			{
				const FString StructPath = Path + TEXT(".") + Property->GetName();
				const int32 Root = Add(Parent, StructPath, TEXT("{...}"));
				for (TFieldIterator<FProperty> It(Struct->Struct); It; ++It)
				{
					Encode(*It, Value, Root, StructPath, It->GetName());
				}
				return;
			}
			FString Text;
			Property->ExportText_Direct(Text, Value, Value, nullptr, PPF_None);
			Add(Parent, Path + TEXT(".") + Key, Text);
		}
	};
}

TEST_CLASS_WITH_FLAGS(FAniMantisRewindTracksSpec, "AniMantis.Editor.RewindTracks",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(ATracedRewindTraceReadsBackItsMachinesMatchersAndWeights)
	{
		using namespace FAniMantisRewindTracksSpecPrivate;
		FAniMantisTrace Trace;
		Trace.UpdateSerial = 7;
		FAniMantisTraceMachine& Machine = Trace.Machines.AddDefaulted_GetRef();
		Machine.Machine = TEXT("Air");
		Machine.State = TEXT("FallLoop");
		Machine.StateWeight = 0.75f;
		FAniMantisTraceMatch& Match = Trace.Matches.AddDefaulted_GetRef();
		Match.Node = TEXT("MM");
		Match.Database = TEXT("PSD_Run_Stops");
		Match.Clip = TEXT("M_Neutral_Run_Stop_F_Lfoot");
		Match.Cost = 0.25f;
		Match.bContinuing = false;
		Trace.NodeWeights.Add(TEXT("Stride"), 0.5f);
		Trace.NodeWeights.Add(TEXT("Slot"), 1.0f);
		Trace.Inputs.Add(TEXT("Speed"), 480.f);

		// The component's other properties come first in a real update; the trace struct is one of them.
		FEncoder Encoder;
		Encoder.Add(INDEX_NONE, TEXT(".bPublishSnapshot"), TEXT("False"));
		const FStructProperty* Property = CastField<FStructProperty>(UAniMantisGraphComponent::StaticClass()->FindPropertyByName(TEXT("RewindTrace")));
		ASSERT_THAT(IsNotNull(Property));
		Encoder.EncodeValue(Property, &Trace, INDEX_NONE, FString(), Property->GetName());

		FAniMantisRewindFrame Frame;
		ASSERT_THAT(IsTrue(AniMantisRewind::ParseFrame(Encoder.Values, Frame)));
		ASSERT_THAT(AreEqual(1, Frame.Machines.Num()));
		ASSERT_THAT(AreEqual(FString(TEXT("Air")), Frame.Machines[0].Machine));
		ASSERT_THAT(AreEqual(FString(TEXT("FallLoop")), Frame.Machines[0].State));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Frame.Machines[0].StateWeight, 0.75f)));
		ASSERT_THAT(AreEqual(1, Frame.Matches.Num()));
		ASSERT_THAT(AreEqual(FString(TEXT("M_Neutral_Run_Stop_F_Lfoot")), Frame.Matches[0].Clip));
		ASSERT_THAT(AreEqual(FString(TEXT("PSD_Run_Stops")), Frame.Matches[0].Database));
		ASSERT_THAT(IsFalse(Frame.Matches[0].bContinuing));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Frame.Matches[0].Cost, 0.25f)));
		ASSERT_THAT(AreEqual(2, Frame.NodeWeights.Num()));
		ASSERT_THAT(IsTrue(FMath::IsNearlyEqual(Frame.NodeWeights.FindRef(TEXT("Stride")), 0.5f)));
	}

	TEST_METHOD(AnUpdateWithoutTheTraceIsNotAFrame)
	{
		FAniMantisRewindFrame Frame;
		const TArray<FAniMantisTracedValue> Values = { { INDEX_NONE, TEXT(".bPublishSnapshot"), TEXT("False") } };
		ASSERT_THAT(IsFalse(AniMantisRewind::ParseFrame(Values, Frame)));
	}
};

#endif
