#include <cstring>
#include <limits>
#include <vector>

#include "LuvProtocol.h"
#include "doctest.h"

using namespace luv::protocol;

namespace {

std::vector<std::byte> makeBlock(u32 bytes) { return std::vector<std::byte>(bytes, std::byte{0xCD}); }

// Writes View + Time + RenderSettings into block; returns used bytes.
u32 writeBasicRequest(std::vector<std::byte>& block, u64 seq) {
    RecordWriter w = beginRequest(block.data(), u32(block.size()));
    auto* v = w.begin<ViewRecord>();
    REQUIRE(v);
    v->width = 1920;
    v->height = 1080;
    for (int i = 0; i < 4; ++i) v->cameraWorld.m[i][i] = 1.0;
    v->cameraWorld.m[3][2] = 500.0;
    v->projection.m[0][0] = 1.5;
    v->nearClip = 0.1;
    v->farClip = 10000.0;
    v->upAxis = u32(UpAxis::Y);
    w.end(v);

    auto* t = w.begin<TimeRecord>();
    REQUIRE(t);
    t->seconds = 1.25;
    t->frame = 30.0;
    t->fps = 24.0;
    t->flags = kTimePlaying;
    w.end(t);

    auto* r = w.begin<RenderSettingsRecord>();
    REQUIRE(r);
    r->screenPercentage = 75.0f;
    r->warmupCount = 4;
    r->outputMode = u32(OutputMode::Lit);
    r->flags = kRenderCameraCut;
    r->engineWarmupCount = 12;
    w.end(r);

    REQUIRE(finishRequest(w, seq, kRequestFullSync));
    return w.used();
}

// A two-triangle quad (4 vertices) in one section, then a frame for it.
struct MeshRequest {
    std::vector<std::byte> block = makeBlock(4096);
    u32 used = 0;

    explicit MeshRequest(bool frameIndices = false, u32 badIndex = 0) {
        RecordWriter w = beginRequest(block.data(), u32(block.size()));
        auto* n = w.begin<NodeUpsertRecord>();
        REQUIRE(n);
        n->id = 7;
        n->parentId = 3;
        n->kind = u32(NodeKind::Mesh);
        n->name = w.appendString("quadShape");
        w.end(n);

        auto* x = w.begin<TransformRecord>();
        REQUIRE(x);
        x->id = 3;
        for (int i = 0; i < 4; ++i) x->world.m[i][i] = 1.0;
        x->world.m[3][1] = 25.0;
        x->visible = 1;
        w.end(x);

        auto* t = w.begin<MeshTopologyRecord>();
        REQUIRE(t);
        t->id = 7;
        t->topologyHash = 0xABCDu;
        t->vertexCount = 4;
        t->indexCount = 6;
        const MeshSection section{99, 0, 6};
        t->sections = w.appendArray(&section, 1);
        const u32 idx[6] = {0, 1, 2, 2, 1, badIndex ? badIndex : 3};
        t->indices = w.appendArray(idx, 6);
        const float uv[8] = {0, 0, 1, 0, 0, 1, 1, 1};
        t->uv0 = w.appendArray(uv, 8);
        t->bboxMax[0] = 1.0f;
        w.end(t);

        auto* f = w.begin<MeshFrameRecord>();
        REQUIRE(f);
        f->id = 7;
        f->topologyHash = 0xABCDu;
        f->vertexCount = 4;
        const float pos[12] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0.5f};
        f->positions = w.appendArray(pos, 12);
        const float nrm[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        f->normals = w.appendArray(nrm, 12);
        if (frameIndices) {
            f->flags |= kMeshFrameHasIndices;
            const u32 flipped[6] = {0, 1, 3, 0, 3, 2};
            f->indices = w.appendArray(flipped, 6);
        }
        w.end(f);
        REQUIRE(finishRequest(w, 1, 0));
        used = w.used();
    }

    RecordReader reader(const RequestHeader*& h) {
        bool valid = false;
        RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
        REQUIRE(valid);
        return rd;
    }
};

}  // namespace

TEST_CASE("records: node, transform and mesh records round-trip and pass the checks") {
    MeshRequest m(true);
    const RequestHeader* h = nullptr;
    RecordReader rd = m.reader(h);
    RecordView rv;

    REQUIRE(rd.next(rv));
    const auto* n = rv.as<NodeUpsertRecord>();
    REQUIRE(n);
    CHECK(n->parentId == 3);
    std::string_view name;
    REQUIRE(rd.string(n->name, name));
    CHECK(name == "quadShape");

    REQUIRE(rd.next(rv));
    const auto* x = rv.as<TransformRecord>();
    REQUIRE(x);
    CHECK(x->world.m[3][1] == 25.0);

    REQUIRE(rd.next(rv));
    REQUIRE(validMeshTopology(rd, rv));
    const auto* t = rv.as<MeshTopologyRecord>();
    CHECK(rd.array<MeshSection>(t->sections)[0].materialSlotId == 99);
    CHECK(rd.array<u32>(t->indices)[5] == 3);
    CHECK(rd.array<float>(t->uv0)[7] == 1.0f);

    REQUIRE(rd.next(rv));
    CHECK(validMeshFrame(rd, rv, 6));
    CHECK_FALSE(validMeshFrame(rd, rv, 9));  // the frame's indices must match the topology's count
    const auto* f = rv.as<MeshFrameRecord>();
    CHECK(rd.array<float>(f->positions)[11] == 0.5f);
    CHECK(rd.array<u32>(f->indices)[2] == 3);
}

