#include "LuvRenderOverride.h"
#include "LuvSceneTracker.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <utility>
#include <vector>

#include <maya/MAnimControl.h>
#include <maya/MConditionMessage.h>
#include <maya/MDagPath.h>
#include <maya/MFnCamera.h>
#include <maya/MFrameContext.h>
#include <maya/MGlobal.h>
#include <maya/MMatrix.h>
#include <maya/MPoint.h>
#include <maya/MSelectionList.h>
#include <maya/MRenderTargetManager.h>
#include <maya/MShaderManager.h>
#include <maya/MStateManager.h>
#include <maya/MTextureManager.h>
#include <maya/MUIDrawManager.h>
#include <maya/MUiMessage.h>

#include "LuvConnection.h"
#include "LuvGpuReceive.h"
#include "LuvRequestBuilder.h"
#include "LuvSettings.h"
#include "LuvToolsCommon.h"

namespace luv {

using namespace MHWRender;

const char* LuvRenderOverride::kName = "liveUnrealViewportOverride";

namespace {
MString gShaderFolder;

// How far the UE depth moves away from the camera under a selection
// wireframe: one texel's worth of the surface slope (UE's jitter stays within
// half a texel) plus 0.1 % of the distance (depth buffer precision).
constexpr float kWirePushSlope = 1.0f;
constexpr float kWirePushRelative = 0.001f;

// Test hook state: the Maya frame each recent request was sent at, and, once
// a test asked for it, a copy of the last UE frame shown.
struct UeFrameCopy {
    bool armed = false;
    uint64_t seq = 0;
    double mayaFrame = 0.0;
    bool knownFrame = false;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<std::byte> color;  // BGRA8, tightly packed
    std::vector<float> depth;      // linear cm, tightly packed
};
UeFrameCopy gFrameCopy;
std::deque<std::pair<uint64_t, double>> gSentFrames;
// Draws since the plugin loaded, and the draw each request went out in.
uint64_t gDrawIndex = 0;
std::deque<std::pair<uint64_t, uint64_t>> gSentDraws;
// The last UE frame shown: its request and the Maya frame that request was
// sent at (-1 when no longer known).
uint64_t gShownSeq = 0;
double gShownMayaFrame = -1.0;

// Color-managed viewing in the live panel on Maya before 2024, which cannot
// apply its view transform backwards to keep UE's display-ready colors as
// they are. While a panel shows UE (connected), its color-managed viewing is
// turned off; it goes back on when the panel draws Maya's own view again
// (disconnected, or set to another renderer) or the plug-in unloads. A
// panel's color management is only turned back on when it was turned off
// here.
class ColorManagementHold {
public:
    // Called on every draw of the live panel. Returns true while this draw
    // still has the view transform on for a panel that shows UE: turning it
    // off takes effect from a later draw (Maya applies it when idle), and
    // UE's image would be transformed twice in this one. Only for a short
    // while after turning it off was asked: when Maya stays busy, or the
    // user turns it on again, the panel shows UE anyway.
    bool update([[maybe_unused]] const MString& panel, [[maybe_unused]] const MFrameContext* frame,
                [[maybe_unused]] bool showsUe) {
#if MAYA_API_VERSION < 20240000
        if (panel.length() == 0) return false;
        Entry* entry = find(panel);
        if (showsUe && frame && frame->getPostEffectEnabled(MFrameContext::kViewColorTransformEnabled)) {
            if (!entry) {
                MStatus status;
                const MCallbackId id =
                    MUiMessage::add3dViewRenderOverrideChangedCallback(panel, &onOverrideChanged, this, &status);
                if (!status) return false;  // not a model panel
                entries_.push_back({panel, id, false});
                entry = &entries_.back();
            }
            if (!entry->held) {
                entry->held = true;
                entry->heldAt = std::chrono::steady_clock::now();
                setEnabled(panel, false);
                if (!told_) {
                    told_ = true;
                    MGlobal::displayInfo("Live Unreal Viewport: color-managed viewing is off in " + panel +
                                         " while it shows UE (UE's image is already display-ready); it comes "
                                         "back when the panel shows Maya's view again.");
                }
            }
            return std::chrono::steady_clock::now() - entry->heldAt < std::chrono::milliseconds(500);
        } else if (!showsUe && entry && entry->held) {
            entry->held = false;
            setEnabled(panel, true);
        }
#endif
        return false;
    }

    // The plug-in unloads: panels get their color management back.
    void releaseAll() {
        for (Entry& e : entries_) {
            if (e.held) setEnabled(e.panel, true);
            if (e.callback) MMessage::removeCallback(e.callback);
        }
        entries_.clear();
    }

private:
    struct Entry {
        MString panel;
        MCallbackId callback = 0;
        bool held = false;
        std::chrono::steady_clock::time_point heldAt;
    };

    Entry* find(const MString& panel) {
        for (Entry& e : entries_)
            if (e.panel == panel) return &e;
        return nullptr;
    }

    // Deferred: the panel's state must not change while it draws.
    static void setEnabled(const MString& panel, bool on) {
        MGlobal::executeCommandOnIdle("if (`modelEditor -exists \"" + panel + "\"`) modelEditor -edit -cmEnabled " +
                                      (on ? "true" : "false") + " \"" + panel + "\"");
    }

    static void onOverrideChanged(const MString& panel, const MString&, const MString& newOverride, void* self) {
        auto* hold = static_cast<ColorManagementHold*>(self);
        if (newOverride == MString(LuvRenderOverride::kName)) return;
        if (Entry* e = hold->find(panel); e && e->held) {
            e->held = false;
            setEnabled(panel, true);
        }
    }

    std::vector<Entry> entries_;
    bool told_ = false;
};
ColorManagementHold gColorManagementHold;

void rememberSentFrame(uint64_t seq) {
    gSentFrames.emplace_back(seq, MAnimControl::currentTime().value());
    while (gSentFrames.size() > 256) gSentFrames.pop_front();
    gSentDraws.emplace_back(seq, gDrawIndex);
    while (gSentDraws.size() > 256) gSentDraws.pop_front();
}

// Counters for the HUD and `liveUnrealViewport -status -verbose`, since the
// current connection. The HUD shows the averages of the last whole second.
struct Counters {
    uint64_t draws = 0;
    uint64_t requests = 0;
    uint64_t ueFrames = 0;
    uint64_t gpuFrames = 0;  // UE frames that came through shared GPU textures
    double extractMs = 0.0;  // summed per request
    double writeMs = 0.0;
    double ueApplyMs = 0.0;  // summed per UE frame shown
    double ueRenderMs = 0.0;
    double ueReadbackMs = 0.0;
    double ueCopyMs = 0.0;   // part of ueReadbackMs
    double ueGpuMs = 0.0;    // UE's GPU frame time at publish
    double uploadMs = 0.0;   // Maya's texture upload, summed per UE frame shown
    double lagDraws = 0.0;  // Maya draws between sending a request and showing its UE frame, summed

    Counters minus(const Counters& o) const {
        Counters d;
        d.draws = draws - o.draws;
        d.requests = requests - o.requests;
        d.ueFrames = ueFrames - o.ueFrames;
        d.gpuFrames = gpuFrames - o.gpuFrames;
        d.extractMs = extractMs - o.extractMs;
        d.writeMs = writeMs - o.writeMs;
        d.ueApplyMs = ueApplyMs - o.ueApplyMs;
        d.ueRenderMs = ueRenderMs - o.ueRenderMs;
        d.ueReadbackMs = ueReadbackMs - o.ueReadbackMs;
        d.ueCopyMs = ueCopyMs - o.ueCopyMs;
        d.ueGpuMs = ueGpuMs - o.ueGpuMs;
        d.uploadMs = uploadMs - o.uploadMs;
        d.lagDraws = lagDraws - o.lagDraws;
        return d;
    }
};

struct Stats {
    using Clock = std::chrono::steady_clock;
    Counters total;
    Counters windowStart;
    Clock::time_point windowTime = Clock::now();
    Counters lastSecond;
    double lastSecondLength = 0.0;  // seconds, 0 until a window closed

