// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"

#if !UE_BUILD_SHIPPING

class IConsoleObject;

/** Development-only AniMantis.Use/Reload/Off/Dump commands. */
namespace AniMantisConsole
{
	void Register(TArray<IConsoleObject*>& OutCommands);
	void Unregister(TArray<IConsoleObject*>& Commands);
}

#endif // !UE_BUILD_SHIPPING
