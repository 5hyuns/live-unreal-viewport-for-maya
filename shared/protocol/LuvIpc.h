// LuvIpc.h - Windows kernel objects and session logic shared by both peers.
//
// UE is the server (creates the control block, events and response region).
// Maya is the client (takes the client lock, creates the request region).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "LuvProtocol.h"

namespace luv::ipc {

using namespace luv::protocol;

// ---------------------------------------------------------------------------
// RAII wrappers
// ---------------------------------------------------------------------------

class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE h) : h_(h == INVALID_HANDLE_VALUE ? nullptr : h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& o) noexcept : h_(std::exchange(o.h_, nullptr)) {}
    Handle& operator=(Handle&& o) noexcept {
        if (this != &o) {
            reset();
            h_ = std::exchange(o.h_, nullptr);
        }
        return *this;
    }
    ~Handle() { reset(); }

    void reset() {
        if (h_) CloseHandle(h_);
        h_ = nullptr;
    }
    HANDLE get() const { return h_; }
    explicit operator bool() const { return h_ != nullptr; }

private:
    HANDLE h_ = nullptr;
};

class Mapping {
public:
    Mapping() = default;
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;
    Mapping(Mapping&& o) noexcept { *this = std::move(o); }
    Mapping& operator=(Mapping&& o) noexcept {
        if (this != &o) {
            close();
            handle_ = std::move(o.handle_);
            view_ = std::exchange(o.view_, nullptr);
            size_ = std::exchange(o.size_, 0);
        }
        return *this;
    }
    ~Mapping() { close(); }

    // Creates a new, zero-filled mapping. Fails if the name already exists.
    bool create(const std::wstring& name, u32 size) {
        close();
        HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, name.c_str());
        if (!h) return false;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(h);
            return false;
        }
        handle_ = Handle(h);
        return mapView(size);
    }

    // Maps the whole section, whatever size the creator gave it, and fails if
    // it is smaller than minSize. A size read from elsewhere can belong to a
    // newer generation than the name, so it is never used as the view size.
    bool open(const std::wstring& name, u32 minSize) {
        close();
        HANDLE h = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
        if (!h) return false;
        handle_ = Handle(h);
        view_ = MapViewOfFile(handle_.get(), FILE_MAP_ALL_ACCESS, 0, 0, 0);
        MEMORY_BASIC_INFORMATION info{};
        if (!view_ || VirtualQuery(view_, &info, sizeof info) == 0 || info.RegionSize < minSize ||
            info.RegionSize > 0xFFFFFFFFull) {
            close();
            return false;
        }
        size_ = u32(info.RegionSize);
        return true;
    }

    void close() {
        if (view_) UnmapViewOfFile(view_);
        view_ = nullptr;
        size_ = 0;
        handle_.reset();
    }

    std::byte* data() const { return static_cast<std::byte*>(view_); }
    u32 size() const { return size_; }
    explicit operator bool() const { return view_ != nullptr; }

private:
    bool mapView(u32 size) {
        view_ = MapViewOfFile(handle_.get(), FILE_MAP_ALL_ACCESS, 0, 0, size);
        if (!view_) {
            handle_.reset();
            return false;
        }
        size_ = size;
        return true;
    }

    Handle handle_;
    void* view_ = nullptr;
    u32 size_ = 0;
};

class Event {
public:
    bool create(const std::wstring& name, bool initiallySet) {
        h_ = Handle(CreateEventW(nullptr, FALSE, initiallySet ? TRUE : FALSE, name.c_str()));
        return bool(h_);
    }
    bool open(const std::wstring& name) {
        h_ = Handle(OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, name.c_str()));
        return bool(h_);
    }
    void set() const { SetEvent(h_.get()); }
    void reset() const { ResetEvent(h_.get()); }
    HANDLE get() const { return h_.get(); }
    explicit operator bool() const { return bool(h_); }
    void close() { h_.reset(); }

private:
    Handle h_;
};

// ---------------------------------------------------------------------------
// Object names
// ---------------------------------------------------------------------------

// Every editor's objects carry its process id, so several editors can serve
// at once. suffix lets tests run beside a real session; it is empty in
// production.
struct Names {
    std::wstring prefix;

    explicit Names(const std::wstring& suffix = {}, u32 uePid = 0, u16 versionMajor = kVersionMajor)
        : prefix(L"Local\\LiveUnrealViewport" + suffix + L"." + std::to_wstring(versionMajor) + L"." +
                 std::to_wstring(uePid) + L".") {}

    std::wstring control() const { return prefix + L"Control"; }
    std::wstring clientLock() const { return prefix + L"ClientLock"; }
    std::wstring requestReady() const { return prefix + L"RequestReady"; }
    std::wstring requestConsumed() const { return prefix + L"RequestConsumed"; }
    std::wstring frameReady() const { return prefix + L"FrameReady"; }
    std::wstring request(u32 mayaPid, u32 gen) const {
        return prefix + L"Req." + std::to_wstring(mayaPid) + L"." + std::to_wstring(gen);
    }
    std::wstring response(u32 uePid, u32 gen) const {
        return prefix + L"Resp." + std::to_wstring(uePid) + L"." + std::to_wstring(gen);
    }
};

