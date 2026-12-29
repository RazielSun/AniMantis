// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "Components/SkeletalMeshComponent.h"
#include "GameFramework/Actor.h"

/**
 * The mesh a copy_pose / retarget node reads: the owner's skeletal mesh its 'component' names, or, with no
 * name, the first skeletal mesh up the attach chain. One lookup for the build, the component checks and the tick
 * prerequisites, so they cannot disagree about which mesh is the source.
 */
namespace AniMantisPoseSource
{
	/** The owner's skeletal mesh component called Name, or null. */
	inline USkeletalMeshComponent* FindNamed(const AActor* Owner, const FName Name)
	{
		if (!Owner || Name.IsNone())
		{
			return nullptr;
		}
		TInlineComponentArray<USkeletalMeshComponent*> Meshes(Owner);
		for (USkeletalMeshComponent* Candidate : Meshes)
		{
			if (Candidate && Candidate->GetFName() == Name)
			{
				return Candidate;
			}
		}
		return nullptr;
	}

	/** The first skeletal mesh up Of's attach chain (Of itself excluded), or null. */
	inline USkeletalMeshComponent* FindParent(const USceneComponent* Of)
	{
		for (USceneComponent* Parent = Of ? Of->GetAttachParent() : nullptr; Parent; Parent = Parent->GetAttachParent())
		{
			if (USkeletalMeshComponent* Mesh = Cast<USkeletalMeshComponent>(Parent))
			{
				return Mesh;
			}
		}
		return nullptr;
	}

	/** The source of a node on Mesh: the named mesh of Mesh's owner, or with no name Mesh's skeletal attach parent. */
	inline USkeletalMeshComponent* Find(const USkeletalMeshComponent& Mesh, const FName Name)
	{
		return Name.IsNone() ? FindParent(&Mesh) : FindNamed(Mesh.GetOwner(), Name);
	}
}
