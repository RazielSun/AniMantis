// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Modules/ModuleInterface.h"
#include "Modules/ModuleManager.h"

#include "AniMantisConsole.h"
#include "Compiler/AniMantisCompiler.h"
#include "Compiler/AniMantisConditionCompiler.h"
#include "Compiler/AniMantisSourceReader.h"
#include "Features/IModularFeatures.h"
#include "AniMantisGraphAsset.h"
#include "GameDelegates.h"
#include "AniMantisLog.h"
#include "Runtime/AniMantisResolver.h"

DEFINE_LOG_CATEGORY(LogAniMantis);
DEFINE_STAT(STAT_AniMantis_Inputs);
DEFINE_STAT(STAT_AniMantis_Update);
DEFINE_STAT(STAT_AniMantis_Evaluate);
DEFINE_STAT(STAT_AniMantis_Instances);

class FAniMantisModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
#if !UE_BUILD_SHIPPING
		AniMantisConsole::Register(ConsoleCommands);
#endif
#if WITH_EDITOR
		CookHandle = FGameDelegates::Get().GetModifyCookDelegate().AddStatic(&UAniMantisGraphAsset::ModifyCook);
#endif
		// Cached definitions hold conditions compiled by whichever external compiler was registered then, and sources
		// read by whichever source reader owned the path.
		IModularFeatures& Features = IModularFeatures::Get();
		FeatureRegisteredHandle = Features.OnModularFeatureRegistered().AddStatic(&FAniMantisModule::OnFeatureChanged);
		FeatureUnregisteredHandle = Features.OnModularFeatureUnregistered().AddStatic(&FAniMantisModule::OnFeatureChanged);
	}

	static void OnFeatureChanged(const FName& Type, IModularFeature*)
	{
		if (Type == IAniMantisConditionCompiler::GetModularFeatureName() || Type == IAniMantisSourceReader::GetModularFeatureName())
		{
			AniMantisCompiler::ClearCache();
		}
	}

	virtual void ShutdownModule() override
	{
#if !UE_BUILD_SHIPPING
		AniMantisConsole::Unregister(ConsoleCommands);
#endif
#if WITH_EDITOR
		FGameDelegates::Get().GetModifyCookDelegate().Remove(CookHandle);
#endif
		// Before static destruction: the caches hold strong references to graph assets and resolved resources.
		UAniMantisGraphAsset::ReleaseCache();
		AniMantisResolver::ClearCache();
		// IModularFeatures is a function-local static: it outlives every module.
		IModularFeatures::Get().OnModularFeatureRegistered().Remove(FeatureRegisteredHandle);
		IModularFeatures::Get().OnModularFeatureUnregistered().Remove(FeatureUnregisteredHandle);
	}

private:
	FDelegateHandle FeatureRegisteredHandle;
	FDelegateHandle FeatureUnregisteredHandle;
#if WITH_EDITOR
	FDelegateHandle CookHandle;
#endif
#if !UE_BUILD_SHIPPING
	TArray<IConsoleObject*> ConsoleCommands;
#endif
};

IMPLEMENT_MODULE(FAniMantisModule, AniMantis)