TEST_CASE("records: mesh records with bad arrays are rejected") {
    SUBCASE("an index past the vertex count") {
        MeshRequest m(false, 4);
        const RequestHeader* h = nullptr;
        RecordReader rd = m.reader(h);
        RecordView rv;
        REQUIRE(rd.next(rv));
        REQUIRE(rd.next(rv));
        REQUIRE(rd.next(rv));
        CHECK_FALSE(validMeshTopology(rd, rv));
    }
    SUBCASE("an array that runs into the next record") {
        MeshRequest m;
        const RequestHeader* h = nullptr;
        RecordReader rd = m.reader(h);
        RecordView rv;
        REQUIRE(rd.next(rv));
        REQUIRE(rd.next(rv));
        REQUIRE(rd.next(rv));
        auto* t = const_cast<MeshTopologyRecord*>(rv.as<MeshTopologyRecord>());
        t->uv0.offset = rv.offset + rv.size - 8;  // starts inside, ends in the frame record
        CHECK_FALSE(validMeshTopology(rd, rv));
    }
    SUBCASE("counts that disagree") {
        MeshRequest m;
        const RequestHeader* h = nullptr;
        RecordReader rd = m.reader(h);
        RecordView rv;
        REQUIRE(rd.next(rv));
        REQUIRE(rd.next(rv));
        REQUIRE(rd.next(rv));
        auto* t = const_cast<MeshTopologyRecord*>(rv.as<MeshTopologyRecord>());
        t->vertexCount = 5;  // uv0 holds 4 vertices
        CHECK_FALSE(validMeshTopology(rd, rv));
        t->vertexCount = 4;
        REQUIRE(rd.next(rv));
        auto* f = const_cast<MeshFrameRecord*>(rv.as<MeshFrameRecord>());
        f->flags |= kMeshFrameHasTangents;  // flag set, no tangent array
        CHECK_FALSE(validMeshFrame(rd, rv, 6));
    }
}

TEST_CASE("records: View, Time and RenderSettings round-trip") {
    auto block = makeBlock(4096);
    u32 used = writeBasicRequest(block, 7);

    const RequestHeader* h = nullptr;
    bool valid = false;
    RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
    REQUIRE(valid);
    CHECK(h->seq == 7);
    CHECK(h->flags == kRequestFullSync);
    CHECK(h->totalBytes == used);
    CHECK(h->recordCount == 3);

    RecordView rv;
    REQUIRE(rd.next(rv));
    const auto* v = rv.as<ViewRecord>();
    REQUIRE(v);
    CHECK(v->width == 1920);
    CHECK(v->height == 1080);
    CHECK(v->cameraWorld.m[3][2] == 500.0);
    CHECK(v->projection.m[0][0] == 1.5);
    CHECK(v->farClip == 10000.0);
    CHECK(rv.as<TimeRecord>() == nullptr);

    REQUIRE(rd.next(rv));
    const auto* t = rv.as<TimeRecord>();
    REQUIRE(t);
    CHECK(t->seconds == 1.25);
    CHECK(t->fps == 24.0);
    CHECK(t->flags == kTimePlaying);

    REQUIRE(rd.next(rv));
    const auto* r = rv.as<RenderSettingsRecord>();
    REQUIRE(r);
    CHECK(r->screenPercentage == 75.0f);
    CHECK(r->warmupCount == 4);
    RenderSettingsRecord settings;
    REQUIRE(readRenderSettings(rv, settings));
    CHECK(settings.flags == kRenderCameraCut);
    CHECK(settings.engineWarmupCount == 12);

    CHECK_FALSE(rd.next(rv));
    CHECK_FALSE(rd.error());
}

TEST_CASE("records: a 1.0 RenderSettings record reads with engineWarmupCount 0") {
    // The 1.0 layout: header, screenPercentage, warmupCount, outputMode, flags.
    struct Old {
        RecordHeader header;
        float screenPercentage;
        u32 warmupCount, outputMode, flags;
    } old{{u16(RecordType::RenderSettings), 0, 24}, 50.0f, 8, u32(OutputMode::Unlit), kRenderFixedExposure};
    static_assert(sizeof(Old) == kRenderSettingsSize10);
    std::vector<std::byte> block(sizeof(Old));
    std::memcpy(block.data(), &old, sizeof old);

    RecordReader rd(block.data(), u32(block.size()), 0, 1);
    RecordView rv;
    REQUIRE(rd.next(rv));
    CHECK(rv.as<RenderSettingsRecord>() == nullptr);  // too short for the 1.1 struct
    RenderSettingsRecord s;
    REQUIRE(readRenderSettings(rv, s));
    CHECK(s.screenPercentage == 50.0f);
    CHECK(s.warmupCount == 8);
    CHECK(s.outputMode == u32(OutputMode::Unlit));
    CHECK(s.flags == kRenderFixedExposure);
    CHECK(s.engineWarmupCount == 0);
}

