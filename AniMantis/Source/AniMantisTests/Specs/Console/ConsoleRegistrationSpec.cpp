// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Misc/AutomationTest.h"
#if WITH_AUTOMATION_TESTS && !UE_BUILD_SHIPPING
#include "CQTest.h"
#include "HAL/IConsoleManager.h"

TEST_CLASS_WITH_FLAGS(FAniMantisConsoleRegistrationSpec, "AniMantis.Console.Registration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)
{
	TEST_METHOD(CommandsAreRegistered)
	{
		for (const TCHAR* Name : {TEXT("AniMantis.Use"), TEXT("AniMantis.Reload"), TEXT("AniMantis.Off"), TEXT("AniMantis.Dump")})
		{
			ASSERT_THAT(IsNotNull(IConsoleManager::Get().FindConsoleObject(Name)));
		}
	}
};

#endif
