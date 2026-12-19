#include "edastudio/legalization.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace edastudio {
namespace {

inline DBU floor_div(DBU a, DBU b) {
    if (b == 0) return 0;
    DBU q = a / b;
    DBU r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}

inline DBU ceil_div(DBU a, DBU b) {
    if (b == 0) return 0;
    return -floor_div(-a, b);
}

inline DBU snap_up_to_site(DBU x, DBU base, DBU sw) {
    if (sw <= 0) return x;
    return base + ceil_div(x - base, sw) * sw;
}

inline DBU snap_down_to_site(DBU x, DBU base, DBU sw) {
    if (sw <= 0) return x;
    return base + floor_div(x - base, sw) * sw;
}

inline DBU snap_nearest_to_site(DBU x, DBU base, DBU sw) {
    if (sw <= 0) return x;
    const DBU k = static_cast<DBU>(std::llround(static_cast<double>(x - base) / static_cast<double>(sw)));
    return base + k * sw;
}

inline DBU effective_width(DBU raw_w, DBU sw) {
    if (sw <= 0) return raw_w;
    if (raw_w <= 0) return 0;
    return ceil_div(raw_w, sw) * sw;
}

struct MacroHaloMap {
    std::unordered_map<ObjId, RectI> by_inst;
};

MacroHaloMap build_macro_halos(const Design& design) {
    MacroHaloMap map;
    std::unordered_map<ObjId, const MacroSpec*> spec_map;
    spec_map.reserve(design.macros.size());
    for (const auto& ms : design.macros) {
        if (ms.inst_id != INVALID_ID) {
            spec_map[ms.inst_id] = &ms;
        }
    }
    for (const auto& inst : design.instances) {
        if (!inst.is_macro) continue;
        RectI r = inst.bbox_with_halo();
        auto it = spec_map.find(inst.id);
        if (it != spec_map.end()) {
            const RectI b = inst.bbox();
            const MacroSpec* ms = it->second;
            RectI sr{b.x0 - ms->halo_left, b.y0 - ms->halo_bottom,
                     b.x1 + ms->halo_right, b.y1 + ms->halo_top};
            r.unite(sr);
        }
        map.by_inst[inst.id] = r;
    }
    return map;
}

struct Interval {
    DBU x0 = 0;
    DBU x1 = 0;
};

std::vector<Interval> subtract_interval(const std::vector<Interval>& src, DBU ox0, DBU ox1) {
    if (ox1 <= ox0) return src;
    std::vector<Interval> out;
    out.reserve(src.size() + 1);
    for (const auto& seg : src) {
        if (ox1 <= seg.x0 || ox0 >= seg.x1) {
            out.push_back(seg);
        } else {
            if (ox0 > seg.x0) out.push_back({seg.x0, ox0});
            if (ox1 < seg.x1) out.push_back({ox1, seg.x1});
        }
    }
    return out;
}

struct AbacusCluster {
    double e = 0.0;      // sum weights
    double q = 0.0;      // sum e_i * (x'_rel_i - offset_i)
    double s = 0.0;      // sum e_i * (offset_i - x'_rel_i)^2  (exact O(1) quad cost!)
    DBU w = 0;           // total effective width
    DBU x = 0;           // left x in absolute DBU, snapped to row site grid
    std::vector<ObjId> cells;
};

struct ClusterHeader {
    double e = 0.0;
    double q = 0.0;
    double s = 0.0;
    DBU w = 0;
    DBU x = 0;
};

inline double cluster_cost(double e, double q, double s, DBU x_abs, DBU sr_x0) {
    const double xr = static_cast<double>(x_abs - sr_x0);
    return e * xr * xr - 2.0 * q * xr + s;
}

inline DBU snap_cluster_x(double opt_rel, DBU w, DBU sr_x0, DBU sr_x1, DBU row_x0, DBU sw) {
    const double min_rel = 0.0;
    const double max_rel = static_cast<double>(std::max<DBU>(0, sr_x1 - sr_x0 - w));
    const double clamped_rel = std::clamp(opt_rel, min_rel, max_rel);
    const DBU raw_abs = sr_x0 + static_cast<DBU>(std::llround(clamped_rel));
    const DBU min_abs = snap_up_to_site(sr_x0, row_x0, sw);
    const DBU max_abs = snap_down_to_site(sr_x1 - w, row_x0, sw);
    if (max_abs < min_abs) return min_abs;
    return std::clamp(snap_nearest_to_site(raw_abs, row_x0, sw), min_abs, max_abs);
}

inline ClusterHeader merge_headers(const ClusterHeader& a, const ClusterHeader& b) {
    ClusterHeader m;
    const double wa = static_cast<double>(a.w);
    m.e = a.e + b.e;
    m.q = a.q + (b.q - b.e * wa);
    m.s = a.s + b.s - 2.0 * wa * b.q + b.e * wa * wa;
    m.w = a.w + b.w;
    m.x = a.x;
    return m;
}

inline void merge_clusters_inplace(AbacusCluster& dst, const AbacusCluster& src) {
    const double wd = static_cast<double>(dst.w);
    dst.e += src.e;
    dst.q += (src.q - src.e * wd);
    dst.s += src.s - 2.0 * wd * src.q + src.e * wd * wd;
    dst.w += src.w;
    dst.cells.insert(dst.cells.end(), src.cells.begin(), src.cells.end());
}

struct Subrow {
    int row_idx = -1;
    DBU row_x0 = 0;
    DBU x0 = 0;
    DBU x1 = 0;
    DBU y0 = 0;
    DBU y1 = 0;
    DBU site_width = 1;
    Orient orient = Orient::N;
    DBU used_w = 0;
    ObjId fence_region = INVALID_ID; // INVALID_ID if unrestricted