TEST_CASE("records: a 2.0 RenderSettings record reads with the level's own look") {
    // The 1.1-2.0 layout: 32 bytes, padding where 2.1 has viewFlags.
    std::vector<std::byte> block(32);
    RecordHeader h{u16(RecordType::RenderSettings), 0, 32};
    std::memcpy(block.data(), &h, sizeof h);
    const float percent = 80.0f;
    std::memcpy(block.data() + 8, &percent, sizeof percent);

    RecordReader rd(block.data(), u32(block.size()), 0, 1);
    RecordView rv;
    REQUIRE(rd.next(rv));
    RenderSettingsRecord s;
    REQUIRE(readRenderSettings(rv, s));
    CHECK(s.screenPercentage == 80.0f);
    CHECK(s.viewFlags == 0);
    CHECK(s.exposureCompensation == 0.0f);
    CHECK(s.fixedEv100 == 0.0f);
}

TEST_CASE("records: an unknown record type is skipped") {
    auto block = makeBlock(4096);
    RecordWriter w = beginRequest(block.data(), u32(block.size()));
    auto* a = w.begin<NodeRemoveRecord>();
    a->id = 1;
    w.end(a);
    auto* unknown = w.begin<NodeRemoveRecord>();
    unknown->header.type = 0x7777;  // a type from a newer minor version
    unknown->id = 2;
    w.end(unknown);
    auto* b = w.begin<NodeRemoveRecord>();
    b->id = 3;
    w.end(b);
    REQUIRE(finishRequest(w, 1, 0));

    const RequestHeader* h = nullptr;
    bool valid = false;
    RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
    REQUIRE(valid);
    std::vector<u64> ids;
    RecordView rv;
    while (rd.next(rv)) {
        if (const auto* rem = rv.as<NodeRemoveRecord>()) ids.push_back(rem->id);
    }
    CHECK_FALSE(rd.error());
    CHECK(ids == std::vector<u64>{1, 3});
}

TEST_CASE("records: malformed input is rejected without reading past the end") {
    auto block = makeBlock(4096);
    u32 used = writeBasicRequest(block, 1);
    auto* first = reinterpret_cast<RecordHeader*>(block.data() + sizeof(RequestHeader));

    SUBCASE("truncated buffer") {
        const RequestHeader* h = nullptr;
        bool valid = true;
        readRequest(block.data(), used - 8, h, valid);
        CHECK_FALSE(valid);  // totalBytes exceeds what is available

        RecordReader rd(block.data(), used - 8, sizeof(RequestHeader), 3);
        RecordView rv;
        int n = 0;
        while (rd.next(rv)) ++n;
        CHECK(n == 2);
        CHECK(rd.error());
    }
    SUBCASE("size zero") {
        first->size = 0;
        RecordReader rd(block.data(), used, sizeof(RequestHeader), 3);
        RecordView rv;
        CHECK_FALSE(rd.next(rv));
        CHECK(rd.error());
    }
    SUBCASE("misaligned size") {
        first->size = sizeof(ViewRecord) + 4;
        RecordReader rd(block.data(), used, sizeof(RequestHeader), 3);
        RecordView rv;
        CHECK_FALSE(rd.next(rv));
        CHECK(rd.error());
    }
    SUBCASE("size runs past the end") {
        first->size = 1u << 20;
        RecordReader rd(block.data(), used, sizeof(RequestHeader), 3);
        RecordView rv;
        CHECK_FALSE(rd.next(rv));
        CHECK(rd.error());
    }
    SUBCASE("bad magic") {
        reinterpret_cast<RequestHeader*>(block.data())->magic = 0;
        const RequestHeader* h = nullptr;
        bool valid = true;
        readRequest(block.data(), used, h, valid);
        CHECK_FALSE(valid);
    }
}

TEST_CASE("records: strings and arrays round-trip") {
    auto block = makeBlock(4096);
    RecordWriter w = beginRequest(block.data(), u32(block.size()));
    auto* n = w.begin<NodeUpsertRecord>();
    REQUIRE(n);
    n->id = 42;
    n->kind = u32(NodeKind::Mesh);
    n->name = w.appendString("|char|body_한글Shape");
    w.end(n);
    auto* e = w.begin<NodeUpsertRecord>();
    REQUIRE(e);
    e->id = 43;
    e->name = w.appendString("");
    w.end(e);
    auto* m = w.begin<MeshFrameRecord>();
    REQUIRE(m);
    const float pos[6] = {1, 2, 3, 4, 5, 6};
    m->vertexCount = 2;
    m->positions = w.appendArray(pos, 6);
    w.end(m);
    REQUIRE(finishRequest(w, 1, 0));

    const RequestHeader* h = nullptr;
    bool valid = false;
    RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
    REQUIRE(valid);
    RecordView rv;
    std::string_view s;

    REQUIRE(rd.next(rv));
    REQUIRE(rd.string(rv.as<NodeUpsertRecord>()->name, s));
    CHECK(s == "|char|body_한글Shape");

    REQUIRE(rd.next(rv));
    REQUIRE(rd.string(rv.as<NodeUpsertRecord>()->name, s));
    CHECK(s.empty());

    REQUIRE(rd.next(rv));
    auto arr = rd.array<float>(rv.as<MeshFrameRecord>()->positions);
    REQUIRE(arr.size() == 6);
    CHECK(arr[5] == 6.0f);
    CHECK(rv.size % 8 == 0);

    // References outside the block are refused.
    CHECK_FALSE(rd.string(StringRef{4000, 200}, s));
    CHECK(rd.array<float>(ArrayRef{4000, 200}).empty());
}