// Regions grow to 1.5x what is needed, rounded to 64 KB, and never shrink.
inline u32 grownSize(u32 required) {
    u64 grown = u64(required) + u64(required) / 2;
    grown = (grown + 0xFFFF) & ~u64(0xFFFF);
    return grown > 0xFFFFFFFFull ? 0xFFFFFFFFu : u32(grown);
}

inline u32 currentPid() { return GetCurrentProcessId(); }

// Region generations are unique within a process, so a region name is never
// reused while the peer may still hold the previous region open.
inline u32 nextGeneration() {
    static std::atomic<u32> counter{0};
    return ++counter;
}

enum class WaitResult { Signaled, Timeout, PeerDied, Failed };

inline WaitResult waitEventOrPeer(HANDLE event, HANDLE peer, DWORD timeoutMs) {
    HANDLE hs[2] = {event, peer};
    DWORD n = peer ? 2 : 1;
    DWORD r = WaitForMultipleObjects(n, hs, FALSE, timeoutMs);
    if (r == WAIT_OBJECT_0) return WaitResult::Signaled;
    if (n == 2 && r == WAIT_OBJECT_0 + 1) return WaitResult::PeerDied;
    if (r == WAIT_TIMEOUT) return WaitResult::Timeout;
    return WaitResult::Failed;
}

// Bytes of a response region for this image size; above 4 GiB the size
// cannot be described in the control block and ensureResponse refuses it.
inline u64 responseRegionBytes(u32 width, u32 height, u32 eventBytes) {
    u64 slot = slotBytes(u64(width) * 4, u64(width) * 4, height);
    return alignUp(sizeof(ResponseHeader), 256) + slot * kSlotCount + eventBytes;
}

inline constexpr u32 kDefaultEventBytes = 1024 * 1024;  // room for a piece of a large level list

// One image slot as seen by either side.
struct SlotView {
    u32 index = 0;
    u64 seq = 0;
    u32 width = 0;
    u32 height = 0;
    u32 colorPitch = 0;
    u32 depthPitch = 0;
    std::byte* color = nullptr;  // BGRA8, colorPitch * height bytes
    float* depth = nullptr;      // R32F linear cm; rows depthPitch bytes apart
    SlotTiming timing{};         // UE's time spent on this frame
    float gpuMs = 0.0f;          // UE's last GPU frame time at publish (0 = unknown)
    u64 gpuValue = 0;            // 1.6: not 0 = pixels in shared pair gpuPair, done at this UE fence value
    u32 gpuPair = 0;
    explicit operator bool() const { return color != nullptr; }
};

inline SlotView slotView(std::byte* region, u32 index) {
    auto* h = reinterpret_cast<ResponseHeader*>(region);
    SlotView v;
    v.index = index;
    v.seq = atomicLoad(h->slotSeq[index]);
    v.width = h->width;
    v.height = h->height;
    v.colorPitch = h->colorPitch;
    v.depthPitch = h->depthPitch;
    v.color = region + h->slotOffset[index];
    v.depth = reinterpret_cast<float*>(v.color + size_t(h->colorPitch) * h->height);
    v.timing = h->slotTiming[index];
    v.gpuMs = h->slotGpuMs[index];
    v.gpuValue = h->slotGpuValue[index];
    v.gpuPair = h->slotGpuPair[index];
    return v;
}

// Copies UTF-8 text into a fixed field, NUL-terminated, cut before a
// character that does not fit whole.
inline void copyText(char* field, size_t size, const std::string& text) {
    size_t n = std::min(text.size(), size - 1);
    if (n < text.size()) {
        while (n > 0 && (u8(text[n]) & 0xC0) == 0x80) --n;  // n would split a character
    }
    std::memcpy(field, text.data(), n);
    field[n] = '\0';
}

inline std::string fieldText(const char* field, size_t size) {
    return std::string(field, strnlen(field, size));
}

// One editor serving Maya, as listServers() finds it.
struct ServerInfo {
    u32 pid = 0;      // the editor's process id
    u32 mayaPid = 0;  // the Maya connected to it, 0 = free
    u16 versionMinor = 0;
    std::string projectName;
    std::string projectFile;
    std::string clientName;  // of the connected client (2.12); empty: none, or a Maya before 2.12
    std::string clientVersion;
};

// How UE shows a client: "Maya 2026", "Blender 5.3.0"; "Maya" when the client
// did not name itself (clients before 2.12).
inline std::string clientDisplayName(const std::string& name, const std::string& version) {
    if (name.empty()) return version.empty() ? std::string("Maya") : "Maya " + version;
    return version.empty() ? name : name + " " + version;
}

