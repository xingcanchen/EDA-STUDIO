#include "edastudio/floorplan.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace edastudio {
namespace {

constexpr DBU kInfDBU = std::numeric_limits<DBU>::max() / 4;

std::string to_lower_copy(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool contains_substr(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

bool is_clock_port_name(const std::string& name) {
    const std::string low = to_lower_copy(name);
    return contains_substr(low, "clk") || contains_substr(low, "clock");
}

bool is_reset_port_name(const std::string& name) {
    const std::string low = to_lower_copy(name);
    return contains_substr(low, "rst") || contains_substr(low, "reset");
}

std::pair<DBU, DBU> inst_base_size(const Design& design, const Instance& inst) {
    DBU w = inst.width;
    DBU h = inst.height;
    if ((w <= 0 || h <= 0) && inst.cell_id != INVALID_ID) {
        if (const Cell* cell = design.lib.get_cell(inst.cell_id)) {
            if (w <= 0) w = cell->width;
            if (h <= 0) h = cell->height;
        }
    }
    if (w <= 0) w = 1;
    if (h <= 0) h = 1;
    return {w, h};
}

double inst_area_um2(const Design& design, const Instance& inst, double inv_dbu) {
    const auto [w, h] = inst_base_size(design, inst);
    double a = static_cast<double>(w) * inv_dbu * static_cast<double>(h) * inv_dbu;
    if (a <= 0.0 && inst.cell_id != INVALID_ID) {
        if (const Cell* cell = design.lib.get_cell(inst.cell_id)) {
            a = cell->area_um2;
        }
    }
    return std::max(0.0, a);
}

Orient next_quarter_turn(Orient o) {
    switch (o) {
        case Orient::N:  return Orient::E;
        case Orient::E:  return Orient::S;
        case Orient::S:  return Orient::W;
        case Orient::W:  return Orient::N;
        case Orient::FN: return Orient::FE;
        case Orient::FE: return Orient::FS;
        case Orient::FS: return Orient::FW;
        case Orient::FW: return Orient::FN;
    }
    return Orient::N;
}

double rect_overlap_um2(const RectI& a, const RectI& b, double inv_dbu) {
    const RectI inter = a.intersection(b);
    if (inter.empty()) return 0.0;
    return (static_cast<double>(inter.width()) * inv_dbu) *
           (static_cast<double>(inter.height()) * inv_dbu);
}

double boundary_violation_um2(const RectI& box, const RectI& core, double inv_dbu) {
    const double area_box = (static_cast<double>(box.width()) * inv_dbu) *
                            (static_cast<double>(box.height()) * inv_dbu);
    if (area_box <= 0.0) return 0.0;
    const double inside = rect_overlap_um2(box, core, inv_dbu);
    return std::max(0.0, area_box - inside);
}

double rect_gap_um(const RectI& a, const RectI& b, double inv_dbu) {
    const DBU dx = std::max<DBU>(0, std::max(a.x0 - b.x1, b.x0 - a.x1));
    const DBU dy = std::max<DBU>(0, std::max(a.y0 - b.y1, b.y0 - a.y1));
    return std::sqrt(static_cast<double>(dx) * static_cast<double>(dx) +
                     static_cast<double>(dy) * static_cast<double>(dy)) * inv_dbu;
}

struct MacroItem {
    ObjId inst_id = INVALID_ID;
    DBU base_w = 0;
    DBU base_h = 0;
    DBU halo_x = 0;
    DBU halo_y = 0;
    Orient orig_orient = Orient::N;
    bool allow_rotate = true;
};

struct MacroNetPin {
    int macro_idx = -1;
    PointI raw_offset{0, 0};
};

struct MacroNet {
    double weight = 1.0;
    bool has_fixed = false;
    DBU fx0 = 0, fy0 = 0, fx1 = 0, fy1 = 0;
    std::vector<MacroNetPin> macro_pins;
};

struct PackingEval {
    double cost = 0.0;
    double area_um2 = 0.0;
    double hpwl_um = 0.0;
    double overlap_um2 = 0.0;
    double boundary_viol_um2 = 0.0;
    double spacing_viol_um2 = 0.0;
    double congestion_est = 0.0;
    std::vector<DBU> xs;       // actual macro origin x (inside halo)
    std::vector<DBU> ys;       // actual macro origin y (inside halo)
    std::vector<Orient> orients;
};

struct NormScales {
    double area = 1.0;
    double hpwl = 1.0;
    double overlap = 1.0;
    double boundary = 1.0;
    double spacing = 1.0;
    double congestion = 1.0;
};

struct MacroFloorplanContext {
    const Design* design = nullptr;
    const FloorplanParams* params = nullptr;
    double inv_dbu = 1e-3;
    RectI core_area{};
    std::vector<MacroItem> macros;
    std::vector<RectI> fixed_macro_halos;
    std::vector<RectI> fixed_macro_bodies;
    std::vector<RectI> blockages;
    std::vector<MacroNet> nets;
    double desired_channel_um = 1.0;
    int cong_nx = 8;
    int cong_ny = 8;
    std::vector<double> cong_demand;
    NormScales norm;

    DBU eff_w(int m, Orient o) const {
        return rotated_width(macros[m].base_w, macros[m].base_h, o) + 2 * macros[m].halo_x;
    }
    DBU eff_h(int m, Orient o) const {
        return rotated_height(macros[m].base_w, macros[m].base_h, o) + 2 * macros[m].halo_y;
    }

    double compute_cost(const PackingEval& ev) const {
        return params->w_area * (ev.area_um2 / norm.area) +
               params->w_hpwl * (ev.hpwl_um / norm.hpwl) +
               params->w_overlap * (ev.overlap_um2 / norm.overlap) +
               params->w_boundary * (ev.boundary_viol_um2 / norm.boundary) +
               params->w_spacing * (ev.spacing_viol_um2 / norm.spacing) +
               params->w_congestion * (ev.congestion_est / norm.congestion);
    }

    void evaluate_positions(const std::vector<DBU>& halo_x0,
                            const std::vector<DBU>& halo_y0,
                            const std::vector<Orient>& orients,
                            PackingEval& out,
                            bool compute_cost_flag = true) {
        const int M = static_cast<int>(macros.size());
        out.xs.resize(M);
        out.ys.resize(M);
        out.orients = orients;

        std::vector<RectI> halo_boxes(M);
        std::vector<RectI> body_boxes(M);

        DBU min_x = kInfDBU, min_y = kInfDBU;
        DBU max_x = -kInfDBU, max_y = -kInfDBU;

        for (int i = 0; i < M; ++i) {
            const Orient o = orients[i];
            const DBU rw = rotated_width(macros[i].base_w, macros[i].base_h, o);
            const DBU rh = rotated_height(macros[i].base_w, macros[i].base_h, o);
            const DBU hx = macros[i].halo_x;
            const DBU hy = macros[i].halo_y;
            const DBU mx = halo_x0[i] + hx;
            const DBU my = halo_y0[i] + hy;
            out.xs[i] = mx;
            out.ys[i] = my;
            body_boxes[i] = RectI{mx, my, mx + rw, my + rh};
            halo_boxes[i] = RectI{halo_x0[i], halo_y0[i], mx + rw + hx, my + rh + hy};

            min_x = std::min(min_x, halo_boxes[i].x0);
            min_y = std::min(min_y, halo_boxes[i].y0);
            max_x = std::max(max_x, halo_boxes[i].x1);
            max_y = std::max(max_y, halo_boxes[i].y1);
        }

        for (const RectI& fb : fixed_macro_halos) {
            min_x = std::min(min_x, fb.x0);
            min_y = std::min(min_y, fb.y0);
            max_x = std::max(max_x, fb.x1);
            max_y = std::max(max_y, fb.y1);
        }

        if (M > 0 || !fixed_macro_halos.empty()) {
            out.area_um2 = (static_cast<double>(std::max<DBU>(0, max_x - min_x)) * inv_dbu) *
                           (static_cast<double>(std::max<DBU>(0, max_y - min_y)) * inv_dbu);
        } else {
            out.area_um2 = 0.0;
        }

        double overlap = 0.0;
        double bnd_viol = 0.0;
        double spacing_viol = 0.0;

        for (int i = 0; i < M; ++i) {
            bnd_viol += boundary_violation_um2(halo_boxes[i], core_area, inv_dbu);
            for (int j = i + 1; j < M; ++j) {
                overlap += rect_overlap_um2(halo_boxes[i], halo_boxes[j], inv_dbu);
                const double gap = rect_gap_um(body_boxes[i], body_boxes[j], inv_dbu);
                if (gap < desired_channel_um) {
                    const double deficit = desired_channel_um - gap;
                    spacing_viol += deficit * deficit;
                }
            }
            for (size_t k = 0; k < fixed_macro_halos.size(); ++k) {
                overlap += rect_overlap_um2(halo_boxes[i], fixed_macro_halos[k], inv_dbu);
                const double gap = rect_gap_um(body_boxes[i], fixed_macro_bodies[k], inv_dbu);
                if (gap < desired_channel_um) {
                    const double deficit = desired_channel_um - gap;
                    spacing_viol += deficit * deficit;
                }
            }
            for (const RectI& blk : blockages) {
                overlap += rect_overlap_um2(body_boxes[i], blk, inv_dbu);
            }
        }
        out.overlap_um2 = overlap;
        out.boundary_viol_um2 = bnd_viol;
        out.spacing_viol_um2 = spacing_viol;

        // Congestion estimation grid inside core_area
        cong_demand.assign(static_cast<size_t>(cong_nx * cong_ny), 0.0);
        const double cw = std::max(1.0, static_cast<double>(core_area.width()));
        const double ch = std::max(1.0, static_cast<double>(core_area.height()));

        auto add_box_demand = [&](DBU x0, DBU y0, DBU x1, DBU y1, double val) {
            const int ix0 = std::clamp(static_cast<int>(((x0 - core_area.x0) / cw) * cong_nx), 0, cong_nx - 1);
            const int ix1 = std::clamp(static_cast<int>(((x1 - core_area.x0) / cw) * cong_nx), 0, cong_nx - 1);
            const int iy0 = std::clamp(static_cast<int>(((y0 - core_area.y0) / ch) * cong_ny), 0, cong_ny - 1);
            const int iy1 = std::clamp(static_cast<int>(((y1 - core_area.y0) / ch) * cong_ny), 0, cong_ny - 1);
            const int cnt = (ix1 - ix0 + 1) * (iy1 - iy0 + 1);
            const double per_bin = val / static_cast<double>(std::max(1, cnt));
            for (int iy = iy0; iy <= iy1; ++iy) {
                for (int ix = ix0; ix <= ix1; ++ix) {
                    cong_demand[static_cast<size_t>(iy * cong_nx + ix)] += per_bin;
                }
            }
        };

        // HPWL on precomputed macro-connected nets
        double hpwl = 0.0;
        for (const MacroNet& mn : nets) {
            DBU nx0 = kInfDBU, ny0 = kInfDBU;
            DBU nx1 = -kInfDBU, ny1 = -kInfDBU;
            if (mn.has_fixed) {
                nx0 = mn.fx0; ny0 = mn.fy0;
                nx1 = mn.fx1; ny1 = mn.fy1;
            }
            for (const MacroNetPin& mp : mn.macro_pins) {
                const int m = mp.macro_idx;
                const PointI p = transform_point(mp.raw_offset,
                                                 macros[m].base_w, macros[m].base_h,
                                                 orients[m], PointI{out.xs[m], out.ys[m]});
                nx0 = std::min(nx0, p.x);
                ny0 = std::min(ny0, p.y);
                nx1 = std::max(nx1, p.x);
                ny1 = std::max(ny1, p.y);
            }
            if (nx1 >= nx0 && ny1 >= ny0) {
                const double net_hpwl = (static_cast<double>(nx1 - nx0) +
                                         static_cast<double>(ny1 - ny0)) * inv_dbu;
                hpwl += mn.weight * net_hpwl;
                add_box_demand(nx0, ny0, nx1, ny1, mn.weight * net_hpwl / std::max(1.0, (cw + ch) * inv_dbu * 0.1));
            }
        }
        out.hpwl_um = hpwl;

        // Penalize routing demand passing through macro blockages
        double macro_cong_pen = 0.0;
        for (int i = 0; i < M; ++i) {
            const RectI& b = body_boxes[i];
            const int ix0 = std::clamp(static_cast<int>(((b.x0 - core_area.x0) / cw) * cong_nx), 0, cong_nx - 1);
            const int ix1 = std::clamp(static_cast<int>(((b.x1 - core_area.x0) / cw) * cong_nx), 0, cong_nx - 1);
            const int iy0 = std::clamp(static_cast<int>(((b.y0 - core_area.y0) / ch) * cong_ny), 0, cong_ny - 1);
            const int iy1 = std::clamp(static_cast<int>(((b.y1 - core_area.y0) / ch) * cong_ny), 0, cong_ny - 1);
            for (int iy = iy0; iy <= iy1; ++iy) {
                for (int ix = ix0; ix <= ix1; ++ix) {
                    const double bin_area_um2 = (cw * inv_dbu / cong_nx) * (ch * inv_dbu / cong_ny);
                    const RectI bin_r{
                        core_area.x0 + static_cast<DBU>(ix * (cw / cong_nx)),
                        core_area.y0 + static_cast<DBU>(iy * (ch / cong_ny)),
                        core_area.x0 + static_cast<DBU>((ix + 1) * (cw / cong_nx)),
                        core_area.y0 + static_cast<DBU>((iy + 1) * (ch / cong_ny))
                    };
                    const double blk_frac = bin_area_um2 > 1e-9
                        ? rect_overlap_um2(b, bin_r, inv_dbu) / bin_area_um2
                        : 0.0;
                    const double d = cong_demand[static_cast<size_t>(iy * cong_nx + ix)];
                    macro_cong_pen += d * blk_frac;
                }
            }
        }
        double peak_d = 0.0;
        for (double d : cong_demand) peak_d = std::max(peak_d, d);
        out.congestion_est = peak_d + macro_cong_pen;

        if (compute_cost_flag) {
            out.cost = compute_cost(out);
        }
    }
};

// ============================================================================
// Engine 1: B*-Tree Simulated Annealing with O(M) Contour Packing
// ============================================================================
struct BStarState {
    int root = -1;
    std::vector<int> parent;
    std::vector<int> left;
    std::vector<int> right;
    std::vector<Orient> orients;

    void init_balanced(int M, const std::vector<Orient>& init_orients) {
        parent.assign(M, -1);
        left.assign(M, -1);
        right.assign(M, -1);
        orients = init_orients;
        root = (M > 0) ? 0 : -1;
        for (int i = 0; i < M; ++i) {
            const int l = 2 * i + 1;
            const int r = 2 * i + 2;
            if (l < M) {
                left[i] = l;
                parent[l] = i;
            }
            if (r < M) {
                right[i] = r;
                parent[r] = i;
            }
        }
    }

    void detach_node(int u) {
        const int p = parent[u];
        const int l = left[u];
        const int r = right[u];

        int replacement = -1;
        if (l == -1) {
            replacement = r;
        } else if (r == -1) {
            replacement = l;
        } else {
            // Splice right subtree onto rightmost open right-child slot of left subtree
            replacement = l;
            int z = l;
            while (right[z] != -1) {
                z = right[z];
            }
            right[z] = r;
            parent[r] = z;
        }

        if (replacement != -1) {
            parent[replacement] = p;
        }
        if (p == -1) {
            root = replacement;
        } else if (left[p] == u) {
            left[p] = replacement;
        } else {
            right[p] = replacement;
        }

        parent[u] = -1;
        left[u] = -1;
        right[u] = -1;
    }

    void insert_node(int u, int target, bool as_left) {
        int& slot = as_left ? left[target] : right[target];
        const int old_child = slot;
        slot = u;
        parent[u] = target;
        left[u] = -1;
        right[u] = -1;
        if (old_child != -1) {
            if (as_left) {
                left[u] = old_child;
            } else {
                right[u] = old_child;
            }
            parent[old_child] = u;
        }
    }
};

struct ContourNode {
    DBU x0 = 0;
    DBU x1 = 0;
    DBU y = 0;
    int prev = -1;
    int next = -1;
};

void pack_bstar_tree(const BStarState& st,
                     const MacroFloorplanContext& ctx,
                     std::vector<DBU>& halo_x0,
                     std::vector<DBU>& halo_y0) {
    const int M = static_cast<int>(ctx.macros.size());
    halo_x0.assign(M, ctx.core_area.x0);
    halo_y0.assign(M, ctx.core_area.y0);
    if (M == 0 || st.root < 0) return;

    // Doubly-linked horizontal skyline contour over [0, +inf)
    std::vector<ContourNode> pool;
    pool.reserve(static_cast<size_t>(2 * M + 4));
    pool.push_back(ContourNode{0, kInfDBU, 0, -1, -1});
    int head = 0;

    // Contour query/update starting from node hint `start_idx` (amortized O(1) per step)
    auto place_on_contour = [&](DBU qx0, DBU qx1, DBU h, int start_idx) -> std::pair<DBU, int> {
        int cur = (start_idx >= 0 && start_idx < static_cast<int>(pool.size())) ? start_idx : head;
        // Walk left if hint is past qx0
        while (cur != -1 && pool[cur].prev != -1 && pool[cur].x0 > qx0) {
            cur = pool[cur].prev;
        }
        // Walk right until segment reaches qx0
        while (cur != -1 && pool[cur].x1 <= qx0) {
            cur = pool[cur].next;
        }
        if (cur == -1) cur = head;

        DBU base_y = 0;
        const int first = cur;
        int last = cur;
        while (cur != -1 && pool[cur].x0 < qx1) {
            base_y = std::max(base_y, pool[cur].y);
            last = cur;
            cur = pool[cur].next;
        }
        const DBU new_y = base_y + h;

        const DBU left_x0 = pool[first].x0;
        const DBU left_y = pool[first].y;
        const int left_prev = pool[first].prev;

        const DBU right_x1 = pool[last].x1;
        const DBU right_y = pool[last].y;
        const int right_next = pool[last].next;

        // Build replacement chain: [left remnant] -> [new segment] -> [right remnant]
        int chain_head = -1;
        int chain_tail = -1;
        auto append_seg = [&](DBU sx0, DBU sx1, DBU sy) {
            if (sx1 <= sx0) return;
            const int id = static_cast<int>(pool.size());
            pool.push_back(ContourNode{sx0, sx1, sy, chain_tail, -1});
            if (chain_tail != -1) {
                pool[chain_tail].next = id;
            } else {
                chain_head = id;
            }
            chain_tail = id;
        };

        int new_seg_id = -1;
        if (left_x0 < qx0) {
            append_seg(left_x0, qx0, left_y);
        }
        new_seg_id = static_cast<int>(pool.size());
        append_seg(qx0, qx1, new_y);
        if (qx1 < right_x1) {
            append_seg(qx1, right_x1, right_y);
        }

        if (left_prev != -1) {
            pool[left_prev].next = chain_head;
        } else {
            head = chain_head;
        }
        pool[chain_head].prev = left_prev;

        pool[chain_tail].next = right_next;
        if (right_next != -1) {
            pool[right_next].prev = chain_tail;
        }

        return {base_y, new_seg_id};
    };

    struct StackItem {
        int node;
        DBU x;
        int contour_hint;
    };
    std::vector<StackItem> stk;
    stk.reserve(M);
    stk.push_back({st.root, 0, head});

    while (!stk.empty()) {
        const StackItem it = stk.back();
        stk.pop_back();
        const int u = it.node;
        const DBU ew = ctx.eff_w(u, st.orients[u]);
        const DBU eh = ctx.eff_h(u, st.orients[u]);
        const auto [y, seg_id] = place_on_contour(it.x, it.x + ew, eh, it.contour_hint);
        halo_x0[u] = ctx.core_area.x0 + it.x;
        halo_y0[u] = ctx.core_area.y0 + y;

        // Push right first so left child is visited immediately next (preorder DFS)
        if (st.right[u] != -1) {
            stk.push_back({st.right[u], it.x, seg_id});
        }
        if (st.left[u] != -1) {
            stk.push_back({st.left[u], it.x + ew, seg_id});
        }
    }
}

void perturb_bstar(BStarState& st, const MacroFloorplanContext& ctx, std::mt19937& rng) {
    const int M = static_cast<int>(ctx.macros.size());
    if (M == 0) return;
    std::uniform_int_distribution<int> op_dist(0, M >= 2 ? 2 : 0);
    std::uniform_int_distribution<int> node_dist(0, M - 1);
    const int op = op_dist(rng);

    if (op == 0) {
        // Rotate macro (try up to M times if some macros forbid rotation)
        const int u = node_dist(rng);
        if (ctx.macros[u].allow_rotate) {
            st.orients[u] = next_quarter_turn(st.orients[u]);
            return;
        }
        if (M >= 2) {
            int a = node_dist(rng);
            int b = (a + 1 + rng() % static_cast<uint32_t>(M - 1)) % M;
            std::swap(st.orients[a], st.orients[b]);
        }
    } else if (op == 1) {
        // Swap two nodes' positions in the B*-tree
        const int u = node_dist(rng);
        int v = node_dist(rng);
        if (u == v) v = (u + 1) % M;

        const int pu = st.parent[u], lu = st.left[u], ru = st.right[u];
        const int pv = st.parent[v], lv = st.left[v], rv = st.right[v];

        // Clean swap handling both adjacent and non-adjacent nodes
        if (pu == v) {
            const bool u_was_left = (lv == u);
            if (pv == -1) st.root = u;
            else if (st.left[pv] == v) st.left[pv] = u;
            else st.right[pv] = u;
            st.parent[u] = pv;
            st.parent[v] = u;
            if (u_was_left) {
                st.left[u] = v; st.right[u] = rv;
                if (rv != -1) st.parent[rv] = u;
            } else {
                st.right[u] = v; st.left[u] = lv;
                if (lv != -1) st.parent[lv] = u;
            }
            st.left[v] = lu; st.right[v] = ru;
            if (lu != -1) st.parent[lu] = v;
            if (ru != -1) st.parent[ru] = v;
        } else if (pv == u) {
            const bool v_was_left = (lu == v);
            if (pu == -1) st.root = v;
            else if (st.left[pu] == u) st.left[pu] = v;
            else st.right[pu] = v;
            st.parent[v] = pu;
            st.parent[u] = v;
            if (v_was_left) {
                st.left[v] = u; st.right[v] = ru;
                if (ru != -1) st.parent[ru] = v;
            } else {
                st.right[v] = u; st.left[v] = lu;
                if (lu != -1) st.parent[lu] = v;
            }
            st.left[u] = lv; st.right[u] = rv;
            if (lv != -1) st.parent[lv] = u;
            if (rv != -1) st.parent[rv] = u;
        } else {
            if (pu == -1) st.root = v;
            else if (st.left[pu] == u) st.left[pu] = v;
            else st.right[pu] = v;

            if (pv == -1) st.root = u;
            else if (st.left[pv] == v) st.left[pv] = u;
            else st.right[pv] = u;

            std::swap(st.parent[u], st.parent[v]);
            std::swap(st.left[u], st.left[v]);
            std::swap(st.right[u], st.right[v]);

            if (st.left[u] != -1) st.parent[st.left[u]] = u;
            if (st.right[u] != -1) st.parent[st.right[u]] = u;
            if (st.left[v] != -1) st.parent[st.left[v]] = v;
            if (st.right[v] != -1) st.parent[st.right[v]] = v;
        }
    } else {
        // Delete node u and reinsert as left/right child of a random node v
        const int u = node_dist(rng);
        st.detach_node(u);
        int v = node_dist(rng);
        if (v == u) v = (u + 1) % M;
        const bool as_left = (rng() & 1u) != 0u;
        st.insert_node(u, v, as_left);
    }
}

// ============================================================================
// Engine 2: Sequence Pair Simulated Annealing with O(M^2) DAG Packing
// ============================================================================
struct SeqPairState {
    std::vector<int> pos_seq;
    std::vector<int> neg_seq;
    std::vector<Orient> orients;

    void init(int M, const std::vector<Orient>& init_orients) {
        pos_seq.resize(M);
        neg_seq.resize(M);
        std::iota(pos_seq.begin(), pos_seq.end(), 0);
        std::iota(neg_seq.begin(), neg_seq.end(), 0);
        orients = init_orients;
    }
};

void pack_sequence_pair(const SeqPairState& st,
                        const MacroFloorplanContext& ctx,
                        std::vector<DBU>& halo_x0,
                        std::vector<DBU>& halo_y0) {
    const int M = static_cast<int>(ctx.macros.size());
    halo_x0.assign(M, ctx.core_area.x0);
    halo_y0.assign(M, ctx.core_area.y0);
    if (M == 0) return;

    std::vector<int> neg_idx(M, 0);
    std::vector<DBU> ew(M, 0), eh(M, 0);
    for (int i = 0; i < M; ++i) {
        neg_idx[st.neg_seq[i]] = i;
        ew[i] = ctx.eff_w(i, st.orients[i]);
        eh[i] = ctx.eff_h(i, st.orients[i]);
    }

    // Horizontal constraint graph (pos_idx[a] < pos_idx[b] && neg_idx[a] < neg_idx[b] => a left of b)
    std::vector<DBU> xs(M, 0);
    for (int i = 0; i < M; ++i) {
        const int b = st.pos_seq[i];
        const int nb = neg_idx[b];
        DBU xb = 0;
        for (int j = 0; j < i; ++j) {
            const int a = st.pos_seq[j];
            if (neg_idx[a] < nb) {
                xb = std::max(xb, xs[a] + ew[a]);
            }
        }
        xs[b] = xb;
    }

    // Vertical constraint graph (pos_idx[a] > pos_idx[b] && neg_idx[a] < neg_idx[b] => a below b)
    std::vector<DBU> ys(M, 0);
    for (int i = M - 1; i >= 0; --i) {
        const int b = st.pos_seq[i];
        const int nb = neg_idx[b];
        DBU yb = 0;
        for (int j = M - 1; j > i; --j) {
            const int a = st.pos_seq[j];
            if (neg_idx[a] < nb) {
                yb = std::max(yb, ys[a] + eh[a]);
            }
        }
        ys[b] = yb;
    }

    for (int i = 0; i < M; ++i) {
        halo_x0[i] = ctx.core_area.x0 + xs[i];
        halo_y0[i] = ctx.core_area.y0 + ys[i];
    }
}

void perturb_seqpair(SeqPairState& st, const MacroFloorplanContext& ctx, std::mt19937& rng) {
    const int M = static_cast<int>(ctx.macros.size());
    if (M == 0) return;
    std::uniform_int_distribution<int> op_dist(0, 3);
    std::uniform_int_distribution<int> idx_dist(0, M - 1);
    int op = op_dist(rng);
    if (M < 2) op = 3;

    if (op == 0) {
        int i = idx_dist(rng), j = idx_dist(rng);
        if (i == j) j = (i + 1) % M;
        std::swap(st.pos_seq[i], st.pos_seq[j]);
    } else if (op == 1) {
        int i = idx_dist(rng), j = idx_dist(rng);
        if (i == j) j = (i + 1) % M;
        std::swap(st.neg_seq[i], st.neg_seq[j]);
    } else if (op == 2) {
        // Swap two macros in both pos_seq and neg_seq
        int a = idx_dist(rng), b = idx_dist(rng);
        if (a == b) b = (a + 1) % M;
        int pa = -1, pb = -1, na = -1, nb = -1;
        for (int k = 0; k < M; ++k) {
            if (st.pos_seq[k] == a) pa = k;
            else if (st.pos_seq[k] == b) pb = k;
            if (st.neg_seq[k] == a) na = k;
            else if (st.neg_seq[k] == b) nb = k;
        }
        if (pa >= 0 && pb >= 0) std::swap(st.pos_seq[pa], st.pos_seq[pb]);
        if (na >= 0 && nb >= 0) std::swap(st.neg_seq[na], st.neg_seq[nb]);
    } else {
        int u = idx_dist(rng);
        if (ctx.macros[u].allow_rotate) {
            st.orients[u] = next_quarter_turn(st.orients[u]);
        } else if (M >= 2) {
            int j = (u + 1) % M;
            std::swap(st.pos_seq[u], st.pos_seq[j]);
        }
    }
}

void push_macro_frame(std::vector<MacroFrame>& frames,
                      int iter,
                      const MacroFloorplanContext& ctx,
                      const PackingEval& ev) {
    MacroFrame f;
    f.iter = iter;
    f.inst_ids.reserve(ctx.macros.size());
    for (const MacroItem& m : ctx.macros) f.inst_ids.push_back(m.inst_id);
    f.xs = ev.xs;
    f.ys = ev.ys;
    f.orients = ev.orients;
    frames.push_back(std::move(f));
}

} // namespace

void build_rows_and_tracks(Design& design, const FloorplanParams& params) {
    if (design.tech.dbu_per_micron <= 0) {
        design.tech.dbu_per_micron = 1000;
    }
    if (design.tech.layers.empty()) {
        design.tech.ensure_default_layers();
    }
    const double inv_dbu = 1.0 / static_cast<double>(design.tech.dbu_per_micron);

    DBU site_w = 190;
    DBU row_h = 1400;
    ObjId core_site_id = INVALID_ID;
    if (!design.tech.sites.empty()) {
        site_w = design.tech.sites[0].width > 0 ? design.tech.sites[0].width : 190;
        row_h = design.tech.sites[0].height > 0 ? design.tech.sites[0].height : 1400;
        core_site_id = design.tech.sites[0].id;
    }
    if (params.site_width_um > 0.0) {
        site_w = std::max<DBU>(1, design.tech.um_to_dbu(params.site_width_um));
    }
    if (params.row_height_um > 0.0) {
        row_h = std::max<DBU>(1, design.tech.um_to_dbu(params.row_height_um));
    }
    for (const Site& s : design.tech.sites) {
        if (s.width == site_w && s.height == row_h) {
            core_site_id = s.id;
            break;
        }
    }

    const DBU default_halo = std::max<DBU>(0, design.tech.um_to_dbu(params.macro_halo_um));
    double stdcell_area_um2 = 0.0;
    double macro_halo_area_um2 = 0.0;
    DBU max_macro_ew = 0;
    DBU max_macro_eh = 0;
    size_t macro_count = 0;

    for (const Instance& inst : design.instances) {
        const auto [w, h] = inst_base_size(design, inst);
        if (inst.is_macro) {
            ++macro_count;
            const DBU hx = inst.halo_x > 0 ? inst.halo_x : default_halo;
            const DBU hy = inst.halo_y > 0 ? inst.halo_y : default_halo;
            const DBU ew = rotated_width(w, h, inst.orient) + 2 * hx;
            const DBU eh = rotated_height(w, h, inst.orient) + 2 * hy;
            max_macro_ew = std::max(max_macro_ew, ew);
            max_macro_eh = std::max(max_macro_eh, eh);
            macro_halo_area_um2 += (static_cast<double>(ew) * inv_dbu) *
                                   (static_cast<double>(eh) * inv_dbu);
        } else {
            stdcell_area_um2 += inst_area_um2(design, inst, inv_dbu);
        }
    }

    const DBU margin = std::max<DBU>(0, design.tech.um_to_dbu(params.core_margin_um));
    const double ar = std::clamp(params.aspect_ratio, 0.1, 10.0);

    DBU core_x0 = margin;
    DBU core_y0 = margin;
    int n_sites = 1;
    int n_rows = 1;

    if (params.auto_die_from_util) {
        const double util = std::clamp(params.core_utilization, 0.05, 0.95);
        double target_core_um2 = (stdcell_area_um2 + macro_halo_area_um2) / util;
        if (macro_count > 0) {
            target_core_um2 = std::max(target_core_um2, macro_halo_area_um2 * 1.45 + stdcell_area_um2);
        }
        const double min_core_um2 = static_cast<double>(site_w) * inv_dbu * 16.0 *
                                    static_cast<double>(row_h) * inv_dbu * 8.0;
        target_core_um2 = std::max(target_core_um2, std::max(min_core_um2, 100.0));

        double core_w_um = std::sqrt(target_core_um2 / ar);
        double core_h_um = core_w_um * ar;

        DBU core_w = std::max<DBU>(site_w * 4, design.tech.um_to_dbu(core_w_um));
        DBU core_h = std::max<DBU>(row_h * 2, design.tech.um_to_dbu(core_h_um));

        if (macro_count > 0) {
            const DBU pad = 2 * row_h;
            if (core_w < max_macro_ew + pad) {
                core_w = max_macro_ew + pad;
            }
            if (core_h < max_macro_eh + pad) {
                core_h = max_macro_eh + pad;
            }
        }

        n_sites = std::max(1, static_cast<int>((core_w + site_w - 1) / site_w));
        n_rows = std::max(1, static_cast<int>((core_h + row_h - 1) / row_h));

        const DBU aligned_w = static_cast<DBU>(n_sites) * site_w;
        const DBU aligned_h = static_cast<DBU>(n_rows) * row_h;

        design.die_area = RectI{0, 0, aligned_w + 2 * margin, aligned_h + 2 * margin};
        core_x0 = margin;
        core_y0 = margin;
        design.core_area = RectI{core_x0, core_y0, core_x0 + aligned_w, core_y0 + aligned_h};
    } else {
        const DBU die_w = std::max<DBU>(site_w * 4, design.tech.um_to_dbu(params.fixed_die_w_um));
        const DBU die_h = std::max<DBU>(row_h * 2, design.tech.um_to_dbu(params.fixed_die_h_um));
        design.die_area = RectI{0, 0, die_w, die_h};

        const DBU eff_mx = std::min(margin, std::max<DBU>(0, (die_w - site_w) / 2));
        const DBU eff_my = std::min(margin, std::max<DBU>(0, (die_h - row_h) / 2));
        const DBU avail_w = std::max<DBU>(site_w, die_w - 2 * eff_mx);
        const DBU avail_h = std::max<DBU>(row_h, die_h - 2 * eff_my);

        n_sites = std::max(1, static_cast<int>(avail_w / site_w));
        n_rows = std::max(1, static_cast<int>(avail_h / row_h));

        const DBU aligned_w = static_cast<DBU>(n_sites) * site_w;
        const DBU aligned_h = static_cast<DBU>(n_rows) * row_h;

        core_x0 = (die_w - aligned_w) / 2;
        core_y0 = (die_h - aligned_h) / 2;
        design.core_area = RectI{core_x0, core_y0, core_x0 + aligned_w, core_y0 + aligned_h};
    }

    // Create alternating N / FS standard cell rows
    design.rows.clear();
    design.row_by_name.clear();
    design.rows.reserve(static_cast<size_t>(n_rows));
    for (int r = 0; r < n_rows; ++r) {
        const Orient orient = (r % 2 == 0) ? Orient::N : Orient::FS;
        const ObjId rid = design.add_row(
            "ROW_" + std::to_string(r),
            core_x0,
            core_y0 + static_cast<DBU>(r) * row_h,
            site_w,
            row_h,
            n_sites,
            orient
        );
        if (rid < design.rows.size()) {
            design.rows[rid].site_id = core_site_id;
        }
    }

    // Create alternating H / V routing tracks across routing layers
    if (params.generate_tracks) {
        design.tracks.clear();
        ObjId tid = 0;
        int routing_seq = 0;
        for (const Layer& layer : design.tech.layers) {
            if (layer.type != LayerType::Routing) continue;
            LayerDir dir = layer.dir;
            if (dir != LayerDir::Horizontal && dir != LayerDir::Vertical) {
                dir = (routing_seq % 2 == 0) ? LayerDir::Horizontal : LayerDir::Vertical;
            }
            ++routing_seq;

            DBU step = layer.pitch;
            if (step <= 0) step = layer.width + layer.spacing;
            if (step <= 0) step = std::max<DBU>(1, design.tech.um_to_dbu(0.14));

            const DBU offset = layer.offset > 0 ? (layer.offset % step) : (step / 2);
            Track t;
            t.id = tid++;
            t.layer_idx = layer.metal_index >= 0 ? layer.metal_index : (routing_seq - 1);
            t.dir = dir;
            t.step = step;

            if (dir == LayerDir::Horizontal) {
                t.start = design.die_area.y0 + offset;
                const DBU span = design.die_area.height() - offset;
                t.count = span > 0 ? std::max(1, static_cast<int>(span / step)) : 1;
            } else {
                t.start = design.die_area.x0 + offset;
                const DBU span = design.die_area.width() - offset;
                t.count = span > 0 ? std::max(1, static_cast<int>(span / step)) : 1;
            }
            design.tracks.push_back(t);
        }
    }
}

void place_io_pins_perimeter(Design& design, bool spread_evenly) {
    if (design.ports.empty()) return;
    if (design.die_area.empty()) return;

    // 0: Right, 1: Bottom, 2: Top, 3: Left
    std::vector<ObjId> edges[4];
    std::vector<ObjId> input_queue;
    std::vector<ObjId> output_queue;
    std::vector<ObjId> inout_queue;

    for (size_t i = 0; i < design.ports.size(); ++i) {
        const Port& p = design.ports[i];
        if (p.fixed) continue;
        const ObjId pid = static_cast<ObjId>(i);

        if (is_clock_port_name(p.name)) {
            edges[2].push_back(pid); // clock -> Top
        } else if (is_reset_port_name(p.name)) {
            edges[3].push_back(pid); // reset -> Left
        } else if (p.dir == PinDir::Input) {
            input_queue.push_back(pid);
        } else if (p.dir == PinDir::Output) {
            output_queue.push_back(pid);
        } else {
            inout_queue.push_back(pid);
        }
    }

    auto sort_by_name = [&](std::vector<ObjId>& v) {
        std::sort(v.begin(), v.end(), [&](ObjId a, ObjId b) {
            return design.ports[a].name < design.ports[b].name;
        });
    };

    sort_by_name(input_queue);
    sort_by_name(output_queue);
    sort_by_name(inout_queue);

    // Balance inputs across Left (3) and Bottom (1)
    for (ObjId pid : input_queue) {
        if (edges[3].size() <= edges[1].size()) {
            edges[3].push_back(pid);
        } else {
            edges[1].push_back(pid);
        }
    }
    // Balance outputs across Right (0) and Top (2)
    for (ObjId pid : output_queue) {
        if (edges[0].size() <= edges[2].size()) {
            edges[0].push_back(pid);
        } else {
            edges[2].push_back(pid);
        }
    }
    // Place remaining InOut / Internal pins on least-populated edge
    for (ObjId pid : inout_queue) {
        int best_e = 1;
        for (int e = 0; e < 4; ++e) {
            if (edges[e].size() < edges[best_e].size()) best_e = e;
        }
        edges[best_e].push_back(pid);
    }

    for (int e = 0; e < 4; ++e) {
        sort_by_name(edges[e]);
    }

    const RectI& die = design.die_area;
    const DBU w = die.width();
    const DBU h = die.height();
    const DBU default_pitch = std::max<DBU>(1, design.tech.um_to_dbu(0.56));

    // Determine sensible default routing layer indices
    int h_layer = 1;
    int v_layer = 2;
    if (!design.tech.layers.empty()) {
        int max_r = 0;
        for (const Layer& l : design.tech.layers) {
            if (l.type == LayerType::Routing) max_r = std::max(max_r, l.metal_index);
        }
        h_layer = std::min(1, max_r);
        v_layer = std::min(2, max_r);
    }

    auto assign_edge = [&](int e) {
        const auto& list = edges[e];
        const size_t k = list.size();
        if (k == 0) return;

        const bool is_vertical_edge = (e == 0 || e == 3);
        const DBU edge_start = is_vertical_edge ? die.y0 : die.x0;
        const DBU edge_len = is_vertical_edge ? h : w;

        const DBU pack_margin = std::min(edge_len / 10, default_pitch * 2);
        DBU step = default_pitch;
        if (!spread_evenly && k > 1) {
            const DBU avail = std::max<DBU>(1, edge_len - 2 * pack_margin);
            step = std::min(default_pitch, std::max<DBU>(1, avail / static_cast<DBU>(k - 1)));
        }

        for (size_t i = 0; i < k; ++i) {
            Port& p = design.ports[list[i]];
            DBU coord = edge_start;
            if (spread_evenly) {
                coord = edge_start + (static_cast<DBU>(i + 1) * edge_len) / static_cast<DBU>(k + 1);
            } else {
                coord = edge_start + pack_margin + static_cast<DBU>(i) * step;
                coord = std::clamp(coord, edge_start, edge_start + edge_len);
            }

            if (e == 0) {        // Right
                p.x = die.x1;
                p.y = coord;
                p.orient = Orient::W;
                p.layer_idx = h_layer;
            } else if (e == 1) { // Bottom
                p.x = coord;
                p.y = die.y0;
                p.orient = Orient::N;
                p.layer_idx = v_layer;
            } else if (e == 2) { // Top
                p.x = coord;
                p.y = die.y1;
                p.orient = Orient::S;
                p.layer_idx = v_layer;
            } else {             // Left
                p.x = die.x0;
                p.y = coord;
                p.orient = Orient::E;
                p.layer_idx = h_layer;
            }
            p.placed = true;
        }
    };

    for (int e = 0; e < 4; ++e) assign_edge(e);
}

FloorplanResult run_floorplan(Design& design, const FloorplanParams& params, bool record_frames) {
    const auto t0 = std::chrono::steady_clock::now();
    FloorplanResult res;
    res.algo_name = (params.macro_algo == MacroAlgo::BStarTreeSA) ? "BStarTreeSA" : "SequencePairSA";

    if (design.tech.dbu_per_micron <= 0) {
        design.tech.dbu_per_micron = 1000;
    }
    const double inv_dbu = 1.0 / static_cast<double>(design.tech.dbu_per_micron);
    const DBU halo_dbu = std::max<DBU>(0, design.tech.um_to_dbu(params.macro_halo_um));

    // Apply macro halos to all macro instances & MacroSpec table
    for (Instance& inst : design.instances) {
        if (inst.is_macro) {
            inst.halo_x = halo_dbu;
            inst.halo_y = halo_dbu;
        }
    }
    for (MacroSpec& ms : design.macros) {
        ms.halo_left = halo_dbu;
        ms.halo_right = halo_dbu;
        ms.halo_bottom = halo_dbu;
        ms.halo_top = halo_dbu;
    }

    // Build die/core, standard cell rows, and routing tracks
    build_rows_and_tracks(design, params);

    // Place unfixed I/O pins around the 4 die edges
    if (params.place_io_pins) {
        place_io_pins_perimeter(design, true);
    }

    // Map optional MacroSpec rotation permissions
    std::unordered_map<ObjId, bool> allow_rot_map;
    for (const MacroSpec& ms : design.macros) {
        allow_rot_map[ms.inst_id] = ms.allow_rotate;
    }

    MacroFloorplanContext ctx;
    ctx.design = &design;
    ctx.params = &params;
    ctx.inv_dbu = inv_dbu;
    ctx.core_area = design.core_area;
    ctx.desired_channel_um = std::max(0.5, params.macro_halo_um * 2.0);

    std::unordered_map<ObjId, int> inst_to_macro;
    double stdcell_area_um2 = 0.0;
    double total_macro_area_um2 = 0.0;
    double macro_halo_area_um2 = 0.0;

    for (size_t i = 0; i < design.instances.size(); ++i) {
        const Instance& inst = design.instances[i];
        const ObjId iid = static_cast<ObjId>(i);
        if (!inst.is_macro) {
            stdcell_area_um2 += inst_area_um2(design, inst, inv_dbu);
            continue;
        }
        const auto [bw, bh] = inst_base_size(design, inst);
        total_macro_area_um2 += (static_cast<double>(bw) * inv_dbu) *
                                (static_cast<double>(bh) * inv_dbu);
        const RectI hbox = RectI{
            inst.x - inst.halo_x,
            inst.y - inst.halo_y,
            inst.x + rotated_width(bw, bh, inst.orient) + inst.halo_x,
            inst.y + rotated_height(bw, bh, inst.orient) + inst.halo_y
        };
        macro_halo_area_um2 += (static_cast<double>(hbox.width()) * inv_dbu) *
                               (static_cast<double>(hbox.height()) * inv_dbu);

        // Allow re-floorplanning macros that were managed by a previous run_floorplan call
        const bool is_fp_managed = (inst.attrs.find("fp_managed") != inst.attrs.end());
        if (inst.is_fixed() && !is_fp_managed) {
            ctx.fixed_macro_halos.push_back(hbox);
            ctx.fixed_macro_bodies.push_back(RectI{
                inst.x, inst.y,
                inst.x + rotated_width(bw, bh, inst.orient),
                inst.y + rotated_height(bw, bh, inst.orient)
            });
            continue;
        }

        MacroItem mi;
        mi.inst_id = iid;
        mi.base_w = bw;
        mi.base_h = bh;
        mi.halo_x = inst.halo_x;
        mi.halo_y = inst.halo_y;
        mi.orig_orient = inst.orient;
        auto it_rot = allow_rot_map.find(iid);
        mi.allow_rotate = (it_rot != allow_rot_map.end()) ? it_rot->second : true;

        const int midx = static_cast<int>(ctx.macros.size());
        inst_to_macro[iid] = midx;
        ctx.macros.push_back(mi);
    }

    for (const Blockage& blk : design.blockages) {
        if (blk.type == BlockageType::Placement && !blk.rect.empty()) {
            ctx.blockages.push_back(blk.rect);
        }
    }

    // Build compact macro netlist (movable macros + fixed insts/macros + placed ports)
    for (const Net& net : design.nets) {
        if (net.use == NetUse::Power || net.use == NetUse::Ground || net.use == NetUse::Clock) {
            continue;
        }
        MacroNet mn;
        mn.weight = net.weight > 0.0 ? net.weight : 1.0;
        mn.fx0 = kInfDBU; mn.fy0 = kInfDBU;
        mn.fx1 = -kInfDBU; mn.fy1 = -kInfDBU;
        int total_terms = 0;

        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& pin = design.pins[pid];
            if (pin.inst_id != INVALID_ID && pin.inst_id < design.instances.size()) {
                auto it = inst_to_macro.find(pin.inst_id);
                if (it != inst_to_macro.end()) {
                    mn.macro_pins.push_back(MacroNetPin{it->second, pin.offset});
                    ++total_terms;
                } else {
                    const Instance& other = design.instances[pin.inst_id];
                    if (other.is_fixed()) {
                        const PointI loc = design.pin_location(pid);
                        mn.has_fixed = true;
                        mn.fx0 = std::min(mn.fx0, loc.x);
                        mn.fy0 = std::min(mn.fy0, loc.y);
                        mn.fx1 = std::max(mn.fx1, loc.x);
                        mn.fy1 = std::max(mn.fy1, loc.y);
                        ++total_terms;
                    }
                }
            } else if (pin.port_id != INVALID_ID && pin.port_id < design.ports.size()) {
                const Port& port = design.ports[pin.port_id];
                if (port.placed || port.fixed) {
                    mn.has_fixed = true;
                    mn.fx0 = std::min(mn.fx0, port.x);
                    mn.fy0 = std::min(mn.fy0, port.y);
                    mn.fx1 = std::max(mn.fx1, port.x);
                    mn.fy1 = std::max(mn.fy1, port.y);
                    ++total_terms;
                }
            }
        }
        if (!mn.macro_pins.empty() && total_terms >= 2) {
            ctx.nets.push_back(std::move(mn));
        }
    }

    const int M = static_cast<int>(ctx.macros.size());
    const double core_area_um2 = (static_cast<double>(design.core_area.width()) * inv_dbu) *
                                 (static_cast<double>(design.core_area.height()) * inv_dbu);

    if (M > 0) {
        std::mt19937 rng(params.seed);
        std::uniform_real_distribution<double> u01(0.0, 1.0);
        std::vector<Orient> init_orients(M);
        for (int i = 0; i < M; ++i) init_orients[i] = ctx.macros[i].orig_orient;

        const int total_iters = std::max(0, params.sa_iterations);
        const int hist_step = std::max(1, total_iters / 200);
        const int frame_step = std::max(1, total_iters / 40);

        std::vector<DBU> hx0(M, 0), hy0(M, 0);
        PackingEval cur_ev, cand_ev, best_ev;

        double temp = std::max(1e-6, params.sa_t0);
        const double cooling = std::clamp(params.sa_cooling, 0.5, 0.999999);

        if (params.macro_algo == MacroAlgo::BStarTreeSA) {
            BStarState cur_st, cand_st, best_st;
            cur_st.init_balanced(M, init_orients);
            pack_bstar_tree(cur_st, ctx, hx0, hy0);
            ctx.evaluate_positions(hx0, hy0, cur_st.orients, cur_ev, false);

            // Set normalization factors from initial solution with safe positive floors
            ctx.norm.area = std::max({cur_ev.area_um2, core_area_um2, 1.0});
            ctx.norm.hpwl = std::max({cur_ev.hpwl_um, std::sqrt(std::max(1.0, core_area_um2)), 1.0});
            ctx.norm.overlap = std::max({cur_ev.overlap_um2, core_area_um2 * 0.05, 1.0});
            ctx.norm.boundary = std::max({cur_ev.boundary_viol_um2, core_area_um2 * 0.05, 1.0});
            ctx.norm.spacing = std::max({cur_ev.spacing_viol_um2, 4.0});
            ctx.norm.congestion = std::max({cur_ev.congestion_est, 1.0});

            cur_ev.cost = ctx.compute_cost(cur_ev);
            best_ev = cur_ev;
            best_st = cur_st;

            res.history.push_back(FloorplanIterRecord{
                0, temp, cur_ev.cost, best_ev.cost,
                cur_ev.area_um2, cur_ev.hpwl_um, cur_ev.overlap_um2, cur_ev.boundary_viol_um2
            });
            if (record_frames) push_macro_frame(res.frames, 0, ctx, cur_ev);

            for (int iter = 1; iter <= total_iters; ++iter) {
                cand_st = cur_st;
                perturb_bstar(cand_st, ctx, rng);
                pack_bstar_tree(cand_st, ctx, hx0, hy0);
                ctx.evaluate_positions(hx0, hy0, cand_st.orients, cand_ev, true);

                const double delta = cand_ev.cost - cur_ev.cost;
                bool accept = (delta <= 0.0);
                if (!accept) {
                    const double prob = std::exp(-delta / std::max(temp, 1e-9));
                    accept = (u01(rng) < prob);
                }
                if (accept) {
                    cur_st = std::move(cand_st);
                    cur_ev = cand_ev;
                    if (cur_ev.cost < best_ev.cost) {
                        best_ev = cur_ev;
                        best_st = cur_st;
                    }
                }

                temp *= cooling;
                if (iter % hist_step == 0 || iter == total_iters) {
                    res.history.push_back(FloorplanIterRecord{
                        iter, temp, cur_ev.cost, best_ev.cost,
                        cur_ev.area_um2, cur_ev.hpwl_um, cur_ev.overlap_um2, cur_ev.boundary_viol_um2
                    });
                }
                if (record_frames && (iter % frame_step == 0 || iter == total_iters)) {
                    push_macro_frame(res.frames, iter, ctx, best_ev);
                }
            }
        } else {
            SeqPairState cur_st, cand_st, best_st;
            cur_st.init(M, init_orients);
            pack_sequence_pair(cur_st, ctx, hx0, hy0);
            ctx.evaluate_positions(hx0, hy0, cur_st.orients, cur_ev, false);

            ctx.norm.area = std::max({cur_ev.area_um2, core_area_um2, 1.0});
            ctx.norm.hpwl = std::max({cur_ev.hpwl_um, std::sqrt(std::max(1.0, core_area_um2)), 1.0});
            ctx.norm.overlap = std::max({cur_ev.overlap_um2, core_area_um2 * 0.05, 1.0});
            ctx.norm.boundary = std::max({cur_ev.boundary_viol_um2, core_area_um2 * 0.05, 1.0});
            ctx.norm.spacing = std::max({cur_ev.spacing_viol_um2, 4.0});
            ctx.norm.congestion = std::max({cur_ev.congestion_est, 1.0});

            cur_ev.cost = ctx.compute_cost(cur_ev);
            best_ev = cur_ev;
            best_st = cur_st;

            res.history.push_back(FloorplanIterRecord{
                0, temp, cur_ev.cost, best_ev.cost,
                cur_ev.area_um2, cur_ev.hpwl_um, cur_ev.overlap_um2, cur_ev.boundary_viol_um2
            });
            if (record_frames) push_macro_frame(res.frames, 0, ctx, cur_ev);

            for (int iter = 1; iter <= total_iters; ++iter) {
                cand_st = cur_st;
                perturb_seqpair(cand_st, ctx, rng);
                pack_sequence_pair(cand_st, ctx, hx0, hy0);
                ctx.evaluate_positions(hx0, hy0, cand_st.orients, cand_ev, true);

                const double delta = cand_ev.cost - cur_ev.cost;
                bool accept = (delta <= 0.0);
                if (!accept) {
                    const double prob = std::exp(-delta / std::max(temp, 1e-9));
                    accept = (u01(rng) < prob);
                }
                if (accept) {
                    cur_st = std::move(cand_st);
                    cur_ev = cand_ev;
                    if (cur_ev.cost < best_ev.cost) {
                        best_ev = cur_ev;
                        best_st = cur_st;
                    }
                }

                temp *= cooling;
                if (iter % hist_step == 0 || iter == total_iters) {
                    res.history.push_back(FloorplanIterRecord{
                        iter, temp, cur_ev.cost, best_ev.cost,
                        cur_ev.area_um2, cur_ev.hpwl_um, cur_ev.overlap_um2, cur_ev.boundary_viol_um2
                    });
                }
                if (record_frames && (iter % frame_step == 0 || iter == total_iters)) {
                    push_macro_frame(res.frames, iter, ctx, best_ev);
                }
            }
        }

        // Commit best macro placement and lock macros for downstream stdcell placement
        for (int i = 0; i < M; ++i) {
            Instance& inst = design.instances[ctx.macros[i].inst_id];
            inst.x = best_ev.xs[i];
            inst.y = best_ev.ys[i];
            inst.orient = best_ev.orients[i];
            inst.status = PlaceStatus::Fixed;
            inst.attrs["fp_managed"] = "1";
        }

        res.overlap_um2 = best_ev.overlap_um2;
        res.boundary_viol_um2 = best_ev.boundary_viol_um2;
        res.congestion_est = best_ev.congestion_est;
    } else {
        // 0 movable macros: still evaluate any fixed macros/blockages gracefully
        double fixed_ov = 0.0;
        double fixed_bnd = 0.0;
        for (size_t i = 0; i < ctx.fixed_macro_halos.size(); ++i) {
            fixed_bnd += boundary_violation_um2(ctx.fixed_macro_halos[i], design.core_area, inv_dbu);
            for (size_t j = i + 1; j < ctx.fixed_macro_halos.size(); ++j) {
                fixed_ov += rect_overlap_um2(ctx.fixed_macro_halos[i], ctx.fixed_macro_halos[j], inv_dbu);
            }
        }
        res.overlap_um2 = fixed_ov;
        res.boundary_viol_um2 = fixed_bnd;
        res.congestion_est = 0.0;
        res.history.push_back(FloorplanIterRecord{
            0, 0.0, 0.0, 0.0, core_area_um2,
            static_cast<double>(design.compute_hpwl(false)) * inv_dbu,
            fixed_ov, fixed_bnd
        });
    }

    // Compute usable area after subtracting macros with halo and placement blockages inside core
    double blocked_um2 = 0.0;
    for (const Instance& inst : design.instances) {
        if (inst.is_macro) {
            blocked_um2 += rect_overlap_um2(inst.bbox_with_halo(), design.core_area, inv_dbu);
        }
    }
    for (const RectI& blk : ctx.blockages) {
        blocked_um2 += rect_overlap_um2(blk, design.core_area, inv_dbu);
    }

    int io_placed = 0;
    for (const Port& p : design.ports) {
        if (p.placed || p.fixed) ++io_placed;
    }

    res.die_w_um = static_cast<double>(design.die_area.width()) * inv_dbu;
    res.die_h_um = static_cast<double>(design.die_area.height()) * inv_dbu;
    res.core_w_um = static_cast<double>(design.core_area.width()) * inv_dbu;
    res.core_h_um = static_cast<double>(design.core_area.height()) * inv_dbu;
    res.total_cell_area_um2 = stdcell_area_um2 + total_macro_area_um2;
    res.total_macro_area_um2 = total_macro_area_um2;
    res.usable_area_um2 = std::max(0.0, core_area_um2 - blocked_um2);
    res.actual_util = core_area_um2 > 1e-9 ? (res.total_cell_area_um2 / core_area_um2) : 0.0;
    res.hpwl_um = static_cast<double>(design.compute_hpwl(false)) * inv_dbu;
    res.num_rows = static_cast<int>(design.rows.size());
    res.num_io_placed = io_placed;
    res.ok = true;

    std::ostringstream oss;
    oss << "[AUTONOMOUS] Floorplan (" << res.algo_name << "): "
        << res.num_rows << " rows, " << M << " movable macros optimized, "
        << res.num_io_placed << " IO pins placed, util=" << (res.actual_util * 100.0) << "%";
    res.message = oss.str();
    design.flow_provenance.push_back(res.message);

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace edastudio
