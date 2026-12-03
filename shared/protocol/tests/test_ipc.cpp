#include <atomic>
#include <chrono>
#include <thread>

#include "LuvToolsCommon.h"
#include "doctest.h"

using namespace luv;
using namespace luv::protocol;
using Clock = std::chrono::steady_clock;

TEST_CASE("ipc: client connects; a second client is refused") {
    std::wstring sfx = tools::uniqueSuffix(L"Lock");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));

    ipc::ClientSession first;
    REQUIRE(first.connect(sfx) == ipc::ConnectResult::Ok);
    CHECK(server.control()->mayaPid == ipc::currentPid());

    // The lock is a mutex, which is recursive per thread, so the second
    // client has to live on another thread.
    ipc::ConnectResult second = ipc::ConnectResult::Ok;
    std::thread([&] {
        ipc::ClientSession c;
        second = c.connect(sfx);
    }).join();
    CHECK(second == ipc::ConnectResult::AlreadyAttached);

    first.disconnect();
    ipc::ConnectResult again = ipc::ConnectResult::Failed;
    std::thread([&] {
        ipc::ClientSession c;
        again = c.connect(sfx);
    }).join();
    CHECK(again == ipc::ConnectResult::Ok);
}

TEST_CASE("ipc: no server and version checks") {
    std::wstring sfx = tools::uniqueSuffix(L"Ver");
    {
        ipc::ClientSession c;
        CHECK(c.connect(sfx) == ipc::ConnectResult::NoServer);
    }
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));

    server.control()->versionMajor = kVersionMajor + 1;
    {
        ipc::ClientSession c;
        CHECK(c.connect(sfx) == ipc::ConnectResult::VersionMismatch);
    }
    server.control()->versionMajor = kVersionMajor;
    server.control()->versionMinor = kVersionMinor + 7;
    {
        ipc::ClientSession c;
        CHECK(c.connect(sfx) == ipc::ConnectResult::Ok);
    }
}

TEST_CASE("ipc: the request region grows and the server reads it intact") {
    std::wstring sfx = tools::uniqueSuffix(L"Grow");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx, 4096) == ipc::ConnectResult::Ok);
    u32 genBefore = server.control()->reqGen;

    REQUIRE(client.tryAcquireSend(0));
    std::vector<float> positions(30000);  // 120 KB, far over the region size
    for (size_t i = 0; i < positions.size(); ++i) positions[i] = float(i);

    bool written = false;
    for (int attempt = 0; attempt < 2 && !written; ++attempt) {
        RecordWriter w = beginRequest(client.requestData(), client.requestCapacity());
        auto* m = w.begin<MeshFrameRecord>();
        if (m) m->vertexCount = 10000;
        ArrayRef ref = w.appendArray(positions.data(), u32(positions.size()));
        if (m) m->positions = ref;
        w.end(m);
        written = finishRequest(w, 1, kRequestFullSync);
        if (!written) REQUIRE(client.growRequest(w.requiredBytes()));
    }
    REQUIRE(written);
    CHECK(server.control()->reqGen != genBefore);
    client.submit();

    REQUIRE(server.waitForRequest(1000) == ipc::WaitResult::Signaled);
    std::vector<std::byte> buf;
    REQUIRE(server.takeRequest(buf));
    CHECK(server.connected());
    CHECK(server.control()->lastConsumedSeq == 1);

    const RequestHeader* h = nullptr;
    bool valid = false;
    RecordReader rd = readRequest(buf.data(), u32(buf.size()), h, valid);
    REQUIRE(valid);
    RecordView rv;
    REQUIRE(rd.next(rv));
    auto arr = rd.array<float>(rv.as<MeshFrameRecord>()->positions);
    REQUIRE(arr.size() == positions.size());
    CHECK(arr[29999] == 29999.0f);

    // Consumed: the client may send again at once.
    CHECK(client.tryAcquireSend(0));
}