    void reset() { *this = Stats{}; }

    void tick() {
        const Clock::time_point now = Clock::now();
        const double elapsed = std::chrono::duration<double>(now - windowTime).count();
        if (elapsed < 1.0) return;
        lastSecond = total.minus(windowStart);
        lastSecondLength = elapsed;
        windowStart = total;
        windowTime = now;
    }
};
Stats gStats;

// Test hook: one line per draw while a draw log is open.
FILE* gDrawLog = nullptr;

void logDraw(const MString& destination) {
    if (!gDrawLog) return;
    const MRenderer* renderer = MRenderer::theRenderer();
    unsigned int targetWidth = 0, targetHeight = 0;
    if (renderer) renderer->outputTargetSize(targetWidth, targetHeight);
    std::fprintf(gDrawLog, "%.3f %u %u %d %d %s\n", MAnimControl::currentTime().value(), targetWidth, targetHeight,
                 MConditionMessage::getConditionState("playblasting") ? 1 : 0, MAnimControl::isPlaying() ? 1 : 0,
                 destination.length() ? destination.asUTF8() : "-");
    std::fflush(gDrawLog);
}

double average(double sum, uint64_t count) { return count ? sum / double(count) : 0.0; }

// For example "UE 31 fps | extract 2.8  write 0.3 | UE apply 1.0  render 2.9  readback 19.4 ms".
MString timingLine() {
    const Counters& s = gStats.lastSecond;
    if (gStats.lastSecondLength <= 0.0) return MString();
    char text[256];
    std::snprintf(text, sizeof(text),
                  "UE %.0f fps | extract %.1f  write %.1f | UE apply %.1f  render %.1f  readback %.1f ms",
                  double(s.ueFrames) / gStats.lastSecondLength, average(s.extractMs, s.requests),
                  average(s.writeMs, s.requests), average(s.ueApplyMs, s.ueFrames), average(s.ueRenderMs, s.ueFrames),
                  average(s.ueReadbackMs, s.ueFrames));
    return MString(text);
}

void copyShownFrame(const ipc::SlotView& slot) {
    if (!gFrameCopy.armed) return;
    UeFrameCopy& c = gFrameCopy;
    c.seq = slot.seq;
    c.knownFrame = false;
    for (const auto& [seq, frame] : gSentFrames)
        if (seq == slot.seq) {
            c.mayaFrame = frame;
            c.knownFrame = true;
        }
    c.width = slot.width;
    c.height = slot.height;
    c.color.resize(size_t(slot.width) * slot.height * 4);
    c.depth.resize(size_t(slot.width) * slot.height);
    for (uint32_t y = 0; y < slot.height; ++y) {
        std::memcpy(c.color.data() + size_t(y) * slot.width * 4, slot.color + size_t(y) * slot.colorPitch,
                    size_t(slot.width) * 4);
        std::memcpy(c.depth.data() + size_t(y) * slot.width,
                    reinterpret_cast<const std::byte*>(slot.depth) + size_t(y) * slot.depthPitch,
                    size_t(slot.width) * 4);
    }
}

// The same for a frame UE sent through shared GPU textures: read back from the
// quad's textures (debug only).
void copyShownFrameFromTextures(uint64_t seq, MTexture* color, MTexture* depth) {
    if (!gFrameCopy.armed || !color || !depth) return;
    UeFrameCopy& c = gFrameCopy;
    MTextureDescription desc;
    color->textureDescription(desc);
    int colorPitch = 0, depthPitch = 0;
    size_t slice = 0;
    auto* colorData = static_cast<const std::byte*>(color->rawData(colorPitch, slice));
    auto* depthData = static_cast<const std::byte*>(depth->rawData(depthPitch, slice));
    if (colorData && depthData) {
        c.seq = seq;
        c.knownFrame = false;
        for (const auto& [sentSeq, frame] : gSentFrames)
            if (sentSeq == seq) {
                c.mayaFrame = frame;
                c.knownFrame = true;
            }
        c.width = desc.fWidth;
        c.height = desc.fHeight;
        c.color.resize(size_t(c.width) * c.height * 4);
        c.depth.resize(size_t(c.width) * c.height);
        for (uint32_t y = 0; y < c.height; ++y) {
            std::memcpy(c.color.data() + size_t(y) * c.width * 4, colorData + size_t(y) * colorPitch, size_t(c.width) * 4);
            std::memcpy(c.depth.data() + size_t(y) * c.width, depthData + size_t(y) * depthPitch, size_t(c.width) * 4);
        }
    }
    MTexture::freeRawData(const_cast<std::byte*>(colorData));
    MTexture::freeRawData(const_cast<std::byte*>(depthData));
}

// Maya's side of the shared GPU textures, for the current connection.
LuvGpuReceive& gpuReceive() {
    static LuvGpuReceive receive;
    return receive;
}

bool isOpenGL() {
    MRenderer* renderer = MRenderer::theRenderer();
    return renderer && (renderer->drawAPI() & kOpenGLCoreProfile) != 0;
}
}  // namespace

void LuvRenderOverride::setShaderFolder(const MString& folder) { gShaderFolder = folder; }

// ---------------------------------------------------------------------------
// Operation 1: the UE image
// ---------------------------------------------------------------------------

class LuvImageQuad : public MQuadRender {
public:
    LuvImageQuad() : MQuadRender("luvUeImage") {}
    ~LuvImageQuad() override { release(); }

    const MShaderInstance* shader() override {
        ensureShader();
        return shader_;
    }

    MClearOperation& clearOperation() override {
        mClearOperation.setMask((unsigned int)MClearOperation::kClearAll);
        return mClearOperation;
    }

    // The quad writes depth everywhere, whatever is already there.
    const MDepthStencilState* depthStencilStateOverride() override {
        if (!depthState_) {
            MDepthStencilStateDesc desc;
            desc.depthEnable = true;
            desc.depthWriteEnable = true;
            desc.depthFunc = MStateManager::kCompareAlways;
            depthState_ = MStateManager::acquireDepthStencilState(desc);
        }
        return depthState_;
    }

    bool ready() const { return shader_ && colorTex_ && depthTex_; }
    bool hasSize(int width, int height) const { return int(width_) == width && int(height_) == height; }

    // Shared with the manipulator composite, which tests against the same depth.
    MTexture* depthTexture() const { return depthTex_; }
    const float* projZ() const { return projZ_; }
    const float* depthRemap() const { return remap_; }
    void imageSize(float out[2]) const {
        out[0] = float(width_);
        out[1] = float(height_);
    }

    void upload(const ipc::SlotView& slot) {
        MRenderer* renderer = MRenderer::theRenderer();
        MTextureManager* textures = renderer ? renderer->getTextureManager() : nullptr;
        if (!textures) return;
        if (slot.width != width_ || slot.height != height_) {
            releaseTextures();
            width_ = slot.width;
            height_ = slot.height;
        }
        colorTex_ = updateTexture(textures, colorTex_, "luvUeColor", kB8G8R8A8, slot.color, slot.colorPitch);
        depthTex_ = updateTexture(textures, depthTex_, "luvUeDepth", kR32_FLOAT, slot.depth, slot.depthPitch);
        // The quad only joins the operation list once ready(), so the shader
        // must load here rather than wait for the first shader() call.
        ensureShader();
        bindParameters();
    }

