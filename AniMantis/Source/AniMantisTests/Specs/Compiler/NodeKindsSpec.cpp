// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "CQTest.h"
#include "Compiler/AniMantisNodeKinds.h"
#include "UObject/Class.h"
#include "UObject/UObjectGlobals.h"

/*
 * Metaspec: the node kind table (AniMantisNodeKinds) has one well-formed row per EAniMantisNodeKind,
 * and every kind is either an AniMantis node or names the stock struct the garbage collector sees it through - the
 * class of bug where a new kind's UControlRig (or clip) references were invisible to GC.
 */
TEST_CLASS_WITH_FLAGS(FAniMantisNodeKindsSpec, "AniMantis.Compiler.NodeKinds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(OneRowPerKindInEnumOrder)
	{
		const TConstArrayView<FAniMantisNodeKindInfo> Rows = AniMantisNodeKinds::All();
		ASSERT_THAT(AreEqual(AniMantisNodeKinds::Count, Rows.Num()));
		TSet<FString> Elements;
		for (int32 Index = 0; Index < Rows.Num(); ++Index)
		{
			const FAniMantisNodeKindInfo& Row = Rows[Index];
			ASSERT_THAT(AreEqual(Index, static_cast<int32>(Row.Kind), Row.Element));
			ASSERT_THAT(IsTrue(Row.Element != nullptr && *Row.Element != 0));
			bool bDuplicate = false;
			Elements.Add(Row.Element, &bDuplicate);
			ASSERT_THAT(IsFalse(bDuplicate, Row.Element));
			ASSERT_THAT(IsTrue(AniMantisNodeKinds::FindElement(Row.Element) == &Row, Row.Element));
			ASSERT_THAT(IsTrue(Row.FormatVersion == 1 || Row.FormatVersion == 2, Row.Element));
		}
		ASSERT_THAT(IsNull(AniMantisNodeKinds::FindElement(TEXT("Sequence")), TEXT("element names are exact-case")));
	}

	/** Every stock struct a row names exists in this engine (a rename would leave the node's references to the GC unseen). */
	TEST_METHOD(EveryStockStructResolves)
	{
		int32 Stock = 0;
		for (const FAniMantisNodeKindInfo& Row : AniMantisNodeKinds::All())
		{
			if (!Row.StockStruct)
			{
				continue;
			}
			++Stock;
			const UScriptStruct* Struct = FindObject<UScriptStruct>(nullptr, Row.StockStruct);
			ASSERT_THAT(IsNotNull(Struct, *FString::Printf(TEXT("<%s>: %s"), Row.Element, Row.StockStruct)));
		}
		AddInfo(FString::Printf(TEXT("%d of %d kinds build a stock node"), Stock, AniMantisNodeKinds::Count));
		// The asset players are stock players (their clips must be seen by the GC).
		for (const FAniMantisNodeKindInfo& Row : AniMantisNodeKinds::All())
		{
			ASSERT_THAT(IsTrue(!Row.bAssetPlayer || Row.StockStruct != nullptr, Row.Element));
		}
	}
};
#endif