TEST_CASE("records: overflow reports the bytes needed") {
    std::vector<std::byte> small(128);
    RecordWriter w = beginRequest(small.data(), u32(small.size()));
    auto* v = w.begin<ViewRecord>();
    CHECK(v == nullptr);
    w.end(v);
    auto* t = w.begin<TimeRecord>();
    CHECK(t == nullptr);
    w.end(t);
    CHECK_FALSE(w.ok());
    CHECK(w.requiredBytes() == sizeof(RequestHeader) + sizeof(ViewRecord) + sizeof(TimeRecord));
    CHECK_FALSE(finishRequest(w, 1, 0));

    std::vector<std::byte> big(w.requiredBytes());
    RecordWriter w2 = beginRequest(big.data(), u32(big.size()));
    auto* v2 = w2.begin<ViewRecord>();
    w2.end(v2);
    auto* t2 = w2.begin<TimeRecord>();
    w2.end(t2);
    CHECK(w2.ok());
    CHECK(finishRequest(w2, 1, 0));
}

// ---------------------------------------------------------------------------
// Materials (1.2)
// ---------------------------------------------------------------------------

namespace {

struct ReadParam {
    std::string name;
    ParamKind kind;
    float value[4];
    std::string text;
};

std::vector<ReadParam> collectParams(const RecordReader& rd, const RecordView& rv, ArrayRef ref, bool& ok) {
    std::vector<ReadParam> out;
    ok = readParams(rd, rv, ref, [&](const Param& p) {
        out.push_back({std::string(p.name), p.kind, {p.value[0], p.value[1], p.value[2], p.value[3]},
                       std::string(p.text)});
    });
    return out;
}

const Param kAllKinds[4] = {
    {"Roughness", ParamKind::Scalar, {0.25f, 0, 0, 0}, {}},
    {"Tint", ParamKind::Vector, {1.0f, 0.5f, 0.0f, 1.0f}, {}},
    {"Albedo", ParamKind::Texture, {}, "/Game/Textures/T_Brick.T_Brick"},
    {"UseDetail", ParamKind::Switch, {1.0f, 0, 0, 0}, {}},
};

}  // namespace

TEST_CASE("records: MaterialSlot with every parameter kind and with none round-trips and passes the check") {
    auto block = makeBlock(4096);
    RecordWriter w = beginRequest(block.data(), u32(block.size()));
    auto* s = w.begin<MaterialSlotRecord>();
    REQUIRE(s);
    s->slotId = 0x1001;
    s->materialPath = w.appendString("/Game/M_Brick.M_Brick");
    s->params = appendParams(w, kAllKinds);
    s->baseColor[0] = 0.5f;
    w.end(s);
    auto* e = w.begin<MaterialSlotRecord>();
    REQUIRE(e);
    e->slotId = 0x1002;
    w.end(e);
    REQUIRE(finishRequest(w, 1, 0));

    const RequestHeader* h = nullptr;
    bool valid = false;
    RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
    REQUIRE(valid);
    RecordView rv;
    REQUIRE(rd.next(rv));
    const auto* r = rv.as<MaterialSlotRecord>();
    REQUIRE(r);
    CHECK(validMaterialSlot(rd, rv));
    std::string_view path;
    REQUIRE(rd.string(r->materialPath, path));
    CHECK(path == "/Game/M_Brick.M_Brick");
    bool ok = false;
    auto params = collectParams(rd, rv, r->params, ok);
    REQUIRE(ok);
    REQUIRE(params.size() == 4);
    CHECK(params[0].name == "Roughness");
    CHECK(params[0].kind == ParamKind::Scalar);
    CHECK(params[0].value[0] == 0.25f);
    CHECK(params[1].kind == ParamKind::Vector);
    CHECK(params[1].value[1] == 0.5f);
    CHECK(params[1].value[3] == 1.0f);
    CHECK(params[2].kind == ParamKind::Texture);
    CHECK(params[2].text == "/Game/Textures/T_Brick.T_Brick");
    CHECK(params[3].kind == ParamKind::Switch);
    CHECK(params[3].value[0] == 1.0f);

    REQUIRE(rd.next(rv));
    CHECK(validMaterialSlot(rd, rv));
    params = collectParams(rd, rv, rv.as<MaterialSlotRecord>()->params, ok);
    CHECK(ok);
    CHECK(params.empty());
}

