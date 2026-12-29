// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#include "Compiler/AniMantisSourcePath.h"

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace AniMantisSourcePathPrivate
{
	bool Fail(FAniMantisDiagnosticList& Out, const FString& Path, EAniMantisDiagnosticCode Code, const TCHAR* Message)
	{
		FAniMantisDiagnostic Diagnostic;
		Diagnostic.SourcePath = Path;
		Diagnostic.Code = Code;
		Diagnostic.Message = Message;
		Out.Add(MoveTemp(Diagnostic));
		return false;
	}

	bool HasTraversal(const FString& Path)
	{
		TArray<FString> Segments;
		Path.ParseIntoArray(Segments, TEXT("/"), false);
		return Segments.ContainsByPredicate([](const FString& Segment) { return Segment == TEXT(".."); });
	}
}

bool AniMantisSourcePath::Normalize(const FString& In, const FString& ProjectDir, FString& OutRelative, FString& OutAbsolute,
	FAniMantisDiagnosticList& Out)
{
	using namespace AniMantisSourcePathPrivate;
	if (In.IsEmpty())
	{
		return Fail(Out, In, EAniMantisDiagnosticCode::PathEmpty, TEXT("source path is empty"));
	}
	FString Path = In.Replace(TEXT("\\"), TEXT("/"));
	const bool bDriveLetter = Path.Len() >= 2 && FChar::IsAlpha(Path[0]) && Path[1] == TEXT(':');
	if (Path.StartsWith(TEXT("/")) || bDriveLetter || !FPaths::IsRelative(Path))
	{
		return Fail(Out, In, EAniMantisDiagnosticCode::PathAbsolute, TEXT("source path must be project-relative"));
	}
	if (HasTraversal(Path))
	{
		return Fail(Out, In, EAniMantisDiagnosticCode::PathTraversal, TEXT("source path must not contain '..'"));
	}
	// .xml is built in; .ng needs a registered IAniMantisSourceReader (the compiler reports a missing one).
	const FString Extension = FPaths::GetExtension(Path);
	if (!Extension.Equals(TEXT("xml"), ESearchCase::CaseSensitive) && !Extension.Equals(TEXT("ng"), ESearchCase::CaseSensitive))
	{
		return Fail(Out, In, EAniMantisDiagnosticCode::PathExtension, TEXT("source path must end in lowercase .xml or .ng"));
	}

	// Canonical form: no empty or "." segments.
	TArray<FString> Segments;
	Path.ParseIntoArray(Segments, TEXT("/"), true);
	Segments.RemoveAll([](const FString& Segment) { return Segment == TEXT("."); });
	Path = FString::Join(Segments, TEXT("/"));

	FString Root = FPaths::ConvertRelativePathToFull(ProjectDir);
	FPaths::NormalizeDirectoryName(Root);
	Root += TEXT("/");
	FString Full = FPaths::ConvertRelativePathToFull(Root, Path);
	FPaths::NormalizeFilename(Full);
	FPaths::CollapseRelativeDirectories(Full);
	if (HasTraversal(Full))
	{
		return Fail(Out, In, EAniMantisDiagnosticCode::PathTraversal, TEXT("source path must not contain '..'"));
	}
	if (!FPaths::IsUnderDirectory(Full, Root) || !Full.StartsWith(Root, ESearchCase::CaseSensitive))
	{
		return Fail(Out, In, EAniMantisDiagnosticCode::PathOutsideProject, TEXT("source path is outside the project"));
	}
	OutRelative = Full.RightChop(Root.Len());
	OutAbsolute = Full;
	return true;
}

bool AniMantisSourcePath::ReadBounded(const FString& Absolute, const FString& Relative, int32 MaxBytes, TArray<uint8>& OutBytes,
	FAniMantisDiagnosticList& Out)
{
	using namespace AniMantisSourcePathPrivate;
	OutBytes.Reset();
	const int64 Size = IFileManager::Get().FileSize(*Absolute);
	if (Size < 0)
	{
		return Fail(Out, Relative, EAniMantisDiagnosticCode::FileReadFailed, TEXT("source file could not be read"));
	}
	if (Size > MaxBytes)
	{
		return Fail(Out, Relative, EAniMantisDiagnosticCode::LimitBytes, TEXT("source file exceeds the byte limit"));
	}
	if (!FFileHelper::LoadFileToArray(OutBytes, *Absolute))
	{
		return Fail(Out, Relative, EAniMantisDiagnosticCode::FileReadFailed, TEXT("source file could not be read"));
	}
	if (OutBytes.Num() > MaxBytes)
	{
		OutBytes.Reset();
		return Fail(Out, Relative, EAniMantisDiagnosticCode::LimitBytes, TEXT("source file exceeds the byte limit"));
	}
	return true;
}