    // For GreedyRow
    std::vector<Interval> free_intervals;
    // For Abacus
    std::vector<AbacusCluster> clusters;

    DBU capacity() const { return x1 > x0 ? x1 - x0 : 0; }
    DBU remaining() const { return capacity() > used_w ? capacity() - used_w : 0; }
};

struct RowRef {
    int row_idx = -1;
    DBU y0 = 0;
    std::vector<size_t> subrow_indices;
};

bool subrow_allowed_for_cell(const Subrow& sr, const Instance& inst, const Design& design, bool respect_regions) {
    if (!respect_regions || inst.region_id == INVALID_ID || inst.region_id >= design.regions.size()) {
        return true;
    }
    const Region& reg = design.regions[inst.region_id];
    if (!reg.is_fence || reg.boxes.empty()) {
        return true;
    }
    return sr.fence_region == inst.region_id;
}

std::vector<Subrow> build_subrows(const Design& design,
                                  const LegalizeParams& params,
                                  const MacroHaloMap& macro_halos,
                                  std::vector<RowRef>& row_refs) {
    std::vector<RectI> obstacles;
    obstacles.reserve(design.instances.size() / 4 + design.blockages.size());

    for (const auto& inst : design.instances) {
        if (inst.is_fixed()) {
            if (inst.is_macro && params.respect_macros) {
                auto it = macro_halos.by_inst.find(inst.id);
                obstacles.push_back(it != macro_halos.by_inst.end() ? it->second : inst.bbox_with_halo());
            } else {
                obstacles.push_back(inst.bbox());
            }
        } else if (inst.is_macro && params.respect_macros && inst.status != PlaceStatus::Unplaced) {
            auto it = macro_halos.by_inst.find(inst.id);
            obstacles.push_back(it != macro_halos.by_inst.end() ? it->second : inst.bbox_with_halo());
        }
    }

    if (params.respect_blockages) {
        for (const auto& blk : design.blockages) {
            if (blk.type == BlockageType::Placement || blk.type == BlockageType::Halo) {
                if (!blk.rect.empty()) {
                    obstacles.push_back(blk.rect);
                }
            }
        }
    }

    // Collect fence regions if active
    struct FenceBox {
        ObjId region_id = INVALID_ID;
        RectI box;
    };
    std::vector<FenceBox> fence_boxes;
    if (params.respect_regions) {
        for (const auto& reg : design.regions) {
            if (!reg.is_fence) continue;
            for (const auto& b : reg.boxes) {
                if (!b.empty()) {
                    fence_boxes.push_back({reg.id, b});
                }
            }
        }
    }

    RectI clip_area = design.core_area;
    if (clip_area.empty()) {
        clip_area = design.die_area;
    }

    std::vector<int> row_order(design.rows.size());
    std::iota(row_order.begin(), row_order.end(), 0);
    std::sort(row_order.begin(), row_order.end(), [&](int a, int b) {
        if (design.rows[a].y0 != design.rows[b].y0) return design.rows[a].y0 < design.rows[b].y0;
        return design.rows[a].x0 < design.rows[b].x0;
    });

    std::vector<Subrow> subrows;
    row_refs.clear();
    row_refs.reserve(row_order.size());

    for (int ridx : row_order) {
        const Row& row = design.rows[static_cast<size_t>(ridx)];
        if (row.num_sites <= 0 || row.site_width <= 0 || row.site_height <= 0) continue;

        DBU rx0 = row.x0;
        DBU rx1 = row.x1();
        if (!clip_area.empty()) {
            if (row.y0 < clip_area.y0 || row.y1() > clip_area.y1) {
                continue;
            }
            rx0 = std::max(rx0, clip_area.x0);
            rx1 = std::min(rx1, clip_area.x1);
        }
        if (rx1 <= rx0) continue;

        std::vector<Interval> free_list{{rx0, rx1}};
        for (const auto& ob : obstacles) {
            if (ob.y0 < row.y1() && ob.y1 > row.y0 && ob.x0 < rx1 && ob.x1 > rx0) {
                free_list = subtract_interval(free_list, ob.x0, ob.x1);
                if (free_list.empty()) break;
            }
        }

        // If fence regions exist, split free intervals at fence boundaries so every subrow
        // belongs cleanly to either a single fence region or unrestricted space.
        std::vector<std::pair<Interval, ObjId>> tagged;
        if (fence_boxes.empty()) {
            tagged.reserve(free_list.size());
            for (const auto& iv : free_list) tagged.push_back({iv, INVALID_ID});
        } else {
            for (const auto& iv : free_list) {
                std::vector<Interval> rem{iv};
                for (const auto& fb : fence_boxes) {
                    if (fb.box.y0 < row.y1() && fb.box.y1 > row.y0) {
                        const DBU fx0 = std::max(iv.x0, fb.box.x0);
                        const DBU fx1 = std::min(iv.x1, fb.box.x1);
                        if (fx1 > fx0) {
                            tagged.push_back({{fx0, fx1}, fb.region_id});
                            rem = subtract_interval(rem, fx0, fx1);
                        }
                    }
                }
                for (const auto& rseg : rem) {
                    tagged.push_back({rseg, INVALID_ID});
                }
            }
            std::sort(tagged.begin(), tagged.end(), [](const auto& a, const auto& b) {
                return a.first.x0 < b.first.x0;
            });
        }

        RowRef ref;
        ref.row_idx = ridx;
        ref.y0 = row.y0;
        for (const auto& item : tagged) {
            const DBU sx0 = snap_up_to_site(item.first.x0, row.x0, row.site_width);
            const DBU sx1 = snap_down_to_site(item.first.x1, row.x0, row.site_width);
            if (sx1 <= sx0) continue;

            Subrow sr;
            sr.row_idx = ridx;
            sr.row_x0 = row.x0;
            sr.x0 = sx0;
            sr.x1 = sx1;
            sr.y0 = row.y0;
            sr.y1 = row.y1();
            sr.site_width = row.site_width;
            sr.orient = row.orient;
            sr.used_w = 0;
            sr.fence_region = item.second;
            sr.free_intervals.push_back({sx0, sx1});
            ref.subrow_indices.push_back(subrows.size());
            subrows.push_back(std::move(sr));
        }
        if (!ref.subrow_indices.empty()) {
            row_refs.push_back(std::move(ref));
        }
    }

    return subrows;
}

int find_nearest_row_ref(const std::vector<RowRef>& row_refs, DBU target_y) {
    if (row_refs.empty()) return -1;
    auto it = std::lower_bound(row_refs.begin(), row_refs.end(), target_y,
                               [](const RowRef& r, DBU y) { return r.y0 < y; });
    if (it == row_refs.end()) return static_cast<int>(row_refs.size()) - 1;
    if (it == row_refs.begin()) return 0;
    const auto prev = it - 1;
    if (std::abs(it->y0 - target_y) < std::abs(prev->y0 - target_y)) {
        return static_cast<int>(it - row_refs.begin());
    }
    return static_cast<int>(prev - row_refs.begin());
}

void consume_free_interval(Subrow& sr, size_t iv_idx, DBU px, DBU pw) {
    const Interval seg = sr.free_intervals[iv_idx];
    const DBU lx0 = seg.x0;
    const DBU lx1 = px;
    const DBU rx0 = px + pw;
    const DBU rx1 = seg.x1;
    if (lx1 > lx0 && rx1 > rx0) {
        sr.free_intervals[iv_idx] = {lx0, lx1};
        sr.free_intervals.insert(sr.free_intervals.begin() + static_cast<std::ptrdiff_t>(iv_idx + 1), {rx0, rx1});
    } else if (lx1 > lx0) {
        sr.free_intervals[iv_idx] = {lx0, lx1};
    } else if (rx1 > rx0) {
        sr.free_intervals[iv_idx] = {rx0, rx1};
    } else {
        sr.free_intervals.erase(sr.free_intervals.begin() + static_cast<std::ptrdiff_t>(iv_idx));
    }
    sr.used_w += pw;
}

bool evaluate_abacus_trial(const Subrow& sr, DBU orig_x, DBU orig_y, DBU eff_w, double& out_delta_cost) {
    if (sr.remaining() < eff_w) return false;
    const double cell_rel = static_cast<double>(orig_x - sr.x0);
    ClusterHeader cur;
    cur.e = 1.0;
    cur.q = cell_rel;
    cur.s = cell_rel * cell_rel;
    cur.w = eff_w;
    cur.x = snap_cluster_x(cell_rel, eff_w, sr.x0, sr.x1, sr.row_x0, sr.site_width);

    double old_cost = 0.0;
    int idx = static_cast<int>(sr.clusters.size()) - 1;
    while (idx >= 0) {
        const AbacusCluster& prev = sr.clusters[static_cast<size_t>(idx)];
        if (prev.x + prev.w <= cur.x) {
            break;
        }
        old_cost += cluster_cost(prev.e, prev.q, prev.s, prev.x, sr.x0);
        ClusterHeader ph{prev.e, prev.q, prev.s, prev.w, prev.x};
        cur = merge_headers(ph, cur);
        cur.x = snap_cluster_x(cur.q / cur.e, cur.w, sr.x0, sr.x1, sr.row_x0, sr.site_width);
        --idx;
    }

    const double new_cost = cluster_cost(cur.e, cur.q, cur.s, cur.x, sr.x0);
    const double dy = static_cast<double>(sr.y0 - orig_y);
    out_delta_cost = (new_cost - old_cost) + dy * dy;
    return true;
}

void commit_abacus_cell(Subrow& sr, ObjId inst_id, DBU orig_x, DBU eff_w) {
    const double cell_rel = static_cast<double>(orig_x - sr.x0);
    AbacusCluster c;
    c.e = 1.0;
    c.q = cell_rel;
    c.s = cell_rel * cell_rel;
    c.w = eff_w;
    c.x = snap_cluster_x(cell_rel, eff_w, sr.x0, sr.x1, sr.row_x0, sr.site_width);
    c.cells.push_back(inst_id);

    sr.clusters.push_back(std::move(c));
    while (sr.clusters.size() >= 2) {
        const size_t n = sr.clusters.size();
        AbacusCluster& prev = sr.clusters[n - 2];
        AbacusCluster& back = sr.clusters[n - 1];
        if (prev.x + prev.w > back.x) {
            merge_clusters_inplace(prev, back);
            sr.clusters.pop_back();
            AbacusCluster& merged = sr.clusters.back();
            merged.x = snap_cluster_x(merged.q / merged.e, merged.w, sr.x0, sr.x1, sr.row_x0, sr.site_width);
        } else {
            break;
        }
    }
    sr.used_w += eff_w;
}

void run_greedy_row(Design& design,
                    const LegalizeParams& params,
                    const std::vector<ObjId>& movable_ids,
                    const std::vector<PointI>& orig_pos,
                    std::vector<Subrow>& subrows,
                    const std::vector<RowRef>& row_refs,
                    std::vector<std::string>& unplaced_names) {
    std::vector<size_t> order(movable_ids.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const Instance& ia = design.instances[movable_ids[a]];
        const Instance& ib = design.instances[movable_ids[b]];
        if (orig_pos[a].x != orig_pos[b].x) return orig_pos[a].x < orig_pos[b].x;
        if (ia.width != ib.width) return ia.width > ib.width;
        return ia.id < ib.id;
    });