TEST_CASE("ipc: triple buffer never shows a torn slot") {
    std::wstring sfx = tools::uniqueSuffix(L"Slots");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);
    REQUIRE(server.ensureResponse(256, 64));

    constexpr u64 kFrames = 10000;
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (u64 seq = 1; seq <= kFrames; ++seq) {
            ipc::SlotView s = server.writeSlot();
            std::memcpy(s.color, &seq, sizeof seq);  // head stamp first
            std::memset(s.color + 8, int(seq & 0xFF), size_t(s.colorPitch) * s.height - 8);
            auto* end = reinterpret_cast<std::byte*>(s.depth) + size_t(s.depthPitch) * s.height;
            std::memcpy(end - 8, &seq, sizeof seq);  // tail stamp last
            server.publish(seq);
        }
        done = true;
    });

    u64 last = 0, seen = 0, torn = 0, backwards = 0;
    while (!done || last < kFrames) {
        ipc::SlotView s = client.acquireLatest();
        if (!s) continue;
        tools::Stamps st = tools::readStamps(s);
        if (st.head != st.tail || st.head != s.seq) ++torn;
        if (s.seq < last) ++backwards;
        if (s.seq != last) ++seen;
        last = s.seq;
        if (done && last == kFrames) break;
    }
    writer.join();
    CHECK(torn == 0);
    CHECK(backwards == 0);
    CHECK(last == kFrames);
    MESSAGE("distinct frames seen by the reader: " << seen);
}

TEST_CASE("ipc: a new image size gives a new response generation") {
    std::wstring sfx = tools::uniqueSuffix(L"Resize");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);

    REQUIRE(server.ensureResponse(64, 32));
    u32 gen1 = server.control()->respGen;
    tools::drawFakeFrame(server.writeSlot());
    tools::stampSlot(server.writeSlot(), 1);
    server.publish(1);
    ipc::SlotView a = client.acquireLatest();
    REQUIRE(a);
    CHECK(a.width == 64);

    REQUIRE(server.ensureResponse(64, 32));  // same size: same region
    CHECK(server.control()->respGen == gen1);

    REQUIRE(server.ensureResponse(128, 48));
    CHECK(server.control()->respGen != gen1);
    CHECK_FALSE(client.acquireLatest());  // nothing published in the new region yet
    tools::stampSlot(server.writeSlot(), 2);
    server.publish(2);
    ipc::SlotView b = client.acquireLatest();
    REQUIRE(b);
    CHECK(b.width == 128);
    CHECK(b.height == 48);
    CHECK(b.seq == 2);
}

TEST_CASE("ipc: a slot carries UE's timing and GPU frame time") {
    std::wstring sfx = tools::uniqueSuffix(L"Timing");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);
    REQUIRE(server.ensureResponse(16, 16));

    SlotTiming timing{};
    timing.applyMs = 1.0f;
    timing.renderMs = 2.0f;
    timing.readbackMs = 30.0f;
    timing.copyMs = 3.0f;
    server.publish(1, timing, 12.5f);
    ipc::SlotView s = client.acquireLatest();
    REQUIRE(s);
    CHECK(s.timing.readbackMs == 30.0f);
    CHECK(s.timing.copyMs == 3.0f);
    CHECK(s.gpuMs == 12.5f);

    server.publish(2);  // a server that does not know the GPU time
    s = client.acquireLatest();
    REQUIRE(s);
    CHECK(s.gpuMs == 0.0f);
    CHECK(s.gpuValue == 0);
}

TEST_CASE("ipc: shared GPU pairs shown by the ready or read slot are in use") {
    std::wstring sfx = tools::uniqueSuffix(L"GpuPair");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);
    REQUIRE(server.ensureResponse(16, 16));

    server.publish(1, {}, 0.0f, 10, 4);  // ready: pair 4
    CHECK(server.gpuPairInUse(4));
    CHECK_FALSE(server.gpuPairInUse(5));

    ipc::SlotView s = client.acquireLatest();  // Maya reads pair 4
    REQUIRE(s);
    CHECK(s.gpuValue == 10);
    CHECK(s.gpuPair == 4);
    server.publish(2, {}, 0.0f, 11, 5);  // ready: pair 5
    CHECK(server.gpuPairInUse(4));
    CHECK(server.gpuPairInUse(5));

    s = client.acquireLatest();  // Maya moves on to pair 5; pair 4 is free
    REQUIRE(s);
    CHECK(s.gpuPair == 5);
    CHECK_FALSE(server.gpuPairInUse(4));
    CHECK(server.gpuPairInUse(5));

    server.publish(3);  // a CPU frame shows no pair
    CHECK(server.gpuPairInUse(5));  // Maya still reads it
    s = client.acquireLatest();
    REQUIRE(s);
    CHECK(s.gpuValue == 0);
    CHECK_FALSE(server.gpuPairInUse(5));
}

