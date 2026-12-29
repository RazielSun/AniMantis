// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS

#include "CQTest.h"
#include "Compiler/AniMantisNodeKinds.h"
#include "Dom/JsonObject.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

/**
 * The VS Code graph profile (Tools/vscode-animantis/animantis.profile.json) must say something about every source
 * element AniMantis knows: styled (`types`), hidden (`hide`), drawn inside another box (`inline`, plus a style) or
 * deliberately plain (`generic`). A new node kind without a decision fails here instead of drifting silently
 * The profile is presentation data owned by this bridge; AniMantis core only exports its vocabulary.
 */
TEST_CLASS_WITH_FLAGS(FAniMantisNodeLangProfileSpec, "AniMantisNodeLang.Profile",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TSharedPtr<FJsonObject> Profile;

	BEFORE_EACH()
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AniMantisNodeLang"));
		ASSERT_THAT(IsTrue(Plugin.IsValid()));
		const FString Path = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Tools/vscode-animantis/animantis.profile.json"));
		FString Text;
		ASSERT_THAT(IsTrue(FFileHelper::LoadFileToString(Text, *Path)));
		ASSERT_THAT(IsTrue(FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Profile) && Profile.IsValid()));
	}

	TSet<FString> Names(const TCHAR* Field) const
	{
		TSet<FString> Out;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Profile->TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values) Out.Add(Value->AsString());
		}
		return Out;
	}

	TEST_METHOD(EveryElementHasExactlyOneDecision)
	{
		const TSet<FString> Hidden = Names(TEXT("hide"));
		const TSet<FString> Generic = Names(TEXT("generic"));
		TSet<FString> Styled;
		const TSharedPtr<FJsonObject>* Types = nullptr;
		ASSERT_THAT(IsTrue(Profile->TryGetObjectField(TEXT("types"), Types)));
		for (const auto& Entry : (*Types)->Values) Styled.Add(FString(Entry.Key));

		TArray<FString> Missing, Twice;
		for (const FString& Element : AniMantisNodeKinds::SourceElements())
		{
			const int32 Decisions = int32(Hidden.Contains(Element)) + int32(Generic.Contains(Element)) + int32(Styled.Contains(Element));
			if (Decisions == 0) Missing.Add(Element);
			if (Decisions > 1) Twice.Add(Element);
		}
		if (Missing.Num() > 0) AddError(FString::Printf(TEXT("no decision in animantis.profile.json for: %s"), *FString::Join(Missing, TEXT(", "))));
		if (Twice.Num() > 0) AddError(FString::Printf(TEXT("more than one decision for: %s"), *FString::Join(Twice, TEXT(", "))));
	}

	TEST_METHOD(EveryNodeKindIsCovered)
	{
		// The node table and the vocabulary must agree, or the check above would miss a kind.
		const TArray<FString> Elements = AniMantisNodeKinds::SourceElements();
		for (const FAniMantisNodeKindInfo& Row : AniMantisNodeKinds::All())
		{
			ASSERT_THAT(IsTrue(Elements.Contains(FString(Row.Element))));
		}
	}

	TEST_METHOD(ProfileNamesAreRealElements)
	{
		// A name the compiler does not know is a typo or a removed kind (stale style).
		const TArray<FString> Elements = AniMantisNodeKinds::SourceElements();
		TArray<FString> Unknown;
		for (const TCHAR* Field : { TEXT("hide"), TEXT("inline"), TEXT("generic") })
		{
			for (const FString& Name : Names(Field)) if (!Elements.Contains(Name)) Unknown.Add(Name);
		}
		const TSharedPtr<FJsonObject>* Types = nullptr;
		if (Profile->TryGetObjectField(TEXT("types"), Types))
		{
			for (const auto& Entry : (*Types)->Values) if (!Elements.Contains(FString(Entry.Key))) Unknown.Add(FString(Entry.Key));
		}
		if (Unknown.Num() > 0) AddError(FString::Printf(TEXT("profile names no AniMantis element: %s"), *FString::Join(Unknown, TEXT(", "))));
	}
};
#endif