    const int num_rows = static_cast<int>(row_refs.size());
    const int win = std::max(1, params.search_row_window);

    auto search_subrows = [&](size_t m_idx, int r_lo, int r_hi,
                              size_t& best_sr, size_t& best_iv, DBU& best_x, DBU& best_cost) -> bool {
        const ObjId id = movable_ids[m_idx];
        const Instance& inst = design.instances[id];
        const DBU tx = orig_pos[m_idx].x;
        const DBU ty = orig_pos[m_idx].y;
        bool found = false;
        best_cost = std::numeric_limits<DBU>::max();

        for (int r = r_lo; r <= r_hi; ++r) {
            const RowRef& ref = row_refs[static_cast<size_t>(r)];
            const DBU dy = std::abs(ref.y0 - ty);
            if (found && dy >= best_cost) continue;

            for (size_t sri : ref.subrow_indices) {
                const Subrow& sr = subrows[sri];
                if (!subrow_allowed_for_cell(sr, inst, design, params.respect_regions)) continue;
                const DBU eff_w = effective_width(inst.width, sr.site_width);
                if (inst.height > (sr.y1 - sr.y0)) continue;
                if (sr.remaining() < eff_w) continue;

                for (size_t ii = 0; ii < sr.free_intervals.size(); ++ii) {
                    const Interval& iv = sr.free_intervals[ii];
                    const DBU lo = snap_up_to_site(iv.x0, sr.row_x0, sr.site_width);
                    const DBU hi = snap_down_to_site(iv.x1 - eff_w, sr.row_x0, sr.site_width);
                    if (hi < lo) continue;
                    const DBU px = std::clamp(snap_nearest_to_site(tx, sr.row_x0, sr.site_width), lo, hi);
                    const DBU cost = std::abs(px - tx) + dy;
                    if (!found || cost < best_cost) {
                        found = true;
                        best_cost = cost;
                        best_sr = sri;
                        best_iv = ii;
                        best_x = px;
                    }
                }
            }
        }
        return found;
    };