    // A frame in shared GPU textures: copied on the GPU into the quad's own
    // textures. False when it could not be copied.
    bool uploadGpu(const ipc::SlotView& slot, protocol::ControlBlock* control) {
        MRenderer* renderer = MRenderer::theRenderer();
        MTextureManager* textures = renderer ? renderer->getTextureManager() : nullptr;
        if (!textures) return false;
        if (slot.width != width_ || slot.height != height_) {
            releaseTextures();
            width_ = slot.width;
            height_ = slot.height;
        }
        const bool fresh = !colorTex_ || !depthTex_;
        if (!colorTex_) colorTex_ = updateTexture(textures, nullptr, "luvUeColor", kB8G8R8A8, nullptr, width_ * 4);
        if (!depthTex_) depthTex_ = updateTexture(textures, nullptr, "luvUeDepth", kR32_FLOAT, nullptr, width_ * 4);
        if (!gpuReceive().copy(control, slot, colorTex_, depthTex_)) {
            // Textures made for this frame hold nothing yet: not shown.
            if (fresh) releaseTextures();
            return false;
        }
        ensureShader();
        bindParameters();
        return true;
    }

    MTexture* colorTexture() const { return colorTex_; }

    // UE sends a display-ready image, and Maya applies its view transform to
    // the whole viewport at the end. When color-managed viewing is on, the
    // shader first maps UE colors through the inverse view transform, so they
    // come out of Maya's transform unchanged. The inverse is sampled into a
    // lookup table, rebuilt whenever the view transform changes.
    // Maya before 2024 cannot apply its view transform backwards: there the
    // live panel's color-managed viewing is turned off while it shows UE
    // (ColorManagementHold), and no table is used.
    void setViewTransform([[maybe_unused]] const MFrameContext& frame) {
#if MAYA_API_VERSION >= 20240000
        const bool enabled = frame.getPostEffectEnabled(MFrameContext::kViewColorTransformEnabled);
        MString name;
        if (enabled) frame.viewTransformName(name);
#else
        const bool enabled = false;
        const MString name;
#endif
        if (enabled != lutEnabled_ || name != lutName_) {
            lutEnabled_ = enabled;
            lutName_ = name;
            if (enabled) buildLut(frame);
            bindParameters();
        }
    }

    // The z column of Maya's projection turns linear depth into device depth.
    void setProjection(const MMatrix& p, double nearClip) {
        projZ_[0] = float(p(2, 2));
        projZ_[1] = float(p(3, 2));
        projZ_[2] = float(p(2, 3));
        projZ_[3] = float(p(3, 3));
        // Detect the projection's depth range from where the near plane lands:
        // -1 (OpenGL style) needs remapping to [0, 1]; 0 (Direct3D style) does not.
        const double clipZ = -nearClip * p(2, 2) + p(3, 2);
        const double clipW = -nearClip * p(2, 3) + p(3, 3);
        const double ndcNear = clipW != 0.0 ? clipZ / clipW : 0.0;
        const bool minusOneToOne = std::fabs(ndcNear + 1.0) < std::fabs(ndcNear);
        remap_[0] = minusOneToOne ? 0.5f : 1.0f;
        remap_[1] = minusOneToOne ? 0.5f : 0.0f;
        bindParameters();
    }

private:
    void ensureShader() {
        if (shader_ || shaderFailed_) return;
        MRenderer* renderer = MRenderer::theRenderer();
        const MShaderManager* shaders = renderer ? renderer->getShaderManager() : nullptr;
        if (!shaders) return;
        const MString file = gShaderFolder + (isOpenGL() ? "/luvComposite.ogsfx" : "/luvComposite.fx");
        shader_ = shaders->getEffectsFileShader(file, "Main");
        if (!shader_) {
            shaderFailed_ = true;
            MGlobal::displayError("Live Unreal Viewport: could not load " + file + "; install Live Unreal Viewport again");
            return;
        }
        bindParameters();
    }

    void bindParameters() {
        if (!shader_) return;
        if (colorTex_) {
            MTextureAssignment a;
            a.texture = colorTex_;
            shader_->setParameter("gColorTex", a);
        }
        if (depthTex_) {
            MTextureAssignment a;
            a.texture = depthTex_;
            shader_->setParameter("gDepthTex", a);
        }
        const bool useLut = lutEnabled_ && lutTex_;
        if (useLut) {
            MTextureAssignment a;
            a.texture = lutTex_;
            shader_->setParameter("gLutTex", a);
        }
        shader_->setParameter("gUseLut", useLut);
        shader_->setParameter("gLutSize", float(kLutSize));
        const float size[2] = {float(width_), float(height_)};
        shader_->setParameter("gImageSize", size);
        shader_->setParameter("gProjZ", projZ_);
        shader_->setParameter("gDepthRemap", remap_);
        // UE rows start at the top. Maya's quad UVs already put texture row 0
        // at the top of the viewport on both Direct3D and OpenGL.
        shader_->setParameter("gFlipV", false);
    }

    MTexture* updateTexture(MTextureManager* textures, MTexture* texture, const char* name, MRasterFormat format,
                            const void* data, uint32_t pitch) {
        if (texture) {
            texture->update(data, false, pitch);
            return texture;
        }
        MTextureDescription desc;
        desc.setToDefault2DTexture();
        desc.fWidth = width_;
        desc.fHeight = height_;
        desc.fDepth = 1;
        desc.fFormat = format;
        desc.fBytesPerRow = pitch;
        desc.fBytesPerSlice = pitch * height_;
        // The texture manager caches textures by name and can hand back the
        // cached one, at its old size, for a name it has seen. A name unique
        // to this acquisition always gives a texture of the size asked for.
        MString unique;
        unique.format("^1s_^2sx^3s_^4s", MString(name), MString() + int(width_), MString() + int(height_),
                      MString() + int(++textureSerial_));
        return textures->acquireTexture(unique, desc, data, false);
    }

    // Table layout: kLutSize slices of kLutSize x kLutSize side by side, blue
    // picks the slice, red runs across a slice, green down it.
    void buildLut([[maybe_unused]] const MFrameContext& frame) {
#if MAYA_API_VERSION >= 20240000
        MRenderer* renderer = MRenderer::theRenderer();
        MTextureManager* textures = renderer ? renderer->getTextureManager() : nullptr;
        if (!textures) return;
        const int n = kLutSize;
        std::vector<float> data(size_t(n) * n * n * 4);
        const float step = 1.0f / float(n - 1);
        for (int b = 0; b < n; ++b)
            for (int g = 0; g < n; ++g)
                for (int r = 0; r < n; ++r) {
                    const MColor in(r * step, g * step, b * step, 1.0f);
                    const MColor out = frame.applyViewTransform(in, MFrameContext::kInverse);
                    float* texel = &data[(size_t(g) * n * n + size_t(b) * n + r) * 4];
                    texel[0] = out.r;
                    texel[1] = out.g;
                    texel[2] = out.b;
                    texel[3] = 1.0f;
                }
        if (lutTex_) textures->releaseTexture(lutTex_);
        MTextureDescription desc;
        desc.setToDefault2DTexture();
        desc.fWidth = n * n;
        desc.fHeight = n;
        desc.fDepth = 1;
        desc.fFormat = kR32G32B32A32_FLOAT;
        desc.fBytesPerRow = n * n * 4 * sizeof(float);
        desc.fBytesPerSlice = desc.fBytesPerRow * n;
        MString unique;  // unique per build, see updateTexture
        unique.format("luvViewTransformInverse_^1s", MString() + int(++textureSerial_));
        lutTex_ = textures->acquireTexture(unique, desc, data.data(), false);
#endif
    }

