// LuvGpuReceive - Maya's side of the shared GPU textures (protocol 1.6).
// Direct3D 11 viewports only.
//
// On each new connection Maya tells UE whether it can open shared textures
// (and on which adapter). When UE publishes a slot whose pixels are in a
// shared pair, Maya copies the pair into the quad's own textures on its GPU,
// signals its fence and stores the value for that pair, so UE knows when it
// may write the pair again.
//
// UE duplicates the handles of a shared set into Maya once. Maya claims the
// set it uses (2.13) and keeps its handles open until another set replaces
// it; UE closes the handles of every set Maya never claimed.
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
    // R32F). False when the pair is not copied: while UE is replacing its set
    // the frame is skipped; when a set cannot be opened the shared path is
    // off for this connection and later slots come through the CPU again.
    bool copy(luv::protocol::ControlBlock* control, const luv::ipc::SlotView& slot, MHWRender::MTexture* color,
              MHWRender::MTexture* depth);

    // Drops everything opened for the connection (the kept handles stay).
    void reset();

private:
    struct Impl;
    // The handles of the last set opened, kept open until another set
    // replaces it, and the last value Maya signaled on that set's fence.
    struct KeptSet {
        uint32_t uePid = 0;
        uint32_t gen = 0;
        uint64_t color[luv::protocol::kGpuTextures] = {};
        uint64_t depth[luv::protocol::kGpuTextures] = {};
        uint64_t ueFence = 0;
        uint64_t mayaFence = 0;
        uint64_t mayaValue = 0;
        bool matches(const luv::protocol::ControlBlock& control) const;
        void take(const luv::protocol::ControlBlock& control, uint32_t setGen);
        void close();
    };
    enum class OpenResult { Opened, NotNow, Failed };
    OpenResult open(luv::protocol::ControlBlock* control);
    void turnOff(luv::protocol::ControlBlock* control, const MString& why);

    Impl* impl_;
    KeptSet kept_;
    uint64_t framesCopied_ = 0;
};
