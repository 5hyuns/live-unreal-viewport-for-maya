// LuvLevelPick - asks UE which of its level actors Maya's live view shows
// inside a rectangle, so a click (or a drag box) in the live view selects
// them like Maya objects. One request carries the question; UE answers it
// for the view it last drew, and the answer is waited for (UE draws its hit
// proxies, the ids its own viewport uses for click selection). Main thread.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace luv {
namespace levelPick {

struct Hit {
    std::string guid;
    double point[3] = {0.0, 0.0, 0.0};  // Maya world space, cm
};

// The rectangle is 0..1 from the top-left corner of the view; single = a
// click (the one actor under its centre). False when UE is not connected or
// did not answer in time; ms gets the time the answer took.
bool pick(double x0, double y0, double x1, double y1, bool single, std::vector<Hit>& out, double* ms = nullptr);

// The same rectangle asked again within a short time gets the same answer
// without asking UE: Maya asks every node under a selection by itself.
const std::vector<Hit>* cachedPick(double x0, double y0, double x1, double y1, bool single);

// UE's LevelActorPick and LevelActorPickDone events.
void onPickHit(uint64_t pickId, const std::string& guid, const double point[3]);
void onPickDone(uint64_t pickId, uint32_t count);

// The last pick's round trip (ms), for -status.
double lastPickMs();

}  // namespace levelPick
}  // namespace luv