    void releaseTextures() {
        MRenderer* renderer = MRenderer::theRenderer();
        MTextureManager* textures = renderer ? renderer->getTextureManager() : nullptr;
        if (textures) {
            if (colorTex_) textures->releaseTexture(colorTex_);
            if (depthTex_) textures->releaseTexture(depthTex_);
        }
        colorTex_ = nullptr;
        depthTex_ = nullptr;
    }

    void release() {
        releaseTextures();
        MRenderer* renderer = MRenderer::theRenderer();
        MTextureManager* textures = renderer ? renderer->getTextureManager() : nullptr;
        if (lutTex_ && textures) textures->releaseTexture(lutTex_);
        lutTex_ = nullptr;
        const MShaderManager* shaders = renderer ? renderer->getShaderManager() : nullptr;
        if (shader_ && shaders) shaders->releaseShader(shader_);
        shader_ = nullptr;
        if (depthState_) MStateManager::releaseDepthStencilState(depthState_);
        depthState_ = nullptr;
    }

    MShaderInstance* shader_ = nullptr;
    bool shaderFailed_ = false;
    const MDepthStencilState* depthState_ = nullptr;
    MTexture* colorTex_ = nullptr;
    MTexture* depthTex_ = nullptr;
    unsigned textureSerial_ = 0;
    static constexpr int kLutSize = 33;
    MTexture* lutTex_ = nullptr;
    bool lutEnabled_ = false;
    MString lutName_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    float projZ_[4] = {0.0f, 0.0f, -1.0f, 0.0f};
    float remap_[2] = {1.0f, 0.0f};
};

// ---------------------------------------------------------------------------
// Operation 5: the Maya scene
// ---------------------------------------------------------------------------

class LuvSceneRender : public MSceneRender {
public:
    LuvSceneRender() : MSceneRender("luvMaya") {}

    void setUeImageShown(bool shown) { ueImageShown_ = shown; }
    void setBackground(const MFrameContext::BackgroundParams& params) { background_ = params; }

    // Over the UE image nothing is cleared, so the UE color and depth stay.
    // Without it the view is cleared to Maya's own background (color or
    // gradient), as Viewport 2.0 draws it.
    MClearOperation& clearOperation() override {
        if (ueImageShown_) {
            mClearOperation.setMask((unsigned int)MClearOperation::kClearNone);
            return mClearOperation;
        }
        mClearOperation.setMask((unsigned int)MClearOperation::kClearAll);
        float color1[4] = {background_.clearColor1.r, background_.clearColor1.g, background_.clearColor1.b,
                           background_.clearColor1.a};
        float color2[4] = {background_.clearColor2.r, background_.clearColor2.g, background_.clearColor2.b,
                           background_.clearColor2.a};
        mClearOperation.setOverridesColors(true);
        mClearOperation.setClearColor(color1);
        mClearOperation.setClearColor2(color2);
        mClearOperation.setClearGradient(background_.displayGradient);
        mClearOperation.setClearDepth(background_.clearDepthValue);
        mClearOperation.setClearStencil(background_.clearStencilValue);
        return mClearOperation;
    }

    // Over the UE image manipulators get their own pass (operations 7 and 8)
    // and polygon meshes are left out: UE draws the streamed ones, and
    // operation 6 draws the luvMayaOnly ones. Without it this pass draws
    // everything, as Viewport 2.0 does.
    MObjectTypeExclusions objectTypeExclusions() override { return MObjectTypeExclusions(exclusions()); }
    MUint64 getObjectTypeExclusions() override { return exclusions(); }

private:
    MUint64 exclusions() const {
        return ueImageShown_ ? MUint64(kExcludeManipulators) | MUint64(kExcludeMeshes) : MUint64(0);
    }

    bool ueImageShown_ = false;
    MFrameContext::BackgroundParams background_{false, true, true, true, MColor(0.36f, 0.36f, 0.36f, 1.0f),
                                                MColor(0.36f, 0.36f, 0.36f, 1.0f), 1.0f, 0};
};

// ---------------------------------------------------------------------------
// Operations 2 and 4: the viewport depth rebuilt from the UE depth, without color
// ---------------------------------------------------------------------------
//
// A selection wireframe lies on the very surface UE drew, and UE's depth of
// that surface moves by a fraction of a texel from frame to frame (temporal
// anti-aliasing jitter), so wire pixels would pass and fail the depth test in
// turn. The pushed pass rewrites the viewport depth from the UE depth moved
// slightly away from the camera (by the surface slope per texel, see
// gDepthPush in luvComposite) just before the wireframe; the restore pass
// writes the unmoved depth back for the operations after it.

class LuvUeDepthQuad : public MQuadRender {
public:
    LuvUeDepthQuad(const MString& name, const LuvImageQuad& ue, float slopePush, float relativePush)
        : MQuadRender(name), ue_(ue) {
        push_[0] = slopePush;
        push_[1] = relativePush;
    }
    ~LuvUeDepthQuad() override {
        MRenderer* renderer = MRenderer::theRenderer();
        const MShaderManager* shaders = renderer ? renderer->getShaderManager() : nullptr;
        if (shader_ && shaders) shaders->releaseShader(shader_);
        if (depthState_) MStateManager::releaseDepthStencilState(depthState_);
        if (blendState_) MStateManager::releaseBlendState(blendState_);
    }

    const MShaderInstance* shader() override {
        if (!shader_ && !shaderFailed_) {
            MRenderer* renderer = MRenderer::theRenderer();
            const MShaderManager* shaders = renderer ? renderer->getShaderManager() : nullptr;
            if (!shaders) return nullptr;
            const MString file = gShaderFolder + (isOpenGL() ? "/luvComposite.ogsfx" : "/luvComposite.fx");
            shader_ = shaders->getEffectsFileShader(file, "Main");
            if (!shader_) {
                shaderFailed_ = true;
                MGlobal::displayError("Live Unreal Viewport: could not load " + file + "; install Live Unreal Viewport again");
                return nullptr;
            }
        }
        if (!shader_ || !ue_.depthTexture()) return nullptr;
        MTextureAssignment depth;
        depth.texture = ue_.depthTexture();
        shader_->setParameter("gDepthTex", depth);
        if (ue_.colorTexture()) {
            MTextureAssignment color;
            color.texture = ue_.colorTexture();
            shader_->setParameter("gColorTex", color);
        }
        float size[2];
        ue_.imageSize(size);
        shader_->setParameter("gImageSize", size);
        shader_->setParameter("gProjZ", ue_.projZ());
        shader_->setParameter("gDepthRemap", ue_.depthRemap());
        shader_->setParameter("gDepthPush", push_);
        shader_->setParameter("gUseLut", false);
        shader_->setParameter("gFlipV", false);
        return shader_;
    }

    MClearOperation& clearOperation() override {
        mClearOperation.setMask((unsigned int)MClearOperation::kClearNone);
        return mClearOperation;
    }

