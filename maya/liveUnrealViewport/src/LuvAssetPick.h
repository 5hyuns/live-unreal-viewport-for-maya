// LuvAssetPick - UE's asset picker for levels, textures and Engine Actor
// assets, opened from Maya (`liveUnrealViewport -pickAsset <kind>
// -pickCallback <python>`).
//
// The command gives the pick an id and queues Command(OpenAssetPicker, id,
// kind); UE shows its asset picker over Maya and answers with an AssetPicked
// event once the user chooses an asset. The pick's Python callable is then
// called with the asset's object path (on idle in the GUI, since events are
// read while Maya draws; right away without a GUI). Closing UE's window picks
// nothing, and the callback is not called.
#pragma once

#include <maya/MString.h>

#include <cstdint>
#include <string>

namespace luv::assetPick {

// "level", "texture", "engineActor" or "material" (protocol kAssetKind*).
bool validKind(const std::string& kind);

// Remembers a pick and returns its id (never 0). `python` names a callable
// taking one string, e.g. "luv_panel._on_level_picked".
uint64_t begin(const std::string& kind, const MString& python);

// UE's answer for a pick: calls its callable with the path. Unknown ids
// (a pick from before a reconnect) are ignored.
void onPicked(uint64_t id, const std::string& path);

// The Python call onPicked runs for this callable and path.
MString callFor(const MString& python, const std::string& path);

// Picks still waiting for UE's answer.
size_t pending();

}  // namespace luv::assetPick