// Every running editor whose session objects exist under this suffix,
// ordered by process id. Each process is probed by the name its control
// block would have, so no list is kept anywhere.
inline std::vector<ServerInfo> listServers(const std::wstring& suffix = {}) {
    std::vector<ServerInfo> servers;
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) return servers;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry)) {
        const u32 pid = entry.th32ProcessID;
        if (pid == 0) continue;
        Mapping control;
        if (!control.open(Names(suffix, pid).control(), sizeof(ControlBlock))) continue;
        const auto* c = reinterpret_cast<const ControlBlock*>(control.data());
        if (atomicLoad(c->magic) != kControlMagic || c->uePid != pid ||
            atomicLoad(c->state) == u32(SessionState::Closing)) {
            continue;
        }
        ServerInfo info;
        info.pid = pid;
        info.mayaPid = atomicLoad(c->mayaPid);
        info.versionMinor = c->versionMinor;
        info.projectName = fieldText(c->projectName, sizeof c->projectName);
        info.projectFile = fieldText(c->projectFile, sizeof c->projectFile);
        if (info.mayaPid != 0) {
            info.clientName = fieldText(c->clientName, sizeof c->clientName);
            info.clientVersion = fieldText(c->clientVersion, sizeof c->clientVersion);
        }
        servers.push_back(std::move(info));
    }
    std::sort(servers.begin(), servers.end(), [](const ServerInfo& a, const ServerInfo& b) { return a.pid < b.pid; });
    return servers;
}

// A running Unreal Editor that listServers() does not list: either its
// plugin speaks another protocol major version (its session names carry
// that version), or it has no session at all (versionMajor 0: the plugin
// is not loaded in it). Used to tell the user why no editor was found.
// Processes whose executable name starts with exePrefix (lower case) count
// as editors.
struct UnservedEditor {
    u32 pid = 0;
    u16 versionMajor = 0;  // 0 = no session under any version
};

inline std::vector<UnservedEditor> listUnservedEditors(const std::wstring& suffix = {},
                                                       const std::wstring& exePrefix = L"unrealeditor",
                                                       u16 highestMajor = 16) {
    std::vector<UnservedEditor> editors;
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) return editors;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry)) {
        std::wstring exe(entry.szExeFile);
        std::transform(exe.begin(), exe.end(), exe.begin(), [](wchar_t c) { return wchar_t(towlower(c)); });
        if (exe.rfind(exePrefix, 0) != 0) continue;
        const u32 pid = entry.th32ProcessID;
        UnservedEditor found{pid, 0};
        bool served = false;
        for (u16 major = 1; major <= highestMajor && !served && found.versionMajor == 0; ++major) {
            HANDLE h = OpenFileMappingW(FILE_MAP_READ, FALSE, Names(suffix, pid, major).control().c_str());
            if (!h) continue;
            CloseHandle(h);
            if (major == kVersionMajor) {
                served = true;
            } else {
                found.versionMajor = major;
            }
        }
        if (!served) editors.push_back(found);
    }
    std::sort(editors.begin(), editors.end(),
              [](const UnservedEditor& a, const UnservedEditor& b) { return a.pid < b.pid; });
    return editors;
}

// ---------------------------------------------------------------------------
// ServerSession (UE side)
//
// Threading: waitForRequest/takeRequest run on one IO thread; the response
// calls run on one render/game thread; heartbeat() may run on its own thread.
// postEvents may run on any thread; the event area is guarded by a mutex.
// ---------------------------------------------------------------------------

class ServerSession {
public:
    ~ServerSession() { stop(); }

    // projectName and projectFile (UTF-8) tell the user which editor this is
    // when several are running.
    bool start(const std::wstring& suffix = {}, const std::string& projectName = {},
               const std::string& projectFile = {}) {
        names_ = Names(suffix, currentPid());
        if (!control_.create(names_.control(), sizeof(ControlBlock))) return false;
        if (!requestReady_.create(names_.requestReady(), false) ||
            !requestConsumed_.create(names_.requestConsumed(), true) || !frameReady_.create(names_.frameReady(), false)) {
            stop();
            return false;
        }
        ControlBlock* c = control();
        c->versionMajor = kVersionMajor;
        c->versionMinor = kVersionMinor;
        c->uePid = currentPid();
        copyText(c->projectName, sizeof c->projectName, projectName);
        copyText(c->projectFile, sizeof c->projectFile, projectFile);
        atomicStore(c->state, u32(SessionState::Idle));
        atomicStore(c->magic, kControlMagic);
        return true;
    }

    void stop() {
        if (control_) atomicStore(control()->state, u32(SessionState::Closing));
        dropClient();
        response_.close();
        request_.close();
        requestReady_.close();
        requestConsumed_.close();
        frameReady_.close();
        control_.close();
    }

    ControlBlock* control() const { return reinterpret_cast<ControlBlock*>(control_.data()); }
    bool connected() const { return bool(client_); }
    u32 clientPid() const { return clientPid_; }
    // The connected client's name and version as it wrote them (2.12); both
    // empty for a Maya before 2.12. Read when the client attaches.
    const std::string& clientName() const { return clientName_; }
    const std::string& clientVersion() const { return clientVersion_; }
    // Counts attached clients: changes whenever a client (also the same
    // process again) attaches. Any thread.
    u32 attachCount() const { return attachCount_.load(); }
    std::string clientDisplayName() const { return ipc::clientDisplayName(clientName_, clientVersion_); }

