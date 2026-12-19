#include "edastudio/routing.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <queue>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace edastudio {
namespace {

constexpr ObjId OWNER_EMPTY = INVALID_ID;
constexpr ObjId OWNER_BLOCKED = INVALID_ID - 1;
constexpr ObjId OWNER_SPECIAL = INVALID_ID - 2;
constexpr size_t MAX_DRC_STORED_VIOLATIONS = 5000;

inline DBU snap_to_grid(DBU v, DBU grid) {
    if (grid <= 1) return v;
    return static_cast<DBU>(std::llround(static_cast<double>(v) / static_cast<double>(grid))) * grid;
}

inline DBU ceil_to_mult(DBU v, DBU m) {
    if (m <= 1) return v;
    DBU r = v % m;
    if (r == 0) return v;
    if (r > 0) return v + (m - r);
    return v - r;
}

struct LayerSpec {
    LayerDir dir = LayerDir::Horizontal;
    DBU pitch = 140;
    DBU width = 70;
    DBU spacing = 70;
    DBU via_enclosure = 20;
};

LayerSpec get_layer_spec(const Technology& tech, int metal_idx) {
    for (const auto& l : tech.layers) {
        if (l.type == LayerType::Routing && l.metal_index == metal_idx) {
            LayerSpec s;
            s.dir = (l.dir == LayerDir::Horizontal || l.dir == LayerDir::Vertical)
                        ? l.dir
                        : ((metal_idx % 2 == 0) ? LayerDir::Horizontal : LayerDir::Vertical);
            s.pitch = l.pitch > 0 ? l.pitch : 140;
            s.width = l.width > 0 ? l.width : 70;
            s.spacing = l.spacing > 0 ? l.spacing : 70;
            s.via_enclosure = l.via_enclosure >= 0 ? l.via_enclosure : 20;
            return s;
        }
    }
    LayerSpec fallback;
    fallback.dir = (metal_idx % 2 == 0) ? LayerDir::Horizontal : LayerDir::Vertical;
    return fallback;
}

int get_pin_layer(const Design& design, ObjId pid) {
    if (pid >= design.pins.size()) return 0;
    const Pin& p = design.pins[pid];
    if (p.port_id != INVALID_ID && p.port_id < design.ports.size()) {
        return std::max(0, design.ports[p.port_id].layer_idx);
    }
    if (p.inst_id != INVALID_ID && p.inst_id < design.instances.size()) {
        const Instance& inst = design.instances[p.inst_id];
        const Cell* cell = design.lib.get_cell(inst.cell_id);
        if (cell) {
            const int ci = cell->find_pin(p.name);
            if (ci >= 0) return std::max(0, cell->pins[static_cast<size_t>(ci)].layer_idx);
        }
    }
    return 0;
}

RectI compute_routing_area(const Design& design) {
    RectI area = design.die_area;
    if (area.empty()) area = design.core_area;
    for (const auto& p : design.pins) {
        PointI pt = design.pin_location(p.id);
        if (area.empty()) area = RectI{pt.x, pt.y, pt.x + 1, pt.y + 1};
        else area.unite({pt.x, pt.y, pt.x, pt.y});
    }
    if (area.empty()) area = RectI{0, 0, 10000, 10000};
    return area;
}

void add_via_stack(Design& design, ObjId net_id, PointI pos, int l0, int l1, DBU cut_size, DBU enclosure,
                   std::vector<ViaInst>& out_vias) {
    if (l0 == l1) return;
    const int lo = std::min(l0, l1);
    const int hi = std::max(l0, l1);
    for (int l = lo; l < hi; ++l) {
        ViaInst v;
        v.id = static_cast<ObjId>(design.vias.size() + out_vias.size());
        v.net_id = net_id;
        v.lower_layer_idx = l;
        v.upper_layer_idx = l + 1;
        v.pos = pos;
        v.cut_size = cut_size;
        v.enclosure = enclosure;
        out_vias.push_back(v);
    }
}

void add_wire_seg(Design& design, ObjId net_id, int layer_idx, PointI p0, PointI p1, DBU width, bool is_special,
                  std::vector<WireSegment>& out_wires) {
    if (p0 == p1) return;
    WireSegment w;
    w.id = static_cast<ObjId>(design.wires.size() + out_wires.size());
    w.net_id = net_id;
    w.layer_idx = layer_idx;
    w.p0 = p0;
    w.p1 = p1;
    w.width = width;
    w.is_special = is_special;
    out_wires.push_back(w);
}

// ============================================================================
// Multi-terminal decomposition (Prim MST & Hanan-grid Iterated 1-Steiner)
// ============================================================================

struct TreeEdge2D {
    int u = 0;
    int v = 0;
};

DBU prim_mst_length(const std::vector<PointI>& pts, std::vector<TreeEdge2D>* out_edges) {
    const size_t n = pts.size();
    if (n <= 1) {
        if (out_edges) out_edges->clear();
        return 0;
    }
    std::vector<uint8_t> in_tree(n, 0);
    std::vector<DBU> best_d(n, std::numeric_limits<DBU>::max());
    std::vector<int> parent(n, -1);
    best_d[0] = 0;
    DBU total = 0;
    if (out_edges) {
        out_edges->clear();
        out_edges->reserve(n - 1);
    }

    for (size_t step = 0; step < n; ++step) {
        int u = -1;
        DBU ud = std::numeric_limits<DBU>::max();
        for (size_t i = 0; i < n; ++i) {
            if (!in_tree[i] && best_d[i] < ud) {
                ud = best_d[i];
                u = static_cast<int>(i);
            }
        }
        if (u < 0) break;
        in_tree[static_cast<size_t>(u)] = 1;
        total += ud;
        if (out_edges && parent[static_cast<size_t>(u)] >= 0) {
            out_edges->push_back({parent[static_cast<size_t>(u)], u});
        }
        const PointI pu = pts[static_cast<size_t>(u)];
        for (size_t v = 0; v < n; ++v) {
            if (in_tree[v]) continue;
            const DBU d = std::abs(pts[v].x - pu.x) + std::abs(pts[v].y - pu.y);
            if (d < best_d[v]) {
                best_d[v] = d;
                parent[v] = u;
            }
        }
    }
    return total;
}

std::vector<TreeEdge2D> decompose_net_2d(const std::vector<PointI>& terminals,
                                         NetDecompAlgo algo,
                                         std::vector<PointI>& out_nodes) {
    out_nodes = terminals;
    std::vector<TreeEdge2D> edges;
    if (terminals.size() <= 1) return edges;

    if (algo == NetDecompAlgo::MST || terminals.size() <= 2 || terminals.size() > 24) {
        prim_mst_length(out_nodes, &edges);
        return edges;
    }

    // Iterated 1-Steiner on Hanan grid.
    DBU cur_wl = prim_mst_length(out_nodes, &edges);
    const size_t max_steiner = std::min<size_t>(terminals.size(), 10);

    for (size_t iter = 0; iter < max_steiner; ++iter) {
        std::vector<DBU> xs;
        std::vector<DBU> ys;
        xs.reserve(out_nodes.size());
        ys.reserve(out_nodes.size());
        for (const auto& p : out_nodes) {
            xs.push_back(p.x);
            ys.push_back(p.y);
        }
        std::sort(xs.begin(), xs.end());
        xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
        std::sort(ys.begin(), ys.end());
        ys.erase(std::unique(ys.begin(), ys.end()), ys.end());

        // Guard against huge candidate sets.
        const size_t x_step = std::max<size_t>(1, xs.size() / 12);
        const size_t y_step = std::max<size_t>(1, ys.size() / 12);

        bool found = false;
        DBU best_wl = cur_wl;
        PointI best_s{};
        std::vector<PointI> trial = out_nodes;
        trial.push_back({0, 0});

        for (size_t xi = 0; xi < xs.size(); xi += x_step) {
            for (size_t yi = 0; yi < ys.size(); yi += y_step) {
                const PointI cand{xs[xi], ys[yi]};
                bool exists = false;
                for (const auto& p : out_nodes) {
                    if (p == cand) { exists = true; break; }
                }
                if (exists) continue;
                trial.back() = cand;
                const DBU wl = prim_mst_length(trial, nullptr);
                if (wl < best_wl) {
                    best_wl = wl;
                    best_s = cand;
                    found = true;
                }
            }
        }
        if (!found) break;
        out_nodes.push_back(best_s);
        cur_wl = best_wl;
    }

    prim_mst_length(out_nodes, &edges);
    return edges;
}

// ============================================================================
// Global Router
// ============================================================================

struct GEdgeKey {
    uint8_t kind = 0; // 0 = H, 1 = V, 2 = Via
    int l = 0;
    int x = 0;
    int y = 0;
    bool operator==(const GEdgeKey& o) const {
        return kind == o.kind && l == o.l && x == o.x && y == o.y;
    }
};

struct GEdgeKeyHash {
    size_t operator()(const GEdgeKey& k) const {
        size_t h = static_cast<size_t>(k.kind);
        h = h * 1315423911u ^ static_cast<size_t>(k.l + 17);
        h = h * 1315423911u ^ static_cast<size_t>(k.x + 131);
        h = h * 1315423911u ^ static_cast<size_t>(k.y + 977);
        return h;
    }
};

struct NetGRoute {
    ObjId net_id = INVALID_ID;
    bool ok = false;
    std::vector<GEdgeKey> edges;
    std::unordered_set<GEdgeKey, GEdgeKeyHash> edge_set;
    std::vector<int> used_nodes;
};

struct GlobalGrid {
    RectI area;
    int nx = 1;
    int ny = 1;
    int nl = 2;
    DBU mfg = 1;
    std::vector<LayerSpec> layer_specs;
    std::vector<int> h_cap, h_dem;
    std::vector<double> h_hist;
    std::vector<int> v_cap, v_dem;
    std::vector<double> v_hist;
    GlobalRouteParams params;

    // Reusable timestamped search buffers
    std::vector<uint32_t> stamp;
    std::vector<double> g_score;
    std::vector<int> parent_node;
    std::vector<uint8_t> parent_kind;
    uint32_t cur_stamp = 0;