    // Depth written everywhere, color left alone.
    const MDepthStencilState* depthStencilStateOverride() override {
        if (!depthState_) {
            MDepthStencilStateDesc desc;
            desc.depthEnable = true;
            desc.depthWriteEnable = true;
            desc.depthFunc = MStateManager::kCompareAlways;
            depthState_ = MStateManager::acquireDepthStencilState(desc);
        }
        return depthState_;
    }
    const MBlendState* blendStateOverride() override {
        if (!blendState_) {
            MBlendStateDesc desc;
            desc.setDefaults();
            for (auto& target : desc.targetBlends) target.targetWriteMask = MBlendState::kNoChannels;
            blendState_ = MStateManager::acquireBlendState(desc);
        }
        return blendState_;
    }

private:
    const LuvImageQuad& ue_;
    float push_[2];
    MShaderInstance* shader_ = nullptr;
    bool shaderFailed_ = false;
    const MDepthStencilState* depthState_ = nullptr;
    const MBlendState* blendState_ = nullptr;
};

// ---------------------------------------------------------------------------
// Operations 3 and 6: a given set of shapes over the UE image
// ---------------------------------------------------------------------------

class LuvListRender : public MSceneRender {
public:
    LuvListRender(const MString& name, bool wireframe) : MSceneRender(name), wireframe_(wireframe) {}

    void setShapes(const MSelectionList& shapes) { shapes_ = shapes; }
    bool empty() const { return shapes_.isEmpty(); }

    const MSelectionList* objectSetOverride() override { return &shapes_; }
    MDisplayMode displayModeOverride() override { return wireframe_ ? kWireFrame : kNoDisplayModeOverride; }

    MClearOperation& clearOperation() override {
        mClearOperation.setMask((unsigned int)MClearOperation::kClearNone);
        return mClearOperation;
    }

    MObjectTypeExclusions objectTypeExclusions() override { return kExcludeManipulators; }
    MUint64 getObjectTypeExclusions() override { return MUint64(kExcludeManipulators); }

private:
    MSelectionList shapes_;
    bool wireframe_;
};

// ---------------------------------------------------------------------------
// Operations 7 and 8: manipulators over the UE image, hidden where UE
// geometry is in front
//
// Maya draws manipulators without testing them against the scene depth, so
// they cannot be depth-tested against the UE image directly. They are drawn
// alone into an offscreen color and depth pair instead; the composite quad
// then copies each manipulator pixel whose depth is nearer than the UE depth.
// Maya objects still never hide a manipulator, as in Maya's own viewport.
// ---------------------------------------------------------------------------

class LuvManipRender : public MSceneRender {
public:
    LuvManipRender() : MSceneRender("luvManipulators") {}

    void setTargets(MRenderTarget* color, MRenderTarget* depth) {
        targets_[0] = color;
        targets_[1] = depth;
    }

    MRenderTarget* const* targetOverrideList(unsigned int& listSize) override {
        listSize = targets_[0] && targets_[1] ? 2 : 0;
        return listSize ? targets_ : nullptr;
    }

    MClearOperation& clearOperation() override {
        mClearOperation.setMask((unsigned int)MClearOperation::kClearAll);
        float transparent[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        mClearOperation.setClearColor(transparent);
        mClearOperation.setClearGradient(false);
        mClearOperation.setClearDepth(1.0f);
        return mClearOperation;
    }

    MSceneFilterOption renderFilterOverride() override { return kRenderUIItems; }
    MObjectTypeExclusions objectTypeExclusions() override {
        return MObjectTypeExclusions(~(unsigned int)kExcludeManipulators);
    }
    MUint64 getObjectTypeExclusions() override { return ~MUint64(kExcludeManipulators); }

private:
    MRenderTarget* targets_[2] = {nullptr, nullptr};
};

class LuvManipComposite : public MQuadRender {
public:
    explicit LuvManipComposite(const LuvImageQuad& ue) : MQuadRender("luvManipComposite"), ue_(ue) {}
    ~LuvManipComposite() override {
        MRenderer* renderer = MRenderer::theRenderer();
        const MShaderManager* shaders = renderer ? renderer->getShaderManager() : nullptr;
        if (shader_ && shaders) shaders->releaseShader(shader_);
        if (depthState_) MStateManager::releaseDepthStencilState(depthState_);
    }

    void setInputs(MRenderTarget* color, MRenderTarget* depth) {
        color_ = color;
        depth_ = depth;
    }

    const MShaderInstance* shader() override {
        if (!shader_ && !shaderFailed_) {
            MRenderer* renderer = MRenderer::theRenderer();
            const MShaderManager* shaders = renderer ? renderer->getShaderManager() : nullptr;
            if (!shaders) return nullptr;
            const MString file = gShaderFolder + (isOpenGL() ? "/luvManipComposite.ogsfx" : "/luvManipComposite.fx");
            shader_ = shaders->getEffectsFileShader(file, "Main");
            if (!shader_) {
                shaderFailed_ = true;
                MGlobal::displayError("Live Unreal Viewport: could not load " + file + "; install Live Unreal Viewport again");
                return nullptr;
            }
        }
        if (!shader_) return nullptr;
        MRenderTargetAssignment colorAssignment{color_};
        MRenderTargetAssignment depthAssignment{depth_};
        shader_->setParameter("gManipColor", colorAssignment);
        shader_->setParameter("gManipDepth", depthAssignment);
        const bool testUe = ue_.depthTexture() != nullptr;
        if (testUe) {
            MTextureAssignment a;
            a.texture = ue_.depthTexture();
            shader_->setParameter("gUeDepthTex", a);
        }
        shader_->setParameter("gTestUeDepth", testUe);
        shader_->setParameter("gProjZ", ue_.projZ());
        shader_->setParameter("gDepthRemap", ue_.depthRemap());
        return shader_;
    }

    MClearOperation& clearOperation() override {
        mClearOperation.setMask((unsigned int)MClearOperation::kClearNone);
        return mClearOperation;
    }

    // The composite neither tests nor changes the viewport depth.
    const MDepthStencilState* depthStencilStateOverride() override {
        if (!depthState_) {
            MDepthStencilStateDesc desc;
            desc.depthEnable = false;
            desc.depthWriteEnable = false;
            depthState_ = MStateManager::acquireDepthStencilState(desc);
        }
        return depthState_;
    }

private:
    const LuvImageQuad& ue_;
    MShaderInstance* shader_ = nullptr;
    bool shaderFailed_ = false;
    const MDepthStencilState* depthState_ = nullptr;
    MRenderTarget* color_ = nullptr;
    MRenderTarget* depth_ = nullptr;
};

// ---------------------------------------------------------------------------
// Operation 9: HUD with a status line
// ---------------------------------------------------------------------------

class LuvHudRender : public MHUDRender {
public:
    void setStatus(const MString& text) { status_ = text; }
    // A red line above the status line; empty hides it.
    void setWarning(const MString& text) { warning_ = text; }
    // An orange line above those, naming what UE does not get; empty hides it.
    void setNotice(const MString& text) { notice_ = text; }

    bool hasUIDrawables() const override { return true; }

