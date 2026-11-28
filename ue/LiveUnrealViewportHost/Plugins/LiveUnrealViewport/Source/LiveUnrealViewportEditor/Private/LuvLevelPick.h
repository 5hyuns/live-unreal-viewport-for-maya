// LuvLevelPick - which level actors Maya's view shows inside a rectangle, for
// clicking UE's level actors in Maya. UE draws its hit proxies (the ids its
// own editor viewport uses for click selection) for the view Maya asked for,
// so actors without collision are found too and whatever is in front of an
// actor, Maya's meshes included, hides it. Game thread only.
#pragma once

#include "CoreMinimal.h"
#include "LuvFrameRenderer.h"

class AActor;
class UWorld;

struct FLuvPickHit
{
	TWeakObjectPtr<AActor> Actor;
	FVector Hit = FVector::ZeroVector;  // UE world space: where the view's ray meets the actor
};

namespace LuvLevelPick
{
// The level actors seen in Rect (pixels of View's image, from the top-left
// corner). With bSingle, only the actor under the pixel nearest Rect's
// centre that shows one. Actors under Root (Maya's own nodes) are left out.
TArray<FLuvPickHit> Pick(UWorld* World, const FLuvViewRequest& View, const FIntRect& Rect, bool bSingle,
	const AActor* Root);

// Parses "x0 y0 x1 y1 s" (0..1 from the top-left corner, s = 1 for a single
// click) into a pixel rectangle of a Width x Height image.
bool ParseRect(const FString& Text, uint32 Width, uint32 Height, FIntRect& Rect, bool& bSingle);
}  // namespace LuvLevelPick