    GlobalGrid(const Design& d, const GlobalRouteParams& p) : params(p) {
        area = compute_routing_area(d);
        nx = std::max(2, p.gcell_nx);
        ny = std::max(2, p.gcell_ny);
        nl = std::max(2, p.num_layers);
        mfg = std::max<DBU>(1, d.tech.manufacturing_grid);

        layer_specs.resize(static_cast<size_t>(nl));
        for (int l = 0; l < nl; ++l) {
            layer_specs[static_cast<size_t>(l)] = get_layer_spec(d.tech, l);
        }

        const size_t nh = static_cast<size_t>(nl) * static_cast<size_t>(ny) * static_cast<size_t>(nx - 1);
        const size_t nv = static_cast<size_t>(nl) * static_cast<size_t>(ny - 1) * static_cast<size_t>(nx);
        h_cap.assign(nh, 0);
        h_dem.assign(nh, 0);
        h_hist.assign(nh, 0.0);
        v_cap.assign(nv, 0);
        v_dem.assign(nv, 0);
        v_hist.assign(nv, 0.0);

        for (int l = 0; l < nl; ++l) {
            const LayerDir dir = layer_specs[static_cast<size_t>(l)].dir;
            const int hc = (dir == LayerDir::Horizontal) ? std::max(1, p.h_capacity) : std::max(1, p.h_capacity / 4);
            const int vc = (dir == LayerDir::Vertical) ? std::max(1, p.v_capacity) : std::max(1, p.v_capacity / 4);
            for (int y = 0; y < ny; ++y) {
                for (int x = 0; x < nx - 1; ++x) h_cap[h_idx(l, x, y)] = hc;
            }
            for (int y = 0; y < ny - 1; ++y) {
                for (int x = 0; x < nx; ++x) v_cap[v_idx(l, x, y)] = vc;
            }
        }

        // Deduct capacity for routing blockages.
        for (const auto& blk : d.blockages) {
            if (blk.type != BlockageType::Routing || blk.rect.empty()) continue;
            const int gx0 = x_to_gx(blk.rect.x0);
            const int gx1 = x_to_gx(blk.rect.x1);
            const int gy0 = y_to_gy(blk.rect.y0);
            const int gy1 = y_to_gy(blk.rect.y1);
            for (int l = 0; l < nl; ++l) {
                if (blk.layer_idx >= 0 && blk.layer_idx != l) continue;
                for (int y = gy0; y <= gy1; ++y) {
                    for (int x = gx0; x <= gx1; ++x) {
                        if (x < nx - 1) h_cap[h_idx(l, x, y)] = 0;
                        if (y < ny - 1) v_cap[v_idx(l, x, y)] = 0;
                    }
                }
            }
        }

        const size_t ntotal = static_cast<size_t>(nl) * static_cast<size_t>(ny) * static_cast<size_t>(nx);
        stamp.assign(ntotal, 0);
        g_score.assign(ntotal, std::numeric_limits<double>::infinity());
        parent_node.assign(ntotal, -1);
        parent_kind.assign(ntotal, 255);
    }

    inline size_t h_idx(int l, int x, int y) const {
        return (static_cast<size_t>(l) * static_cast<size_t>(ny) + static_cast<size_t>(y)) *
                   static_cast<size_t>(nx - 1) +
               static_cast<size_t>(x);
    }
    inline size_t v_idx(int l, int x, int y) const {
        return (static_cast<size_t>(l) * static_cast<size_t>(ny - 1) + static_cast<size_t>(y)) *
                   static_cast<size_t>(nx) +
               static_cast<size_t>(x);
    }
    inline int node_id(int l, int x, int y) const {
        return (l * ny + y) * nx + x;
    }
    inline void decode_node(int id, int& l, int& x, int& y) const {
        x = id % nx;
        const int t = id / nx;
        y = t % ny;
        l = t / ny;
    }

    int x_to_gx(DBU x) const {
        if (area.width() <= 0) return 0;
        const double t = static_cast<double>(x - area.x0) / static_cast<double>(area.width());
        return std::clamp(static_cast<int>(std::floor(t * nx)), 0, nx - 1);
    }
    int y_to_gy(DBU y) const {
        if (area.height() <= 0) return 0;
        const double t = static_cast<double>(y - area.y0) / static_cast<double>(area.height());
        return std::clamp(static_cast<int>(std::floor(t * ny)), 0, ny - 1);
    }
    DBU gx_center(int gx) const {
        const DBU raw = area.x0 + static_cast<DBU>((static_cast<double>(2 * gx + 1) * area.width()) / (2.0 * nx));
        return snap_to_grid(raw, mfg);
    }
    DBU gy_center(int gy) const {
        const DBU raw = area.y0 + static_cast<DBU>((static_cast<double>(2 * gy + 1) * area.height()) / (2.0 * ny));
        return snap_to_grid(raw, mfg);
    }

    void next_stamp() {
        if (++cur_stamp == 0) {
            std::fill(stamp.begin(), stamp.end(), 0);
            cur_stamp = 1;
        }
    }

    double edge_cost(uint8_t kind, int l, int x, int y, const std::unordered_set<GEdgeKey, GEdgeKeyHash>* reuse) const {
        if (kind == 2) {
            const GEdgeKey k{2, l, x, y};
            if (reuse && reuse->count(k)) return 0.05;
            return params.via_cost;
        }
        const GEdgeKey k{kind, l, x, y};
        if (reuse && reuse->count(k)) return 0.05;

        const bool is_h = (kind == 0);
        const size_t idx = is_h ? h_idx(l, x, y) : v_idx(l, x, y);
        const int cap = is_h ? h_cap[idx] : v_cap[idx];
        const int dem = is_h ? h_dem[idx] : v_dem[idx];
        const double hist = is_h ? h_hist[idx] : v_hist[idx];

        const LayerDir dir = layer_specs[static_cast<size_t>(l)].dir;
        const bool wrong_way = (is_h && dir == LayerDir::Vertical) || (!is_h && dir == LayerDir::Horizontal);
        const double base = wrong_way ? params.wrong_way_penalty : 1.0;

        double cong = 0.0;
        if (cap <= 0) {
            cong = params.congestion_weight * 8.0 * (1.0 + dem);
        } else {
            const double ratio = static_cast<double>(dem + 1) / static_cast<double>(cap);
            if (ratio > 1.0) cong = params.congestion_weight * (ratio * ratio * 3.0);
            else cong = params.congestion_weight * 0.2 * ratio * ratio * ratio;
        }
        return base + cong + hist;
    }

    void add_demand(const NetGRoute& nr, int delta) {
        for (const auto& e : nr.edges) {
            if (e.kind == 0) h_dem[h_idx(e.l, e.x, e.y)] += delta;
            else if (e.kind == 1) v_dem[v_idx(e.l, e.x, e.y)] += delta;
        }
    }

    void compute_overflow_stats(int& total_ovf, int& max_ovf, std::vector<float>* cmap) const {
        total_ovf = 0;
        max_ovf = 0;
        if (cmap) cmap->assign(static_cast<size_t>(nx) * static_cast<size_t>(ny), 0.0f);
        for (int l = 0; l < nl; ++l) {
            for (int y = 0; y < ny; ++y) {
                for (int x = 0; x < nx - 1; ++x) {
                    const size_t i = h_idx(l, x, y);
                    const int d = h_dem[i], c = h_cap[i];
                    if (d > c) {
                        const int ovf = d - c;
                        total_ovf += ovf;
                        max_ovf = std::max(max_ovf, ovf);
                    }
                    if (cmap) {
                        const float ratio = (c > 0) ? (static_cast<float>(d) / static_cast<float>(c))
                                                    : (d > 0 ? static_cast<float>(d + 1) : 0.0f);
                        float& a = (*cmap)[static_cast<size_t>(y * nx + x)];
                        float& b = (*cmap)[static_cast<size_t>(y * nx + x + 1)];
                        a = std::max(a, ratio);
                        b = std::max(b, ratio);
                    }
                }
            }
            for (int y = 0; y < ny - 1; ++y) {
                for (int x = 0; x < nx; ++x) {
                    const size_t i = v_idx(l, x, y);
                    const int d = v_dem[i], c = v_cap[i];
                    if (d > c) {
                        const int ovf = d - c;
                        total_ovf += ovf;
                        max_ovf = std::max(max_ovf, ovf);
                    }
                    if (cmap) {
                        const float ratio = (c > 0) ? (static_cast<float>(d) / static_cast<float>(c))
                                                    : (d > 0 ? static_cast<float>(d + 1) : 0.0f);
                        float& a = (*cmap)[static_cast<size_t>(y * nx + x)];
                        float& b = (*cmap)[static_cast<size_t>((y + 1) * nx + x)];
                        a = std::max(a, ratio);
                        b = std::max(b, ratio);
                    }
                }
            }
        }
    }

    void update_history() {
        for (size_t i = 0; i < h_dem.size(); ++i) {
            if (h_dem[i] > h_cap[i]) {
                h_hist[i] += params.history_cost_inc * static_cast<double>(h_dem[i] - h_cap[i]);
            }
        }
        for (size_t i = 0; i < v_dem.size(); ++i) {
            if (v_dem[i] > v_cap[i]) {
                v_hist[i] += params.history_cost_inc * static_cast<double>(v_dem[i] - v_cap[i]);
            }
        }
    }

    bool net_has_overflow(const NetGRoute& nr) const {
        for (const auto& e : nr.edges) {
            if (e.kind == 0) {
                const size_t i = h_idx(e.l, e.x, e.y);
                if (h_dem[i] > h_cap[i]) return true;
            } else if (e.kind == 1) {
                const size_t i = v_idx(e.l, e.x, e.y);
                if (v_dem[i] > v_cap[i]) return true;
            }
        }
        return false;
    }

    int find_pref_layer(bool horizontal) const {
        const LayerDir want = horizontal ? LayerDir::Horizontal : LayerDir::Vertical;
        for (int l = 0; l < nl; ++l) {
            if (layer_specs[static_cast<size_t>(l)].dir == want) return l;
        }
        return horizontal ? 0 : std::min(1, nl - 1);
    }

    static void append_step(int x0, int y0, int l0, int x1, int y1, int l1, std::vector<GEdgeKey>& path) {
        if (l0 == l1 && y0 == y1 && std::abs(x1 - x0) == 1) {
            path.push_back({0, l0, std::min(x0, x1), y0});
        } else if (l0 == l1 && x0 == x1 && std::abs(y1 - y0) == 1) {
            path.push_back({1, l0, x0, std::min(y0, y1)});
        } else if (x0 == x1 && y0 == y1 && std::abs(l1 - l0) == 1) {
            path.push_back({2, std::min(l0, l1), x0, y0});
        }
    }