    void heartbeat() { atomicIncrement(control()->heartbeat); }
    void setBusy(BusyReason r) { atomicStore(control()->busyReason, u32(r)); }

    // Waits for a request or for the client to die. A client that
    // disconnected cleanly (mayaPid back to 0) is dropped here too.
    WaitResult waitForRequest(DWORD timeoutMs) {
        WaitResult r = waitEventOrPeer(requestReady_.get(), client_.get(), timeoutMs);
        if (r == WaitResult::PeerDied) {
            dropClient();
        } else if (r == WaitResult::Timeout && client_ && atomicLoad(control()->mayaPid) == 0) {
            dropClient();
            return WaitResult::PeerDied;
        }
        return r;
    }

    // After waitForRequest signaled: copies the request into out, marks it
    // consumed and lets the client write the next one. Returns false on a
    // malformed request (it is still consumed).
    bool takeRequest(std::vector<std::byte>& out) {
        ControlBlock* c = control();
        u32 pid = atomicLoad(c->mayaPid);
        const u32 serial = atomicLoad(c->connectSerial);
        if (pid != 0 && (pid != clientPid_ || serial != clientSerial_)) {
            // The same process connecting again: its earlier session's events
            // mean nothing to it, as for any new client.
            if (pid == clientPid_) forgetEvents();
            attachClient(pid);
            clientSerial_ = serial;
        }
        u32 gen = atomicLoad(c->reqGen);
        u32 bytes = atomicLoad(c->reqBytes);
        if (gen != requestGen_ || !request_) {
            request_.open(names_.request(pid, gen), bytes);
            requestGen_ = gen;
        }
        bool good = false;
        if (request_) {
            auto* h = reinterpret_cast<const RequestHeader*>(request_.data());
            u32 total = h->totalBytes;
            if (h->magic == kRequestMagic && total >= sizeof(RequestHeader) && total <= request_.size()) {
                out.assign(request_.data(), request_.data() + total);
                atomicStore(c->lastConsumedSeq, h->seq);
                good = true;
            }
        }
        requestConsumed_.set();
        if (good) acknowledgeEvents(reinterpret_cast<const RequestHeader*>(out.data())->eventsHandled);
        return good;
    }

    // Appends event records (write them with the writer the callback gets;
    // offsets are relative to the event area) and publishes the area. When
    // the area cannot hold them, nothing of this batch is kept and false is
    // returned; events posted earlier stay.
    template <class F>
    bool postEvents(F&& write) {
        std::lock_guard<std::mutex> lock(eventsMutex_);
        RecordWriter w(events_.data(), u32(events_.size()), eventsUsed_);
        write(w);
        if (!w.ok()) return false;
        if (w.recordCount() == 0) return true;
        eventsUsed_ = w.used();
        eventsCount_ += w.recordCount();
        writeEventArea();
        return true;
    }

    // The response header (null before the first ensureResponse). Tests only.
    const ResponseHeader* responseHeader() const {
        return response_ ? reinterpret_cast<const ResponseHeader*>(response_.data()) : nullptr;
    }

    // Makes sure the response region matches the image size and the client.
    // A new size, and every newly attached client, gets a new generation:
    // a client starts with empty slots and the slot roles the header states.
    // Call before writeSlot().
    bool ensureResponse(u32 width, u32 height) {
        const bool fresh = freshResponse_.exchange(false);
        if (response_ && !fresh) {
            auto* h = reinterpret_cast<ResponseHeader*>(response_.data());
            if (h->width == width && h->height == height) return true;
        }
        const u64 bytes = responseRegionBytes(width, height, kDefaultEventBytes);
        if (width == 0 || height == 0 || bytes > 0xFFFFFFFFull) return false;
        std::lock_guard<std::mutex> lock(eventsMutex_);
        const u32 need = u32(bytes);
        Mapping next;
        u32 gen = nextGeneration();
        if (!next.create(names_.response(currentPid(), gen), need)) return false;
        auto* h = reinterpret_cast<ResponseHeader*>(next.data());
        h->uePid = currentPid();
        h->width = width;
        h->height = height;
        h->colorFormat = u32(ColorFormat::BGRA8_sRGB);
        h->depthFormat = u32(DepthFormat::R32F_LinearCm);
        h->colorPitch = width * 4;
        h->depthPitch = width * 4;
        u32 slot = u32(slotBytes(h->colorPitch, h->depthPitch, height));
        u32 first = alignUp(sizeof(ResponseHeader), 256);
        for (u32 i = 0; i < kSlotCount; ++i) h->slotOffset[i] = first + slot * i;
        h->firstEvent = first + slot * kSlotCount;
        h->eventBytes = kDefaultEventBytes;
        h->readySlot = 1;  // roles: UE writes 0, 1 is ready (no new frame), Maya reads 2
        writeSlot_ = 0;
        atomicStore(h->magic, kResponseMagic);
        response_ = std::move(next);
        responseGen_ = gen;
        writeEventArea();  // events not yet acknowledged move to the new region
        ControlBlock* c = control();
        atomicStore(c->respBytes, need);
        atomicStore(c->respGen, gen);
        return true;
    }