    for (size_t m_idx : order) {
        const ObjId id = movable_ids[m_idx];
        Instance& inst = design.instances[id];
        if (num_rows == 0) {
            inst.status = PlaceStatus::Unplaced;
            unplaced_names.push_back(inst.name);
            continue;
        }
        const int r0 = find_nearest_row_ref(row_refs, orig_pos[m_idx].y);
        const int lo = std::max(0, r0 - win);
        const int hi = std::min(num_rows - 1, r0 + win);

        size_t best_sr = 0;
        size_t best_iv = 0;
        DBU best_x = 0;
        DBU best_cost = 0;
        bool placed = search_subrows(m_idx, lo, hi, best_sr, best_iv, best_x, best_cost);
        if (!placed && (lo > 0 || hi < num_rows - 1)) {
            placed = search_subrows(m_idx, 0, num_rows - 1, best_sr, best_iv, best_x, best_cost);
        }

        if (placed) {
            Subrow& sr = subrows[best_sr];
            const DBU eff_w = effective_width(inst.width, sr.site_width);
            consume_free_interval(sr, best_iv, best_x, eff_w);
            inst.x = best_x;
            inst.y = sr.y0;
            inst.orient = sr.orient;
            inst.status = PlaceStatus::Placed;
        } else {
            // Do NOT hide, drop, or shrink — leave unplaced explicitly.
            inst.status = PlaceStatus::Unplaced;
            unplaced_names.push_back(inst.name);
        }
    }
}