    bool route_2pin_manhattan(int sx, int sy, int sl, int tx, int ty, int tl,
                              const std::unordered_set<GEdgeKey, GEdgeKeyHash>* reuse,
                              std::vector<GEdgeKey>& out_edges) const {
        const int hl = find_pref_layer(true);
        const int vl = find_pref_layer(false);
        double best_cost = std::numeric_limits<double>::infinity();
        std::vector<GEdgeKey> best_path;
        std::vector<GEdgeKey> cand;

        auto eval_cand = [&](const std::vector<GEdgeKey>& p) {
            double c = 0.0;
            for (const auto& e : p) c += edge_cost(e.kind, e.l, e.x, e.y, reuse);
            if (c < best_cost) {
                best_cost = c;
                best_path = p;
            }
        };

        auto add_vias = [&](int x, int y, int l_from, int l_to, std::vector<GEdgeKey>& p) {
            const int step = l_to > l_from ? 1 : -1;
            for (int l = l_from; l != l_to; l += step) {
                p.push_back({2, std::min(l, l + step), x, y});
            }
        };
        auto add_h = [&](int x0, int x1, int y, int l, std::vector<GEdgeKey>& p) {
            const int step = x1 > x0 ? 1 : -1;
            for (int x = x0; x != x1; x += step) {
                p.push_back({0, l, std::min(x, x + step), y});
            }
        };
        auto add_v = [&](int x, int y0, int y1, int l, std::vector<GEdgeKey>& p) {
            const int step = y1 > y0 ? 1 : -1;
            for (int y = y0; y != y1; y += step) {
                p.push_back({1, l, x, std::min(y, y + step)});
            }
        };

        // L-shape H-then-V
        cand.clear();
        add_vias(sx, sy, sl, hl, cand);
        add_h(sx, tx, sy, hl, cand);
        add_vias(tx, sy, hl, vl, cand);
        add_v(tx, sy, ty, vl, cand);
        add_vias(tx, ty, vl, tl, cand);
        eval_cand(cand);

        // L-shape V-then-H
        cand.clear();
        add_vias(sx, sy, sl, vl, cand);
        add_v(sx, sy, ty, vl, cand);
        add_vias(sx, ty, vl, hl, cand);
        add_h(sx, tx, ty, hl, cand);
        add_vias(tx, ty, hl, tl, cand);
        eval_cand(cand);

        // Z-shape H-V-H
        if (std::abs(tx - sx) >= 2 && sy != ty) {
            const int lo = std::min(sx, tx) + 1;
            const int hi = std::max(sx, tx) - 1;
            const int step = std::max(1, (hi - lo + 1) / 8);
            for (int mx = lo; mx <= hi; mx += step) {
                cand.clear();
                add_vias(sx, sy, sl, hl, cand);
                add_h(sx, mx, sy, hl, cand);
                add_vias(mx, sy, hl, vl, cand);
                add_v(mx, sy, ty, vl, cand);
                add_vias(mx, ty, vl, hl, cand);
                add_h(mx, tx, ty, hl, cand);
                add_vias(tx, ty, hl, tl, cand);
                eval_cand(cand);
            }
        }
        // Z-shape V-H-V
        if (std::abs(ty - sy) >= 2 && sx != tx) {
            const int lo = std::min(sy, ty) + 1;
            const int hi = std::max(sy, ty) - 1;
            const int step = std::max(1, (hi - lo + 1) / 8);
            for (int my = lo; my <= hi; my += step) {
                cand.clear();
                add_vias(sx, sy, sl, vl, cand);
                add_v(sx, sy, my, vl, cand);
                add_vias(sx, my, vl, hl, cand);
                add_h(sx, tx, my, hl, cand);
                add_vias(tx, my, hl, vl, cand);
                add_v(tx, my, ty, vl, cand);
                add_vias(tx, ty, vl, tl, cand);
                eval_cand(cand);
            }
        }

        out_edges = std::move(best_path);
        return true;
    }

    bool route_2pin_lee(int sx, int sy, int sl, int tx, int ty, int tl, std::vector<GEdgeKey>& out_edges) {
        const int sid = node_id(sl, sx, sy);
        const int tid = node_id(tl, tx, ty);
        if (sid == tid) { out_edges.clear(); return true; }

        for (int pass = 0; pass < 2; ++pass) {
            const bool respect_cap = (pass == 0);
            next_stamp();
            std::queue<int> q;
            q.push(sid);
            stamp[static_cast<size_t>(sid)] = cur_stamp;
            parent_node[static_cast<size_t>(sid)] = -1;

            bool found = false;
            while (!q.empty()) {
                const int u = q.front();
                q.pop();
                if (u == tid) { found = true; break; }
                int l, x, y;
                decode_node(u, l, x, y);

                auto try_push = [&](int nl2, int nx2, int ny2, uint8_t kind, int el, int ex, int ey) {
                    if (respect_cap && kind != 2) {
                        const size_t idx = (kind == 0) ? h_idx(el, ex, ey) : v_idx(el, ex, ey);
                        const int cap = (kind == 0) ? h_cap[idx] : v_cap[idx];
                        const int dem = (kind == 0) ? h_dem[idx] : v_dem[idx];
                        if (dem >= cap) return;
                    }
                    const int v = node_id(nl2, nx2, ny2);
                    if (stamp[static_cast<size_t>(v)] == cur_stamp) return;
                    stamp[static_cast<size_t>(v)] = cur_stamp;
                    parent_node[static_cast<size_t>(v)] = u;
                    parent_kind[static_cast<size_t>(v)] = kind;
                    q.push(v);
                };

                if (x + 1 < nx) try_push(l, x + 1, y, 0, l, x, y);
                if (x > 0) try_push(l, x - 1, y, 0, l, x - 1, y);
                if (y + 1 < ny) try_push(l, x, y + 1, 1, l, x, y);
                if (y > 0) try_push(l, x, y - 1, 1, l, x, y - 1);
                if (l + 1 < nl) try_push(l + 1, x, y, 2, l, x, y);
                if (l > 0) try_push(l - 1, x, y, 2, l - 1, x, y);
            }

            if (found) {
                out_edges.clear();
                int cur = tid;
                while (cur != sid) {
                    const int p = parent_node[static_cast<size_t>(cur)];
                    int l0, x0, y0, l1, x1, y1;
                    decode_node(p, l0, x0, y0);
                    decode_node(cur, l1, x1, y1);
                    append_step(x0, y0, l0, x1, y1, l1, out_edges);
                    cur = p;
                }
                return true;
            }
        }
        return false;
    }

    bool route_2pin_astar(int sx, int sy, int sl, int tx, int ty, int tl,
                          const std::unordered_set<GEdgeKey, GEdgeKeyHash>* reuse,
                          std::vector<GEdgeKey>& out_edges) {
        const int sid = node_id(sl, sx, sy);
        const int tid = node_id(tl, tx, ty);
        if (sid == tid) { out_edges.clear(); return true; }

        next_stamp();
        using PQItem = std::pair<double, int>;
        std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;

        auto heur = [&](int l, int x, int y) {
            return static_cast<double>(std::abs(x - tx) + std::abs(y - ty)) +
                   ((l != tl) ? params.via_cost : 0.0);
        };

        stamp[static_cast<size_t>(sid)] = cur_stamp;
        g_score[static_cast<size_t>(sid)] = 0.0;
        parent_node[static_cast<size_t>(sid)] = -1;
        pq.push({heur(sl, sx, sy), sid});

        bool found = false;
        while (!pq.empty()) {
            const auto [f, u] = pq.top();
            pq.pop();
            if (u == tid) { found = true; break; }
            int l, x, y;
            decode_node(u, l, x, y);
            const double gu = g_score[static_cast<size_t>(u)];
            if (f > gu + heur(l, x, y) + 1e-9) continue;

            auto relax = [&](int nl2, int nx2, int ny2, uint8_t kind, int el, int ex, int ey) {
                const int v = node_id(nl2, nx2, ny2);
                const double ng = gu + edge_cost(kind, el, ex, ey, reuse);
                if (stamp[static_cast<size_t>(v)] != cur_stamp || ng < g_score[static_cast<size_t>(v)]) {
                    stamp[static_cast<size_t>(v)] = cur_stamp;
                    g_score[static_cast<size_t>(v)] = ng;
                    parent_node[static_cast<size_t>(v)] = u;
                    pq.push({ng + heur(nl2, nx2, ny2), v});
                }
            };

            if (x + 1 < nx) relax(l, x + 1, y, 0, l, x, y);
            if (x > 0) relax(l, x - 1, y, 0, l, x - 1, y);
            if (y + 1 < ny) relax(l, x, y + 1, 1, l, x, y);
            if (y > 0) relax(l, x, y - 1, 1, l, x, y - 1);
            if (l + 1 < nl) relax(l + 1, x, y, 2, l, x, y);
            if (l > 0) relax(l - 1, x, y, 2, l - 1, x, y);
        }

        if (!found) return false;
        out_edges.clear();
        int cur = tid;
        while (cur != sid) {
            const int p = parent_node[static_cast<size_t>(cur)];
            int l0, x0, y0, l1, x1, y1;
            decode_node(p, l0, x0, y0);
            decode_node(cur, l1, x1, y1);
            append_step(x0, y0, l0, x1, y1, l1, out_edges);
            cur = p;
        }
        return true;
    }

    NetGRoute route_net(const Design& design, ObjId nid, RouteAlgo use_algo) {
        NetGRoute nr;
        nr.net_id = nid;
        const Net& net = design.nets[nid];

        struct GPin {
            int gx = 0;
            int gy = 0;
            int gl = 0;
        };
        std::vector<GPin> unique_pins;
        std::vector<PointI> term_pts;
        std::unordered_map<int, int> gcell_layer;

        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const PointI pt = design.pin_location(pid);
            const int gx = x_to_gx(pt.x);
            const int gy = y_to_gy(pt.y);
            const int gl = std::clamp(get_pin_layer(design, pid), 0, nl - 1);
            const int key = gy * nx + gx;
            if (!gcell_layer.count(key)) {
                gcell_layer[key] = gl;
                unique_pins.push_back({gx, gy, gl});
                term_pts.push_back({gx, gy});
            }
        }

        if (unique_pins.size() <= 1) {
            nr.ok = true;
            return nr;
        }

        std::vector<PointI> tree_nodes;
        const std::vector<TreeEdge2D> edges2d = decompose_net_2d(term_pts, params.decomp, tree_nodes);

        auto node_layer = [&](int idx) -> int {
            if (idx < static_cast<int>(unique_pins.size())) return unique_pins[static_cast<size_t>(idx)].gl;
            return find_pref_layer(true);
        };

        std::vector<GEdgeKey> seg_edges;
        bool all_ok = true;
        for (const auto& te : edges2d) {
            const PointI a = tree_nodes[static_cast<size_t>(te.u)];
            const PointI b = tree_nodes[static_cast<size_t>(te.v)];
            const int la = node_layer(te.u);
            const int lb = node_layer(te.v);
            seg_edges.clear();
            bool ok = false;
            if (use_algo == RouteAlgo::Manhattan) {
                ok = route_2pin_manhattan(a.x, a.y, la, b.x, b.y, lb, &nr.edge_set, seg_edges);
            } else if (use_algo == RouteAlgo::Lee) {
                ok = route_2pin_lee(a.x, a.y, la, b.x, b.y, lb, seg_edges);
            } else {
                ok = route_2pin_astar(a.x, a.y, la, b.x, b.y, lb, &nr.edge_set, seg_edges);
            }
            if (!ok) {
                all_ok = false;
            } else {
                for (const auto& e : seg_edges) {
                    if (nr.edge_set.insert(e).second) {
                        nr.edges.push_back(e);
                    }
                }
            }
        }
        nr.ok = all_ok;
        return nr;
    }