    // The slot UE is free to fill now.
    SlotView writeSlot() const { return response_ ? slotView(response_.data(), writeSlot_) : SlotView{}; }

    // Hands the filled write slot to Maya and signals FrameReady.
    // gpuValue/gpuPair: see ResponseHeader::slotGpuValue (0 = CPU planes).
    void publish(u64 seq, const SlotTiming& timing = {}, float gpuMs = 0.0f, u64 gpuValue = 0, u32 gpuPair = 0) {
        auto* h = reinterpret_cast<ResponseHeader*>(response_.data());
        h->slotTiming[writeSlot_] = timing;
        h->slotGpuMs[writeSlot_] = gpuMs;
        h->slotGpuValue[writeSlot_] = gpuValue;
        h->slotGpuPair[writeSlot_] = gpuPair;
        atomicStore(h->slotSeq[writeSlot_], seq);
        u32 prev = atomicExchange(h->readySlot, writeSlot_ | kSlotNewFrameBit);
        writeSlot_ = prev & kSlotIndexMask;
        frameReady_.set();
    }

    // True when Maya's read slot, or a ready slot Maya has not taken yet,
    // shows shared pair `pair`, so UE must not write that pair yet. A ready
    // slot without the new-frame flag is the one Maya gave back.
    bool gpuPairInUse(u32 pair) const {
        if (!response_) return false;
        auto* h = reinterpret_cast<ResponseHeader*>(response_.data());
        const u32 ready = atomicLoad(h->readySlot);
        const u32 readyIndex = ready & kSlotIndexMask;
        const bool readyIsNew = (ready & kSlotNewFrameBit) != 0;
        for (u32 s = 0; s < kSlotCount; ++s) {
            if (s == writeSlot_ || (s == readyIndex && !readyIsNew)) continue;
            if (h->slotGpuValue[s] != 0 && h->slotGpuPair[s] == pair) return true;
        }
        return false;
    }

    // Forgets the client: process handle, request region, state back to Idle.
    // The control block's client fields are cleared only while they still
    // name the client dropped here: a client that connected meanwhile keeps
    // its process id and name.
    void dropClient() {
        const u32 dropped = clientPid_;
        client_.reset();
        clientPid_ = 0;
        clientName_.clear();
        clientVersion_.clear();
        request_.close();
        requestGen_ = 0;
        if (control_) {
            ControlBlock* c = control();
            if (dropped != 0 && atomicCompareExchange(c->mayaPid, dropped, 0u)) {
                std::memset(c->clientName, 0, sizeof c->clientName);
                std::memset(c->clientVersion, 0, sizeof c->clientVersion);
            }
            atomicStore(c->state, u32(SessionState::Idle));
        }
        if (requestReady_) requestReady_.reset();
        if (requestConsumed_) requestConsumed_.set();  // the next client may write at once
        forgetEvents();
    }

private:
    // A new client starts from a full sync; old events mean nothing to it.
    // Numbers keep counting up, so a client that handled events of this
    // session never skips a new one.
    void forgetEvents() {
        std::lock_guard<std::mutex> lock(eventsMutex_);
        firstEventNumber_ += eventsCount_;
        eventsUsed_ = 0;
        eventsCount_ = 0;
        writeEventArea();
    }

    // Drops every pending event once the client has handled all of them.
    void acknowledgeEvents(u64 handled) {
        std::lock_guard<std::mutex> lock(eventsMutex_);
        if (eventsCount_ == 0 || handled < firstEventNumber_ + eventsCount_ - 1) return;
        firstEventNumber_ += eventsCount_;
        eventsUsed_ = 0;
        eventsCount_ = 0;
        writeEventArea();
    }

    // Copies the pending events into the response region. The sequence is
    // odd while the area changes, so a reader can tell a torn copy.
    // Caller holds eventsMutex_.
    void writeEventArea() {
        if (!response_) return;
        auto* h = reinterpret_cast<ResponseHeader*>(response_.data());
        if (eventsUsed_ > h->eventBytes) return;
        atomicStore(h->eventSeq, h->eventSeq + 1);
        std::memcpy(response_.data() + h->firstEvent, events_.data(), eventsUsed_);
        h->eventCount = eventsCount_;
        h->firstEventNumber = firstEventNumber_;
        atomicStore(h->eventSeq, h->eventSeq + 1);
    }

    void attachClient(u32 pid) {
        client_ = Handle(OpenProcess(SYNCHRONIZE, FALSE, pid));
        clientPid_ = pid;
        // The client wrote its name before its process id, which was read
        // with acquire order, so the name is complete here.
        const ControlBlock* c = control();
        clientName_ = fieldText(c->clientName, sizeof c->clientName);
        clientVersion_ = fieldText(c->clientVersion, sizeof c->clientVersion);
        request_.close();
        requestGen_ = 0;
        freshResponse_.store(true);  // the next ensureResponse gives this client a region of its own
        attachCount_.fetch_add(1);
        atomicStore(control()->state, u32(SessionState::Connected));
    }