void run_abacus(Design& design,
                const LegalizeParams& params,
                const std::vector<ObjId>& movable_ids,
                const std::vector<PointI>& orig_pos,
                std::vector<Subrow>& subrows,
                const std::vector<RowRef>& row_refs,
                std::vector<std::string>& unplaced_names) {
    std::vector<size_t> order(movable_ids.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const Instance& ia = design.instances[movable_ids[a]];
        const Instance& ib = design.instances[movable_ids[b]];
        if (orig_pos[a].x != orig_pos[b].x) return orig_pos[a].x < orig_pos[b].x;
        if (ia.width != ib.width) return ia.width > ib.width;
        return ia.id < ib.id;
    });

    std::unordered_map<ObjId, DBU> orig_x_map;
    orig_x_map.reserve(movable_ids.size());
    for (size_t i = 0; i < movable_ids.size(); ++i) {
        orig_x_map[movable_ids[i]] = orig_pos[i].x;
    }

    const int num_rows = static_cast<int>(row_refs.size());
    const int win = std::max(1, params.search_row_window);

    auto search_range = [&](size_t m_idx, int r_lo, int r_hi,
                            size_t& best_sr, double& best_cost) -> bool {
        const ObjId id = movable_ids[m_idx];
        const Instance& inst = design.instances[id];
        const DBU ox = orig_pos[m_idx].x;
        const DBU oy = orig_pos[m_idx].y;
        bool found = false;
        best_cost = std::numeric_limits<double>::infinity();

        for (int r = r_lo; r <= r_hi; ++r) {
            const RowRef& ref = row_refs[static_cast<size_t>(r)];
            const double dy = static_cast<double>(ref.y0 - oy);
            if (found && dy * dy > best_cost) continue;

            for (size_t sri : ref.subrow_indices) {
                const Subrow& sr = subrows[sri];
                if (!subrow_allowed_for_cell(sr, inst, design, params.respect_regions)) continue;
                if (inst.height > (sr.y1 - sr.y0)) continue;
                const DBU eff_w = effective_width(inst.width, sr.site_width);
                double delta_cost = 0.0;
                if (evaluate_abacus_trial(sr, ox, oy, eff_w, delta_cost)) {
                    if (!found || delta_cost < best_cost) {
                        found = true;
                        best_cost = delta_cost;
                        best_sr = sri;
                    }
                }
            }
        }
        return found;
    };

    for (size_t m_idx : order) {
        const ObjId id = movable_ids[m_idx];
        Instance& inst = design.instances[id];
        if (num_rows == 0) {
            inst.status = PlaceStatus::Unplaced;
            unplaced_names.push_back(inst.name);
            continue;
        }
        const int r0 = find_nearest_row_ref(row_refs, orig_pos[m_idx].y);
        const int lo = std::max(0, r0 - win);
        const int hi = std::min(num_rows - 1, r0 + win);

        size_t best_sr = 0;
        double best_cost = 0.0;
        bool placed = search_range(m_idx, lo, hi, best_sr, best_cost);
        if (!placed && (lo > 0 || hi < num_rows - 1)) {
            placed = search_range(m_idx, 0, num_rows - 1, best_sr, best_cost);
        }

        if (placed) {
            Subrow& sr = subrows[best_sr];
            const DBU eff_w = effective_width(inst.width, sr.site_width);
            commit_abacus_cell(sr, id, orig_pos[m_idx].x, eff_w);
        } else {
            inst.status = PlaceStatus::Unplaced;
            unplaced_names.push_back(inst.name);
        }
    }

    // Write back final legalized positions from every committed cluster chain.
    for (const auto& sr : subrows) {
        for (const auto& cl : sr.clusters) {
            DBU cur_x = cl.x;
            for (ObjId cid : cl.cells) {
                Instance& inst = design.instances[cid];
                inst.x = cur_x;
                inst.y = sr.y0;
                inst.orient = sr.orient;
                inst.status = PlaceStatus::Placed;
                cur_x += effective_width(inst.width, sr.site_width);
            }
        }
    }
}

} // namespace

