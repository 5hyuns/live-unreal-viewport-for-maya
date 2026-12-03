#include "LuvAssetPick.h"

#include <maya/MGlobal.h>

#include <map>

#include "LuvProtocol.h"

namespace luv::assetPick {

namespace {

struct Pick {
    std::string kind;
    MString python;
};

std::map<uint64_t, Pick>& picks() {
    static std::map<uint64_t, Pick> all;
    return all;
}

// A Python string literal holding `text` (UTF-8 kept as it is).
std::string pythonLiteral(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '\\' || c == '"') out += '\\';
        if (c == '\n' || c == '\r') continue;  // object paths have none
        out += c;
    }
    return out + "\"";
}

}  // namespace

bool validKind(const std::string& kind) {
    return kind == protocol::kAssetKindLevel || kind == protocol::kAssetKindTexture ||
           kind == protocol::kAssetKindEngineActor || kind == protocol::kAssetKindMaterial;
}

uint64_t begin(const std::string& kind, const MString& python) {
    static uint64_t next = 0;
    const uint64_t id = ++next;
    picks()[id] = Pick{kind, python};
    return id;
}

MString callFor(const MString& python, const std::string& path) {
    return python + "(" + MString(pythonLiteral(path).c_str()) + ")";
}

void onPicked(uint64_t id, const std::string& path) {
    auto it = picks().find(id);
    if (it == picks().end() || path.empty()) return;
    const MString python = it->second.python;
    picks().erase(it);
    if (python.length() == 0) return;
    const MString call = callFor(python, path);
    if (MGlobal::mayaState() == MGlobal::kInteractive) MGlobal::executePythonCommandOnIdle(call, false);
    else MGlobal::executePythonCommand(call, false, false);
}

size_t pending() { return picks().size(); }

}  // namespace luv::assetPick
