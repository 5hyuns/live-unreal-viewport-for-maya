#include "LuvProperties.h"

#include "UObject/UnrealType.h"

using namespace luv::protocol;

namespace
{
bool SetNumber(FProperty* Prop, void* Addr, double Value)
{
	if (FBoolProperty* Bool = CastField<FBoolProperty>(Prop))
	{
		Bool->SetPropertyValue(Addr, Value != 0.0);
		return true;
	}
	if (FEnumProperty* Enum = CastField<FEnumProperty>(Prop))
	{
		Enum->GetUnderlyingProperty()->SetIntPropertyValue(Addr, int64(FMath::RoundToDouble(Value)));
		return true;
	}
	if (FNumericProperty* Num = CastField<FNumericProperty>(Prop))
	{
		if (Num->IsFloatingPoint())
		{
			Num->SetFloatingPointPropertyValue(Addr, Value);
		}
		else
		{
			Num->SetIntPropertyValue(Addr, int64(FMath::RoundToDouble(Value)));
		}
		return true;
	}
	return false;
}

bool SetVector(FProperty* Prop, void* Addr, const FLinearColor& Value)
{
	FStructProperty* Struct = CastField<FStructProperty>(Prop);
	if (!Struct)
	{
		return false;
	}
	if (Struct->Struct == TBaseStructure<FLinearColor>::Get())
	{
		*static_cast<FLinearColor*>(Addr) = Value;
		return true;
	}
	if (Struct->Struct == TBaseStructure<FColor>::Get())
	{
		*static_cast<FColor*>(Addr) = Value.ToFColor(true);
		return true;
	}
	if (Struct->Struct == TBaseStructure<FVector>::Get())
	{
		*static_cast<FVector*>(Addr) = FVector(Value.R, Value.G, Value.B);
		return true;
	}
	return false;
}

bool SetText(FProperty* Prop, void* Addr, const FString& Text)
{
	if (FStrProperty* Str = CastField<FStrProperty>(Prop))
	{
		Str->SetPropertyValue(Addr, Text);
		return true;
	}
	if (FNameProperty* Name = CastField<FNameProperty>(Prop))
	{
		Name->SetPropertyValue(Addr, FName(*Text));
		return true;
	}
	if (FObjectPropertyBase* Object = CastField<FObjectPropertyBase>(Prop))
	{
		UObject* Asset = Text.IsEmpty() ? nullptr
			: StaticLoadObject(Object->PropertyClass, nullptr, *Text, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Text.IsEmpty() && !Asset)
		{
			return false;
		}
		Object->SetObjectPropertyValue(Addr, Asset);
		return true;
	}
	return false;
}
}  // namespace

namespace LuvProperties
{
FString ToString(std::string_view Utf8)
{
	const FUTF8ToTCHAR Converted(Utf8.data(), int32(Utf8.size()));
	return FString(Converted.Length(), Converted.Get());
}

TArray<FLuvParam> ReadParams(const RecordReader& Reader, const RecordView& Record, ArrayRef Ref)
{
	TArray<FLuvParam> Out;
	readParams(Reader, Record, Ref, [&Out](const Param& In)
	{
		FLuvParam& P = Out.AddDefaulted_GetRef();
		P.Name = FName(*ToString(In.name));
		P.Kind = In.kind;
		P.Value = FLinearColor(In.value[0], In.value[1], In.value[2], In.value[3]);
		P.Text = ToString(In.text);
	});
	return Out;
}

bool Set(UObject* Target, const FLuvParam& P)
{
	FProperty* Prop = Target ? FindFProperty<FProperty>(Target->GetClass(), P.Name) : nullptr;
	if (!Prop || Prop->ArrayDim != 1)
	{
		return false;
	}
	void* Addr = Prop->ContainerPtrToValuePtr<void>(Target);
	switch (P.Kind)
	{
	case ParamKind::Scalar:
	case ParamKind::Switch:
		return SetNumber(Prop, Addr, P.Value.R);
	case ParamKind::Vector:
		return SetVector(Prop, Addr, P.Value);
	case ParamKind::Texture:
		return SetText(Prop, Addr, P.Text);
	}
	return false;
}
}  // namespace LuvProperties
