// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "AniMantisRewindTracks.h"

#include "AniMantisGraphComponent.h"
#include "IGameplayProvider.h"
#include "IRewindDebugger.h"
#include "TraceServices/Model/AnalysisSession.h"
#include "Common/ProviderLock.h"

#define LOCTEXT_NAMESPACE "AniMantisRewind"

namespace AniMantisRewind
{
	FLinearColor ColorOf(const FString& Text)
	{
		FRandomStream Stream(GetTypeHash(Text));
		return FLinearColor::MakeFromHSV8(static_cast<uint8>(Stream.FRand() * 255.f), 128, 160);
	}

	void ReadFrames(uint64 ObjectId, double TraceStart, double TraceEnd, TArray<FAniMantisRewindFrame>& Out)
	{
		Out.Reset();
		const TraceServices::IAnalysisSession* Session = IRewindDebugger::Instance()->GetAnalysisSession();
		const IGameplayProvider* Provider = Session ? Session->ReadProvider<IGameplayProvider>("GameplayProvider") : nullptr;
		if (!Provider)
		{
			return;
		}
		TraceServices::FProviderReadScopeLock Lock(*Provider);
		Provider->ReadObjectPropertiesTimeline(ObjectId, [&](const IGameplayProvider::ObjectPropertiesTimeline& Timeline)
		{
			Timeline.EnumerateEvents(TraceStart, TraceEnd, [&](double, double, uint32, const FObjectPropertiesMessage& Message)
			{
				TArray<FAniMantisTracedValue> Values;
				Provider->ReadObjectPropertiesStorage(ObjectId, Message, [&](const TConstArrayView<FObjectPropertyValue>& Storage)
				{
					Values.Reserve(Storage.Num());
					for (const FObjectPropertyValue& Value : Storage)
					{
						Values.Add({ Value.ParentId, Provider->GetPropertyName(Value.NameId), Value.Value ? Value.Value : TEXT("") });
					}
				});
				FAniMantisRewindFrame Frame;
				if (ParseFrame(Values, Frame))
				{
					Frame.Time = Message.ElapsedTime;
					Out.Add(MoveTemp(Frame));
				}
				return TraceServices::EEventEnumerate::Continue;
			});
		});
	}

	FSegmentTrack::FSegmentTrack(uint64 InObjectId, EKind InKind, const FString& InId, TSharedRef<FFrames> InFrames)
		: ObjectId(InObjectId), Kind(InKind), Id(InId), Frames(InFrames)
	{
		Name = FText::FromString((Kind == EKind::Machine ? TEXT("machine ") : TEXT("matcher ")) + Id);
		Icon = FSlateIcon("EditorStyle", "Sequencer.Tracks.Event", "Sequencer.Tracks.Event");
		EventData = MakeShared<SEventTimelineView::FTimelineEventData>();
	}

	void FSegmentTrack::Rebuild()
	{
		EventData->EventWindows.Reset();
		EventData->EventPoints.Reset();
		FString Current;
		double Start = 0.0, Last = 0.0;
		auto Close = [&]()
		{
			if (!Current.IsEmpty())
			{
				EventData->EventWindows.Add({ Start, Last, FText::FromString(Current), FText::FromString(Current), ColorOf(Current) });
			}
		};
		for (const FAniMantisRewindFrame& Frame : Frames->Frames)
		{
			FString Label;
			if (Kind == EKind::Machine)
			{
				const FAniMantisRewindFrame::FMachine* M = Frame.Machines.FindByPredicate([this](const auto& X) { return X.Machine == Id; });
				Label = M ? M->State : FString();
			}
			else if (const FAniMantisRewindFrame::FMatch* M = Frame.Matches.FindByPredicate([this](const auto& X) { return X.Node == Id; }))
			{
				Label = M->Clip;
				if (!M->bContinuing)
				{
					EventData->EventPoints.Add({ Frame.Time, LOCTEXT("Pick", "search"),
						FText::FromString(FString::Printf(TEXT("%s from %s, cost %.3f"), *M->Clip, *M->Database, M->Cost)), FLinearColor::White });
				}
			}
			if (Label != Current)
			{
				Close();
				Current = Label;
				Start = Frame.Time;
			}
			Last = Frame.Time;
		}
		Close();
	}

	TSharedPtr<SWidget> FSegmentTrack::GetTimelineViewInternal()
	{
		return SNew(SEventTimelineView)
			.ViewRange_Lambda([]() { return IRewindDebugger::Instance()->GetCurrentViewRange(); })
			.EventData_Raw(this, &FSegmentTrack::GetEventData);
	}

	FWeightTrack::FWeightTrack(uint64 InObjectId, const FString& InNode, TSharedRef<FFrames> InFrames)
		: ObjectId(InObjectId), Node(InNode), Frames(InFrames)
	{
		Icon = FSlateIcon("EditorStyle", "Sequencer.Tracks.Event", "Sequencer.Tracks.Event");
		CurveData = MakeShared<SCurveTimelineView::FTimelineCurveData>();
	}

