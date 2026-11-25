// LuvGpuReceive - Maya's side of the shared GPU textures (protocol 1.6).
// Direct3D 11 viewports only.
//
// On each new connection Maya tells UE whether it can open shared textures
// (and on which adapter). When UE publishes a slot whose pixels are in a
// shared pair, Maya copies the pair into the quad's own textures on its GPU,
// signals its fence and stores the value for that pair, so UE knows when it
// may write the pair again.
//
// Main thread only.
#pragma once

#include <cstdint>

#include <maya/MString.h>

#include "LuvIpc.h"

namespace MHWRender {
class MTexture;
}

class LuvGpuReceive {
public:
    LuvGpuReceive();
    ~LuvGpuReceive();
    LuvGpuReceive(const LuvGpuReceive&) = delete;
    LuvGpuReceive& operator=(const LuvGpuReceive&) = delete;

    // Writes Maya's side of the control block. Call once per connection.
    void advertise(luv::protocol::ControlBlock* control);

    // Copies the slot's pair into the two textures (same size, BGRA8 and
    // R32F). False when the pair cannot be read; the shared path is then off
    // for this connection and later slots come through the CPU again.
    bool copy(luv::protocol::ControlBlock* control, const luv::ipc::SlotView& slot, MHWRender::MTexture* color,
              MHWRender::MTexture* depth);

    // Drops everything opened for the connection.
    void reset();

    uint64_t framesCopied() const { return framesCopied_; }

private:
    struct Impl;
    bool open(luv::protocol::ControlBlock* control);
    void turnOff(luv::protocol::ControlBlock* control, const MString& why);

    Impl* impl_;
    uint64_t framesCopied_ = 0;
};