TEST_CASE("records: MaterialSlot with a bad parameter list fails the check") {
    auto write = [](std::vector<std::byte>& block, auto&& spoil) {
        RecordWriter w = beginRequest(block.data(), u32(block.size()));
        auto* s = w.begin<MaterialSlotRecord>();
        s->slotId = 1;
        s->params = appendParams(w, kAllKinds);
        spoil(w, s);
        w.end(s);
        REQUIRE(finishRequest(w, 1, 0));
    };
    auto check = [](std::vector<std::byte>& block) {
        const RequestHeader* h = nullptr;
        bool valid = false;
        RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
        RecordView rv;
        REQUIRE(rd.next(rv));
        return validMaterialSlot(rd, rv);
    };
    auto params = [](std::vector<std::byte>& block, MaterialSlotRecord* s) {
        return reinterpret_cast<NamedParam*>(block.data() + s->params.offset);
    };
    {
        auto block = makeBlock(4096);
        write(block, [&](RecordWriter&, MaterialSlotRecord* s) { params(block, s)[1].kind = 9; });
        CHECK_FALSE(check(block));  // unknown kind
    }
    {
        auto block = makeBlock(4096);
        write(block, [&](RecordWriter&, MaterialSlotRecord* s) { params(block, s)[0].name = {}; });
        CHECK_FALSE(check(block));  // no name
    }
    {
        auto block = makeBlock(4096);
        write(block, [&](RecordWriter&, MaterialSlotRecord* s) { params(block, s)[2].text = {8, 10}; });
        CHECK_FALSE(check(block));  // texture path outside the record
    }
    {
        auto block = makeBlock(4096);
        write(block, [&](RecordWriter&, MaterialSlotRecord* s) { s->params.count = 50; });
        CHECK_FALSE(check(block));  // array runs past the record
    }
    {
        auto block = makeBlock(4096);
        write(block, [&](RecordWriter&, MaterialSlotRecord* s) { s->materialPath = {8, 12}; });
        CHECK_FALSE(check(block));  // path outside the record
    }
}

TEST_CASE("records: MaterialInfo round-trips with each load result") {
    const MaterialLoad results[3] = {MaterialLoad::Ok, MaterialLoad::NotFound, MaterialLoad::NotAMaterial};
    for (MaterialLoad result : results) {
        auto block = makeBlock(4096);
        RecordWriter w(block.data(), u32(block.size()), 0);
        auto* e = w.begin<MaterialInfoEvent>();
        REQUIRE(e);
        e->slotId = 7;
        e->result = u32(result);
        e->materialPath = w.appendString("/Game/M_Test.M_Test");
        if (result == MaterialLoad::Ok) e->params = appendParams(w, kAllKinds);
        w.end(e);
        REQUIRE(w.ok());

        RecordReader rd(block.data(), w.used(), 0, w.recordCount());
        RecordView rv;
        REQUIRE(rd.next(rv));
        const auto* r = rv.as<MaterialInfoEvent>();
        REQUIRE(r);
        CHECK(validMaterialInfo(rd, rv));
        CHECK(r->slotId == 7);
        CHECK(r->result == u32(result));
        bool ok = false;
        auto params = collectParams(rd, rv, r->params, ok);
        CHECK(ok);
        CHECK(params.size() == (result == MaterialLoad::Ok ? 4u : 0u));
    }
}

TEST_CASE("records: MaterialList round-trips; a string outside the record fails it") {
    auto block = makeBlock(4096);
    RecordWriter w(block.data(), u32(block.size()), 0);
    auto* e = w.begin<MaterialListEvent>();
    REQUIRE(e);
    e->folder = w.appendString("/Game");
    e->paths = w.appendString("/Game/A/M_X.M_X\n/Game/B/MI_Y.MI_Y");
    w.end(e);
    REQUIRE(w.ok());

    RecordReader rd(block.data(), w.used(), 0, w.recordCount());
    RecordView rv;
    REQUIRE(rd.next(rv));
    const auto* r = rv.as<MaterialListEvent>();
    REQUIRE(r);
    CHECK(validMaterialList(rd, rv));
    std::string_view folder, paths;
    REQUIRE(rd.string(r->folder, folder));
    REQUIRE(rd.string(r->paths, paths));
    CHECK(folder == "/Game");
    CHECK(paths == "/Game/A/M_X.M_X\n/Game/B/MI_Y.MI_Y");

    auto* bad = const_cast<MaterialListEvent*>(r);
    bad->paths.offset = u32(w.used()) + 64;
    CHECK_FALSE(validMaterialList(rd, rv));
}

