// Copyright (c) 2026 Aleksandr Kardakov. Licensed under the MIT License. See LICENSE.

#pragma once

#include "CoreMinimal.h"

class FProperty;
class UClass;
class UFunction;
class UObject;

/**
 * Reads an owner.<Member> input: a bool/numeric/enum UPROPERTY, or a parameterless UFUNCTION returning one, or a dotted
 * property path through object and struct properties (owner.CharacterMovement.Velocity.Z): bound once, read as memory.
 */
struct ANIMANTIS_API FAniMantisMemberReader
{
	const FProperty* Property = nullptr;
	UFunction* Function = nullptr;
	const FProperty* ReturnProperty = nullptr;
	/** Path segments before Property: object properties are followed, struct properties offset into. */
	TArray<const FProperty*> Path;

	bool IsBound() const { return Property != nullptr || Function != nullptr; }
	/** Game thread. A function is called through ProcessEvent, so prefer properties or host inputs on hot actors. */
	float Read(UObject* Owner) const;
	/** Binds against the owner's class; false (with a reason) when the member is missing or of an unsupported type. */
	static bool Bind(const UClass& OwnerClass, FName Member, FAniMantisMemberReader& Out, FString& OutWhy);
};