    void write_net_geometry(Design& design, const NetGRoute& nr,
                            std::vector<WireSegment>& out_wires,
                            std::vector<ViaInst>& out_vias,
                            int& total_vias,
                            double& total_wl_um) const {
        Net& net = design.nets[nr.net_id];
        DBU net_wl = 0;
        int net_vias = 0;
        const bool is_clk = (net.use == NetUse::Clock);

        // Emit merged horizontal and vertical runs per layer.
        for (const auto& e : nr.edges) {
            const LayerSpec& ls = layer_specs[static_cast<size_t>(e.l)];
            if (e.kind == 0) {
                PointI p0{gx_center(e.x), gy_center(e.y)};
                PointI p1{gx_center(e.x + 1), gy_center(e.y)};
                add_wire_seg(design, nr.net_id, e.l, p0, p1, ls.width, is_clk, out_wires);
                net_wl += std::abs(p1.x - p0.x) + std::abs(p1.y - p0.y);
            } else if (e.kind == 1) {
                PointI p0{gx_center(e.x), gy_center(e.y)};
                PointI p1{gx_center(e.x), gy_center(e.y + 1)};
                add_wire_seg(design, nr.net_id, e.l, p0, p1, ls.width, is_clk, out_wires);
                net_wl += std::abs(p1.x - p0.x) + std::abs(p1.y - p0.y);
            } else {
                PointI p{gx_center(e.x), gy_center(e.y)};
                add_via_stack(design, nr.net_id, p, e.l, e.l + 1, ls.width, ls.via_enclosure, out_vias);
                ++net_vias;
            }
        }

        // Track which layers are touched at each GCell by this net for pin access stubs.
        std::unordered_map<int, int> cell_anchor_layer;
        for (const auto& e : nr.edges) {
            cell_anchor_layer[e.y * nx + e.x] = e.l;
            if (e.kind == 0) cell_anchor_layer[e.y * nx + e.x + 1] = e.l;
            else if (e.kind == 1) cell_anchor_layer[(e.y + 1) * nx + e.x] = e.l;
        }

        // Connect actual pin locations cleanly to GCell centers (with vias if layers differ).
        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const PointI raw = design.pin_location(pid);
            const PointI pt{snap_to_grid(raw.x, mfg), snap_to_grid(raw.y, mfg)};
            const int gx = x_to_gx(pt.x);
            const int gy = y_to_gy(pt.y);
            const int pl = std::clamp(get_pin_layer(design, pid), 0, nl - 1);
            const LayerSpec& ls = layer_specs[static_cast<size_t>(pl)];
            const PointI gc{gx_center(gx), gy_center(gy)};
            if (pt != gc) {
                if (pt.x != gc.x && pt.y != gc.y) {
                    const PointI mid{gc.x, pt.y};
                    add_wire_seg(design, nr.net_id, pl, pt, mid, ls.width, is_clk, out_wires);
                    add_wire_seg(design, nr.net_id, pl, mid, gc, ls.width, is_clk, out_wires);
                    net_wl += std::abs(mid.x - pt.x) + std::abs(gc.y - mid.y);
                } else {
                    add_wire_seg(design, nr.net_id, pl, pt, gc, ls.width, is_clk, out_wires);
                    net_wl += std::abs(gc.x - pt.x) + std::abs(gc.y - pt.y);
                }
            }
            auto it = cell_anchor_layer.find(gy * nx + gx);
            if (it != cell_anchor_layer.end() && it->second != pl) {
                const int lo_v = std::min(pl, it->second);
                const int hi_v = std::max(pl, it->second);
                add_via_stack(design, nr.net_id, gc, lo_v, hi_v, ls.width, ls.via_enclosure, out_vias);
                net_vias += (hi_v - lo_v);
            } else if (it == cell_anchor_layer.end()) {
                // Multiple pins sharing the same GCell with no inter-cell edges.
                cell_anchor_layer[gy * nx + gx] = pl;
            }
        }

        net.is_routed = nr.ok;
        net.routed_wl = net_wl;
        net.num_vias = net_vias;
        total_vias += net_vias;
        total_wl_um += design.tech.dbu_to_um(net_wl);
    }
};

std::string route_algo_name(RouteAlgo a) {
    switch (a) {
        case RouteAlgo::Manhattan: return "Manhattan";
        case RouteAlgo::Lee: return "Lee";
        case RouteAlgo::AStar: return "AStar";
        case RouteAlgo::MazeRR: return "MazeRR";
    }
    return "AStar";
}

bool should_route_net(const Net& net, bool route_clock) {
    if (net.use == NetUse::Power || net.use == NetUse::Ground) return false;
    if (net.use == NetUse::Clock && !route_clock) return false;
    return net.pin_ids.size() >= 2;
}

std::vector<ObjId> order_nets(const Design& design, const std::vector<ObjId>& ids, const std::string& mode) {
    std::vector<ObjId> ord = ids;
    if (mode == "input") return ord;
    if (mode == "fanout_asc") {
        std::stable_sort(ord.begin(), ord.end(), [&](ObjId a, ObjId b) {
            return design.nets[a].pin_ids.size() < design.nets[b].pin_ids.size();
        });
    } else if (mode == "hpwl_desc") {
        std::vector<DBU> h(design.nets.size(), 0);
        for (ObjId id : ord) h[id] = design.compute_net_hpwl(id);
        std::stable_sort(ord.begin(), ord.end(), [&](ObjId a, ObjId b) { return h[a] > h[b]; });
    } else {
        std::vector<DBU> h(design.nets.size(), 0);
        for (ObjId id : ord) h[id] = design.compute_net_hpwl(id);
        std::stable_sort(ord.begin(), ord.end(), [&](ObjId a, ObjId b) { return h[a] < h[b]; });
    }
    return ord;
}

} // namespace