TEST_CASE("records: a reader without MaterialInfo skips it and reads the next event") {
    auto block = makeBlock(4096);
    RecordWriter w(block.data(), u32(block.size()), 0);
    auto* info = w.begin<MaterialInfoEvent>();
    info->slotId = 7;
    info->materialPath = w.appendString("/Game/M_Test.M_Test");
    info->params = appendParams(w, kAllKinds);
    w.end(info);
    auto* topo = w.begin<TopologyRequestEvent>();
    topo->id = 42;
    w.end(topo);
    REQUIRE(w.ok());

    RecordReader rd(block.data(), w.used(), 0, w.recordCount());
    std::vector<u64> ids;
    RecordView rv;
    while (rd.next(rv))
        if (const auto* t = rv.as<TopologyRequestEvent>()) ids.push_back(t->id);
    CHECK_FALSE(rd.error());
    CHECK(ids == std::vector<u64>{42});
}

namespace {

const Param kLightExtensions[2] = {
    {"AttenuationRadius", ParamKind::Scalar, {800.0f, 0, 0, 0}, {}},
    {"bUseTemperature", ParamKind::Switch, {1.0f, 0, 0, 0}, {}},
};

void writeLight(RecordWriter& w, u64 id, LightType type, bool extensions) {
    auto* l = w.begin<LightRecord>();
    REQUIRE(l);
    l->id = id;
    l->type = u32(type);
    l->flags = type == LightType::Point ? 0u : u32(kLightCastShadow);
    l->color[0] = 1.0f, l->color[1] = 0.5f, l->color[2] = 0.25f;
    l->intensity = 2.0f + float(id);
    if (type == LightType::Spot) l->innerConeAngle = 30.0f, l->outerConeAngle = 40.0f;
    if (type == LightType::Area) l->areaSize[0] = 200.0f, l->areaSize[1] = 100.0f;
    if (extensions) l->extensions = appendParams(w, kLightExtensions);
    w.end(l);
}

}  // namespace

TEST_CASE("records: Light of each type round-trips and passes the check") {
    const LightType types[4] = {LightType::Directional, LightType::Point, LightType::Spot, LightType::Area};
    auto block = makeBlock(4096);
    RecordWriter w = beginRequest(block.data(), u32(block.size()));
    for (u32 i = 0; i < 4; ++i) writeLight(w, 10 + i, types[i], i % 2 == 1);
    REQUIRE(finishRequest(w, 1, 0));

    const RequestHeader* h = nullptr;
    bool valid = false;
    RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
    REQUIRE(valid);
    for (u32 i = 0; i < 4; ++i) {
        RecordView rv;
        REQUIRE(rd.next(rv));
        CHECK(validLight(rd, rv));
        LightRecord l{};
        REQUIRE(readLight(rv, l));
        CHECK(l.id == 10 + i);
        CHECK(l.type == u32(types[i]));
        CHECK(l.color[1] == 0.5f);
        CHECK(l.intensity == 12.0f + float(i));
        CHECK(l.innerConeAngle == (types[i] == LightType::Spot ? 30.0f : 0.0f));
        CHECK(l.outerConeAngle == (types[i] == LightType::Spot ? 40.0f : 0.0f));
        CHECK(l.areaSize[0] == (types[i] == LightType::Area ? 200.0f : 0.0f));
        CHECK(l.areaSize[1] == (types[i] == LightType::Area ? 100.0f : 0.0f));
        bool ok = false;
        auto ext = collectParams(rd, rv, l.extensions, ok);
        CHECK(ok);
        REQUIRE(ext.size() == (i % 2 == 1 ? 2u : 0u));
        if (!ext.empty()) {
            CHECK(ext[0].name == "AttenuationRadius");
            CHECK(ext[0].value[0] == 800.0f);
            CHECK(ext[1].kind == ParamKind::Switch);
        }
    }
}

TEST_CASE("records: a 1.2 Light record reads with area size 0") {
    // The 1.2 layout ends with the extension list; its array follows directly.
    for (bool extensions : {false, true}) {
        auto block = makeBlock(4096);
        RecordWriter w = beginRequest(block.data(), u32(block.size()));
        auto* l = w.begin<LightRecord>();
        REQUIRE(l);
        // Write a 1.3 record, then shift its data down over the area size field.
        l->id = 5;
        l->type = u32(LightType::Area);
        l->intensity = 3.0f;
        l->areaSize[0] = 99.0f, l->areaSize[1] = 77.0f;
        if (extensions) l->extensions = appendParams(w, kLightExtensions);
        w.end(l);
        REQUIRE(finishRequest(w, 1, 0));

        std::byte* rec = block.data() + sizeof(RequestHeader);
        auto* r = reinterpret_cast<LightRecord*>(rec);
        const u32 shift = sizeof(LightRecord) - kLightSize12;
        const u32 dataBytes = r->header.size - u32(sizeof(LightRecord));
        std::memmove(rec + kLightSize12, rec + sizeof(LightRecord), dataBytes);
        r->header.size -= shift;
        if (extensions) {
            auto* p = reinterpret_cast<NamedParam*>(rec + kLightSize12);
            r->extensions.offset -= shift;
            for (u32 i = 0; i < r->extensions.count; ++i) {
                p[i].name.offset -= shift;
                if (p[i].text.byteLength) p[i].text.offset -= shift;
            }
        }
        auto* req = reinterpret_cast<RequestHeader*>(block.data());
        req->totalBytes -= shift;

        const RequestHeader* h = nullptr;
        bool valid = false;
        RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
        REQUIRE(valid);
        RecordView rv;
        REQUIRE(rd.next(rv));
        CHECK(rv.size == kLightSize12 + dataBytes);
        CHECK(validLight(rd, rv));
        LightRecord out{};
        REQUIRE(readLight(rv, out));
        CHECK(out.id == 5);
        CHECK(out.intensity == 3.0f);
        CHECK(out.areaSize[0] == 0.0f);
        CHECK(out.areaSize[1] == 0.0f);
        bool ok = false;
        auto ext = collectParams(rd, rv, out.extensions, ok);
        CHECK(ok);
        CHECK(ext.size() == (extensions ? 2u : 0u));
    }
}