    void addUIDrawables(MUIDrawManager& draw, const MFrameContext& frame) override {
        int x = 0, y = 0, w = 0, h = 0;
        frame.getViewportDimensions(x, y, w, h);
        draw.beginDrawable();
        draw.setColor(MColor(1.0f, 0.85f, 0.3f));
        draw.text2d(MPoint(12.0, double(h) - 28.0), status_, MUIDrawManager::kLeft);
        double lineY = double(h) - 46.0;
        if (warning_.length() > 0) {
            draw.setColor(MColor(1.0f, 0.25f, 0.2f));
            draw.text2d(MPoint(12.0, lineY), warning_, MUIDrawManager::kLeft);
            lineY -= 18.0;
        }
        if (notice_.length() > 0) {
            draw.setColor(MColor(1.0f, 0.55f, 0.1f));
            draw.text2d(MPoint(12.0, lineY), notice_, MUIDrawManager::kLeft);
        }
        draw.endDrawable();
    }

private:
    MString status_;
    MString warning_;
    MString notice_;
};

// ---------------------------------------------------------------------------

LuvRenderOverride::LuvRenderOverride(const MString& name)
    : MRenderOverride(name),
      quad_(std::make_unique<LuvImageQuad>()),
      scene_(std::make_unique<LuvSceneRender>()),
      mayaOnly_(std::make_unique<LuvListRender>("luvMayaOnly", false)),
      selection_(std::make_unique<LuvListRender>("luvSelection", true)),
      selectionDepth_(std::make_unique<LuvUeDepthQuad>("luvSelectionDepth", *quad_, kWirePushSlope, kWirePushRelative)),
      restoreDepth_(std::make_unique<LuvUeDepthQuad>("luvRestoreDepth", *quad_, 0.0f, 0.0f)),
      manip_(std::make_unique<LuvManipRender>()),
      manipComposite_(std::make_unique<LuvManipComposite>(*quad_)),
      hud_(std::make_unique<LuvHudRender>()),
      present_(std::make_unique<MPresentTarget>("luvPresent")) {
    playblastCallback_ = MConditionMessage::addConditionCallback(
        "playblasting",
        [](bool state, void* self) {
            if (state) static_cast<LuvRenderOverride*>(self)->playblastStarted_ = true;
        },
        this);
}

LuvRenderOverride::~LuvRenderOverride() {
    if (playblastCallback_) MMessage::removeCallback(playblastCallback_);
    gColorManagementHold.releaseAll();
    releaseManipTargets();
}

void LuvRenderOverride::releaseManipTargets() {
    MRenderer* renderer = MRenderer::theRenderer();
    const MRenderTargetManager* targets = renderer ? renderer->getRenderTargetManager() : nullptr;
    if (targets) {
        if (manipColor_) targets->releaseRenderTarget(manipColor_);
        if (manipDepth_) targets->releaseRenderTarget(manipDepth_);
    }
    manipColor_ = nullptr;
    manipDepth_ = nullptr;
}

// Offscreen color and depth for the manipulator pass, at the viewport size.
bool LuvRenderOverride::ensureManipTargets() {
    MRenderer* renderer = MRenderer::theRenderer();
    const MRenderTargetManager* targets = renderer ? renderer->getRenderTargetManager() : nullptr;
    unsigned int width = 0, height = 0;
    if (!targets || renderer->outputTargetSize(width, height) != MS::kSuccess || width == 0 || height == 0)
        return false;
    const MRenderTargetDescription colorDesc("luvManipColor", width, height, 1, kR8G8B8A8_UNORM, 1, false);
    const MRenderTargetDescription depthDesc("luvManipDepth", width, height, 1, kD32_FLOAT, 1, false);
    if (manipColor_ && manipDepth_) {
        manipColor_->updateDescription(colorDesc);
        manipDepth_->updateDescription(depthDesc);
    } else {
        releaseManipTargets();
        manipColor_ = targets->acquireRenderTarget(colorDesc);
        manipDepth_ = targets->acquireRenderTarget(depthDesc);
    }
    return manipColor_ && manipDepth_;
}

DrawAPI LuvRenderOverride::supportedDrawAPIs() const { return DrawAPI(kDirectX11 | kOpenGLCoreProfile); }

// Writes and submits one request; the caller owns the send. Returns the seq
// sent, or 0 when nothing was written.
uint64_t LuvRenderOverride::sendRequest(ipc::ClientSession& session, const MFrameContext& frame, uint32_t flags,
                                        const RenderOptions& options) {
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    tracker.update();
    if (tracker.fullSyncPending()) flags |= protocol::kRequestFullSync;
    RequestTiming timing;
    if (!writeRequest(session, &frame, nextSeq_, flags, &timing, options)) return 0;
    return submitWritten(session, timing);
}

// Submits the request just written and commits the scene changes it carries.
uint64_t LuvRenderOverride::submitWritten(ipc::ClientSession& session, const RequestTiming& timing) {
    session.submit();
    ++gStats.total.requests;
    gStats.total.extractMs += timing.extractMs;
    gStats.total.writeMs += timing.writeMs;
    rememberSentFrame(nextSeq_);
    LuvSceneTracker::get().commit();
    return nextSeq_++;
}

// An interactive draw sends its view and the scene changes. Once the request
// has repeated the last one exactly for kSettleDelay (camera, time, settings
// and scene all unchanged: the user stopped), it goes once more with the
// warm-up passes, so UE's image settles: the motion blur and temporal smear
// of the last move go away. A redraw is booked for that moment, as nothing
// else may draw then. Repeats sooner than that (a redraw that shows UE's
// answer between two steps of a drag) send nothing. After the settle,
// identical draws send nothing (the send stays owned) until something
// changes, or until a second has passed since the last send: a later redraw
// then shows what changed on the UE side only (its own animation, edits in
// the editor). The redraw that shows UE's answer comes sooner than that, so
// this never loops.
void LuvRenderOverride::sendInteractive(ipc::ClientSession& session, const MFrameContext& frame) {
    constexpr auto kSettleDelay = std::chrono::milliseconds(200);
    constexpr auto kIdleResend = std::chrono::seconds(1);
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    tracker.update();
    const uint32_t flags = tracker.fullSyncPending() ? protocol::kRequestFullSync : 0u;
    RequestTiming timing;
    uint64_t hash = 0;
    if (!writeRequest(session, &frame, nextSeq_, flags, &timing, {}, &hash)) return;
    const auto now = std::chrono::steady_clock::now();
    if (hash != lastRequestHash_) {
        lastRequestHash_ = hash;
        lastChangeTime_ = now;
        settleSent_ = false;
    } else if (settleSent_) {
        if (now - lastSendTime_ < kIdleResend) return;
    } else if (now - lastChangeTime_ < kSettleDelay) {
        LuvConnection::get().setRedrawPanel(destination_);
        LuvConnection::get().redrawAfter(
            std::chrono::duration_cast<std::chrono::milliseconds>(kSettleDelay - (now - lastChangeTime_)) +
            std::chrono::milliseconds(1));
        return;
    } else {
        RenderOptions settle;
        settle.warmupCount = LuvSettings::load().renderWarmup;
        if (!writeRequest(session, &frame, nextSeq_, flags, &timing, settle)) return;
        settleSent_ = true;
    }
    lastSendTime_ = now;
    LuvConnection::get().setRedrawPanel(destination_);
    submitWritten(session, timing);
}

// A playblast frame waits for UE to take the previous request, sends this
// frame as Deterministic | Playblast and waits for UE's image of it, so every
// playblast image carries its own frame. Both waits go on while UE is alive
// and its heartbeat moves; a heartbeat standing still for kStallLimit, or no
// frame for kFrameLimit while UE reports no busy reason (its editor held by a
// dialog), ends the wait with a warning. After that, frames do not wait: they are sent
// only when UE has taken the previous request, and the image shown is UE's
// last one. Once UE publishes the frame it did not answer in time, frames
// wait again.
void LuvRenderOverride::sendPlayblastFrame(ipc::ClientSession& session, const MFrameContext& frame) {
    using Outcome = ipc::ClientSession::WaitOutcome;
    constexpr auto kStallLimit = std::chrono::seconds(2);
    constexpr auto kFrameLimit = std::chrono::seconds(30);
    if (ueUnresponsive_) {
        const ipc::SlotView latest = session.acquireLatest();
        if (latest && latest.seq >= unansweredSeq_) {
            ueUnresponsive_ = false;
            hud_->setWarning(MString());
        }
    }
    const bool wait = !ueUnresponsive_;
    Outcome outcome = Outcome::Ok;
    if (wait) outcome = session.acquireSendWaiting(kStallLimit);
    else if (!session.tryAcquireSend(0)) return;
    uint64_t seq = 0;
    if (outcome == Outcome::Ok) {
        // A shot change in the camera sequencer switches the camera mid
        // playblast: UE must not carry the other camera's history over.
        MStatus status;
        const MDagPath cameraPath = frame.getCurrentCameraPath(&status);
        const MString camera = status ? cameraPath.fullPathName() : MString();
        if (camera != playblastCamera_) cameraCutPending_ = true;
        RenderOptions options = playblastOptions_;
        if (cameraCutPending_) options.flags |= protocol::kRenderCameraCut;
        seq = sendRequest(session, frame, protocol::kRequestDeterministic | protocol::kRequestPlayblast, options);
        if (seq == 0) return;
        cameraCutPending_ = false;
        playblastCamera_ = camera;
        if (!wait) return;
        ipc::SlotView slot;
        outcome = session.waitForFrame(seq, slot, kStallLimit, kFrameLimit);
    }
    if (outcome == Outcome::Timeout) {
        ueUnresponsive_ = true;
        // The request UE did not answer: this frame's, or the previous one
        // when UE did not even take that.
        unansweredSeq_ = seq != 0 ? seq : nextSeq_ - 1;
        const MString frameText = MString() + MAnimControl::currentTime().value();
        hud_->setWarning("UE not responding: playblast frames show the last UE image");
        MGlobal::displayWarning("Live Unreal Viewport: UE did not answer playblast frame " + frameText +
                                "; the playblast goes on with the last UE image.");
    }
    // PeerDied: the session is marked disconnected; the next draw says so.
}

void LuvRenderOverride::exchangeWithUe(const MFrameContext& frame) {
    LuvConnection& connection = LuvConnection::get();
    ipc::ClientSession* session = connection.session();
    LuvSceneTracker& tracker = LuvSceneTracker::get();
    if (!session) {
        showImage_ = false;
        // Not in playblast images, which then match Viewport 2.0's.
        hud_->setStatus(MConditionMessage::getConditionState("playblasting")
                            ? MString()
                            : MString("Live Unreal Viewport: UE not connected"));
        if (tracker.active() && !tracker.recording()) tracker.stop();
        return;
    }
    if (connection.connectionId() != connectionId_) {
        connectionId_ = connection.connectionId();
        shownSeq_ = 0;
        shownSlot_ = kNoSlot;
        lastRequestHash_ = 0;
        settleSent_ = false;
        gStats.reset();
        tracker.requestFullSync();  // a new session starts from an empty UE scene
        gpuReceive().advertise(session->control());
    }
    if (!tracker.active()) tracker.start();
    readUeEvents(*session);

    const bool playblast = MConditionMessage::getConditionState("playblasting");
    if (playblast != inPlayblast_ || (playblast && playblastStarted_)) {
        inPlayblast_ = playblast;
        playblastStarted_ = false;
        ueUnresponsive_ = false;
        hud_->setWarning(MString());
        if (playblast) {
            const LuvSettings settings = LuvSettings::load();
            playblastOptions_.warmupCount = settings.renderWarmup;
            playblastOptions_.engineWarmupCount = settings.engineWarmup;
            cameraCutPending_ = true;
            playblastCamera_ = MString();
        }
    }
    if (playblast) {
        sendPlayblastFrame(*session, frame);
    } else if (session->tryAcquireSend(0)) {
        // Interactive: send this draw's view and the scene changes if UE has
        // taken the previous request. Changes stay pending until a request
        // carries them.
        sendInteractive(*session, frame);
    }

    // Show the newest finished frame (a new request's, or an image UE
    // rendered again for an edit made in UE: same number, another slot).
    // A frame of another size was rendered for another viewport (or before
    // a resize) and is not shown here.
    int viewX = 0, viewY = 0, viewWidth = 0, viewHeight = 0;
    frame.getViewportDimensions(viewX, viewY, viewWidth, viewHeight);
    const ipc::SlotView slot = session->acquireLatest();
    bool shown = false;
    if (slot && (slot.seq != shownSeq_ || slot.index != shownSlot_) && int(slot.width) == viewWidth && int(slot.height) == viewHeight) {
        const auto uploadStart = std::chrono::steady_clock::now();
        if (slot.gpuValue != 0) {
            shown = quad_->uploadGpu(slot, session->control());
            if (shown) {
                ++gStats.total.gpuFrames;
                copyShownFrameFromTextures(slot.seq, quad_->colorTexture(), quad_->depthTexture());
            }
        } else {
            quad_->upload(slot);
            copyShownFrame(slot);
            shown = true;
        }
        gStats.total.uploadMs +=
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - uploadStart).count();
    }
    if (shown) {
        for (const auto& [seq, sentDraw] : gSentDraws)
            if (seq == slot.seq) gStats.total.lagDraws += double(gDrawIndex - sentDraw);
        ++gStats.total.ueFrames;
        gStats.total.ueApplyMs += slot.timing.applyMs;
        gStats.total.ueRenderMs += slot.timing.renderMs;
        gStats.total.ueReadbackMs += slot.timing.readbackMs;
        gStats.total.ueCopyMs += slot.timing.copyMs;
        gStats.total.ueGpuMs += slot.gpuMs;
        shownSeq_ = slot.seq;
        shownSlot_ = slot.index;
        gShownSeq = slot.seq;
        gShownMayaFrame = -1.0;
        for (const auto& [seq, sentFrame] : gSentFrames)
            if (seq == slot.seq) gShownMayaFrame = sentFrame;
    }

