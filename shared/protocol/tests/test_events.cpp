// UE -> Maya events: numbered, kept until Maya acknowledges them, never
// handled twice, carried over to a new response generation.
#include <set>
#include <string>
#include <vector>

#include "LuvToolsCommon.h"
#include "doctest.h"

using namespace luv;
using namespace luv::protocol;

namespace {

struct Pair {
    std::wstring sfx = tools::uniqueSuffix(L"Evt");
    ipc::ServerSession server;
    ipc::ClientSession client;
    u64 seq = 0;

    Pair() {
        REQUIRE(server.start(sfx));
        REQUIRE(client.connect(sfx) == ipc::ConnectResult::Ok);
        REQUIRE(server.ensureResponse(64, 32));
    }

    // One request round trip, carrying the client's acknowledgement.
    void roundTrip() {
        REQUIRE(client.tryAcquireSend(1000));
        RecordWriter w = beginRequest(client.requestData(), client.requestCapacity());
        REQUIRE(finishRequest(w, ++seq, seq == 1 ? kRequestFullSync : 0u, client.eventsHandled()));
        client.submit();
        REQUIRE(server.waitForRequest(1000) == ipc::WaitResult::Signaled);
        std::vector<std::byte> buf;
        REQUIRE(server.takeRequest(buf));
    }

    bool postTopologyRequests(std::initializer_list<u64> ids) {
        return server.postEvents([&](RecordWriter& w) {
            for (u64 id : ids) {
                auto* e = w.begin<TopologyRequestEvent>();
                if (e) e->id = id;
                w.end(e);
            }
        });
    }

    std::vector<u64> readIds() {
        std::vector<u64> ids;
        client.readEvents([&](const RecordReader&, const RecordView& rv) {
            if (const auto* e = rv.as<TopologyRequestEvent>()) ids.push_back(e->id);
        });
        return ids;
    }

    const ResponseHeader* header() const { return server.responseHeader(); }
};

}  // namespace

TEST_CASE("events: each event is handled once, until acknowledged") {
    Pair p;
    p.roundTrip();  // attaches the client
    REQUIRE(p.postTopologyRequests({1, 2}));
    CHECK(p.readIds() == std::vector<u64>{1, 2});
    CHECK(p.readIds().empty());  // nothing new
    CHECK(p.client.eventsHandled() == 2);

    // More events before Maya acknowledged: the area holds 1, 2, 3, but
    // only 3 is new to the client.
    REQUIRE(p.postTopologyRequests({3}));
    CHECK(p.header()->eventCount == 3);
    CHECK(p.readIds() == std::vector<u64>{3});

    // The next request acknowledges 3, so UE clears the area.
    p.roundTrip();
    CHECK(p.header()->eventCount == 0);
    CHECK(p.readIds().empty());

    REQUIRE(p.postTopologyRequests({4}));
    CHECK(p.header()->firstEventNumber == 4);
    CHECK(p.readIds() == std::vector<u64>{4});
}

TEST_CASE("events: an acknowledgement covers only what the client had read") {
    Pair p;
    p.roundTrip();
    REQUIRE(p.postTopologyRequests({1}));
    CHECK(p.readIds() == std::vector<u64>{1});
    REQUIRE(p.postTopologyRequests({2}));  // posted after the client's read
    p.roundTrip();                         // acknowledges 1 only: the area keeps both
    CHECK(p.header()->eventCount == 2);
    CHECK(p.readIds() == std::vector<u64>{2});
    p.roundTrip();  // acknowledges 2: now the area is cleared
    CHECK(p.header()->eventCount == 0);
}

TEST_CASE("events: pending events move to a new response generation") {
    Pair p;
    p.roundTrip();
    REQUIRE(p.postTopologyRequests({7, 8}));
    REQUIRE(p.server.ensureResponse(128, 64));  // new size, new region
    CHECK(p.readIds() == std::vector<u64>{7, 8});
}

TEST_CASE("events: strings inside events are read from the event area") {
    Pair p;
    p.roundTrip();
    REQUIRE(p.server.postEvents([](RecordWriter& w) {
        auto* e = w.begin<LogEvent>();
        if (e) {
            e->level = u32(LogLevel::Warning);
            e->message = w.appendString("material /Game/M_Missing not found");
        }
        w.end(e);
    }));
    std::string message;
    p.client.readEvents([&](const RecordReader& rd, const RecordView& rv) {
        std::string_view s;
        if (const auto* e = rv.as<LogEvent>(); e && rd.string(e->message, s)) message = s;
    });
    CHECK(message == "material /Game/M_Missing not found");
}

TEST_CASE("events: an area being rewritten is not read") {
    Pair p;
    p.roundTrip();
    REQUIRE(p.postTopologyRequests({5}));
    auto* h = const_cast<ResponseHeader*>(p.header());
    const u64 seq = h->eventSeq;
    REQUIRE(seq % 2 == 0);
    h->eventSeq = seq + 1;  // as while UE writes
    CHECK(p.readIds().empty());
    h->eventSeq = seq;
    CHECK(p.readIds() == std::vector<u64>{5});
}

TEST_CASE("events: a dropped client leaves no events for the next one") {
    Pair p;
    p.roundTrip();
    REQUIRE(p.postTopologyRequests({9}));
    p.client.disconnect();
    REQUIRE(p.server.waitForRequest(100) == ipc::WaitResult::PeerDied);
    CHECK(p.header()->eventCount == 0);

    ipc::ClientSession next;
    REQUIRE(next.connect(p.sfx) == ipc::ConnectResult::Ok);
    std::vector<u64> ids;
    next.readEvents([&](const RecordReader&, const RecordView& rv) {
        if (const auto* e = rv.as<TopologyRequestEvent>()) ids.push_back(e->id);
    });
    CHECK(ids.empty());
}

TEST_CASE("events: the area overflowing refuses the batch, keeps the rest") {
    Pair p;
    p.roundTrip();
    REQUIRE(p.postTopologyRequests({1}));
    const bool posted = p.server.postEvents([](RecordWriter& w) {
        for (int i = 0; i < 100000; ++i) {
            auto* e = w.begin<TopologyRequestEvent>();
            if (e) e->id = 1000 + i;
            w.end(e);
        }
    });
    CHECK_FALSE(posted);
    CHECK(p.readIds() == std::vector<u64>{1});
}
