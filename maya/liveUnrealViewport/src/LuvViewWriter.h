// LuvViewWriter - fills the View, Time, RenderSettings and CameraProps
// records for one viewport draw.
#pragma once

#include <cstdint>

#include "LuvIpc.h"

#include <maya/MApiNamespace.h>  // Maya's own forward declarations

namespace luv {

// What the RenderSettings record asks UE for. Interactive draws use the
// defaults; playblast frames set the warm-up counts and, on the first frame,
// the camera cut.
struct RenderOptions {
    uint32_t warmupCount = 0;
    uint32_t engineWarmupCount = 0;
    uint32_t flags = 0;  // protocol::RenderFlags
};

// Writes the View, Time, RenderSettings and CameraProps records. Returns
// false when the viewport has no size (nothing to send).
bool writeViewRecords(protocol::RecordWriter& w, const MHWRender::MFrameContext& frame,
                      const RenderOptions& options = {});

}  // namespace luv