    MStatus status;
    MDagPath cameraPath = frame.getCurrentCameraPath(&status);
    MFnCamera camera;
    const double nearClip = status && camera.setObject(cameraPath) == MS::kSuccess ? camera.nearClippingPlane() : 0.1;
    quad_->setProjection(frame.getMatrix(MFrameContext::kProjectionMtx), nearClip);
    quad_->setViewTransform(frame);

    ++gStats.total.draws;
    ++gDrawIndex;
    gStats.tick();

    showImage_ = shownSeq_ != 0 && quad_->ready() && quad_->hasSize(viewWidth, viewHeight);
    MString hudText = showImage_ ? MString("Live Unreal Viewport: UE connected")
                                 : MString("Live Unreal Viewport: waiting for the first UE frame");
    const MString timing = timingLine();
    if (timing.length() > 0) hudText += MString("   ") + timing;
    // The status line is for working in the panel: playblast images stay
    // clean (a warning about a stalled UE still shows).
    hud_->setStatus(inPlayblast_ ? MString() : hudText);
}

namespace {
// The panel still shows this override on screen.
bool panelShowsOverride(const MString& panel, const MString& overrideName) {
    int exists = 0;
    MGlobal::executeCommand("modelEditor -exists \"" + panel + "\"", exists);
    if (!exists) return false;
    MString shown;
    MGlobal::executeCommand("modelEditor -query -rendererOverrideName \"" + panel + "\"", shown);
    if (shown != overrideName) return false;
    // A panel whose window was closed lives on without a control.
    MString control;
    MGlobal::executeCommand("panel -query -control \"" + panel + "\"", control);
    if (control.length() == 0) return false;
    int obscured = 1;
    if (!MGlobal::executeCommand("control -query -isObscured \"" + panel + "\"", obscured)) return false;
    return !obscured;
}
}  // namespace

// Whether this draw's panel is the live panel, taking that role when no
// other panel holds it. A playblast always takes it: its frames must be UE's.
bool LuvRenderOverride::takesLivePanel(const MString& destination) {
    if (destination.length() == 0 || destination == livePanel_) return true;
    if (MConditionMessage::getConditionState("playblasting") || livePanel_.length() == 0 ||
        !panelShowsOverride(livePanel_, name())) {
        livePanel_ = destination;
        shownSeq_ = 0;  // the image held is the previous panel's view
        shownSlot_ = kNoSlot;
        lastRequestHash_ = 0;
        settleSent_ = false;
        return true;
    }
    return false;
}

MStatus LuvRenderOverride::setup(const MString& destination) {
    logDraw(destination);
    destination_ = destination;
    LuvSceneTracker::get().onDraw(LuvConnection::get().isConnected());
    if (!takesLivePanel(destination)) {
        showImage_ = false;
        hud_->setStatus("Live Unreal Viewport: UE is shown in " + livePanel_ +
                        " only (one panel at a time); this panel draws Maya's view");
        if (!otherPanelWarned_) {
            otherPanelWarned_ = true;
            MGlobal::displayWarning("Live Unreal Viewport: UE renders one view, so only " + livePanel_ +
                                    " shows it. " + destination +
                                    " draws Maya's own view until that panel is closed, hidden or set to another renderer.");
        }
    } else {
        const MFrameContext* frame = getFrameContext();
        if (frame) exchangeWithUe(*frame);
        // Until color-managed viewing is off, the panel draws Maya's view, as
        // before UE's first frame. A playblast frame shows UE in any case.
        if (gColorManagementHold.update(destination, frame, LuvConnection::get().isConnected()) &&
            !MConditionMessage::getConditionState("playblasting"))
            showImage_ = false;
    }
    // Items Maya draws over the UE image without UE lighting; not in
    // playblast images.
    const LuvSceneTracker& items = LuvSceneTracker::get();
    const bool notice = LuvConnection::get().isConnected() && items.active() && !items.notSentItems().empty() &&
                        !MConditionMessage::getConditionState("playblasting") && notSent::showInViewport();
    hud_->setNotice(notice ? "Not in Unreal (drawn by Maya): " + items.notSentSummary() : MString());

    opCount_ = 0;
    const LuvSceneTracker& tracker = LuvSceneTracker::get();
    if (showImage_) {
        ops_[opCount_++] = quad_.get();
        // The wireframe goes right after the UE image, against the pushed
        // depth, which is then put back before Maya's own objects draw.
        selection_->setShapes(tracker.selectedStreamedShapes());
        if (!selection_->empty()) {
            ops_[opCount_++] = selectionDepth_.get();
            ops_[opCount_++] = selection_.get();
            ops_[opCount_++] = restoreDepth_.get();
        }
    }
    scene_->setUeImageShown(showImage_);
    // From the second frame of a playblast on, Maya reports a background
    // that clears nothing and is opaque black; the last background that
    // clears the color is kept instead.
    if (const MFrameContext* frame = getFrameContext()) {
        MFrameContext::BackgroundParams background;
        frame->getBackgroundParameters(background);
        if (background.clearColorFlag) scene_->setBackground(background);
    }
    ops_[opCount_++] = scene_.get();
    if (showImage_) {
        mayaOnly_->setShapes(tracker.mayaOnlyShapes());
        if (!mayaOnly_->empty()) ops_[opCount_++] = mayaOnly_.get();
        if (ensureManipTargets()) {
            manip_->setTargets(manipColor_, manipDepth_);
            manipComposite_->setInputs(manipColor_, manipDepth_);
            ops_[opCount_++] = manip_.get();
            ops_[opCount_++] = manipComposite_.get();
        }
    }
    ops_[opCount_++] = hud_.get();
    ops_[opCount_++] = present_.get();
    return MS::kSuccess;
}

MStatus LuvRenderOverride::cleanup() {
    current_ = -1;
    return MS::kSuccess;
}

bool LuvRenderOverride::startOperationIterator() {
    current_ = 0;
    return opCount_ > 0;
}

MRenderOperation* LuvRenderOverride::renderOperation() {
    return current_ >= 0 && current_ < opCount_ ? ops_[current_] : nullptr;
}

bool LuvRenderOverride::nextRenderOperation() {
    ++current_;
    return current_ < opCount_;
}

bool debugDrawLog(const MString& path) {
    if (gDrawLog) {
        std::fclose(gDrawLog);
        gDrawLog = nullptr;
    }
    if (path.length() == 0) return true;
    if (_wfopen_s(&gDrawLog, path.asWChar(), L"w") != 0) gDrawLog = nullptr;
    if (!gDrawLog) return false;
    std::fprintf(gDrawLog, "# time targetWidth targetHeight playblasting playing destination\n");
    return true;
}

MString verboseStatus() {
    const Counters& t = gStats.total;
    const Counters& s = gStats.lastSecond;
    const double len = gStats.lastSecondLength;
    char text[1024];
    std::snprintf(text, sizeof(text),
                  "draws=%llu requests=%llu ueFrames=%llu gpuFrames=%llu extractMsTotal=%.3f writeMsTotal=%.3f ueApplyMsTotal=%.3f "
                  "ueRenderMsTotal=%.3f ueReadbackMsTotal=%.3f ueCopyMsTotal=%.3f ueGpuMsTotal=%.3f uploadMsTotal=%.3f lagDrawsTotal=%.1f drawFps=%.1f ueFps=%.1f extractMs=%.2f writeMs=%.2f "
                  "ueApplyMs=%.2f ueRenderMs=%.2f ueReadbackMs=%.2f lastSentSeq=%llu shownSeq=%llu shownFrame=%.3f",
                  (unsigned long long)t.draws, (unsigned long long)t.requests, (unsigned long long)t.ueFrames,
                  (unsigned long long)t.gpuFrames,
                  t.extractMs, t.writeMs, t.ueApplyMs, t.ueRenderMs, t.ueReadbackMs, t.ueCopyMs, t.ueGpuMs, t.uploadMs, t.lagDraws,
                  len > 0.0 ? double(s.draws) / len : 0.0, len > 0.0 ? double(s.ueFrames) / len : 0.0,
                  average(s.extractMs, s.requests), average(s.writeMs, s.requests), average(s.ueApplyMs, s.ueFrames),
                  average(s.ueRenderMs, s.ueFrames), average(s.ueReadbackMs, s.ueFrames),
                  (unsigned long long)(gSentFrames.empty() ? 0 : gSentFrames.back().first),
                  (unsigned long long)gShownSeq, gShownMayaFrame);
    return MString(text);
}

bool debugSaveUeFrame(const MString& folder, MString& result) {
    UeFrameCopy& c = gFrameCopy;
    if (!c.armed) {
        c = UeFrameCopy{};
        c.armed = true;
    }
    if (c.seq == 0 || !c.knownFrame) {
        result = "none";
        return true;
    }
    char base[64];
    std::snprintf(base, sizeof(base), "/ue_%04ld", std::lround(c.mayaFrame));
    const std::string stem = std::string(folder.asUTF8()) + base;
    if (!tools::writePngBgra(stem + ".png", c.color.data(), c.width, c.height, c.width * 4) ||
        !tools::writePfm(stem + ".pfm", c.depth.data(), c.width, c.height, c.width * 4)) {
        result = MString("cannot write ") + stem.c_str();
        return false;
    }
    result = MString() + c.mayaFrame + " " + double(c.seq);
    return true;
}

}  // namespace luv