LegalizeResult audit_legality(const Design& design, bool check_blockages, bool check_macros) {
    const auto t0 = std::chrono::steady_clock::now();
    LegalizeResult res;
    res.algo_name = "Audit";

    if (design.instances.empty()) {
        res.ok = true;
        res.message = "Design has no instances.";
        const auto t1 = std::chrono::steady_clock::now();
        res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    }

    // Sort row indices by y0 for fast row lookup.
    std::vector<size_t> row_order(design.rows.size());
    std::iota(row_order.begin(), row_order.end(), 0);
    std::sort(row_order.begin(), row_order.end(), [&](size_t a, size_t b) {
        if (design.rows[a].y0 != design.rows[b].y0) return design.rows[a].y0 < design.rows[b].y0;
        return design.rows[a].x0 < design.rows[b].x0;
    });

    RectI core = design.core_area.empty() ? design.die_area : design.core_area;
    RectI grid_bounds = core;
    if (!design.die_area.empty()) grid_bounds.unite(design.die_area);

    std::vector<RectI> inst_boxes(design.instances.size());
    std::vector<uint8_t> inst_active(design.instances.size(), 0);
    for (size_t i = 0; i < design.instances.size(); ++i) {
        const Instance& inst = design.instances[i];
        if (inst.status == PlaceStatus::Unplaced) {
            ++res.unplaced_cells;
            res.unplaced_names.push_back(inst.name);
            continue;
        }
        RectI b = inst.bbox();
        inst_boxes[i] = b;
        inst_active[i] = 1;
        if (grid_bounds.empty()) grid_bounds = b;
        else grid_bounds.unite(b);

        if (!inst.is_fixed()) {
            if (!core.empty() && !core.contains(b)) {
                ++res.out_of_bounds;
            }
            if (!inst.is_macro) {
                // Find row matching inst.y
                auto it = std::lower_bound(row_order.begin(), row_order.end(), inst.y,
                                           [&](size_t ridx, DBU y) { return design.rows[ridx].y0 < y; });
                const Row* matched_row = nullptr;
                while (it != row_order.end() && design.rows[*it].y0 == inst.y) {
                    const Row& cand = design.rows[*it];
                    if (b.x0 >= cand.x0 && b.x1 <= cand.x1()) {
                        matched_row = &cand;
                        break;
                    }
                    ++it;
                }
                if (!matched_row) {
                    ++res.row_misaligned;
                } else {
                    if (matched_row->site_width > 0 &&
                        ((inst.x - matched_row->x0) % matched_row->site_width) != 0) {
                        ++res.site_misaligned;
                    }
                    if (inst.orient != matched_row->orient) {
                        ++res.orient_violations;
                    }
                }
            }
        } else {
            if (!design.die_area.empty() && !design.die_area.contains(b)) {
                ++res.out_of_bounds;
            }
        }
    }

    // O(N) spatial overlap detection using SpatialGrid.
    if (grid_bounds.empty()) {
        grid_bounds = RectI{0, 0, 1, 1};
    }
    const int grid_dim = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(design.instances.size()))), 16, 128);
    SpatialGrid inst_grid;
    // Give unplaced instances empty rects so SpatialGrid ignores them safely.
    std::vector<RectI> grid_rects(design.instances.size(), RectI{0, 0, 0, 0});
    for (size_t i = 0; i < design.instances.size(); ++i) {
        if (inst_active[i]) grid_rects[i] = inst_boxes[i];
    }
    inst_grid.build(grid_bounds, grid_dim, grid_dim, grid_rects);

    std::vector<ObjId> candidates;
    std::vector<uint32_t> seen_stamp(design.instances.size(), 0);
    uint32_t stamp = 0;
    for (size_t i = 0; i < design.instances.size(); ++i) {
        if (!inst_active[i]) continue;
        const Instance& ia = design.instances[i];
        candidates.clear();
        inst_grid.query(inst_boxes[i], candidates);
        if (++stamp == 0) {
            std::fill(seen_stamp.begin(), seen_stamp.end(), 0);
            stamp = 1;
        }
        for (ObjId jid : candidates) {
            if (jid >= design.instances.size() || jid <= static_cast<ObjId>(i)) continue;
            if (seen_stamp[jid] == stamp) continue;
            seen_stamp[jid] = stamp;
            if (!inst_active[jid]) continue;
            const Instance& ib = design.instances[jid];
            if (ia.is_fixed() && ib.is_fixed()) continue;
            if (inst_boxes[i].intersects_strict(inst_boxes[jid])) {
                ++res.overlap_count;
            }
        }
    }

    // Blockage and macro halo collisions using SpatialGrid.
    if (check_blockages || check_macros) {
        std::vector<RectI> obs_rects;
        if (check_blockages) {
            for (const auto& blk : design.blockages) {
                if (blk.type == BlockageType::Placement || blk.type == BlockageType::Halo) {
                    if (!blk.rect.empty()) obs_rects.push_back(blk.rect);
                }
            }
        }
        std::vector<ObjId> obs_macro_inst;
        obs_macro_inst.assign(obs_rects.size(), INVALID_ID);
        if (check_macros) {
            MacroHaloMap macro_halos = build_macro_halos(design);
            for (const auto& inst : design.instances) {
                if (!inst.is_macro || inst.status == PlaceStatus::Unplaced) continue;
                auto it = macro_halos.by_inst.find(inst.id);
                RectI hr = (it != macro_halos.by_inst.end()) ? it->second : inst.bbox_with_halo();
                if (!hr.empty()) {
                    obs_rects.push_back(hr);
                    obs_macro_inst.push_back(inst.id);
                }
            }
        }

        if (!obs_rects.empty()) {
            const int odim = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(obs_rects.size()))), 8, 64);
            RectI obs_bounds = grid_bounds;
            for (const auto& r : obs_rects) obs_bounds.unite(r);
            SpatialGrid obs_grid;
            obs_grid.build(obs_bounds, odim, odim, obs_rects);

            std::vector<ObjId> obs_cands;
            std::vector<uint32_t> obs_seen(obs_rects.size(), 0);
            uint32_t ostamp = 0;
            for (size_t i = 0; i < design.instances.size(); ++i) {
                if (!inst_active[i]) continue;
                const Instance& inst = design.instances[i];
                if (inst.is_fixed()) continue;
                obs_cands.clear();
                obs_grid.query(inst_boxes[i], obs_cands);
                if (++ostamp == 0) {
                    std::fill(obs_seen.begin(), obs_seen.end(), 0);
                    ostamp = 1;
                }
                for (ObjId oid : obs_cands) {
                    if (oid >= obs_rects.size() || obs_seen[oid] == ostamp) continue;
                    obs_seen[oid] = ostamp;
                    if (obs_macro_inst[oid] == inst.id) continue;
                    if (inst_boxes[i].intersects_strict(obs_rects[oid])) {
                        ++res.blockage_violations;
                    }
                }
            }
        }
    }

    res.ok = (res.overlap_count == 0 &&
              res.unplaced_cells == 0 &&
              res.row_misaligned == 0 &&
              res.site_misaligned == 0 &&
              res.out_of_bounds == 0 &&
              res.blockage_violations == 0 &&
              res.orient_violations == 0);

    std::ostringstream oss;
    if (res.ok) {
        oss << "Legal placement verified (0 violations).";
    } else {
        oss << "Illegal placement: overlaps=" << res.overlap_count
            << ", unplaced=" << res.unplaced_cells
            << ", row_misaligned=" << res.row_misaligned
            << ", site_misaligned=" << res.site_misaligned
            << ", oob=" << res.out_of_bounds
            << ", blockage=" << res.blockage_violations
            << ", orient=" << res.orient_violations << ".";
    }
    res.message = oss.str();

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

