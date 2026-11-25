// LuvProperties - sets a Maya-side value (FLuvParam) on a UE object property
// found by name, for light extension entries and engine actor props.
// Game thread only.
#pragma once

#include <string_view>

#include "CoreMinimal.h"
#include "LuvMaterialSlots.h"
#include "LuvProtocolInclude.h"

namespace LuvProperties
{
FString ToString(std::string_view Utf8);

// The entries of a parameter list (the record passed its protocol checks).
TArray<FLuvParam> ReadParams(const luv::protocol::RecordReader& Reader, const luv::protocol::RecordView& Record,
	luv::protocol::ArrayRef Ref);

// Sets the property named P.Name on Target: Scalar and Switch on bool,
// enum and number properties; Vector on FLinearColor, FColor and FVector;
// Texture (text) on string, name and object properties (an object path is
// loaded). False when there is no such property or it takes no value of
// this kind. The caller marks render state dirty when needed.
bool Set(UObject* Target, const FLuvParam& P);
}  // namespace LuvProperties
