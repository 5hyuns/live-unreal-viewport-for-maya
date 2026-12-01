#include "LuvGpuReceive.h"

#include <d3d11_4.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <maya/MGlobal.h>
#include <maya/MTextureManager.h>
#include <maya/MViewport2Renderer.h>

using Microsoft::WRL::ComPtr;
using namespace luv;
using namespace luv::protocol;

namespace {
uint64_t luidValue(const LUID& luid) { return uint64_t(luid.LowPart) | (uint64_t(uint32_t(luid.HighPart)) << 32); }

HANDLE asHandle(uint64_t value) { return reinterpret_cast<HANDLE>(uintptr_t(value)); }

// The D3D11 texture behind a VP2 texture, or null. The handle VP2 gives is a
// COM object, a texture or a shader resource view of one; ask it which.
ComPtr<ID3D11Texture2D> nativeTexture(MHWRender::MTexture* texture) {
    ComPtr<ID3D11Texture2D> result;
    auto* object = texture ? static_cast<IUnknown*>(texture->resourceHandle()) : nullptr;
    if (!object) return result;
    if (SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&result)))) return result;
    ComPtr<ID3D11View> view;
    if (SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&view)))) {
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        if (resource) resource.As(&result);
    }
    return result;
}
}  // namespace

struct LuvGpuReceive::Impl {
    ComPtr<ID3D11Device1> device;
    ComPtr<ID3D11Device5> device5;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Texture2D> color[kGpuTextures];
    ComPtr<ID3D11Texture2D> depth[kGpuTextures];
    ComPtr<ID3D11Fence> mayaFence;
    uint32_t openedGen = 0;
    uint64_t mayaValue = 0;
    bool off = false;
};

LuvGpuReceive::LuvGpuReceive() : impl_(new Impl) {}

LuvGpuReceive::~LuvGpuReceive() {
    delete impl_;
    kept_.close();
}

bool LuvGpuReceive::KeptSet::matches(const ControlBlock& control) const {
    if (gen == 0 || control.uePid != uePid || ipc::atomicLoad(control.gpuGen) != gen) return false;
    for (uint32_t i = 0; i < kGpuTextures; ++i)
        if (control.colorHandle[i] != color[i] || control.depthHandle[i] != depth[i]) return false;
    return control.ueFenceHandle == ueFence && control.mayaFenceHandle == mayaFence;
}

void LuvGpuReceive::KeptSet::take(const ControlBlock& control) {
    close();
    uePid = control.uePid;
    gen = ipc::atomicLoad(control.gpuGen);
    for (uint32_t i = 0; i < kGpuTextures; ++i) {
        color[i] = control.colorHandle[i];
        depth[i] = control.depthHandle[i];
    }
    ueFence = control.ueFenceHandle;
    mayaFence = control.mayaFenceHandle;
    mayaValue = 0;
}

void LuvGpuReceive::KeptSet::close() {
    for (uint32_t i = 0; i < kGpuTextures; ++i) {
        if (color[i]) CloseHandle(asHandle(color[i]));
        if (depth[i]) CloseHandle(asHandle(depth[i]));
    }
    if (ueFence) CloseHandle(asHandle(ueFence));
    if (mayaFence) CloseHandle(asHandle(mayaFence));
    *this = KeptSet();
}

void LuvGpuReceive::reset() {
    delete impl_;
    impl_ = new Impl;
}

