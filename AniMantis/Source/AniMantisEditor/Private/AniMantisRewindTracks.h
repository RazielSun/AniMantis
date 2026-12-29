// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "AniMantisRewindParse.h"
#include "IRewindDebuggerTrackCreator.h"
#include "RewindDebuggerTrack.h"
#include "SCurveTimelineView.h"
#include "SEventTimelineView.h"
#include "Textures/SlateIcon.h"

namespace AniMantisRewind
{
	/** The frames of one component in the view, read once per refresh and shared by its child tracks. */
	struct FFrames
	{
		TArray<FAniMantisRewindFrame> Frames;
	};

	/** A machine's states or a matcher's clips over time, as named windows (fresh picks as points, with their cost). */
	class FSegmentTrack : public RewindDebugger::FRewindDebuggerTrack
	{
	public:
		enum class EKind : uint8 { Machine, Matcher };
		FSegmentTrack(uint64 InObjectId, EKind InKind, const FString& InId, TSharedRef<FFrames> InFrames);
		const FString& GetId() const { return Id; }
		void Rebuild();
	private:
		virtual bool UpdateInternal() override { return false; }
		virtual TSharedPtr<SWidget> GetTimelineViewInternal() override;
		virtual FSlateIcon GetIconInternal() override { return Icon; }
		virtual FText GetDisplayNameInternal() const override { return Name; }
		virtual uint64 GetObjectIdInternal() const override { return ObjectId; }
		TSharedPtr<SEventTimelineView::FTimelineEventData> GetEventData() const { return EventData; }

		uint64 ObjectId;
		EKind Kind;
		FString Id;
		FText Name;
		FSlateIcon Icon;
		TSharedRef<FFrames> Frames;
		TSharedPtr<SEventTimelineView::FTimelineEventData> EventData;
	};

	/** A top-level node's weight over time. */
	class FWeightTrack : public RewindDebugger::FRewindDebuggerTrack
	{
	public:
		FWeightTrack(uint64 InObjectId, const FString& InNode, TSharedRef<FFrames> InFrames);
		const FString& GetNode() const { return Node; }
		void Rebuild();
	private:
		virtual bool UpdateInternal() override { return false; }
		virtual TSharedPtr<SWidget> GetTimelineViewInternal() override;
		virtual FSlateIcon GetIconInternal() override { return Icon; }
		virtual FText GetDisplayNameInternal() const override { return FText::FromString(TEXT("weight ") + Node); }
		virtual uint64 GetObjectIdInternal() const override { return ObjectId; }
		TSharedPtr<SCurveTimelineView::FTimelineCurveData> GetCurveData() const { return CurveData; }

		uint64 ObjectId;
		FString Node;
		FSlateIcon Icon;
		TSharedRef<FFrames> Frames;
		TSharedPtr<SCurveTimelineView::FTimelineCurveData> CurveData;
	};

	/** "AniMantis": one child per state machine and matcher, and per top-level node whose weight changes in view. */
	class FGraphTrack : public RewindDebugger::FRewindDebuggerTrack
	{
	public:
		explicit FGraphTrack(uint64 InObjectId);
	private:
		virtual bool UpdateInternal() override;
		virtual FSlateIcon GetIconInternal() override { return Icon; }
		virtual FName GetNameInternal() const override { return "AniMantis"; }
		virtual FText GetDisplayNameInternal() const override { return NSLOCTEXT("AniMantisRewind", "GraphTrack", "AniMantis"); }
		virtual uint64 GetObjectIdInternal() const override { return ObjectId; }
		virtual TConstArrayView<TSharedPtr<FRewindDebuggerTrack>> GetChildrenInternal(TArray<TSharedPtr<FRewindDebuggerTrack>>& OutTracks) const override;

		uint64 ObjectId;
		FSlateIcon Icon;
		TSharedRef<FFrames> Frames;
		int32 UpdateCounter = 0;
		TArray<TSharedPtr<FSegmentTrack>> Segments;
		TArray<TSharedPtr<FWeightTrack>> WeightTracks;
		TArray<TSharedPtr<RewindDebugger::FRewindDebuggerTrack>> Children;
	};

	class FTrackCreator : public RewindDebugger::IRewindDebuggerTrackCreator
	{
	private:
		virtual FName GetTargetTypeNameInternal() const override;
		virtual FName GetNameInternal() const override;
		virtual void GetTrackTypesInternal(TArray<RewindDebugger::FRewindDebuggerTrackType>& Types) const override;
		virtual TSharedPtr<RewindDebugger::FRewindDebuggerTrack> CreateTrackInternal(const RewindDebugger::FObjectId& InObjectId) const override;
		virtual bool HasDebugInfoInternal(const RewindDebugger::FObjectId& InObjectId) const override;
	};

	/** Reads every traced update of ObjectId between the trace times into frames (elapsed recording time). */
	void ReadFrames(uint64 ObjectId, double TraceStart, double TraceEnd, TArray<FAniMantisRewindFrame>& Out);
}