	void FWeightTrack::Rebuild()
	{
		CurveData->Points.Reset();
		for (const FAniMantisRewindFrame& Frame : Frames->Frames)
		{
			if (const float* Weight = Frame.NodeWeights.Find(Node))
			{
				CurveData->Points.Add({ Frame.Time, *Weight });
			}
		}
	}

	TSharedPtr<SWidget> FWeightTrack::GetTimelineViewInternal()
	{
		return SNew(SCurveTimelineView)
			.FillColor(ColorOf(Node))
			.CurveColor(ColorOf(Node) * 0.5f)
			.RenderFill(false)
			.ViewRange_Lambda([]() { return IRewindDebugger::Instance()->GetCurrentViewRange(); })
			.CurveData_Raw(this, &FWeightTrack::GetCurveData);
	}

	FGraphTrack::FGraphTrack(uint64 InObjectId) : ObjectId(InObjectId), Frames(MakeShared<FFrames>())
	{
		Icon = FSlateIcon("EditorStyle", "Sequencer.Tracks.Event", "Sequencer.Tracks.Event");
	}

	bool FGraphTrack::UpdateInternal()
	{
		// Re-read the trace every few refreshes, as the stock property tracks do.
		if (++UpdateCounter < 10 && !Children.IsEmpty())
		{
			return false;
		}
		UpdateCounter = 0;
		const TRange<double> Range = IRewindDebugger::Instance()->GetCurrentTraceRange();
		ReadFrames(ObjectId, Range.GetLowerBoundValue(), Range.GetUpperBoundValue(), Frames->Frames);

		TArray<FString> Machines, Matchers, Weights;
		TMap<FString, TPair<float, float>> WeightRange;
		for (const FAniMantisRewindFrame& Frame : Frames->Frames)
		{
			for (const auto& M : Frame.Machines) { Machines.AddUnique(M.Machine); }
			for (const auto& M : Frame.Matches) { Matchers.AddUnique(M.Node); }
			for (const auto& W : Frame.NodeWeights)
			{
				TPair<float, float>& R = WeightRange.FindOrAdd(W.Key, { W.Value, W.Value });
				R.Key = FMath::Min(R.Key, W.Value);
				R.Value = FMath::Max(R.Value, W.Value);
			}
		}
		// Only nodes whose weight moves in view: the rest are always 1 or 0 and would bury the ones that blend.
		for (const auto& R : WeightRange) { if (R.Value.Value - R.Value.Key > 0.01f) { Weights.Add(R.Key); } }
		Weights.Sort();

		Segments.Reset();
		WeightTracks.Reset();
		for (const FString& Machine : Machines) { Segments.Add(MakeShared<FSegmentTrack>(ObjectId, FSegmentTrack::EKind::Machine, Machine, Frames)); }
		for (const FString& Matcher : Matchers) { Segments.Add(MakeShared<FSegmentTrack>(ObjectId, FSegmentTrack::EKind::Matcher, Matcher, Frames)); }
		for (const FString& Node : Weights) { WeightTracks.Add(MakeShared<FWeightTrack>(ObjectId, Node, Frames)); }
		const int32 Before = Children.Num();
		Children.Reset();
		for (const TSharedPtr<FSegmentTrack>& Segment : Segments) { Segment->Rebuild(); Children.Add(Segment); }
		for (const TSharedPtr<FWeightTrack>& Weight : WeightTracks) { Weight->Rebuild(); Children.Add(Weight); }
		const bool bChanged = Before != Children.Num();
		return bChanged;
	}

	TConstArrayView<TSharedPtr<RewindDebugger::FRewindDebuggerTrack>> FGraphTrack::GetChildrenInternal(TArray<TSharedPtr<RewindDebugger::FRewindDebuggerTrack>>&) const
	{
		return Children;
	}

	FName FTrackCreator::GetTargetTypeNameInternal() const { return UAniMantisGraphComponent::StaticClass()->GetFName(); }
	FName FTrackCreator::GetNameInternal() const { return "AniMantis"; }

	void FTrackCreator::GetTrackTypesInternal(TArray<RewindDebugger::FRewindDebuggerTrackType>& Types) const
	{
		Types.Add({ "AniMantis", LOCTEXT("TrackType", "AniMantis") });
	}

	TSharedPtr<RewindDebugger::FRewindDebuggerTrack> FTrackCreator::CreateTrackInternal(const RewindDebugger::FObjectId& InObjectId) const
	{
		return MakeShared<FGraphTrack>(InObjectId.GetMainId());
	}

	bool FTrackCreator::HasDebugInfoInternal(const RewindDebugger::FObjectId& InObjectId) const
	{
		const TraceServices::IAnalysisSession* Session = IRewindDebugger::Instance()->GetAnalysisSession();
		const IGameplayProvider* Provider = Session ? Session->ReadProvider<IGameplayProvider>("GameplayProvider") : nullptr;
		bool bHas = false;
		if (Provider)
		{
			TraceServices::FProviderReadScopeLock Lock(*Provider);
			Provider->ReadObjectPropertiesTimeline(InObjectId.GetMainId(), [&bHas](const IGameplayProvider::ObjectPropertiesTimeline&) { bHas = true; });
		}
		return bHas;
	}
}

#undef LOCTEXT_NAMESPACE
