// LuvSettings - user settings of the plugin. They live in Maya optionVars,
// so they last across sessions, unless the scene has a luvSettings node
// (LuvSettingsNode): then the node's values win and travel with the scene.
// Set with `liveUnrealViewport -renderWarmup N`, `-engineWarmup N` and
// `-lightIntensityScale F` (these write the node when there is one);
// `-status -verbose` lists them.
#pragma once

#include <cstdint>
#include <string>

namespace luv {

struct LuvSettings {
    // Playblast frames: UE renders each frame this many extra times at the
    // same time and camera, so temporal effects settle; only the last pass
    // is read back. The first frame (a camera cut) gets more passes on the UE
    // side, so this count only has to settle a frame that follows another.
    // Interactive views get the same count once when they stop changing.
    uint32_t renderWarmup = 16;
    // Playblast start: UE ticks the world this many times at the first frame
    // before rendering it, so particles and other simulations settle.
    uint32_t engineWarmup = 0;
    // Multiplies the intensity of every Maya light sent to UE (after the
    // per-type conversion), so one number matches the overall brightness.
    float lightIntensityScale = 1.0f;
    // Scene node only (no optionVars):
    float screenPercentage = 100.0f;
    uint32_t outputMode = 0;  // protocol::OutputMode
    bool sendLights = true;
    std::string levelPath;    // UE level to open, empty = whatever is open
    // View options UE renders with (protocol::ViewFlags: a set bit turns an
    // effect of the level off), and the exposure values they use.
    uint32_t viewFlags = 0;
    float exposureCompensation = 0.0f;  // EV, with auto exposure
    float fixedEv100 = 1.0f;            // without (UE's editor viewport default)
    // The camera's shutter angle sets UE's motion blur amount (off: the level's).
    bool shutterFromCamera = false;

    static LuvSettings load();
    static void saveRenderWarmup(uint32_t value);
    static void saveEngineWarmup(uint32_t value);
    static void saveLightIntensityScale(float value);
};

}  // namespace luv
