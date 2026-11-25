// Runs fake-maya against fake-ue as separate processes.
#include <chrono>
#include <thread>

#include "LuvToolsCommon.h"
#include "doctest.h"

using namespace luv;
using Clock = std::chrono::steady_clock;

namespace {

constexpr long kExitOk = 0, kExitDisconnected = 2, kExitTimeout = 4;

long runPair(const std::wstring& ueArgs, const std::wstring& mayaArgs, DWORD timeoutMs) {
    std::wstring sfx = tools::uniqueSuffix(L"Peers");
    tools::ChildProcess ue, maya;
    REQUIRE(ue.start(LUV_FAKE_UE_PATH, L"--quiet --suffix " + sfx + L" " + ueArgs));
    REQUIRE(maya.start(LUV_FAKE_MAYA_PATH, L"--check-fake --suffix " + sfx + L" " + mayaArgs));
    return maya.wait(timeoutMs);
}

}  // namespace

TEST_CASE("fake peers: deterministic, 200 frames, every seq matches") {
    CHECK(runPair(L"", L"--mode deterministic --frames 200", 30000) == kExitOk);
}

TEST_CASE("fake peers: interactive, 500 frames with a slow server, no torn frame, no blocking send") {
    CHECK(runPair(L"--delay-ms 30", L"--mode interactive --frames 500", 60000) == kExitOk);
}

TEST_CASE("fake peers: streamed meshes pass the checks and need no topology request") {
    CHECK(runPair(L"", L"--meshes --mode deterministic --frames 100 --expect-topology-requests 0", 30000) == kExitOk);
}

TEST_CASE("fake peers: a frame sent before its topology is answered once, then accepted") {
    CHECK(runPair(L"", L"--meshes --mode deterministic --frames 100 --topology-change-at 50 --hold-topology "
                       L"--expect-topology-requests 1",
                  30000) == kExitOk);
}

TEST_CASE("fake peers: meshes in interactive mode") {
    CHECK(runPair(L"--delay-ms 10", L"--meshes --mode interactive --frames 300 --topology-change-at 100", 60000) ==
          kExitOk);
}

TEST_CASE("fake peers: a busy server is waited for, not timed out") {
    // 5 s of "shader compile" is longer than the 2 s heartbeat limit, but
    // the heartbeat keeps moving, so the client must keep waiting.
    CHECK(runPair(L"--busy 5", L"--mode deterministic --frames 3", 30000) == kExitOk);
}

TEST_CASE("fake peers: playblast frames from a slow server each answer their own frame") {
    // fake-ue paints each image with the color of the request's Maya frame.
    CHECK(runPair(L"--delay-ms 20 --time-color", L"--mode deterministic --playblast --frames 100 --check-time-color",
                  30000) == kExitOk);
}

TEST_CASE("fake peers: a server busy in the middle of a playblast is waited for") {
    CHECK(runPair(L"--busy 3 --busy-after 10", L"--mode deterministic --playblast --frames 30", 30000) == kExitOk);
}

TEST_CASE("fake peers: a hung server is a timeout about 2 s after its last frame") {
    auto t0 = Clock::now();
    long rc = runPair(L"--stall-after 10", L"--mode deterministic --playblast --frames 100", 30000);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    CHECK(rc == kExitTimeout);
    CHECK(ms < 4000);
}

TEST_CASE("fake peers: killing the server is reported within 500 ms") {
    std::wstring sfx = tools::uniqueSuffix(L"Kill");
    tools::ChildProcess ue, maya;
    REQUIRE(ue.start(LUV_FAKE_UE_PATH, L"--quiet --delay-ms 20 --suffix " + sfx));
    REQUIRE(maya.start(LUV_FAKE_MAYA_PATH, L"--suffix " + sfx + L" --mode deterministic --frames 100000"));
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    REQUIRE(maya.wait(0) == -1);  // still running

    TerminateProcess(ue.handle(), 1);
    auto t0 = Clock::now();
    long rc = maya.wait(5000);
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
    CHECK(rc == kExitDisconnected);
    CHECK(ms < 500);
}

TEST_CASE("fake peers: material slots come back as MaterialInfo with the same path and parameters") {
    CHECK(runPair(L"", L"--mode deterministic --frames 5 --expect-material-info "
                       L"--materials \"1=/Game/M_A.M_A;Rough=0.25|2=/Game/M_B.M_B;Tint=1,0.5,0,1;Use=true|"
                       L"3=/Game/M_C.M_C;Albedo=/Game/T_C.T_C\"",
                  30000) == kExitOk);
}

TEST_CASE("fake peers: a missing material is reported with MaterialInfo and NodeError") {
    CHECK(runPair(L"", L"--mode deterministic --frames 5 --expect-material-info --expect-node-errors 1 "
                       L"--materials \"1=/Game/M_A.M_A|2=/Missing/M_X.M_X\"",
                  30000) == kExitOk);
}

TEST_CASE("fake peers: a picker command comes back as MaterialPicked") {
    CHECK(runPair(L"--picked-path /Game/M_Picked.M_Picked",
                  L"--mode deterministic --frames 5 --pick 3 --expect-picked /Game/M_Picked.M_Picked", 30000) ==
          kExitOk);
}

namespace {

const wchar_t* const kFourLights =
    L"\"1=dir;1,0.9,0.8;3.5;shadow|2=point;0.2,0.4,1;800;AttenuationRadius=1200|"
    L"3=spot;1,1,1;1500;cone=20,25;shadow;bUseTemperature=true|4=area;1,0.5,0.25;600;area=200,100\"";

}  // namespace

TEST_CASE("fake peers: four lights arrive unchanged") {
    CHECK(runPair(std::wstring(L"--expect-lights ") + kFourLights,
                  std::wstring(L"--mode deterministic --frames 5 --lights ") + kFourLights, 30000) == kExitOk);
}

TEST_CASE("fake peers: a light that differs from the expected one is reported") {
    CHECK(runPair(std::wstring(L"--expect-lights ") + kFourLights,
                  L"--mode deterministic --frames 5 --lights \"1=dir;1,0.9,0.8;3.5;shadow\"", 30000) == 3);
}