// The size in the control block can already belong to a newer, smaller
// region when the client opens the generation it read. The client must still
// map the whole region it opens, so the slots it reads lie inside the view.
TEST_CASE("ipc: a stale region size does not shorten the client's view") {
    std::wstring sfx = tools::uniqueSuffix(L"StaleSize");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);

    REQUIRE(server.ensureResponse(512, 256));
    tools::drawFakeFrame(server.writeSlot());
    server.publish(7);
    server.control()->respBytes = u32(ipc::responseRegionBytes(16, 16, ipc::kDefaultEventBytes));  // a smaller region's size

    ipc::SlotView s = client.acquireLatest();
    REQUIRE(s);
    CHECK(s.width == 512);
    CHECK(s.seq == 7);
    // The last texel of the last row is readable and holds what the server drew.
    CHECK(tools::pixelColor(s, 511, 255) == tools::expectedColor(511, 255));
    CHECK(tools::pixelDepth(s, 511, 255) == doctest::Approx(tools::expectedDepth(511, 255, 512, 256)));
}

TEST_CASE("ipc: the client sees the server die within 100 ms") {
    std::wstring sfx = tools::uniqueSuffix(L"Death");
    tools::ChildProcess ue;
    REQUIRE(ue.start(LUV_FAKE_UE_PATH, L"--quiet --suffix " + sfx));

    ipc::ClientSession client;
    auto deadline = Clock::now() + std::chrono::seconds(5);
    ipc::ConnectResult cr;
    while ((cr = client.connect(sfx)) != ipc::ConnectResult::Ok && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    REQUIRE(cr == ipc::ConnectResult::Ok);

    TerminateProcess(ue.handle(), 1);
    auto t0 = Clock::now();
    ipc::WaitResult r = client.waitFrame(2000);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    CHECK(r == ipc::WaitResult::PeerDied);
    CHECK(ms < 100);
    CHECK_FALSE(client.connected());
}

TEST_CASE("ipc: several editors are listed and the client picks one") {
    std::wstring sfx = tools::uniqueSuffix(L"Several");
    tools::ChildProcess a, b;
    REQUIRE(a.start(LUV_FAKE_UE_PATH, L"--quiet --project Alpha --suffix " + sfx));
    REQUIRE(b.start(LUV_FAKE_UE_PATH, L"--quiet --project Beta --suffix " + sfx));
    auto deadline = Clock::now() + std::chrono::seconds(5);
    std::vector<ipc::ServerInfo> servers;
    while ((servers = ipc::listServers(sfx)).size() < 2 && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    REQUIRE(servers.size() == 2);
    const ipc::ServerInfo& alpha = servers[0].projectName == "Alpha" ? servers[0] : servers[1];
    const ipc::ServerInfo& beta = servers[0].projectName == "Alpha" ? servers[1] : servers[0];
    CHECK(alpha.projectName == "Alpha");
    CHECK(beta.projectName == "Beta");
    CHECK(alpha.projectFile == "C:/fake-ue/Alpha.uproject");
    CHECK(alpha.mayaPid == 0);
    CHECK(ipc::listServers(sfx + L"X").empty());  // another suffix sees none

    ipc::ClientSession first;
    CHECK(first.connect(sfx) == ipc::ConnectResult::SeveralServers);
    REQUIRE(first.connectTo(beta.pid, sfx) == ipc::ConnectResult::Ok);
    CHECK(first.serverPid() == beta.pid);

    // Beta is taken now, so the next client gets the only free one, Alpha.
    ipc::ConnectResult second = ipc::ConnectResult::Failed;
    u32 secondPid = 0;
    std::vector<ipc::ServerInfo> during;
    std::thread([&] {
        ipc::ClientSession c;
        second = c.connect(sfx);
        secondPid = c.serverPid();
        during = ipc::listServers(sfx);
        ipc::ClientSession d;  // both taken
        CHECK(d.connect(sfx) == ipc::ConnectResult::AlreadyAttached);
        CHECK(d.connectTo(beta.pid, sfx) == ipc::ConnectResult::AlreadyAttached);
    }).join();
    CHECK(second == ipc::ConnectResult::Ok);
    CHECK(secondPid == alpha.pid);
    REQUIRE(during.size() == 2);
    CHECK(during[0].mayaPid == ipc::currentPid());
    CHECK(during[1].mayaPid == ipc::currentPid());

    // A process id that serves nothing is refused.
    ipc::ClientSession none;
    CHECK(none.connectTo(ipc::currentPid(), sfx) == ipc::ConnectResult::NoServer);
}

TEST_CASE("ipc: project text is cut before a character that does not fit") {
    char field[6];
    ipc::copyText(field, sizeof field, "abc");
    CHECK(std::string(field) == "abc");
    ipc::copyText(field, sizeof field, "abcd\xC3\xA9");  // "abcdé": the two-byte é does not fit in 5
    CHECK(std::string(field) == "abcd");
    ipc::copyText(field, sizeof field, "abcdefgh");
    CHECK(std::string(field) == "abcde");
}

TEST_CASE("ipc: the server drops a client that disconnects cleanly") {
    std::wstring sfx = tools::uniqueSuffix(L"Clean");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);
    REQUIRE(client.tryAcquireSend(0));
    RecordWriter w = beginRequest(client.requestData(), client.requestCapacity());
    REQUIRE(finishRequest(w, 1, kRequestFullSync));
    client.submit();
    REQUIRE(server.waitForRequest(1000) == ipc::WaitResult::Signaled);
    std::vector<std::byte> buf;
    REQUIRE(server.takeRequest(buf));
    REQUIRE(server.connected());

    REQUIRE(client.tryAcquireSend(0));  // owns the send, then leaves without submitting
    client.disconnect();
    CHECK(server.waitForRequest(50) == ipc::WaitResult::PeerDied);
    CHECK_FALSE(server.connected());
    CHECK(server.control()->state == u32(SessionState::Idle));

    // The next client may send immediately.
    ipc::ClientSession next;
    REQUIRE(next.connect(sfx) == ipc::ConnectResult::Ok);
    CHECK(next.tryAcquireSend(0));
}

TEST_CASE("ipc: an editor of another protocol version is found and named") {
    // This test process stands in for the editor: its executable name is
    // the prefix, and a control block under another major version is the
    // session an older or newer plugin would have made.
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring name(exe);
    name = name.substr(name.find_last_of(L"\\/") + 1);
    std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return wchar_t(towlower(c)); });

    std::wstring sfx = tools::uniqueSuffix(L"Other");
    auto find = [&] {
        for (const ipc::UnservedEditor& e : ipc::listUnservedEditors(sfx, name)) {
            if (e.pid == ipc::currentPid()) return e;
        }
        return ipc::UnservedEditor{};
    };
    CHECK(find().pid == ipc::currentPid());  // no session: the plugin is not loaded
    CHECK(find().versionMajor == 0);
    {
        ipc::Mapping other;
        REQUIRE(other.create(ipc::Names(sfx, ipc::currentPid(), kVersionMajor + 1).control(), sizeof(ControlBlock)));
        CHECK(find().versionMajor == kVersionMajor + 1);
    }
    ipc::ServerSession server;  // a session of this version: served, not listed
    REQUIRE(server.start(sfx));
    CHECK(find().pid == 0);
}

