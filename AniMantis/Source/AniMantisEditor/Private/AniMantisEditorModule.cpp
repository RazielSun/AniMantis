// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisRewindTracks.h"
#include "Features/IModularFeatures.h"
#include "Modules/ModuleManager.h"

/** Registers the AniMantis Rewind Debugger tracks. */
class FAniMantisEditorModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		IModularFeatures::Get().RegisterModularFeature(RewindDebugger::IRewindDebuggerTrackCreator::ModularFeatureName, &TrackCreator);
	}

	virtual void ShutdownModule() override
	{
		IModularFeatures::Get().UnregisterModularFeature(RewindDebugger::IRewindDebuggerTrackCreator::ModularFeatureName, &TrackCreator);
	}

private:
	AniMantisRewind::FTrackCreator TrackCreator;
};

IMPLEMENT_MODULE(FAniMantisEditorModule, AniMantisEditor)