GRouteResult run_global_routing(Design& design, const GlobalRouteParams& params) {
    const auto t0 = std::chrono::steady_clock::now();
    GRouteResult res;
    res.algo_name = route_algo_name(params.algo);

    GlobalGrid gg(design, params);
    res.gcell_nx = gg.nx;
    res.gcell_ny = gg.ny;
    res.num_layers = gg.nl;

    // Clear prior wires/vias for nets being routed (preserve special clock wires if not routing clocks).
    if (params.route_clock_nets) {
        design.clear_routing();
    } else {
        std::vector<WireSegment> keep_w;
        for (const auto& w : design.wires) {
            if (w.is_special) keep_w.push_back(w);
        }
        std::vector<ViaInst> keep_v;
        for (const auto& v : design.vias) {
            if (v.net_id < design.nets.size() && design.nets[v.net_id].use == NetUse::Clock) {
                keep_v.push_back(v);
            }
        }
        design.wires = std::move(keep_w);
        design.vias = std::move(keep_v);
    }

    std::vector<ObjId> target_nets;
    for (auto& net : design.nets) {
        if (should_route_net(net, params.route_clock_nets)) {
            net.is_routed = false;
            net.routed_wl = 0;
            net.num_vias = 0;
            target_nets.push_back(net.id);
        }
    }
    target_nets = order_nets(design, target_nets, params.net_order);

    std::unordered_map<ObjId, NetGRoute> net_routes;
    net_routes.reserve(target_nets.size());
    const RouteAlgo init_algo = (params.algo == RouteAlgo::MazeRR) ? RouteAlgo::AStar : params.algo;

    for (ObjId nid : target_nets) {
        NetGRoute nr = gg.route_net(design, nid, init_algo);
        if (nr.ok) gg.add_demand(nr, 1);
        net_routes[nid] = std::move(nr);
    }

    auto measure_iter = [&](int iter) -> GRouteIterRecord {
        GRouteIterRecord rec;
        rec.iter = iter;
        double wl_um = 0.0;
        int vias = 0;
        int r_ok = 0, r_fail = 0;
        for (ObjId nid : target_nets) {
            const NetGRoute& nr = net_routes[nid];
            if (nr.ok) ++r_ok;
            else ++r_fail;
            for (const auto& e : nr.edges) {
                if (e.kind == 0) {
                    wl_um += design.tech.dbu_to_um(std::abs(gg.gx_center(e.x + 1) - gg.gx_center(e.x)));
                } else if (e.kind == 1) {
                    wl_um += design.tech.dbu_to_um(std::abs(gg.gy_center(e.y + 1) - gg.gy_center(e.y)));
                } else {
                    ++vias;
                }
            }
        }
        int tot_ovf = 0, max_ovf = 0;
        gg.compute_overflow_stats(tot_ovf, max_ovf, nullptr);
        rec.total_wl_um = wl_um;
        rec.total_overflow = tot_ovf;
        rec.max_overflow = max_ovf;
        rec.via_count = vias;
        rec.routed_nets = r_ok;
        rec.unrouted_nets = r_fail;
        return rec;
    };

    GRouteIterRecord best_rec = measure_iter(0);
    std::unordered_map<ObjId, NetGRoute> best_routes = net_routes;
    res.history.push_back(best_rec);

    if (params.algo == RouteAlgo::MazeRR && (best_rec.total_overflow > 0 || best_rec.unrouted_nets > 0)) {
        const int max_it = std::max(1, params.max_rr_iters);
        for (int it = 1; it <= max_it; ++it) {
            gg.update_history();
            std::vector<ObjId> ripup;
            for (ObjId nid : target_nets) {
                const NetGRoute& nr = net_routes[nid];
                if (!nr.ok || gg.net_has_overflow(nr)) {
                    ripup.push_back(nid);
                }
            }
            if (ripup.empty()) break;

            for (ObjId nid : ripup) {
                NetGRoute& nr = net_routes[nid];
                if (nr.ok) gg.add_demand(nr, -1);
            }
            ripup = order_nets(design, ripup, "hpwl_desc");
            for (ObjId nid : ripup) {
                NetGRoute nr = gg.route_net(design, nid, RouteAlgo::AStar);
                if (nr.ok) gg.add_demand(nr, 1);
                net_routes[nid] = std::move(nr);
            }

            const GRouteIterRecord rec = measure_iter(it);
            res.history.push_back(rec);

            const bool better =
                (rec.unrouted_nets < best_rec.unrouted_nets) ||
                (rec.unrouted_nets == best_rec.unrouted_nets && rec.total_overflow < best_rec.total_overflow) ||
                (rec.unrouted_nets == best_rec.unrouted_nets && rec.total_overflow == best_rec.total_overflow &&
                 rec.total_wl_um < best_rec.total_wl_um);
            if (better) {
                best_rec = rec;
                best_routes = net_routes;
            }
            if (rec.total_overflow == 0 && rec.unrouted_nets == 0) break;
        }
    }

    // Rebuild demand strictly from best_routes so congestion_map matches written geometry.
    std::fill(gg.h_dem.begin(), gg.h_dem.end(), 0);
    std::fill(gg.v_dem.begin(), gg.v_dem.end(), 0);
    std::vector<WireSegment> new_wires;
    std::vector<ViaInst> new_vias;
    int total_vias = 0;
    double total_wl_um = 0.0;

    for (ObjId nid : target_nets) {
        const NetGRoute& nr = best_routes[nid];
        if (nr.ok) {
            gg.add_demand(nr, 1);
            gg.write_net_geometry(design, nr, new_wires, new_vias, total_vias, total_wl_um);
            ++res.routed_nets;
        } else {
            design.nets[nid].is_routed = false;
            ++res.unrouted_nets;
            res.failed_nets.push_back(design.nets[nid].name);
        }
    }
    design.wires.insert(design.wires.end(), new_wires.begin(), new_wires.end());
    design.vias.insert(design.vias.end(), new_vias.begin(), new_vias.end());

    gg.compute_overflow_stats(res.total_overflow, res.max_overflow, &res.congestion_map);
    res.total_wl_um = total_wl_um;
    res.via_count = total_vias;
    res.ok = (res.unrouted_nets == 0);

    std::ostringstream oss;
    oss << res.algo_name << " global routing: " << res.routed_nets << "/" << target_nets.size()
        << " nets routed, WL=" << res.total_wl_um << " um, vias=" << res.via_count
        << ", overflow=" << res.total_overflow << " (max=" << res.max_overflow << ").";
    res.message = oss.str();

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

GRouteResult route_single_net_global(Design& design, ObjId net_id, const GlobalRouteParams& params) {
    const auto t0 = std::chrono::steady_clock::now();
    GRouteResult res;
    res.algo_name = route_algo_name(params.algo);

    if (net_id >= design.nets.size()) {
        res.ok = false;
        res.message = "Invalid net_id.";
        return res;
    }

    GlobalGrid gg(design, params);
    res.gcell_nx = gg.nx;
    res.gcell_ny = gg.ny;
    res.num_layers = gg.nl;

    // Remove existing segments/vias belonging to net_id, and register other nets' demand.
    std::vector<WireSegment> kept_w;
    kept_w.reserve(design.wires.size());
    for (const auto& w : design.wires) {
        if (w.net_id == net_id) continue;
        kept_w.push_back(w);
        const int l = std::clamp(w.layer_idx, 0, gg.nl - 1);
        const int gx0 = gg.x_to_gx(std::min(w.p0.x, w.p1.x));
        const int gx1 = gg.x_to_gx(std::max(w.p0.x, w.p1.x));
        const int gy0 = gg.y_to_gy(std::min(w.p0.y, w.p1.y));
        const int gy1 = gg.y_to_gy(std::max(w.p0.y, w.p1.y));
        for (int y = gy0; y <= gy1; ++y) {
            for (int x = gx0; x < gx1; ++x) ++gg.h_dem[gg.h_idx(l, x, y)];
        }
        for (int x = gx0; x <= gx1; ++x) {
            for (int y = gy0; y < gy1; ++y) ++gg.v_dem[gg.v_idx(l, x, y)];
        }
    }
    std::vector<ViaInst> kept_v;
    kept_v.reserve(design.vias.size());
    for (const auto& v : design.vias) {
        if (v.net_id != net_id) kept_v.push_back(v);
    }
    design.wires = std::move(kept_w);
    design.vias = std::move(kept_v);

    const RouteAlgo use_algo = (params.algo == RouteAlgo::MazeRR) ? RouteAlgo::AStar : params.algo;
    NetGRoute nr = gg.route_net(design, net_id, use_algo);
    std::vector<WireSegment> new_w;
    std::vector<ViaInst> new_v;
    int vias = 0;
    double wl_um = 0.0;
    if (nr.ok) {
        gg.add_demand(nr, 1);
        gg.write_net_geometry(design, nr, new_w, new_v, vias, wl_um);
        design.wires.insert(design.wires.end(), new_w.begin(), new_w.end());
        design.vias.insert(design.vias.end(), new_v.begin(), new_v.end());
        res.routed_nets = 1;
        res.ok = true;
    } else {
        design.nets[net_id].is_routed = false;
        res.unrouted_nets = 1;
        res.failed_nets.push_back(design.nets[net_id].name);
        res.ok = false;
    }

    gg.compute_overflow_stats(res.total_overflow, res.max_overflow, &res.congestion_map);
    res.total_wl_um = wl_um;
    res.via_count = vias;
    res.message = res.ok ? ("Routed net " + design.nets[net_id].name)
                         : ("Failed to route net " + design.nets[net_id].name);
    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

// ============================================================================
// Detailed Router (3D A* Track Router with Rip-up & Reroute)
// ============================================================================

DetailedRouteResult run_detailed_routing(Design& design, const DetailedRouteParams& params) {
    const auto t0 = std::chrono::steady_clock::now();
    DetailedRouteResult res;

    const DBU mfg = std::max<DBU>(1, design.tech.manufacturing_grid);
    const int nl = std::max(2, params.num_layers);

    std::vector<LayerSpec> lspecs(static_cast<size_t>(nl));
    DBU max_w = 0, max_sp = 0, max_enc = 0;
    for (int l = 0; l < nl; ++l) {
        lspecs[static_cast<size_t>(l)] = get_layer_spec(design.tech, l);
        max_w = std::max(max_w, lspecs[static_cast<size_t>(l)].width);
        max_sp = std::max(max_sp, lspecs[static_cast<size_t>(l)].spacing);
        max_enc = std::max(max_enc, lspecs[static_cast<size_t>(l)].via_enclosure);
    }

    // Even multiple of mfg so wire bbox half-width stays clean on manufacturing grid.
    const DBU wire_w = ceil_to_mult(params.wire_width_dbu > 0 ? params.wire_width_dbu : max_w, 2 * mfg);
    const DBU min_sp = params.min_spacing_dbu > 0 ? params.min_spacing_dbu : max_sp;
    const DBU via_cut = wire_w;
    const DBU via_enc = ceil_to_mult(max_enc, mfg);
    const DBU min_legal_pitch = ceil_to_mult(std::max(wire_w + min_sp, via_cut + 2 * via_enc + min_sp), mfg);

    RectI area = compute_routing_area(design);
    area.expand(min_legal_pitch * 2);

    DBU pitch = min_legal_pitch;
    if (params.track_pitch_dbu > 0) {
        pitch = std::max(min_legal_pitch, ceil_to_mult(params.track_pitch_dbu, mfg));
    } else {
        const DBU max_span = std::max(area.width(), area.height());
        if (max_span / std::max<DBU>(1, pitch) > 160) {
            pitch = std::max(min_legal_pitch, ceil_to_mult(max_span / 150, mfg));
        }
    }

    // Safety cap on memory for very large dies.
    const DBU max_span = std::max(area.width(), area.height());
    if (max_span / std::max<DBU>(1, pitch) > 360) {
        pitch = std::max(pitch, ceil_to_mult(max_span / 320, mfg));
    }

    const DBU gx0 = ceil_to_mult(area.x0, mfg);
    const DBU gy0 = ceil_to_mult(area.y0, mfg);
    const int nx = std::max(4, static_cast<int>(area.width() / pitch) + 2);
    const int ny = std::max(4, static_cast<int>(area.height() / pitch) + 2);

    auto x_of = [&](int ix) { return gx0 + static_cast<DBU>(ix) * pitch; };
    auto y_of = [&](int iy) { return gy0 + static_cast<DBU>(iy) * pitch; };
    auto ix_of = [&](DBU x) {
        return std::clamp(static_cast<int>(std::llround(static_cast<double>(x - gx0) / static_cast<double>(pitch))),
                          0, nx - 1);
    };
    auto iy_of = [&](DBU y) {
        return std::clamp(static_cast<int>(std::llround(static_cast<double>(y - gy0) / static_cast<double>(pitch))),
                          0, ny - 1);
    };
    auto node_id = [&](int l, int ix, int iy) { return (l * ny + iy) * nx + ix; };
    auto decode = [&](int id, int& l, int& ix, int& iy) {
        ix = id % nx;
        const int t = id / nx;
        iy = t % ny;
        l = t / ny;
    };

    const size_t ntotal = static_cast<size_t>(nl) * static_cast<size_t>(ny) * static_cast<size_t>(nx);
    std::vector<ObjId> owner(ntotal, OWNER_EMPTY);

    // Clear prior non-special routing (preserve special clock wires if not routing clocks).
    std::vector<WireSegment> preserved_wires;
    std::vector<ViaInst> preserved_vias;
    if (params.route_clock_nets) {
        design.clear_routing();
    } else {
        for (const auto& w : design.wires) {
            if (w.is_special) preserved_wires.push_back(w);
        }
        for (const auto& v : design.vias) {
            if (v.net_id < design.nets.size() && design.nets[v.net_id].use == NetUse::Clock) {
                preserved_vias.push_back(v);
            }
        }
        design.wires = preserved_wires;
        design.vias = preserved_vias;
    }

    // Mark preserved special wires as occupied so signal tracks avoid shorting to them.
    for (const auto& w : preserved_wires) {
        const int l = std::clamp(w.layer_idx, 0, nl - 1);
        const RectI b = w.bbox();
        const int x0 = std::clamp(static_cast<int>(std::floor(static_cast<double>(b.x0 - min_sp - gx0) / pitch)), 0, nx - 1);
        const int x1 = std::clamp(static_cast<int>(std::ceil(static_cast<double>(b.x1 + min_sp - gx0) / pitch)), 0, nx - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(static_cast<double>(b.y0 - min_sp - gy0) / pitch)), 0, ny - 1);
        const int y1 = std::clamp(static_cast<int>(std::ceil(static_cast<double>(b.y1 + min_sp - gy0) / pitch)), 0, ny - 1);
        for (int iy = y0; iy <= y1; ++iy) {
            for (int ix = x0; ix <= x1; ++ix) owner[static_cast<size_t>(node_id(l, ix, iy))] = OWNER_SPECIAL;
        }
    }

    // Mark routing blockages and macro obstructions.
    auto mark_block_rect = [&](const RectI& r, int layer_filter) {
        if (r.empty()) return;
        const int x0 = std::clamp(static_cast<int>(std::floor(static_cast<double>(r.x0 - min_sp - gx0) / pitch)), 0, nx - 1);
        const int x1 = std::clamp(static_cast<int>(std::ceil(static_cast<double>(r.x1 + min_sp - gx0) / pitch)), 0, nx - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(static_cast<double>(r.y0 - min_sp - gy0) / pitch)), 0, ny - 1);
        const int y1 = std::clamp(static_cast<int>(std::ceil(static_cast<double>(r.y1 + min_sp - gy0) / pitch)), 0, ny - 1);
        for (int l = 0; l < nl; ++l) {
            if (layer_filter >= 0 && layer_filter != l) continue;
            for (int iy = y0; iy <= y1; ++iy) {
                for (int ix = x0; ix <= x1; ++ix) {
                    if (owner[static_cast<size_t>(node_id(l, ix, iy))] == OWNER_EMPTY) {
                        owner[static_cast<size_t>(node_id(l, ix, iy))] = OWNER_BLOCKED;
                    }
                }
            }
        }
    };
    for (const auto& blk : design.blockages) {
        if (blk.type == BlockageType::Routing) mark_block_rect(blk.rect, blk.layer_idx);
    }
    for (const auto& inst : design.instances) {
        if (!inst.is_macro || inst.status == PlaceStatus::Unplaced) continue;
        const Cell* cell = design.lib.get_cell(inst.cell_id);
        if (cell && !cell->obstructions.empty()) {
            for (const auto& obs : cell->obstructions) {
                mark_block_rect(transform_rect(obs, inst.width, inst.height, inst.orient, {inst.x, inst.y}), 0);
            }
        }
    }

    // Collect target nets.
    std::vector<ObjId> target_nets;
    for (auto& net : design.nets) {
        if (should_route_net(net, params.route_clock_nets)) {
            net.is_routed = false;
            net.routed_wl = 0;
            net.num_vias = 0;
            target_nets.push_back(net.id);
        }
    }
    target_nets = order_nets(design, target_nets, "hpwl_asc");

    struct PinNode {
        ObjId pid = INVALID_ID;
        PointI snapped_pos;
        int pin_layer = 0;
        int tx = 0;
        int ty = 0;
        int tl = 0;
        int track_nid = -1;
    };
    struct NetPlan {
        ObjId net_id = INVALID_ID;
        std::vector<PinNode> pins;
        std::vector<int> owned_nodes;
        std::vector<std::pair<int, int>> seg_edges; // pairs of adjacent track node ids
        bool routed = false;
    };

    std::unordered_map<ObjId, NetPlan> plans;
    plans.reserve(target_nets.size());

    // Reserve unique track access nodes for every pin.
    for (ObjId nid : target_nets) {
        NetPlan np;
        np.net_id = nid;
        const Net& net = design.nets[nid];
        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const PointI raw = design.pin_location(pid);
            const PointI sp{snap_to_grid(raw.x, mfg), snap_to_grid(raw.y, mfg)};
            const int pl = std::clamp(get_pin_layer(design, pid), 0, nl - 1);
            int tx = ix_of(sp.x);
            int ty = iy_of(sp.y);
            int tl = pl;

            int cand_nid = node_id(tl, tx, ty);
            if (owner[static_cast<size_t>(cand_nid)] != OWNER_EMPTY &&
                owner[static_cast<size_t>(cand_nid)] != nid) {
                // Find nearest free track node via small BFS ring search.
                bool found_slot = false;
                for (int rad = 1; rad <= 6 && !found_slot; ++rad) {
                    for (int dl = 0; dl < nl && !found_slot; ++dl) {
                        const int l2 = (pl + dl) % nl;
                        for (int dy = -rad; dy <= rad && !found_slot; ++dy) {
                            const int y2 = ty + dy;
                            if (y2 < 0 || y2 >= ny) continue;
                            for (int dx = -rad; dx <= rad; ++dx) {
                                if (std::max(std::abs(dx), std::abs(dy)) != rad && dl == 0) continue;
                                const int x2 = tx + dx;
                                if (x2 < 0 || x2 >= nx) continue;
                                const int id2 = node_id(l2, x2, y2);
                                if (owner[static_cast<size_t>(id2)] == OWNER_EMPTY) {
                                    tx = x2; ty = y2; tl = l2; cand_nid = id2;
                                    found_slot = true;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
            if (owner[static_cast<size_t>(cand_nid)] == OWNER_EMPTY ||
                owner[static_cast<size_t>(cand_nid)] == OWNER_BLOCKED) {
                owner[static_cast<size_t>(cand_nid)] = nid;
            }
            np.pins.push_back({pid, sp, pl, tx, ty, tl, cand_nid});
        }
        plans[nid] = std::move(np);
    }

    // Timestamped A* scratch buffers.
    std::vector<uint32_t> stamp(ntotal, 0);
    std::vector<double> g_score(ntotal, std::numeric_limits<double>::infinity());
    std::vector<int> parent(ntotal, -1);
    uint32_t cur_stamp = 0;
    const int max_exp = std::max(2000, params.max_search_expansions);

    auto clear_net_route = [&](NetPlan& np) {
        std::unordered_set<int> pin_reserved;
        for (const auto& pn : np.pins) {
            if (pn.track_nid >= 0) pin_reserved.insert(pn.track_nid);
        }
        for (int id : np.owned_nodes) {
            if (!pin_reserved.count(id) && owner[static_cast<size_t>(id)] == np.net_id) {
                owner[static_cast<size_t>(id)] = OWNER_EMPTY;
            }
        }
        np.owned_nodes.clear();
        np.seg_edges.clear();
        np.routed = false;
    };

    auto route_net_plan = [&](NetPlan& np) -> bool {
        clear_net_route(np);
        if (np.pins.size() <= 1) {
            np.routed = true;
            return true;
        }

        // Gather unique pin track nodes.
        std::vector<int> unique_nodes;
        std::unordered_set<int> seen_pn;
        for (const auto& pn : np.pins) {
            if (seen_pn.insert(pn.track_nid).second) unique_nodes.push_back(pn.track_nid);
        }
        if (unique_nodes.size() <= 1) {
            np.routed = true;
            return true;
        }

        // Build MST ordering of unique pin track nodes.
        std::vector<PointI> pts;
        pts.reserve(unique_nodes.size());
        for (int id : unique_nodes) {
            int l, ix, iy;
            decode(id, l, ix, iy);
            pts.push_back({ix, iy});
        }
        std::vector<TreeEdge2D> edges;
        prim_mst_length(pts, &edges);

        // Track nodes connected to this net's tree so far.
        std::vector<int> tree_nodes;
        std::unordered_set<int> tree_set;
        tree_nodes.push_back(unique_nodes[0]);
        tree_set.insert(unique_nodes[0]);
        std::unordered_set<int> owned_set;

        for (const auto& te : edges) {
            const int src = unique_nodes[static_cast<size_t>(te.u)];
            const int dst = unique_nodes[static_cast<size_t>(te.v)];
            if (tree_set.count(src) && tree_set.count(dst)) continue;
            const int target = tree_set.count(src) ? dst : src;
            int tl, tx, ty;
            decode(target, tl, tx, ty);

            if (++cur_stamp == 0) {
                std::fill(stamp.begin(), stamp.end(), 0);
                cur_stamp = 1;
            }
            using PQItem = std::pair<double, int>;
            std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> pq;
            auto heur = [&](int l, int x, int y) {
                return 1.15 * (static_cast<double>(std::abs(x - tx) + std::abs(y - ty)) +
                               (l != tl ? 2.5 : 0.0));
            };

            // Multi-source from current connected tree!
            for (int sn : tree_nodes) {
                int sl, sx, sy;
                decode(sn, sl, sx, sy);
                stamp[static_cast<size_t>(sn)] = cur_stamp;
                g_score[static_cast<size_t>(sn)] = 0.0;
                parent[static_cast<size_t>(sn)] = -1;
                pq.push({heur(sl, sx, sy), sn});
            }

            bool found = false;
            int expansions = 0;
            while (!pq.empty() && expansions < max_exp) {
                const auto [f, u] = pq.top();
                pq.pop();
                if (u == target) { found = true; break; }
                int l, x, y;
                decode(u, l, x, y);
                const double gu = g_score[static_cast<size_t>(u)];
                if (f > gu + heur(l, x, y) + 1e-9) continue;
                ++expansions;

                const LayerDir pref = lspecs[static_cast<size_t>(l)].dir;
                auto relax = [&](int nl2, int nx2, int ny2, double step_cost) {
                    const int v = node_id(nl2, nx2, ny2);
                    const ObjId ov = owner[static_cast<size_t>(v)];
                    if (ov != OWNER_EMPTY && ov != np.net_id) return;
                    const double cost = (ov == np.net_id && tree_set.count(v)) ? 0.05 : step_cost;
                    const double ng = gu + cost;
                    if (stamp[static_cast<size_t>(v)] != cur_stamp || ng < g_score[static_cast<size_t>(v)]) {
                        stamp[static_cast<size_t>(v)] = cur_stamp;
                        g_score[static_cast<size_t>(v)] = ng;
                        parent[static_cast<size_t>(v)] = u;
                        pq.push({ng + heur(nl2, nx2, ny2), v});
                    }
                };

                const double h_cost = (pref == LayerDir::Horizontal) ? 1.0 : 3.5;
                const double v_cost = (pref == LayerDir::Vertical) ? 1.0 : 3.5;
                if (x + 1 < nx) relax(l, x + 1, y, h_cost);
                if (x > 0) relax(l, x - 1, y, h_cost);
                if (y + 1 < ny) relax(l, x, y + 1, v_cost);
                if (y > 0) relax(l, x, y - 1, v_cost);
                if (l + 1 < nl) relax(l + 1, x, y, 2.8);
                if (l > 0) relax(l - 1, x, y, 2.8);
            }

            if (!found) {
                clear_net_route(np);
                return false;
            }

            int cur = target;
            while (cur >= 0) {
                const int p = parent[static_cast<size_t>(cur)];
                if (owner[static_cast<size_t>(cur)] == OWNER_EMPTY) {
                    owner[static_cast<size_t>(cur)] = np.net_id;
                }
                if (owned_set.insert(cur).second) {
                    np.owned_nodes.push_back(cur);
                }
                if (tree_set.insert(cur).second) {
                    tree_nodes.push_back(cur);
                }
                if (p >= 0) {
                    np.seg_edges.push_back({p, cur});
                }
                cur = p;
            }
        }
        np.routed = true;
        return true;
    };

    // Initial routing pass.
    for (ObjId nid : target_nets) {
        route_net_plan(plans[nid]);
    }

    // Local rip-up & reroute passes for any failed nets.
    const int max_rr = std::max(0, params.max_reroute_passes);
    for (int pass = 0; pass < max_rr; ++pass) {
        std::vector<ObjId> failed;
        for (ObjId nid : target_nets) {
            if (!plans[nid].routed) failed.push_back(nid);
        }
        if (failed.empty()) break;

        for (ObjId fnid : failed) {
            NetPlan& fnp = plans[fnid];
            if (fnp.pins.empty()) continue;
            int minx = nx, maxx = 0, miny = ny, maxy = 0;
            for (const auto& pn : fnp.pins) {
                minx = std::min(minx, pn.tx); maxx = std::max(maxx, pn.tx);
                miny = std::min(miny, pn.ty); maxy = std::max(maxy, pn.ty);
            }
            minx = std::max(0, minx - 2); maxx = std::min(nx - 1, maxx + 2);
            miny = std::max(0, miny - 2); maxy = std::min(ny - 1, maxy + 2);

            std::unordered_set<ObjId> rip_set;
            for (int l = 0; l < nl; ++l) {
                for (int iy = miny; iy <= maxy; ++iy) {
                    for (int ix = minx; ix <= maxx; ++ix) {
                        const ObjId o = owner[static_cast<size_t>(node_id(l, ix, iy))];
                        if (o != OWNER_EMPTY && o != OWNER_BLOCKED && o != OWNER_SPECIAL && o != fnid) {
                            rip_set.insert(o);
                        }
                    }
                }
            }

            // Snapshot ripped-up nets so we never regress overall routed count.
            const std::vector<ObjId> rip_list(rip_set.begin(), rip_set.end());
            std::unordered_map<ObjId, NetPlan> backup;
            backup[fnid] = fnp;
            for (ObjId rid : rip_list) backup[rid] = plans[rid];
            const std::vector<ObjId> owner_backup = owner;
            int prev_ok = 0;
            if (fnp.routed) ++prev_ok;
            for (ObjId rid : rip_list) if (plans[rid].routed) ++prev_ok;

            for (ObjId rid : rip_list) clear_net_route(plans[rid]);
            int new_ok = route_net_plan(fnp) ? 1 : 0;
            for (ObjId rid : rip_list) if (route_net_plan(plans[rid])) ++new_ok;

            if (new_ok < prev_ok) {
                owner = owner_backup;
                for (auto& kv : backup) plans[kv.first] = std::move(kv.second);
            }
        }
    }

    // Emit merged collinear wires, vias, and pin-access stubs into Design.
    std::vector<WireSegment> new_wires;
    std::vector<ViaInst> new_vias;
    double total_wl_um = 0.0;
    int total_vias = 0;

    for (ObjId nid : target_nets) {
        NetPlan& np = plans[nid];
        Net& net = design.nets[nid];
        if (!np.routed) {
            net.is_routed = false;
            ++res.unrouted_nets;
            res.failed_nets.push_back(net.name);
            continue;
        }

        const bool is_clk = (net.use == NetUse::Clock);
        DBU net_wl = 0;
        int net_vias = 0;

        // Deduplicate unit edges and merge collinear runs on each layer.
        struct UnitRun {
            int l = 0;
            bool horiz = true;
            int fixed = 0; // y if horiz, x if vert
            int a = 0;
            int b = 0;
        };
        std::vector<UnitRun> hruns, vruns;
        std::unordered_set<uint64_t> via_keys;

        for (const auto& pr : np.seg_edges) {
            int l0, x0, y0, l1, x1, y1;
            decode(pr.first, l0, x0, y0);
            decode(pr.second, l1, x1, y1);
            if (l0 == l1 && y0 == y1 && std::abs(x1 - x0) == 1) {
                hruns.push_back({l0, true, y0, std::min(x0, x1), std::max(x0, x1)});
            } else if (l0 == l1 && x0 == x1 && std::abs(y1 - y0) == 1) {
                vruns.push_back({l0, false, x0, std::min(y0, y1), std::max(y0, y1)});
            } else if (x0 == x1 && y0 == y1 && std::abs(l1 - l0) == 1) {
                const int lv = std::min(l0, l1);
                const uint64_t vk = (static_cast<uint64_t>(lv) << 40) |
                                    (static_cast<uint64_t>(y0) << 20) |
                                    static_cast<uint64_t>(x0);
                if (via_keys.insert(vk).second) {
                    add_via_stack(design, nid, {x_of(x0), y_of(y0)}, lv, lv + 1, via_cut, via_enc, new_vias);
                    ++net_vias;
                }
            }
        }

        auto merge_and_emit = [&](std::vector<UnitRun>& runs, bool horiz) {
            std::sort(runs.begin(), runs.end(), [](const UnitRun& p, const UnitRun& q) {
                if (p.l != q.l) return p.l < q.l;
                if (p.fixed != q.fixed) return p.fixed < q.fixed;
                if (p.a != q.a) return p.a < q.a;
                return p.b < q.b;
            });
            size_t i = 0;
            while (i < runs.size()) {
                UnitRun cur = runs[i++];
                while (i < runs.size() && runs[i].l == cur.l && runs[i].fixed == cur.fixed && runs[i].a <= cur.b) {
                    cur.b = std::max(cur.b, runs[i].b);
                    ++i;
                }
                const PointI p0 = horiz ? PointI{x_of(cur.a), y_of(cur.fixed)} : PointI{x_of(cur.fixed), y_of(cur.a)};
                const PointI p1 = horiz ? PointI{x_of(cur.b), y_of(cur.fixed)} : PointI{x_of(cur.fixed), y_of(cur.b)};
                add_wire_seg(design, nid, cur.l, p0, p1, wire_w, is_clk, new_wires);
                net_wl += std::abs(p1.x - p0.x) + std::abs(p1.y - p0.y);
            }
        };
        merge_and_emit(hruns, true);
        merge_and_emit(vruns, false);

        // Emit pin access stubs connecting snapped pin coordinates to assigned track nodes.
        for (const auto& pn : np.pins) {
            const PointI tp{x_of(pn.tx), y_of(pn.ty)};
            if (pn.snapped_pos != tp) {
                if (pn.snapped_pos.x != tp.x && pn.snapped_pos.y != tp.y) {
                    const PointI mid{tp.x, pn.snapped_pos.y};
                    add_wire_seg(design, nid, pn.pin_layer, pn.snapped_pos, mid, wire_w, is_clk, new_wires);
                    add_wire_seg(design, nid, pn.pin_layer, mid, tp, wire_w, is_clk, new_wires);
                    net_wl += std::abs(mid.x - pn.snapped_pos.x) + std::abs(tp.y - mid.y);
                } else {
                    add_wire_seg(design, nid, pn.pin_layer, pn.snapped_pos, tp, wire_w, is_clk, new_wires);
                    net_wl += std::abs(tp.x - pn.snapped_pos.x) + std::abs(tp.y - pn.snapped_pos.y);
                }
            }
            if (pn.pin_layer != pn.tl) {
                add_via_stack(design, nid, tp, pn.pin_layer, pn.tl, via_cut, via_enc, new_vias);
                net_vias += std::abs(pn.tl - pn.pin_layer);
            }
        }

        net.is_routed = true;
        net.routed_wl = net_wl;
        net.num_vias = net_vias;
        total_wl_um += design.tech.dbu_to_um(net_wl);
        total_vias += net_vias;
        ++res.routed_nets;
    }

    design.wires.insert(design.wires.end(), new_wires.begin(), new_wires.end());
    design.vias.insert(design.vias.end(), new_vias.begin(), new_vias.end());

    res.wire_segments = static_cast<int>(design.wires.size());
    res.via_count = total_vias;
    res.total_wl_um = total_wl_um;
    res.ok = (res.unrouted_nets == 0);

    std::ostringstream oss;
    oss << "Detailed routing: " << res.routed_nets << "/" << target_nets.size()
        << " nets routed, segments=" << res.wire_segments << ", vias=" << res.via_count
        << ", WL=" << res.total_wl_um << " um, pitch=" << pitch << " DBU.";
    res.message = oss.str();

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

// ============================================================================
// Educational DRC (6 rules, strictly non-signoff!)
// ============================================================================

namespace {

struct DSU {
    std::vector<int> p, r;
    explicit DSU(size_t n) : p(n), r(n, 0) {
        std::iota(p.begin(), p.end(), 0);
    }
    int find(int x) {
        size_t ux = static_cast<size_t>(x);
        while (p[ux] != static_cast<int>(ux)) {
            const size_t px = static_cast<size_t>(p[ux]);
            p[ux] = p[px];
            ux = static_cast<size_t>(p[ux]);
        }
        return static_cast<int>(ux);
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a == b) return;
        if (r[static_cast<size_t>(a)] < r[static_cast<size_t>(b)]) std::swap(a, b);
        p[static_cast<size_t>(b)] = a;
        if (r[static_cast<size_t>(a)] == r[static_cast<size_t>(b)]) ++r[static_cast<size_t>(a)];
    }
};

std::string net_name_safe(const Design& design, ObjId nid) {
    if (nid != INVALID_ID && nid < design.nets.size()) return design.nets[nid].name;
    return "";
}

void push_drc(DRCReport& rep, DRCViolation v) {
    if (rep.violations.size() < MAX_DRC_STORED_VIOLATIONS) {
        rep.violations.push_back(std::move(v));
    }
}

} // namespace

DRCReport run_educational_drc(const Design& design, bool check_connectivity) {
    const auto t0 = std::chrono::steady_clock::now();
    DRCReport rep;
    rep.is_signoff = false;
    rep.disclaimer = "Educational/Research DRC only — NOT foundry sign-off DRC.";

    const DBU grid = design.tech.manufacturing_grid;

    // 1. MIN_WIDTH & 2. OFF_GRID on wires.
    for (const auto& w : design.wires) {
        const LayerSpec ls = get_layer_spec(design.tech, w.layer_idx);
        const std::string na = net_name_safe(design, w.net_id);
        if (w.width < ls.width) {
            ++rep.min_width_count;
            std::ostringstream oss;
            oss << "Wire width " << w.width << " DBU < min width " << ls.width << " DBU on layer M" << (w.layer_idx + 1);
            push_drc(rep, {"MIN_WIDTH", "ERROR", w.layer_idx, na, "", w.bbox(), oss.str()});
        }
        if (grid > 1) {
            if ((w.p0.x % grid) != 0 || (w.p0.y % grid) != 0 ||
                (w.p1.x % grid) != 0 || (w.p1.y % grid) != 0) {
                ++rep.off_grid_count;
                std::ostringstream oss;
                oss << "Wire endpoint off manufacturing grid (" << grid << " DBU)";
                push_drc(rep, {"OFF_GRID", "ERROR", w.layer_idx, na, "", w.bbox(), oss.str()});
            }
        }
    }

    // 3. VIA_ENCLOSURE & OFF_GRID on vias.
    for (const auto& v : design.vias) {
        const LayerSpec lo = get_layer_spec(design.tech, v.lower_layer_idx);
        const LayerSpec hi = get_layer_spec(design.tech, v.upper_layer_idx);
        const DBU req_enc = std::max(lo.via_enclosure, hi.via_enclosure);
        const std::string na = net_name_safe(design, v.net_id);
        if (v.enclosure < req_enc) {
            ++rep.via_enclosure_count;
            std::ostringstream oss;
            oss << "Via enclosure " << v.enclosure << " DBU < required " << req_enc << " DBU";
            push_drc(rep, {"VIA_ENCLOSURE", "ERROR", v.lower_layer_idx, na, "", v.metal_bbox(), oss.str()});
        }
        if (grid > 1) {
            if ((v.pos.x % grid) != 0 || (v.pos.y % grid) != 0) {
                ++rep.off_grid_count;
                std::ostringstream oss;
                oss << "Via center off manufacturing grid (" << grid << " DBU)";
                push_drc(rep, {"OFF_GRID", "ERROR", v.lower_layer_idx, na, "", v.metal_bbox(), oss.str()});
            }
        }
    }

    // 4. SHORT & 5. MIN_SPACING per routing layer using SpatialGrid.
    struct MetalShape {
        RectI rect;
        ObjId net_id = INVALID_ID;
        int layer_idx = 0;
    };
    std::unordered_map<int, std::vector<MetalShape>> by_layer;
    for (const auto& w : design.wires) {
        by_layer[w.layer_idx].push_back({w.bbox(), w.net_id, w.layer_idx});
    }
    for (const auto& v : design.vias) {
        const RectI mb = v.metal_bbox();
        by_layer[v.lower_layer_idx].push_back({mb, v.net_id, v.lower_layer_idx});
        by_layer[v.upper_layer_idx].push_back({mb, v.net_id, v.upper_layer_idx});
    }

    std::vector<ObjId> cands;
    for (const auto& kv : by_layer) {
        const int layer_idx = kv.first;
        const auto& shapes = kv.second;
        if (shapes.size() < 2) continue;
        const LayerSpec ls = get_layer_spec(design.tech, layer_idx);
        const DBU min_sp = std::max<DBU>(0, ls.spacing);

        RectI bounds = shapes[0].rect;
        std::vector<RectI> rects;
        rects.reserve(shapes.size());
        for (const auto& s : shapes) {
            bounds.unite(s.rect);
            rects.push_back(s.rect);
        }
        if (bounds.empty()) bounds.expand(1);
        const int gdim = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(shapes.size()))), 16, 128);
        SpatialGrid sg;
        sg.build(bounds, gdim, gdim, rects);

        std::vector<uint32_t> seen(shapes.size(), 0);
        uint32_t stamp = 0;

        for (size_t i = 0; i < shapes.size(); ++i) {
            RectI qrect = shapes[i].rect;
            if (min_sp > 0) qrect.expand(min_sp);
            cands.clear();
            sg.query(qrect, cands);
            if (++stamp == 0) {
                std::fill(seen.begin(), seen.end(), 0);
                stamp = 1;
            }
            for (ObjId jid : cands) {
                if (jid >= shapes.size() || jid <= static_cast<ObjId>(i)) continue;
                if (seen[jid] == stamp) continue;
                seen[jid] = stamp;

                const MetalShape& a = shapes[i];
                const MetalShape& b = shapes[jid];
                if (a.net_id == b.net_id) continue;

                const DBU dx = std::max<DBU>(0, std::max(a.rect.x0 - b.rect.x1, b.rect.x0 - a.rect.x1));
                const DBU dy = std::max<DBU>(0, std::max(a.rect.y0 - b.rect.y1, b.rect.y0 - a.rect.y1));

                if (a.rect.intersects_strict(b.rect) || (dx == 0 && dy == 0)) {
                    ++rep.short_count;
                    RectI box = a.rect.intersection(b.rect);
                    if (!box.valid()) {
                        box = a.rect;
                        box.unite(b.rect);
                    }
                    push_drc(rep, {"SHORT", "ERROR", layer_idx,
                                   net_name_safe(design, a.net_id),
                                   net_name_safe(design, b.net_id),
                                   box,
                                   "Short between different nets on layer M" + std::to_string(layer_idx + 1)});
                } else if (min_sp > 0 && dx < min_sp && dy < min_sp) {
                    const double d2 = static_cast<double>(dx) * static_cast<double>(dx) +
                                      static_cast<double>(dy) * static_cast<double>(dy);
                    const double s2 = static_cast<double>(min_sp) * static_cast<double>(min_sp);
                    if (d2 < s2) {
                        ++rep.min_spacing_count;
                        RectI box = a.rect;
                        box.unite(b.rect);
                        std::ostringstream oss;
                        oss << "Spacing " << static_cast<DBU>(std::llround(std::sqrt(d2)))
                            << " DBU < min spacing " << min_sp << " DBU on layer M" << (layer_idx + 1);
                        push_drc(rep, {"MIN_SPACING", "ERROR", layer_idx,
                                       net_name_safe(design, a.net_id),
                                       net_name_safe(design, b.net_id),
                                       box, oss.str()});
                    }
                }
            }
        }
    }

    // 6. OPEN_NET connectivity verification via Union-Find.
    if (check_connectivity) {
        std::vector<std::vector<size_t>> net_wires(design.nets.size());
        std::vector<std::vector<size_t>> net_vias(design.nets.size());
        bool has_signal_wires = false;
        for (size_t i = 0; i < design.wires.size(); ++i) {
            const ObjId nid = design.wires[i].net_id;
            if (nid < design.nets.size()) {
                net_wires[nid].push_back(i);
                if (!design.wires[i].is_special) has_signal_wires = true;
            }
        }
        for (size_t i = 0; i < design.vias.size(); ++i) {
            const ObjId nid = design.vias[i].net_id;
            if (nid < design.nets.size()) net_vias[nid].push_back(i);
        }

        const DBU pin_tol = std::max<DBU>(grid, 1);
        for (const auto& net : design.nets) {
            if (net.pin_ids.size() < 2) continue;
            const auto& ws = net_wires[net.id];
            const auto& vs = net_vias[net.id];
            const bool should_check = net.is_routed || !ws.empty() || !vs.empty() ||
                                      (has_signal_wires && net.use == NetUse::Signal);
            if (!should_check) continue;

            const size_t nw = ws.size();
            const size_t nv = vs.size();
            const size_t np = net.pin_ids.size();
            DSU dsu(nw + nv + np);

            // Cache wire & via bboxes.
            std::vector<RectI> wb(nw);
            for (size_t i = 0; i < nw; ++i) wb[i] = design.wires[ws[i]].bbox();
            std::vector<RectI> vb(nv);
            for (size_t i = 0; i < nv; ++i) vb[i] = design.vias[vs[i]].metal_bbox();

            // Wire-to-wire connectivity on same layer.
            for (size_t i = 0; i < nw; ++i) {
                const int li = design.wires[ws[i]].layer_idx;
                for (size_t j = i + 1; j < nw; ++j) {
                    if (li == design.wires[ws[j]].layer_idx && wb[i].intersects(wb[j])) {
                        dsu.unite(static_cast<int>(i), static_cast<int>(j));
                    }
                }
            }
            // Wire-to-via connectivity on lower/upper layer.
            for (size_t i = 0; i < nw; ++i) {
                const int li = design.wires[ws[i]].layer_idx;
                for (size_t j = 0; j < nv; ++j) {
                    const ViaInst& v = design.vias[vs[j]];
                    if ((li == v.lower_layer_idx || li == v.upper_layer_idx) && wb[i].intersects(vb[j])) {
                        dsu.unite(static_cast<int>(i), static_cast<int>(nw + j));
                    }
                }
            }
            // Via-to-via connectivity on shared layers.
            for (size_t i = 0; i < nv; ++i) {
                const ViaInst& va = design.vias[vs[i]];
                for (size_t j = i + 1; j < nv; ++j) {
                    const ViaInst& vb2 = design.vias[vs[j]];
                    const bool share_layer =
                        (va.lower_layer_idx == vb2.lower_layer_idx || va.lower_layer_idx == vb2.upper_layer_idx ||
                         va.upper_layer_idx == vb2.lower_layer_idx || va.upper_layer_idx == vb2.upper_layer_idx);
                    if (share_layer && vb[i].intersects(vb[j])) {
                        dsu.unite(static_cast<int>(nw + i), static_cast<int>(nw + j));
                    }
                }
            }
            // Pin-to-wire and pin-to-via connectivity on pin's layer.
            RectI pin_bbox;
            bool pin_bbox_init = false;
            for (size_t p = 0; p < np; ++p) {
                const ObjId pid = net.pin_ids[p];
                if (pid >= design.pins.size()) continue;
                const PointI pt = design.pin_location(pid);
                const int pl = get_pin_layer(design, pid);
                if (!pin_bbox_init) { pin_bbox = RectI{pt.x, pt.y, pt.x, pt.y}; pin_bbox_init = true; }
                else pin_bbox.unite({pt.x, pt.y, pt.x, pt.y});

                const int pnode = static_cast<int>(nw + nv + p);
                for (size_t i = 0; i < nw; ++i) {
                    if (design.wires[ws[i]].layer_idx != pl) continue;
                    RectI r = wb[i];
                    r.expand(pin_tol);
                    if (r.contains(pt.x, pt.y)) dsu.unite(pnode, static_cast<int>(i));
                }
                for (size_t j = 0; j < nv; ++j) {
                    const ViaInst& v = design.vias[vs[j]];
                    if (v.lower_layer_idx != pl && v.upper_layer_idx != pl) continue;
                    RectI r = vb[j];
                    r.expand(pin_tol);
                    if (r.contains(pt.x, pt.y)) dsu.unite(pnode, static_cast<int>(nw + j));
                }
            }

            const int root0 = dsu.find(static_cast<int>(nw + nv));
            int disconnected_pins = 0;
            for (size_t p = 1; p < np; ++p) {
                if (dsu.find(static_cast<int>(nw + nv + p)) != root0) {
                    ++disconnected_pins;
                }
            }
            if (disconnected_pins > 0) {
                ++rep.open_net_count;
                std::ostringstream oss;
                oss << "Open net '" << net.name << "': " << (disconnected_pins + 1)
                    << " / " << np << " pins not connected in a single electrical component";
                push_drc(rep, {"OPEN_NET", "ERROR", 0, net.name, "", pin_bbox, oss.str()});
            }
        }
    }

    rep.ok = (rep.min_width_count == 0 &&
              rep.min_spacing_count == 0 &&
              rep.short_count == 0 &&
              rep.open_net_count == 0 &&
              rep.off_grid_count == 0 &&
              rep.via_enclosure_count == 0);

    const auto t1 = std::chrono::steady_clock::now();
    rep.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return rep;
}

} // namespace edastudio