LegalizeResult run_legalization(Design& design, const LegalizeParams& params) {
    const auto t0 = std::chrono::steady_clock::now();
    const double hpwl_before_um = design.tech.dbu_to_um(design.compute_hpwl(false));

    std::vector<ObjId> movable_ids;
    std::vector<PointI> orig_pos;
    movable_ids.reserve(design.instances.size());
    orig_pos.reserve(design.instances.size());

    for (const auto& inst : design.instances) {
        if (!inst.is_fixed() && !inst.is_macro) {
            movable_ids.push_back(inst.id);
            orig_pos.push_back({inst.x, inst.y});
        }
    }

    MacroHaloMap macro_halos = build_macro_halos(design);
    std::vector<RowRef> row_refs;
    std::vector<Subrow> subrows = build_subrows(design, params, macro_halos, row_refs);

    std::vector<std::string> unplaced_names;
    const std::string algo_name = (params.algo == LegalizeAlgo::GreedyRow) ? "GreedyRow" : "Abacus";
    if (params.algo == LegalizeAlgo::GreedyRow) {
        run_greedy_row(design, params, movable_ids, orig_pos, subrows, row_refs, unplaced_names);
    } else {
        run_abacus(design, params, movable_ids, orig_pos, subrows, row_refs, unplaced_names);
    }

    // Displacement metrics over placed movable cells.
    double total_disp_um = 0.0;
    double max_disp_um = 0.0;
    size_t placed_count = 0;
    for (size_t i = 0; i < movable_ids.size(); ++i) {
        const Instance& inst = design.instances[movable_ids[i]];
        if (inst.status == PlaceStatus::Unplaced) continue;
        const double dx = design.tech.dbu_to_um(std::abs(inst.x - orig_pos[i].x));
        const double dy = design.tech.dbu_to_um(std::abs(inst.y - orig_pos[i].y));
        const double d = dx + dy;
        total_disp_um += d;
        max_disp_um = std::max(max_disp_um, d);
        ++placed_count;
    }

    LegalizeResult res = audit_legality(design, params.respect_blockages, params.respect_macros);
    res.algo_name = algo_name;
    res.hpwl_before_um = hpwl_before_um;
    res.hpwl_after_um = design.tech.dbu_to_um(design.compute_hpwl(false));
    res.total_disp_um = total_disp_um;
    res.avg_disp_um = placed_count > 0 ? total_disp_um / static_cast<double>(placed_count) : 0.0;
    res.max_disp_um = max_disp_um;

    if (!unplaced_names.empty() && res.unplaced_names.empty()) {
        res.unplaced_names = unplaced_names;
        res.unplaced_cells = unplaced_names.size();
        res.ok = false;
    }

    std::ostringstream oss;
    if (res.ok) {
        oss << algo_name << " legalization succeeded: " << placed_count << " cells placed, "
            << "avg_disp=" << res.avg_disp_um << " um, max_disp=" << res.max_disp_um << " um, "
            << "0 violations.";
    } else {
        oss << algo_name << " legalization INFEASIBLE/ILLEGAL: placed=" << placed_count
            << ", unplaced=" << res.unplaced_cells
            << ", overlaps=" << res.overlap_count
            << ", row_misaligned=" << res.row_misaligned
            << ", site_misaligned=" << res.site_misaligned
            << ", oob=" << res.out_of_bounds
            << ", blockage=" << res.blockage_violations
            << ", orient=" << res.orient_violations << ".";
    }
    res.message = oss.str();

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace edastudio
