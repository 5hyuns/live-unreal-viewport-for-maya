#include "LuvCameraPull.h"

#include "Editor.h"
#include "LevelEditorViewport.h"

namespace LuvCameraPull
{
namespace
{
bool IsUsable(const FLevelEditorViewportClient* Client)
{
	return Client && Client->IsPerspective();
}
}  // namespace

bool ActiveViewportCamera(FLuvUeCamera& Out)
{
	const FLevelEditorViewportClient* Client = GCurrentLevelEditingViewportClient;
	if (!IsUsable(Client) && GEditor)
	{
		Client = nullptr;
		for (const FLevelEditorViewportClient* Candidate : GEditor->GetLevelViewportClients())
		{
			if (IsUsable(Candidate))
			{
				Client = Candidate;
				break;
			}
		}
	}
	if (!IsUsable(Client))
	{
		return false;
	}
	Out.Pose.Location = Client->GetViewLocation();
	Out.Pose.Rotation = Client->GetViewRotation();
	Out.HorizontalFovDegrees = Client->ViewFOV;
	return true;
}
}  // namespace LuvCameraPull