TEST_CASE("records: Light with a bad extension list or values fails the check") {
    auto check = [](auto&& spoil) {
        auto block = makeBlock(4096);
        RecordWriter w = beginRequest(block.data(), u32(block.size()));
        writeLight(w, 1, LightType::Spot, true);
        REQUIRE(finishRequest(w, 1, 0));
        auto* l = reinterpret_cast<LightRecord*>(block.data() + sizeof(RequestHeader));
        spoil(*l);
        const RequestHeader* h = nullptr;
        bool valid = false;
        RecordReader rd = readRequest(block.data(), u32(block.size()), h, valid);
        RecordView rv;
        REQUIRE(rd.next(rv));
        return validLight(rd, rv);
    };
    CHECK(check([](LightRecord&) {}));
    CHECK_FALSE(check([](LightRecord& l) { l.extensions.count = 50; }));  // list runs past the record
    CHECK_FALSE(check([](LightRecord& l) { l.extensions.offset = 8; }));  // list before the record
    CHECK_FALSE(check([](LightRecord& l) { l.type = 4; }));               // unknown type
    CHECK_FALSE(check([](LightRecord& l) { l.intensity = -1.0f; }));
    CHECK_FALSE(check([](LightRecord& l) { l.color[2] = std::numeric_limits<float>::quiet_NaN(); }));
    CHECK_FALSE(check([](LightRecord& l) { l.areaSize[0] = -5.0f; }));
}

TEST_CASE("records: GpuCache round-trips; no file or a string outside the record fails it") {
    auto block = makeBlock(4096);
    RecordWriter w(block.data(), u32(block.size()), 0);
    auto* r = w.begin<GpuCacheRecord>();
    REQUIRE(r);
    r->id = 42;
    r->filePath = w.appendString("C:/shots/sh010/cache/set.abc");
    r->geometryPath = w.appendString("|");
    w.end(r);
    REQUIRE(w.ok());

    RecordReader rd(block.data(), w.used(), 0, w.recordCount());
    RecordView rv;
    REQUIRE(rd.next(rv));
    const auto* g = rv.as<GpuCacheRecord>();
    REQUIRE(g);
    CHECK(g->id == 42);
    CHECK(validGpuCache(rd, rv));
    std::string_view file, geometry;
    REQUIRE(rd.string(g->filePath, file));
    REQUIRE(rd.string(g->geometryPath, geometry));
    CHECK(file == "C:/shots/sh010/cache/set.abc");
    CHECK(geometry == "|");

    auto* bad = const_cast<GpuCacheRecord*>(g);
    const StringRef kept = bad->filePath;
    bad->filePath.byteLength = 0;
    CHECK_FALSE(validGpuCache(rd, rv));
    bad->filePath = kept;
    bad->geometryPath.offset = u32(w.used()) + 64;
    CHECK_FALSE(validGpuCache(rd, rv));
}