    Names names_;
    Mapping control_;
    Mapping request_;
    Mapping response_;
    Event requestReady_, requestConsumed_, frameReady_;
    Handle client_;
    u32 clientPid_ = 0;
    u32 clientSerial_ = 0;
    std::string clientName_;
    std::string clientVersion_;
    u32 requestGen_ = 0;
    u32 responseGen_ = 0;
    u32 writeSlot_ = 0;
    std::atomic<bool> freshResponse_{false};  // set on the IO thread, read by the response calls
    std::atomic<u32> attachCount_{0};
    std::mutex eventsMutex_;
    std::vector<std::byte> events_ = std::vector<std::byte>(kDefaultEventBytes);
    u32 eventsUsed_ = 0;
    u32 eventsCount_ = 0;
    u64 firstEventNumber_ = 1;
};

// ---------------------------------------------------------------------------
// ClientSession (Maya side)
//
// connect() and disconnect() must run on the same thread: the client lock is
// a mutex, which Windows ties to the owning thread.
// ---------------------------------------------------------------------------

// SeveralServers: more than one editor is free, so the caller has to name one.
enum class ConnectResult { Ok, NoServer, AlreadyAttached, VersionMismatch, SeveralServers, Failed };

class ClientSession {
public:
    ~ClientSession() { disconnect(); }

    // Names this client application for UE (2.12), e.g. ("Maya", "2026") or
    // ("Blender", "5.3.0"). Written on the next connect; at most 31 bytes
    // each (UTF-8). Without it UE shows the client as Maya.
    void setClientInfo(const std::string& name, const std::string& version) {
        clientName_ = name;
        clientVersion_ = version;
    }

    // Connects to the one editor no other Maya is connected to.
    ConnectResult connect(const std::wstring& suffix = {}, u32 initialRequestBytes = 1u << 20) {
        disconnect();
        std::vector<ServerInfo> servers = listServers(suffix);
        if (servers.empty()) return ConnectResult::NoServer;
        std::vector<u32> free;
        for (const ServerInfo& s : servers) {
            if (s.mayaPid == 0) free.push_back(s.pid);
        }
        if (free.empty()) return ConnectResult::AlreadyAttached;
        if (free.size() > 1) return ConnectResult::SeveralServers;
        return connectTo(free[0], suffix, initialRequestBytes);
    }

    // Connects to the editor with this process id.
    ConnectResult connectTo(u32 uePid, const std::wstring& suffix = {}, u32 initialRequestBytes = 1u << 20) {
        disconnect();
        names_ = Names(suffix, uePid);
        HANDLE m = CreateMutexW(nullptr, FALSE, names_.clientLock().c_str());
        if (!m) return ConnectResult::Failed;
        lock_ = Handle(m);
        DWORD w = WaitForSingleObject(m, 0);
        if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
            lock_.reset();
            return ConnectResult::AlreadyAttached;
        }
        lockHeld_ = true;

