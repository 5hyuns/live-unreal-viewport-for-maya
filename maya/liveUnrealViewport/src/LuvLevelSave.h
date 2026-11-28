// LuvLevelSave - saving Maya's scene also saves, in UE, the level actors
// Maya moved there (luvLevelActor nodes). After a save of the scene file
// (not an autosave or a copy saved under another name), the next request
// asks UE to save them; Maya's save does not wait for it. UE answers with the
// packages it saved and why others were not; that goes to the Script Editor.
// A save UE did not answer (not connected, or the editor went away) is asked
// for again on the next connection. On by default; the option is kept
// across sessions (optionVar luvSaveLevelWithScene).
#pragma once

#include <cstdint>
#include <string>

namespace luv::levelSave {

// Registers the scene-save callbacks (plug-in load) and removes them.
void install();
void uninstall();

bool enabled();
void setEnabled(bool on);

// A save waits for UE's answer; its number goes in the command.
bool pending();
uint64_t pendingId();

// What happens after a save of the scene: queues the command when a save is
// due (also used by the tests, which have no scene file).
void onSceneSaved();

// UE's answer (LevelActorsSaved event).
void onSaved(uint64_t saveId, uint32_t saved, uint32_t failed, float elapsedMs, const std::string& packages,
             const std::string& messages);

}  // namespace luv::levelSave