TEST_CASE("ipc: the client names itself; a client without a name is Maya") {
    std::wstring sfx = tools::uniqueSuffix(L"Name");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));

    auto sendOne = [&](ipc::ClientSession& client) {
        REQUIRE(client.tryAcquireSend(1000));
        RecordWriter w = beginRequest(client.requestData(), client.requestCapacity());
        REQUIRE(finishRequest(w, 1, kRequestFullSync));
        client.submit();
        REQUIRE(server.waitForRequest(1000) == ipc::WaitResult::Signaled);
        std::vector<std::byte> buf;
        REQUIRE(server.takeRequest(buf));
    };

    ipc::ClientSession blender;
    blender.setClientInfo("Blender", "5.3.0");
    REQUIRE(blender.connect(sfx) == ipc::ConnectResult::Ok);
    sendOne(blender);
    CHECK(server.clientName() == "Blender");
    CHECK(server.clientVersion() == "5.3.0");
    CHECK(server.clientDisplayName() == "Blender 5.3.0");
    std::vector<ipc::ServerInfo> servers = ipc::listServers(sfx);
    REQUIRE(servers.size() == 1);
    CHECK(servers[0].clientName == "Blender");
    CHECK(servers[0].clientVersion == "5.3.0");

    // The name goes when the client leaves, so a client that writes none
    // (a Maya before 2.12) is not shown with the last one's name.
    blender.disconnect();
    CHECK(server.waitForRequest(50) == ipc::WaitResult::PeerDied);
    CHECK(server.control()->clientName[0] == '\0');
    CHECK(server.control()->clientVersion[0] == '\0');
    ipc::ClientSession unnamed;
    REQUIRE(unnamed.connect(sfx) == ipc::ConnectResult::Ok);
    sendOne(unnamed);
    CHECK(server.clientName().empty());
    CHECK(server.clientDisplayName() == "Maya");

    CHECK(ipc::clientDisplayName("Maya", "2026") == "Maya 2026");
    CHECK(ipc::clientDisplayName("", "2026") == "Maya 2026");
    CHECK(ipc::clientDisplayName("Blender", "") == "Blender");
}

