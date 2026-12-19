#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace edastudio {

using ObjId = uint32_t;
using DBU = int64_t;
constexpr ObjId INVALID_ID = std::numeric_limits<ObjId>::max();

enum class Orient : uint8_t { N = 0, S = 1, E = 2, W = 3, FN = 4, FS = 5, FE = 6, FW = 7 };

enum class PinDir : uint8_t { Input = 0, Output = 1, InOut = 2, Internal = 3 };

enum class NetUse : uint8_t { Signal = 0, Clock = 1, Power = 2, Ground = 3, Reset = 4 };

enum class CellClass : uint8_t { StdCell = 0, Sequential = 1, Buffer = 2, Inverter = 3, Macro = 4, IO = 5, Filler = 6, Tap = 7, Tie = 8 };

enum class LayerType : uint8_t { Routing = 0, Cut = 1, Implant = 2, Overlap = 3 };

enum class LayerDir : uint8_t { Horizontal = 0, Vertical = 1, Both = 2, None = 3 };

enum class PlaceStatus : uint8_t { Unplaced = 0, Placed = 1, Fixed = 2, Locked = 3 };

enum class BlockageType : uint8_t { Placement = 0, Routing = 1, Halo = 2 };

struct PointI {
    DBU x = 0;
    DBU y = 0;
    bool operator==(const PointI& o) const { return x == o.x && y == o.y; }
    bool operator!=(const PointI& o) const { return !(*this == o); }
};

struct RectI {
    DBU x0 = 0;
    DBU y0 = 0;
    DBU x1 = 0;
    DBU y1 = 0;

    bool valid() const { return x1 >= x0 && y1 >= y0; }
    bool empty() const { return x1 <= x0 || y1 <= y0; }
    DBU width() const { return x1 > x0 ? x1 - x0 : 0; }
    DBU height() const { return y1 > y0 ? y1 - y0 : 0; }
    DBU area() const { return empty() ? 0 : (x1 - x0) * (y1 - y0); }
    DBU cx() const { return (x0 + x1) / 2; }
    DBU cy() const { return (y0 + y1) / 2; }

    bool contains(DBU x, DBU y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; }
    bool contains(const RectI& o) const { return o.x0 >= x0 && o.y0 >= y0 && o.x1 <= x1 && o.y1 <= y1; }
    bool intersects_strict(const RectI& o) const {
        return x0 < o.x1 && x1 > o.x0 && y0 < o.y1 && y1 > o.y0;
    }
    bool intersects(const RectI& o) const {
        return x0 <= o.x1 && x1 >= o.x0 && y0 <= o.y1 && y1 >= o.y0;
    }
    RectI intersection(const RectI& o) const {
        return RectI{std::max(x0, o.x0), std::max(y0, o.y0), std::min(x1, o.x1), std::min(y1, o.y1)};
    }
    DBU overlap_area(const RectI& o) const { return intersection(o).area(); }
    void expand(DBU m) {
        x0 -= m; y0 -= m; x1 += m; y1 += m;
    }
    void unite(const RectI& o) {
        if (o.valid()) {
            x0 = std::min(x0, o.x0); y0 = std::min(y0, o.y0);
            x1 = std::max(x1, o.x1); y1 = std::max(y1, o.y1);
        }
    }
    bool operator==(const RectI& o) const { return x0 == o.x0 && y0 == o.y0 && x1 == o.x1 && y1 == o.y1; }
};

inline std::string orient_to_str(Orient o) {
    switch (o) {
        case Orient::N: return "N"; case Orient::S: return "S";
        case Orient::E: return "E"; case Orient::W: return "W";
        case Orient::FN: return "FN"; case Orient::FS: return "FS";
        case Orient::FE: return "FE"; case Orient::FW: return "FW";
    }
    return "N";
}

inline Orient str_to_orient(const std::string& s) {
    if (s == "S") return Orient::S;
    if (s == "E") return Orient::E;
    if (s == "W") return Orient::W;
    if (s == "FN") return Orient::FN;
    if (s == "FS") return Orient::FS;
    if (s == "FE") return Orient::FE;
    if (s == "FW") return Orient::FW;
    return Orient::N;
}

inline PointI transform_point(PointI p, DBU w, DBU h, Orient o, PointI origin = {0, 0}) {
    DBU tx = p.x, ty = p.y;
    switch (o) {
        case Orient::N:  tx = p.x;     ty = p.y;     break;
        case Orient::FN: tx = w - p.x; ty = p.y;     break;
        case Orient::S:  tx = w - p.x; ty = h - p.y; break;
        case Orient::FS: tx = p.x;     ty = h - p.y; break;
        case Orient::E:  tx = p.y;     ty = w - p.x; break;
        case Orient::FE: tx = p.y;     ty = p.x;     break;
        case Orient::W:  tx = h - p.y; ty = p.x;     break;
        case Orient::FW: tx = h - p.y; ty = w - p.x; break;
    }
    return PointI{origin.x + tx, origin.y + ty};
}

inline RectI transform_rect(RectI r, DBU w, DBU h, Orient o, PointI origin = {0, 0}) {
    PointI a = transform_point({r.x0, r.y0}, w, h, o, origin);
    PointI b = transform_point({r.x1, r.y1}, w, h, o, origin);
    return RectI{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
}

inline DBU rotated_width(DBU w, DBU h, Orient o) {
    return (o == Orient::E || o == Orient::W || o == Orient::FE || o == Orient::FW) ? h : w;
}

inline DBU rotated_height(DBU w, DBU h, Orient o) {
    return (o == Orient::E || o == Orient::W || o == Orient::FE || o == Orient::FW) ? w : h;
}

struct Diagnostic {
    std::string severity; // "INFO", "WARNING", "ERROR"
    std::string code;
    std::string message;
    std::string object_name;
};

struct IntegrityReport {
    bool ok = true;
    std::vector<Diagnostic> diagnostics;
    size_t unknown_cells = 0;
    size_t duplicate_instances = 0;
    size_t floating_nets = 0;
    size_t multi_driver_nets = 0;
    size_t combinational_loops = 0;
    std::vector<std::vector<std::string>> loop_paths;
    size_t overlapping_pairs = 0;
    size_t out_of_bounds_instances = 0;

    void add(const std::string& sev, const std::string& code, const std::string& msg, const std::string& obj = "") {
        diagnostics.push_back({sev, code, msg, obj});
        if (sev == "ERROR") ok = false;
    }
};

} // namespace edastudio
