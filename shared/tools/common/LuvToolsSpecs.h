// Text specs the fake peers take on the command line (parameters, lights),
// and their parsed, owning form.
#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "LuvProtocol.h"

namespace luv::tools {

using namespace luv::protocol;

inline std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i)
        if (i == s.size() || s[i] == sep) {
            out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    return out;
}

// A Param that owns its strings.
struct OwnedParam {
    std::string name;
    ParamKind kind = ParamKind::Scalar;
    float value[4] = {};
    std::string text;

    bool operator==(const OwnedParam& o) const {
        return name == o.name && kind == o.kind && std::memcmp(value, o.value, sizeof value) == 0 && text == o.text;
    }

    static OwnedParam from(const Param& p) {
        OwnedParam o;
        o.name = p.name;
        o.kind = p.kind;
        std::memcpy(o.value, p.value, sizeof o.value);
        o.text = p.text;
        return o;
    }
};

// Views of owned params, valid while the source lives.
inline std::vector<Param> paramViews(const std::vector<OwnedParam>& owned) {
    std::vector<Param> out;
    for (const OwnedParam& p : owned) {
        Param q;
        q.name = p.name;
        q.kind = p.kind;
        std::memcpy(q.value, p.value, sizeof q.value);
        q.text = p.text;
        out.push_back(q);
    }
    return out;
}

// <name>=<value>: a switch (true/false), a texture (starts with /), a vector
// (comma-separated, up to 4) or a scalar.
inline OwnedParam parseParam(const std::string& item) {
    OwnedParam p;
    const size_t eq = item.find('=');
    p.name = item.substr(0, eq);
    const std::string v = eq == std::string::npos ? std::string() : item.substr(eq + 1);
    if (v == "true" || v == "false") {
        p.kind = ParamKind::Switch;
        p.value[0] = v == "true" ? 1.0f : 0.0f;
    } else if (!v.empty() && v[0] == '/') {
        p.kind = ParamKind::Texture;
        p.text = v;
    } else if (v.find(',') != std::string::npos) {
        p.kind = ParamKind::Vector;
        std::vector<std::string> parts = split(v, ',');
        for (size_t i = 0; i < parts.size() && i < 4; ++i) p.value[i] = std::stof(parts[i]);
    } else {
        p.value[0] = v.empty() ? 0.0f : std::stof(v);
    }
    return p;
}

// ---------------------------------------------------------------------------
// Lights: "<id>=<type>;<r,g,b>;<intensity>[;cone=i,o][;area=w,h][;shadow]
// [;<extension param>]..." separated by |. Types: dir, point, spot, area.
// ---------------------------------------------------------------------------

struct LightSpec {
    u64 id = 0;
    LightType type = LightType::Point;
    float color[3] = {1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float cone[2] = {};
    float area[2] = {};
    bool shadow = false;
    std::vector<OwnedParam> extensions;

    bool operator==(const LightSpec& o) const {
        return id == o.id && type == o.type && std::memcmp(color, o.color, sizeof color) == 0 &&
               intensity == o.intensity && std::memcmp(cone, o.cone, sizeof cone) == 0 &&
               std::memcmp(area, o.area, sizeof area) == 0 && shadow == o.shadow && extensions == o.extensions;
    }
};

inline const char* lightTypeName(LightType t) {
    switch (t) {
        case LightType::Directional: return "dir";
        case LightType::Point: return "point";
        case LightType::Spot: return "spot";
        case LightType::Area: return "area";
    }
    return "?";
}

inline void parseFloats(const std::string& text, float* out, size_t n) {
    std::vector<std::string> parts = split(text, ',');
    for (size_t i = 0; i < n && i < parts.size(); ++i) out[i] = std::stof(parts[i]);
}

inline std::vector<LightSpec> parseLights(const std::string& spec) {
    std::vector<LightSpec> lights;
    if (spec.empty()) return lights;
    for (const std::string& text : split(spec, '|')) {
        std::vector<std::string> items = split(text, ';');
        LightSpec l;
        const size_t eq = items[0].find('=');
        l.id = std::stoull(items[0].substr(0, eq));
        const std::string type = eq == std::string::npos ? "point" : items[0].substr(eq + 1);
        l.type = type == "dir" ? LightType::Directional
                 : type == "spot" ? LightType::Spot
                 : type == "area" ? LightType::Area
                                  : LightType::Point;
        if (items.size() > 1) parseFloats(items[1], l.color, 3);
        if (items.size() > 2) l.intensity = std::stof(items[2]);
        for (size_t i = 3; i < items.size(); ++i) {
            const std::string& item = items[i];
            if (item == "shadow") l.shadow = true;
            else if (item.rfind("cone=", 0) == 0) parseFloats(item.substr(5), l.cone, 2);
            else if (item.rfind("area=", 0) == 0) parseFloats(item.substr(5), l.area, 2);
            else l.extensions.push_back(parseParam(item));
        }
        lights.push_back(std::move(l));
    }
    return lights;
}

inline void writeLight(RecordWriter& w, const LightSpec& spec) {
    std::vector<Param> ext = paramViews(spec.extensions);
    auto* r = w.begin<LightRecord>();
    if (r) {
        r->id = spec.id;
        r->type = u32(spec.type);
        r->flags = spec.shadow ? u32(kLightCastShadow) : 0u;
        std::memcpy(r->color, spec.color, sizeof r->color);
        r->intensity = spec.intensity;
        r->innerConeAngle = spec.cone[0];
        r->outerConeAngle = spec.cone[1];
        r->areaSize[0] = spec.area[0];
        r->areaSize[1] = spec.area[1];
        r->extensions = appendParams(w, ext);
    }
    w.end(r);
}

// The spec of a record that passed validLight.
inline LightSpec lightFromRecord(const RecordReader& rd, const RecordView& rv) {
    LightRecord r{};
    readLight(rv, r);
    LightSpec l;
    l.id = r.id;
    l.type = LightType(r.type);
    std::memcpy(l.color, r.color, sizeof l.color);
    l.intensity = r.intensity;
    l.cone[0] = r.innerConeAngle, l.cone[1] = r.outerConeAngle;
    l.area[0] = r.areaSize[0], l.area[1] = r.areaSize[1];
    l.shadow = (r.flags & kLightCastShadow) != 0;
    readParams(rd, rv, r.extensions, [&](const Param& p) { l.extensions.push_back(OwnedParam::from(p)); });
    return l;
}

inline std::string describeLight(const LightSpec& l) {
    char buf[256];
    snprintf(buf, sizeof buf, "light %llu  %s  color %g %g %g  intensity %g  cone %g %g  area %g %g  shadow %d",
             (unsigned long long)l.id, lightTypeName(l.type), l.color[0], l.color[1], l.color[2], l.intensity,
             l.cone[0], l.cone[1], l.area[0], l.area[1], int(l.shadow));
    std::string s = buf;
    for (const OwnedParam& p : l.extensions) {
        snprintf(buf, sizeof buf, "  %s=%g,%g,%g,%g'%s'", p.name.c_str(), p.value[0], p.value[1], p.value[2],
                 p.value[3], p.text.c_str());
        s += buf;
    }
    return s;
}

}  // namespace luv::tools