namespace {
// The client sends one empty request with this number; the server takes it.
void sendAndTake(ipc::ClientSession& client, ipc::ServerSession& server, u64 seq) {
    REQUIRE(client.tryAcquireSend(1000));
    RecordWriter w = beginRequest(client.requestData(), client.requestCapacity());
    REQUIRE(finishRequest(w, seq, 0));
    client.submit();
    REQUIRE(server.waitForRequest(1000) == ipc::WaitResult::Signaled);
    std::vector<std::byte> buf;
    REQUIRE(server.takeRequest(buf));
}
}  // namespace

TEST_CASE("ipc: a client that connects again gets a region of its own and none of the earlier frames") {
    std::wstring sfx = tools::uniqueSuffix(L"Again");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    {
        ipc::ClientSession first;
        REQUIRE(first.connect(sfx) == ipc::ConnectResult::Ok);
        sendAndTake(first, server, 1);
        REQUIRE(server.ensureResponse(64, 32));
        tools::drawFakeFrame(server.writeSlot());
        server.publish(5000);
        REQUIRE(first.acquireLatest().seq == 5000);  // the first client holds a slot now
        tools::drawFakeFrame(server.writeSlot());
        server.publish(5001);  // left unread
        first.disconnect();
        CHECK(server.waitForRequest(50) == ipc::WaitResult::PeerDied);
    }

    ipc::ClientSession next;
    REQUIRE(next.connect(sfx) == ipc::ConnectResult::Ok);
    sendAndTake(next, server, 1);
    CHECK_FALSE(next.acquireLatest());  // the earlier client's region is never read
    REQUIRE(server.ensureResponse(64, 32));  // same size, but a new client: a new region
    CHECK_FALSE(next.acquireLatest());       // its slots are empty

    u32 held = 2;  // the slot the client holds before its first frame
    for (u64 seq = 1; seq <= 8; ++seq) {
        CHECK(server.writeSlot().index != held);
        tools::drawFakeFrame(server.writeSlot());
        server.publish(seq);
        ipc::SlotView s = next.acquireLatest();
        REQUIRE(s);
        CHECK(s.seq == seq);
        held = s.index;
    }
}

TEST_CASE("ipc: dropping a client keeps a client that connected meanwhile") {
    std::wstring sfx = tools::uniqueSuffix(L"Drop");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);
    sendAndTake(client, server, 1);
    REQUIRE(server.connected());

    // Another process wrote its name and id before UE dropped the first one.
    ControlBlock* c = server.control();
    ipc::copyText(c->clientName, sizeof c->clientName, "Next");
    ipc::atomicStore(c->mayaPid, 0x7FFFFFF0u);
    server.dropClient();
    CHECK(c->mayaPid == 0x7FFFFFF0u);
    CHECK(std::string(c->clientName) == "Next");
    ipc::atomicStore(c->mayaPid, 0u);
}

TEST_CASE("ipc: an image too large for one region is refused") {
    CHECK(ipc::responseRegionBytes(16384, 16384, ipc::kDefaultEventBytes) > 0xFFFFFFFFull);
    std::wstring sfx = tools::uniqueSuffix(L"Huge");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    CHECK_FALSE(server.ensureResponse(16384, 16384));
    CHECK_FALSE(server.ensureResponse(0, 16));
    CHECK(server.ensureResponse(64, 64));
}

TEST_CASE("ipc: waiting for a frame ends when none comes while UE is alive and not busy") {
    std::wstring sfx = tools::uniqueSuffix(L"NoFrame");
    ipc::ServerSession server;
    REQUIRE(server.start(sfx));
    ipc::ClientSession client;
    REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);
    sendAndTake(client, server, 1);

    std::atomic<bool> stop{false};
    std::thread beat([&] {
        while (!stop) {
            server.heartbeat();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    });
    using ms = std::chrono::milliseconds;
    ipc::SlotView s;
    auto t0 = Clock::now();
    CHECK(client.waitForFrame(1, s, ms(5000), ms(300)) == ipc::ClientSession::WaitOutcome::Timeout);
    CHECK(Clock::now() - t0 < ms(3000));

    // A busy UE (shader compile, level load) is waited for.
    server.setBusy(BusyReason::ShaderCompile);
    std::thread done([&] {
        std::this_thread::sleep_for(ms(800));
        server.setBusy(BusyReason::None);
    });
    t0 = Clock::now();
    CHECK(client.waitForFrame(1, s, ms(5000), ms(300)) == ipc::ClientSession::WaitOutcome::Timeout);
    CHECK(Clock::now() - t0 >= ms(1000));
    done.join();
    stop = true;
    beat.join();
}
