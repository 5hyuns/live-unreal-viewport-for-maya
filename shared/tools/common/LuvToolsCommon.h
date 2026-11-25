// Helpers shared by fake-ue, fake-maya and the protocol tests.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "LuvIpc.h"

namespace luv::tools {

using namespace luv::protocol;

// ---------------------------------------------------------------------------
// Fake image content. fake-ue draws it, fake-maya and the tests check it.
// Row 0 starts with the request seq (8 bytes) and the last 8 bytes of the
// depth plane repeat it, so a torn slot shows up as two different stamps.
// ---------------------------------------------------------------------------

inline constexpr u32 kCheckerCell = 32;
inline constexpr float kDepthNear = 100.0f;
inline constexpr float kDepthFar = 1000.0f;

inline u32 expectedColor(u32 x, u32 y) {  // BGRA8 packed little-endian
    bool light = ((x / kCheckerCell) + (y / kCheckerCell)) % 2 == 0;
    return light ? 0xFFC8C8C8u : 0xFF404040u;
}

inline float expectedDepth(u32 x, u32 y, u32 width, u32 height) {
    if (y < height / 10) return std::numeric_limits<float>::infinity();
    float t = width > 1 ? float(x) / float(width - 1) : 0.0f;
    return kDepthNear + (kDepthFar - kDepthNear) * t;
}

// fake-ue --time-color: a flat color that tells which Maya frame a slot
// answers, coarse enough to survive color management (BGRA8 packed):
// red = (f % 16) * 16 + 8, green = (f / 16 % 16) * 16 + 8, blue = 200, for
// frame f rounded and taken modulo 256.
inline u32 timeColor(double frame) {
    const u32 f = u32(std::lround(frame)) & 0xFFu;
    const u32 r = (f % 16) * 16 + 8, g = (f / 16 % 16) * 16 + 8, b = 200;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

inline void fillColor(const ipc::SlotView& s, u32 bgra) {
    for (u32 y = 0; y < s.height; ++y) {
        auto* row = reinterpret_cast<u32*>(s.color + size_t(s.colorPitch) * y);
        for (u32 x = 0; x < s.width; ++x) row[x] = bgra;
    }
}

inline void stampSlot(const ipc::SlotView& s, u64 seq) {
    std::memcpy(s.color, &seq, sizeof seq);
    auto* depthEnd = reinterpret_cast<std::byte*>(s.depth) + size_t(s.depthPitch) * s.height;
    std::memcpy(depthEnd - sizeof seq, &seq, sizeof seq);
}

struct Stamps {
    u64 head = 0;
    u64 tail = 0;
};

inline Stamps readStamps(const ipc::SlotView& s) {
    Stamps st;
    std::memcpy(&st.head, s.color, sizeof st.head);
    auto* depthEnd = reinterpret_cast<const std::byte*>(s.depth) + size_t(s.depthPitch) * s.height;
    std::memcpy(&st.tail, depthEnd - sizeof st.tail, sizeof st.tail);
    return st;
}

inline void drawFakeFrame(const ipc::SlotView& s) {
    for (u32 y = 0; y < s.height; ++y) {
        auto* row = reinterpret_cast<u32*>(s.color + size_t(s.colorPitch) * y);
        auto* drow = reinterpret_cast<float*>(reinterpret_cast<std::byte*>(s.depth) + size_t(s.depthPitch) * y);
        for (u32 x = 0; x < s.width; ++x) {
            row[x] = expectedColor(x, y);
            drow[x] = expectedDepth(x, y, s.width, s.height);
        }
    }
}

inline u32 pixelColor(const ipc::SlotView& s, u32 x, u32 y) {
    u32 v;
    std::memcpy(&v, s.color + size_t(s.colorPitch) * y + size_t(x) * 4, 4);
    return v;
}

inline float pixelDepth(const ipc::SlotView& s, u32 x, u32 y) {
    float v;
    std::memcpy(&v, reinterpret_cast<const std::byte*>(s.depth) + size_t(s.depthPitch) * y + size_t(x) * 4, 4);
    return v;
}

// ---------------------------------------------------------------------------
// Image files: PNG (stored deflate, no compression) and PFM.
// ---------------------------------------------------------------------------

namespace detail {

inline u32 crc32(const u8* data, size_t n, u32 crc = 0) {
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

inline void putBE32(std::vector<u8>& out, u32 v) {
    out.push_back(u8(v >> 24));
    out.push_back(u8(v >> 16));
    out.push_back(u8(v >> 8));
    out.push_back(u8(v));
}

inline void putChunk(std::vector<u8>& out, const char type[4], const std::vector<u8>& data) {
    putBE32(out, u32(data.size()));
    size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    putBE32(out, crc32(out.data() + start, out.size() - start));
}

}  // namespace detail

// Writes an RGBA8 PNG from a BGRA8 image.
inline bool writePngBgra(const std::string& path, const std::byte* bgra, u32 width, u32 height, u32 pitch) {
    std::vector<u8> raw;
    raw.reserve(size_t(height) * (size_t(width) * 4 + 1));
    for (u32 y = 0; y < height; ++y) {
        raw.push_back(0);  // filter: none
        const auto* row = reinterpret_cast<const u8*>(bgra) + size_t(pitch) * y;
        for (u32 x = 0; x < width; ++x) {
            raw.push_back(row[x * 4 + 2]);
            raw.push_back(row[x * 4 + 1]);
            raw.push_back(row[x * 4 + 0]);
            raw.push_back(row[x * 4 + 3]);
        }
    }
    // zlib stream made of stored blocks
    std::vector<u8> z = {0x78, 0x01};
    size_t pos = 0;
    do {
        size_t n = std::min<size_t>(65535, raw.size() - pos);
        bool last = pos + n == raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(u8(n));
        z.push_back(u8(n >> 8));
        z.push_back(u8(~n));
        z.push_back(u8(~n >> 8));
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    } while (pos < raw.size());
    u32 a = 1, b = 0;
    for (u8 c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    detail::putBE32(z, (b << 16) | a);

    std::vector<u8> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<u8> ihdr;
    detail::putBE32(ihdr, width);
    detail::putBE32(ihdr, height);
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});  // 8-bit RGBA
    detail::putChunk(png, "IHDR", ihdr);
    detail::putChunk(png, "IDAT", z);
    detail::putChunk(png, "IEND", {});

    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
    bool good = fwrite(png.data(), 1, png.size(), f) == png.size();
    fclose(f);
    return good;
}

// Writes a single-channel PFM (rows bottom to top, little-endian).
inline bool writePfm(const std::string& path, const float* depth, u32 width, u32 height, u32 pitchBytes) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
    fprintf(f, "Pf\n%u %u\n-1.0\n", width, height);
    for (u32 y = height; y-- > 0;) {
        const auto* row = reinterpret_cast<const float*>(reinterpret_cast<const std::byte*>(depth) + size_t(pitchBytes) * y);
        fwrite(row, sizeof(float), width, f);
    }
    fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

struct Args {
    std::vector<std::wstring> items;

    Args(int argc, wchar_t** argv) : items(argv + 1, argv + argc) {}

    std::wstring str(const wchar_t* name, const std::wstring& fallback = {}) const {
        for (size_t i = 0; i + 1 < items.size(); ++i)
            if (items[i] == name) return items[i + 1];
        return fallback;
    }
    long long num(const wchar_t* name, long long fallback) const {
        std::wstring s = str(name);
        return s.empty() ? fallback : std::stoll(s);
    }
};

inline std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// ---------------------------------------------------------------------------
// Child processes (tests)
// ---------------------------------------------------------------------------

class ChildProcess {
public:
    ChildProcess() = default;
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ~ChildProcess() { kill(); }

    bool start(const std::wstring& exe, const std::wstring& args) {
        std::wstring cmd = L"\"" + exe + L"\" " + args;
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
        CloseHandle(pi.hThread);
        process_ = ipc::Handle(pi.hProcess);
        return true;
    }

    // Returns the exit code, or -1 on timeout.
    long wait(DWORD timeoutMs) const {
        if (!process_ || WaitForSingleObject(process_.get(), timeoutMs) != WAIT_OBJECT_0) return -1;
        DWORD code = 0;
        GetExitCodeProcess(process_.get(), &code);
        return long(code);
    }

    void kill() {
        if (process_ && WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT) {
            TerminateProcess(process_.get(), 99);
            WaitForSingleObject(process_.get(), 2000);
        }
    }

    HANDLE handle() const { return process_.get(); }

private:
    ipc::Handle process_;
};

// A name suffix unique to this process and call, so tests never collide.
inline std::wstring uniqueSuffix(const wchar_t* tag) {
    static std::atomic<u32> n{0};
    return std::wstring(L"Test") + tag + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(++n);
}

}  // namespace luv::tools