void LuvGpuReceive::advertise(ControlBlock* control) {
    reset();
    if (!control) return;
    uint32_t able = 0;
    MHWRender::MRenderer* renderer = MHWRender::MRenderer::theRenderer();
    if (renderer && (renderer->drawAPI() & MHWRender::kDirectX11) != 0) {
        auto* base = static_cast<ID3D11Device*>(renderer->GPUDeviceHandle());
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<ID3D11DeviceContext> immediate;
        DXGI_ADAPTER_DESC desc = {};
        if (base && SUCCEEDED(base->QueryInterface(IID_PPV_ARGS(&impl_->device))) &&
            SUCCEEDED(base->QueryInterface(IID_PPV_ARGS(&impl_->device5))) &&
            SUCCEEDED(base->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
            SUCCEEDED(adapter->GetDesc(&desc))) {
            base->GetImmediateContext(&immediate);
            if (immediate && SUCCEEDED(immediate.As(&impl_->context))) {
                control->mayaAdapterLuid = luidValue(desc.AdapterLuid);
                able = 1;
            }
        }
    }
    ipc::atomicStore(control->mayaGpu, able);
}

bool LuvGpuReceive::open(ControlBlock* control) {
    Impl& d = *impl_;
    const uint32_t gen = ipc::atomicLoad(control->gpuGen);
    for (auto& t : d.color) t.Reset();
    for (auto& t : d.depth) t.Reset();
    d.mayaFence.Reset();
    d.mayaValue = 0;
    d.openedGen = gen;
    if (control->gpuPid != GetCurrentProcessId()) return false;

    // The handles were duplicated into this process for this set. A set this
    // Maya opened before (an earlier connection to the same editor) comes
    // with the same handle numbers: they are the kept ones, still open, and
    // the fence goes on from the value Maya signaled last. Any other set
    // replaces the kept one, whose handles are closed then.
    if (!kept_.matches(*control)) kept_.take(*control);
    d.mayaValue = kept_.mayaValue;
    bool ok = true;
    for (uint32_t i = 0; i < kGpuTextures; ++i) {
        HANDLE c = asHandle(kept_.color[i]);
        HANDLE z = asHandle(kept_.depth[i]);
        ok = ok && c && z && SUCCEEDED(d.device->OpenSharedResource1(c, IID_PPV_ARGS(&d.color[i]))) &&
             SUCCEEDED(d.device->OpenSharedResource1(z, IID_PPV_ARGS(&d.depth[i])));
    }
    // UE publishes a slot only once its fence has passed, so Maya never
    // waits on it; only Maya's own fence is opened.
    HANDLE mayaFence = asHandle(kept_.mayaFence);
    ok = ok && mayaFence && SUCCEEDED(d.device5->OpenSharedFence(mayaFence, IID_PPV_ARGS(&d.mayaFence)));
    return ok;
}

bool LuvGpuReceive::copy(ControlBlock* control, const ipc::SlotView& slot, MHWRender::MTexture* color,
                         MHWRender::MTexture* depth) {
    Impl& d = *impl_;
    if (d.off || !d.context || !control || slot.gpuPair >= kGpuTextures) return false;
    if (ipc::atomicLoad(control->gpuGen) != d.openedGen && !open(control)) {
        turnOff(control, "cannot open UE's shared textures");
        return false;
    }
    ComPtr<ID3D11Texture2D> dstColor = nativeTexture(color);
    ComPtr<ID3D11Texture2D> dstDepth = nativeTexture(depth);
    ID3D11Texture2D* srcColor = d.color[slot.gpuPair].Get();
    ID3D11Texture2D* srcDepth = d.depth[slot.gpuPair].Get();
    if (!dstColor || !dstDepth || !srcColor || !srcDepth || !d.mayaFence) {
        turnOff(control, "no texture to copy into");
        return false;
    }
    D3D11_TEXTURE2D_DESC a = {}, b = {};
    srcColor->GetDesc(&a);
    dstColor->GetDesc(&b);
    if (a.Width != b.Width || a.Height != b.Height) return false;  // a set of another size; skip this slot

    if (a.Format != b.Format && !(a.Format == DXGI_FORMAT_B8G8R8A8_UNORM && b.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS)) {
        turnOff(control, "Maya's texture format does not match");
        return false;
    }
    d.context->CopyResource(dstColor.Get(), srcColor);
    d.context->CopyResource(dstDepth.Get(), srcDepth);
    d.context->Signal(d.mayaFence.Get(), ++d.mayaValue);
    kept_.mayaValue = d.mayaValue;
    // Submit now: UE reuses the pair only once this signal has happened.
    d.context->Flush();
    ipc::atomicStore(control->mayaRelease[slot.gpuPair], d.mayaValue);
    ++framesCopied_;
    return true;
}

void LuvGpuReceive::turnOff(ControlBlock* control, const MString& why) {
    impl_->off = true;
    if (control) ipc::atomicStore(control->mayaGpu, 0u);
    MGlobal::displayWarning("Live Unreal Viewport: shared GPU textures are off for this connection (" + why +
                            "); UE images come through the CPU.");
}