        if (!control_.open(names_.control(), sizeof(ControlBlock))) return fail(ConnectResult::NoServer);
        ControlBlock* c = control();
        if (atomicLoad(c->magic) != kControlMagic) return fail(ConnectResult::NoServer);
        if (c->versionMajor != kVersionMajor) return fail(ConnectResult::VersionMismatch);
        if (atomicLoad(c->state) == u32(SessionState::Closing) || c->uePid != uePid) {
            return fail(ConnectResult::NoServer);
        }
        if (!requestReady_.open(names_.requestReady()) || !requestConsumed_.open(names_.requestConsumed()) ||
            !frameReady_.open(names_.frameReady())) {
            return fail(ConnectResult::NoServer);
        }
        server_ = Handle(OpenProcess(SYNCHRONIZE, FALSE, c->uePid));
        if (!server_) return fail(ConnectResult::NoServer);
        if (!growRequest(initialRequestBytes)) return fail(ConnectResult::Failed);
        copyText(c->clientName, sizeof c->clientName, clientName_);
        copyText(c->clientVersion, sizeof c->clientVersion, clientVersion_);
        // From 2.13 UE answers every client in a region of its own: the one
        // announced now belongs to an earlier client and is never read.
        staleRespGen_ = c->versionMinor >= 13 ? atomicLoad(c->respGen) : 0u;
        atomicIncrement(c->connectSerial);
        atomicStore(c->mayaPid, currentPid());
        lastHeartbeat_ = atomicLoad(c->heartbeat);
        lastHeartbeatTime_ = std::chrono::steady_clock::now();
        connected_ = true;
        return ConnectResult::Ok;
    }

    void disconnect() {
        if (control_ && connected_) {
            ControlBlock* c = control();
            if (atomicLoad(c->mayaPid) == currentPid()) {
                // Leaving: the client's name goes with it (UE clears it only
                // while it still names the client UE drops).
                std::memset(c->clientName, 0, sizeof c->clientName);
                std::memset(c->clientVersion, 0, sizeof c->clientVersion);
                atomicStore(c->mayaPid, 0u);
            }
        }
        if (sendOwned_ && requestConsumed_) requestConsumed_.set();  // hand the send back
        sendOwned_ = false;
        connected_ = false;
        eventsHandled_ = 0;
        lastEventSeq_ = ~0ull;
        response_.close();
        responseGen_ = 0;
        request_.close();
        requestGen_ = 0;
        server_.reset();
        requestReady_.close();
        requestConsumed_.close();
        frameReady_.close();
        control_.close();
        if (lockHeld_) ReleaseMutex(lock_.get());
        lockHeld_ = false;
        lock_.reset();
    }

    bool connected() const { return connected_; }
    // Process id of the UE editor, 0 when not connected. A client that asks
    // UE to show a window calls AllowSetForegroundWindow with it first, so
    // Windows lets the background editor come to the front.
    u32 serverPid() const { return connected_ ? atomicLoad(control()->uePid) : 0u; }
    ControlBlock* control() const { return reinterpret_cast<ControlBlock*>(control_.data()); }
    HANDLE serverProcess() const { return server_.get(); }
    HANDLE frameReadyEvent() const { return frameReady_.get(); }

    // True when the server process has exited.
    bool serverDied() const { return server_ && WaitForSingleObject(server_.get(), 0) == WAIT_OBJECT_0; }

    // Non-blocking: true when UE consumed the previous request, so a new one
    // may be written now. Once it returns true, the caller owns the request
    // region until submit().
    bool tryAcquireSend(DWORD timeoutMs = 0) {
        if (sendOwned_) return true;
        WaitResult r = waitEventOrPeer(requestConsumed_.get(), server_.get(), timeoutMs);
        if (r == WaitResult::PeerDied) connected_ = false;
        sendOwned_ = r == WaitResult::Signaled;
        return sendOwned_;
    }

    std::byte* requestData() const { return request_.data(); }
    u32 requestCapacity() const { return request_.size(); }

    // Replaces the request region with a larger one (new generation). Only
    // valid while the caller owns the send.
    bool growRequest(u32 requiredBytes) {
        u32 size = grownSize(requiredBytes);
        Mapping next;
        u32 gen = nextGeneration();
        if (!next.create(names_.request(currentPid(), gen), size)) return false;
        request_ = std::move(next);
        requestGen_ = gen;
        ControlBlock* c = control();
        atomicStore(c->reqBytes, size);
        atomicStore(c->reqGen, gen);
        return true;
    }

    void submit() {
        sendOwned_ = false;
        requestReady_.set();
    }

    // Takes the newest frame if UE published one. Returns the slot Maya now
    // holds (possibly the same one as before). Empty before the first frame.
    // A new frame always comes in another slot than the one held, also when
    // UE renders the same request again (it keeps the request's seq).
    SlotView acquireLatest() {
        if (!refreshResponse()) return {};
        auto* h = reinterpret_cast<ResponseHeader*>(response_.data());
        if (atomicLoad(h->readySlot) & kSlotNewFrameBit) {
            u32 prev = atomicExchange(h->readySlot, readSlot_);
            readSlot_ = prev & kSlotIndexMask;
            haveFrame_ = true;
        }
        return haveFrame_ ? slotView(response_.data(), readSlot_) : SlotView{};
    }

    // Waits for FrameReady. PeerDied marks the session disconnected.
    WaitResult waitFrame(DWORD timeoutMs) {
        WaitResult r = waitEventOrPeer(frameReady_.get(), server_.get(), timeoutMs);
        if (r == WaitResult::PeerDied) connected_ = false;
        return r;
    }

    // Calls onEvent(reader, record) for every UE event not handled yet, in
    // order. A torn copy (UE rewriting the area) is skipped and read on a
    // later call. The number of the last handled event goes into the next
    // request header (eventsHandled()), which lets UE clear the area.
    template <class F>
    void readEvents(F&& onEvent) {
        if (!refreshResponse()) return;
        auto* h = reinterpret_cast<ResponseHeader*>(response_.data());
        const u64 before = atomicLoad(h->eventSeq);
        if (before % 2 != 0 || before == lastEventSeq_) return;
        const u32 capacity = h->eventBytes, count = h->eventCount, first = h->firstEvent;
        const u64 firstNumber = h->firstEventNumber;
        if (u64(first) + capacity > response_.size()) return;
        eventCopy_.assign(response_.data() + first, response_.data() + first + capacity);
        if (atomicLoad(h->eventSeq) != before) return;
        lastEventSeq_ = before;
        RecordReader rd(eventCopy_.data(), capacity, 0, count);
        RecordView rv;
        for (u64 number = firstNumber; rd.next(rv); ++number) {
            if (number <= eventsHandled_) continue;
            onEvent(static_cast<const RecordReader&>(rd), static_cast<const RecordView&>(rv));
            eventsHandled_ = number;
        }
    }

    u64 eventsHandled() const { return eventsHandled_; }

    // Blocking forms for deterministic frames. They wait as long as UE is
    // alive and its heartbeat moves (or it reports a busy reason); a heartbeat
    // standing still for longer than stallLimit is a timeout.
    enum class WaitOutcome { Ok, Timeout, PeerDied };

    // Waits until UE has taken the previous request; the caller then owns
    // the request region, as after tryAcquireSend().
    WaitOutcome acquireSendWaiting(std::chrono::milliseconds stallLimit) {
        for (;;) {
            if (tryAcquireSend(50)) return WaitOutcome::Ok;
            if (!connected_) return WaitOutcome::PeerDied;
            if (heartbeatStalled(stallLimit)) return WaitOutcome::Timeout;
        }
    }

    // Waits until UE publishes the frame of request seq (or a later one) and
    // returns it in out. Gives up when UE's heartbeat stops for stallLimit,
    // and, when frameLimit is not zero, when no frame came for frameLimit
    // while UE reports no busy reason (its editor may be held by a dialog
    // while the heartbeat goes on).
    WaitOutcome waitForFrame(u64 seq, SlotView& out, std::chrono::milliseconds stallLimit,
                             std::chrono::milliseconds frameLimit = std::chrono::milliseconds(0)) {
        auto since = std::chrono::steady_clock::now();
        for (;;) {
            SlotView s = acquireLatest();
            if (s && s.seq >= seq) {
                out = s;
                return WaitOutcome::Ok;
            }
            WaitResult r = waitFrame(50);
            if (r == WaitResult::PeerDied || !connected_) return WaitOutcome::PeerDied;
            if (r != WaitResult::Signaled && heartbeatStalled(stallLimit)) return WaitOutcome::Timeout;
            const auto now = std::chrono::steady_clock::now();
            if (atomicLoad(control()->busyReason) != u32(BusyReason::None)) since = now;
            if (frameLimit.count() > 0 && now - since > frameLimit) return WaitOutcome::Timeout;
        }
    }

    // True when the heartbeat has not moved for longer than limit while UE
    // reports no busy reason.
    bool heartbeatStalled(std::chrono::milliseconds limit) {
        ControlBlock* c = control();
        u64 hb = atomicLoad(c->heartbeat);
        auto now = std::chrono::steady_clock::now();
        if (hb != lastHeartbeat_) {
            lastHeartbeat_ = hb;
            lastHeartbeatTime_ = now;
            return false;
        }
        return now - lastHeartbeatTime_ > limit && atomicLoad(c->busyReason) == u32(BusyReason::None);
    }

