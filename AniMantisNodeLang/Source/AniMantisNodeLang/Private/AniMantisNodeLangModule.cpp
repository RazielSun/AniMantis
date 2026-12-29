// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisNodeLang.h"

#include "Features/IModularFeatures.h"
#include "Modules/ModuleManager.h"

class FAniMantisNodeLangModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		// AniMantis clears its compile cache when either feature changes, so graphs compiled before this module loaded
		// (they could not read .ng) are compiled again on next use.
		IModularFeatures::Get().RegisterModularFeature(IAniMantisSourceReader::GetModularFeatureName(), &Reader);
		IModularFeatures::Get().RegisterModularFeature(IAniMantisConditionCompiler::GetModularFeatureName(), &Conditions);
	}

	virtual void ShutdownModule() override
	{
		IModularFeatures::Get().UnregisterModularFeature(IAniMantisConditionCompiler::GetModularFeatureName(), &Conditions);
		IModularFeatures::Get().UnregisterModularFeature(IAniMantisSourceReader::GetModularFeatureName(), &Reader);
	}

private:
	AniMantisNodeLang::FReader Reader;
	AniMantisNodeLang::FConditionCompiler Conditions;
};

IMPLEMENT_MODULE(FAniMantisNodeLangModule, AniMantisNodeLang)
