#include "LuvLevelPick.h"

#include <chrono>
#include <cstdio>
#include <thread>

#include "LuvConnection.h"
#include "LuvIpc.h"
#include "LuvProtocol.h"
#include "LuvRenderOverride.h"
#include "LuvRequestBuilder.h"

namespace luv {
namespace levelPick {

namespace {
using Clock = std::chrono::steady_clock;

// Long enough for UE to take the request and draw its hit proxies; a click
// that waits longer than this selects nothing of UE's.
constexpr auto kAnswerLimit = std::chrono::milliseconds(1500);
// Maya asks every node under one selection right after another.
constexpr auto kCacheLife = std::chrono::milliseconds(300);

struct Pending {
    uint64_t id = 0;
    bool done = false;
    std::vector<Hit> hits;
};
Pending gPending;

struct Cached {
    char key[96] = {};
    Clock::time_point at;
    std::vector<Hit> hits;
    bool valid = false;
};
Cached gCached;
double gLastMs = 0.0;

void keyOf(double x0, double y0, double x1, double y1, bool single, char (&key)[96]) {
    std::snprintf(key, sizeof key, "%.6f %.6f %.6f %.6f %d", x0, y0, x1, y1, single ? 1 : 0);
}

// One request holding only the question (no view: UE answers for the view
// it last drew, the one Maya shows).
bool sendQuestion(ipc::ClientSession& session, uint64_t id, const char* rect) {
    using namespace protocol;
    if (!session.tryAcquireSend(DWORD(kAnswerLimit.count()))) return false;
    RecordWriter w = beginRequest(session.requestData(), session.requestCapacity());
    auto* c = w.begin<CommandRecord>();
    const StringRef argument = w.appendString(rect);
    if (c) {
        c->command = u32(CommandKind::PickLevelActors);
        c->targetId = id;
        c->argument = argument;
    }
    w.end(c);
    if (!finishRequest(w, LuvRenderOverride::takeSeq(), 0, session.eventsHandled())) return false;
    session.submit();
    return true;
}
}  // namespace

bool pick(double x0, double y0, double x1, double y1, bool single, std::vector<Hit>& out, double* ms) {
    out.clear();
    ipc::ClientSession* session = LuvConnection::get().session();
    if (!session) return false;
    static uint64_t nextId = 0;
    char key[96];
    keyOf(x0, y0, x1, y1, single, key);
    const Clock::time_point start = Clock::now();
    gPending = Pending();
    gPending.id = ++nextId;
    if (!sendQuestion(*session, gPending.id, key)) return false;
    while (!gPending.done && Clock::now() - start < kAnswerLimit) {
        readUeEvents(*session);
        if (gPending.done || !LuvConnection::get().isConnected()) break;
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
    gLastMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    if (ms) *ms = gLastMs;
    if (!gPending.done) return false;
    out = gPending.hits;
    std::snprintf(gCached.key, sizeof gCached.key, "%s", key);
    gCached.at = Clock::now();
    gCached.hits = out;
    gCached.valid = true;
    return true;
}

const std::vector<Hit>* cachedPick(double x0, double y0, double x1, double y1, bool single) {
    if (!gCached.valid || Clock::now() - gCached.at > kCacheLife) return nullptr;
    char key[96];
    keyOf(x0, y0, x1, y1, single, key);
    return std::string(key) == gCached.key ? &gCached.hits : nullptr;
}

void onPickHit(uint64_t pickId, const std::string& guid, const double point[3]) {
    if (pickId != gPending.id || gPending.done) return;
    Hit hit;
    hit.guid = guid;
    for (int i = 0; i < 3; ++i) hit.point[i] = point[i];
    gPending.hits.push_back(hit);
}

void onPickDone(uint64_t pickId, uint32_t) {
    if (pickId == gPending.id) gPending.done = true;
}

double lastPickMs() { return gLastMs; }

}  // namespace levelPick
}  // namespace luv
