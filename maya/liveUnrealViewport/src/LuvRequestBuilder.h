// LuvRequestBuilder - writes one complete request: the view records of the
// current draw (when there is one), then the tracker's records, in the order
// of the protocol (View, Time, RenderSettings, NodeUpsert, NodeRemove,
// Transform, MaterialSlot, MeshTopology / MeshFrame).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "LuvIpc.h"
#include "LuvViewWriter.h"

#include <maya/MApiNamespace.h>  // Maya's own forward declarations

namespace luv {

// Handles the UE events not handled yet (TopologyRequest marks the mesh for
// a MeshTopology in the next request). The next request acknowledges them.
// UE's Log events are shown in the Script Editor (info, warning or error)
// and the last ones are kept for -debugUeLog.
void readUeEvents(ipc::ClientSession& client);

// The last UE Log messages, oldest first, as "info|warning|error: text".
std::vector<std::string> recentUeLog();

// Time spent on one request, in milliseconds.
struct RequestTiming {
    double extractMs = 0.0;  // reading the meshes that changed
    double writeMs = 0.0;    // writing the records into the request region
};

// Into the client's request region, growing it when needed. frame may be
// null (no view records). Returns false when nothing was written. Call the
// tracker's update() first and its commit() after a successful write.
// recordsHash, when given, gets a hash of the records (not the header), so
// two requests that would make UE render the same thing compare equal.
bool writeRequest(ipc::ClientSession& client, const MHWRender::MFrameContext* frame, uint64_t seq, uint32_t flags,
                  RequestTiming* timing = nullptr, const RenderOptions& options = {},
                  uint64_t* recordsHash = nullptr);

// Into a plain buffer (tests: -debugRequest). out holds exactly the request.
bool buildRequest(std::vector<std::byte>& out, const MHWRender::MFrameContext* frame, uint64_t seq, uint32_t flags);

}  // namespace luv