TEST_CASE("records: LevelActor and its events round-trip; a GUID of the wrong length fails them") {
    auto block = makeBlock(4096);
    RecordWriter w(block.data(), u32(block.size()), 0);
    auto* r = w.begin<LevelActorRecord>();
    REQUIRE(r);
    r->id = 7;
    r->actorGuid = w.appendString("0123456789ABCDEF0123456789ABCDEF");
    r->actorPath = w.appendString("/Game/Maps/L_Set.L_Set:PersistentLevel.Chair_3");
    w.end(r);
    auto* info = w.begin<LevelActorInfoEvent>();
    REQUIRE(info);
    info->pickId = 3;
    info->actorGuid = w.appendString("FEDCBA9876543210FEDCBA9876543210");
    info->label = w.appendString("Chair_3");
    info->actorPath = w.appendString("");
    info->world.m[3][0] = 100.0;
    info->boundsMin[0] = -50.0;
    info->boundsMax[0] = 50.0;
    info->folder = w.appendString("Props/Chairs");
    w.end(info);
    auto* moved = w.begin<LevelActorMovedEvent>();
    REQUIRE(moved);
    moved->id = 7;
    moved->world.m[3][2] = -25.0;
    w.end(moved);
    auto* removed = w.begin<LevelActorRemovedEvent>();
    REQUIRE(removed);
    removed->actorGuid = w.appendString("00000000000000000000000000000001");
    w.end(removed);
    auto* listDone = w.begin<LevelActorListDoneEvent>();
    REQUIRE(listDone);
    listDone->count = 12;
    w.end(listDone);
    auto* pick = w.begin<LevelActorPickEvent>();
    REQUIRE(pick);
    pick->pickId = 9;
    pick->actorGuid = w.appendString("FEDCBA9876543210FEDCBA9876543210");
    pick->hit[1] = 42.5;
    w.end(pick);
    auto* pickDone = w.begin<LevelActorPickDoneEvent>();
    REQUIRE(pickDone);
    pickDone->pickId = 9;
    pickDone->count = 1;
    w.end(pickDone);
    REQUIRE(w.ok());

    RecordReader rd(block.data(), w.used(), 0, w.recordCount());
    RecordView rv;
    REQUIRE(rd.next(rv));
    const auto* a = rv.as<LevelActorRecord>();
    REQUIRE(a);
    CHECK(a->id == 7);
    CHECK(validLevelActor(rd, rv));
    std::string_view guid;
    REQUIRE(rd.string(a->actorGuid, guid));
    CHECK(guid == "0123456789ABCDEF0123456789ABCDEF");
    auto* bad = const_cast<LevelActorRecord*>(a);
    bad->actorGuid.byteLength = 31;
    CHECK_FALSE(validLevelActor(rd, rv));
    bad->actorGuid.byteLength = 32;
    bad->actorPath.offset = u32(w.used()) + 64;
    CHECK_FALSE(validLevelActor(rd, rv));

    REQUIRE(rd.next(rv));
    const auto* i = rv.as<LevelActorInfoEvent>();
    REQUIRE(i);
    CHECK(validLevelActorInfo(rd, rv));
    CHECK(i->pickId == 3);
    CHECK(i->world.m[3][0] == 100.0);
    CHECK(i->boundsMax[0] == 50.0);
    std::string_view label;
    REQUIRE(rd.string(i->label, label));
    CHECK(label == "Chair_3");
    std::string_view folder;
    REQUIRE(rd.string(i->folder, folder));
    CHECK(folder == "Props/Chairs");

    REQUIRE(rd.next(rv));
    const auto* m = rv.as<LevelActorMovedEvent>();
    REQUIRE(m);
    CHECK(m->id == 7);
    CHECK(m->world.m[3][2] == -25.0);

    REQUIRE(rd.next(rv));
    CHECK(validLevelActorRemoved(rd, rv));
    REQUIRE(rd.next(rv));
    const auto* ld = rv.as<LevelActorListDoneEvent>();
    REQUIRE(ld);
    CHECK(ld->count == 12);
    REQUIRE(rd.next(rv));
    const auto* p = rv.as<LevelActorPickEvent>();
    REQUIRE(p);
    CHECK(validLevelActorPick(rd, rv));
    CHECK(p->pickId == 9);
    CHECK(p->hit[1] == 42.5);
    const_cast<LevelActorPickEvent*>(p)->actorGuid.byteLength = 3;
    CHECK_FALSE(validLevelActorPick(rd, rv));
    REQUIRE(rd.next(rv));
    const auto* pd = rv.as<LevelActorPickDoneEvent>();
    REQUIRE(pd);
    CHECK(pd->pickId == 9);
    CHECK(pd->count == 1);
    CHECK_FALSE(rd.next(rv));
}

TEST_CASE("records: LevelActorsSaved round-trips; a list outside the record fails it") {
    auto block = makeBlock(4096);
    RecordWriter w(block.data(), u32(block.size()), 0);
    auto* e = w.begin<LevelActorsSavedEvent>();
    REQUIRE(e);
    e->saveId = 3;
    e->saved = 2;
    e->failed = 1;
    e->elapsedMs = 120.5f;
    e->packages = w.appendString("/Game/Maps/L_Set\n/Game/__ExternalActors__/Maps/L_World/A/B/XYZ");
    e->messages = w.appendString("/Game/Maps/L_Old: the file is read-only");
    w.end(e);
    REQUIRE(w.ok());

    RecordReader rd(block.data(), w.used(), 0, w.recordCount());
    RecordView rv;
    REQUIRE(rd.next(rv));
    const auto* s = rv.as<LevelActorsSavedEvent>();
    REQUIRE(s);
    CHECK(validLevelActorsSaved(rd, rv));
    CHECK(s->saveId == 3);
    CHECK(s->saved == 2);
    CHECK(s->failed == 1);
    CHECK(s->elapsedMs == 120.5f);
    std::string_view packages, messages;
    REQUIRE(rd.string(s->packages, packages));
    REQUIRE(rd.string(s->messages, messages));
    CHECK(packages == "/Game/Maps/L_Set\n/Game/__ExternalActors__/Maps/L_World/A/B/XYZ");
    CHECK(messages == "/Game/Maps/L_Old: the file is read-only");

    auto* bad = const_cast<LevelActorsSavedEvent*>(s);
    bad->messages.offset = 1u << 20;
    CHECK_FALSE(validLevelActorsSaved(rd, rv));
}