private:
    ConnectResult fail(ConnectResult r) {
        disconnect();
        return r;
    }

    // Every slot the header describes lies inside the mapped bytes.
    static bool responseFits(const ResponseHeader& h, u32 mapped) {
        const u64 slot = u64(h.colorPitch) * h.height + u64(h.depthPitch) * h.height;
        if (h.width == 0 || h.height == 0 || h.colorPitch < u64(h.width) * 4 || h.depthPitch < u64(h.width) * 4)
            return false;
        for (u32 i = 0; i < kSlotCount; ++i)
            if (h.slotOffset[i] < sizeof(ResponseHeader) || h.slotOffset[i] + slot > mapped) return false;
        return true;
    }

    bool refreshResponse() {
        ControlBlock* c = control();
        u32 gen = atomicLoad(c->respGen);
        if (gen == 0 || gen == staleRespGen_) return false;
        if (gen != responseGen_ || !response_) {
            Mapping next;
            if (!next.open(names_.response(c->uePid, gen), atomicLoad(c->respBytes))) return false;
            auto* h = reinterpret_cast<ResponseHeader*>(next.data());
            if (atomicLoad(h->magic) != kResponseMagic || !responseFits(*h, next.size())) return false;
            response_ = std::move(next);
            responseGen_ = gen;
            readSlot_ = 2;
            haveFrame_ = false;
            lastEventSeq_ = ~0ull;  // read the new region's event area once
        }
        return true;
    }

    Names names_;
    Handle lock_;
    bool lockHeld_ = false;
    std::string clientName_;
    std::string clientVersion_;
    Mapping control_;
    Mapping request_;
    Mapping response_;
    Event requestReady_, requestConsumed_, frameReady_;
    Handle server_;
    bool connected_ = false;
    bool sendOwned_ = false;
    u32 staleRespGen_ = 0;  // response region of an earlier client, never read (2.13)
    u32 requestGen_ = 0;
    u32 responseGen_ = 0;
    u32 readSlot_ = 2;
    bool haveFrame_ = false;
    u64 lastEventSeq_ = ~0ull;
    u64 eventsHandled_ = 0;
    std::vector<std::byte> eventCopy_;
    u64 lastHeartbeat_ = 0;
    std::chrono::steady_clock::time_point lastHeartbeatTime_{};
};

}  // namespace luv::ipc
