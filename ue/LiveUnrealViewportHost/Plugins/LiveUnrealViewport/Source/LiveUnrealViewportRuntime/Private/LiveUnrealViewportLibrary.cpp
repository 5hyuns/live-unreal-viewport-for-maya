#include "LiveUnrealViewportLibrary.h"

FLuvMayaTime ULiveUnrealViewportLibrary::GetMayaTime()
{
	const ULiveUnrealViewportSubsystem* Subsystem = ULiveUnrealViewportSubsystem::Get();
	return Subsystem ? Subsystem->GetMayaTime() : FLuvMayaTime();
}
