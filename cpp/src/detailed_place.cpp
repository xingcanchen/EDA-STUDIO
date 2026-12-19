#include "edastudio/detailed_place.hpp"
#include "edastudio/legalization.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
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

constexpr size_t MAX_TRACE_SAMPLES = 200;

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

inline DBU eff_width(const Instance& inst, DBU sw) {
    if (sw <= 0) return inst.width;
    if (inst.width <= 0) return 0;
    return ceil_div(inst.width, sw) * sw;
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

inline bool is_signal_net(const Net& net) {
    return net.use != NetUse::Clock && net.use != NetUse::Power && net.use != NetUse::Ground;
}

struct SubrowSlotView {
    int row_idx = -1;
    int row_rank = -1; // index into row_groups
    DBU row_x0 = 0;
    DBU x0 = 0;
    DBU x1 = 0;
    DBU y0 = 0;
    DBU y1 = 0;
    DBU site_width = 1;
    Orient orient = Orient::N;
    std::vector<ObjId> cells; // kept sorted by inst.x ascending
};

struct RowGroup {
    DBU y0 = 0;
    std::vector<int> subrow_ids;
};

struct DPlaceContext {
    Design& design;
    std::vector<SubrowSlotView> subrows;
    std::vector<RowGroup> row_groups;
    std::vector<int> inst_to_sr;
    std::vector<std::vector<ObjId>> inst_nets;
    std::vector<uint32_t> net_stamp;
    uint32_t cur_stamp = 0;
    std::vector<ObjId> net_scratch;
    std::vector<MoveTrace> traces;
    size_t rejected_illegal = 0;

    explicit DPlaceContext(Design& d)
        : design(d),
          inst_to_sr(d.instances.size(), -1),
          inst_nets(d.instances.size()),
          net_stamp(d.nets.size(), 0) {
        build_connectivity();
        build_subrow_view();
    }

    void build_connectivity() {
        std::vector<uint32_t> local_stamp(design.nets.size(), 0);
        uint32_t s = 0;
        for (const auto& inst : design.instances) {
            if (++s == 0) {
                std::fill(local_stamp.begin(), local_stamp.end(), 0);
                s = 1;
            }
            auto& vec = inst_nets[inst.id];
            for (ObjId pid : inst.pin_ids) {
                if (pid >= design.pins.size()) continue;
                const ObjId nid = design.pins[pid].net_id;
                if (nid == INVALID_ID || nid >= design.nets.size()) continue;
                if (!is_signal_net(design.nets[nid])) continue;
                if (local_stamp[nid] == s) continue;
                local_stamp[nid] = s;
                vec.push_back(nid);
            }
        }
    }

    void build_subrow_view() {
        std::unordered_map<ObjId, const MacroSpec*> spec_map;
        for (const auto& ms : design.macros) {
            if (ms.inst_id != INVALID_ID) spec_map[ms.inst_id] = &ms;
        }
        std::vector<RectI> obstacles;
        for (const auto& inst : design.instances) {
            if (inst.is_fixed() || (inst.is_macro && inst.status != PlaceStatus::Unplaced)) {
                RectI r = inst.bbox_with_halo();
                if (inst.is_macro) {
                    auto it = spec_map.find(inst.id);
                    if (it != spec_map.end()) {
                        RectI b = inst.bbox();
                        r.unite({b.x0 - it->second->halo_left, b.y0 - it->second->halo_bottom,
                                 b.x1 + it->second->halo_right, b.y1 + it->second->halo_top});
                    }
                }
                obstacles.push_back(r);
            }
        }
        for (const auto& blk : design.blockages) {
            if ((blk.type == BlockageType::Placement || blk.type == BlockageType::Halo) && !blk.rect.empty()) {
                obstacles.push_back(blk.rect);
            }
        }

        RectI clip = design.core_area.empty() ? design.die_area : design.core_area;
        std::vector<int> row_order(design.rows.size());
        std::iota(row_order.begin(), row_order.end(), 0);
        std::sort(row_order.begin(), row_order.end(), [&](int a, int b) {
            if (design.rows[a].y0 != design.rows[b].y0) return design.rows[a].y0 < design.rows[b].y0;
            return design.rows[a].x0 < design.rows[b].x0;
        });

        for (int ridx : row_order) {
            const Row& row = design.rows[static_cast<size_t>(ridx)];
            if (row.num_sites <= 0 || row.site_width <= 0 || row.site_height <= 0) continue;
            DBU rx0 = row.x0;
            DBU rx1 = row.x1();
            if (!clip.empty()) {
                if (row.y0 < clip.y0 || row.y1() > clip.y1) continue;
                rx0 = std::max(rx0, clip.x0);
                rx1 = std::min(rx1, clip.x1);
            }
            if (rx1 <= rx0) continue;

            std::vector<Interval> free_list{{rx0, rx1}};
            for (const auto& ob : obstacles) {
                if (ob.y0 < row.y1() && ob.y1 > row.y0 && ob.x0 < rx1 && ob.x1 > rx0) {
                    free_list = subtract_interval(free_list, ob.x0, ob.x1);
                    if (free_list.empty()) break;
                }
            }

            int rank = -1;
            if (row_groups.empty() || row_groups.back().y0 != row.y0) {
                rank = static_cast<int>(row_groups.size());
                RowGroup g;
                g.y0 = row.y0;
                row_groups.push_back(std::move(g));
            } else {
                rank = static_cast<int>(row_groups.size()) - 1;
            }

            for (const auto& iv : free_list) {
                const DBU sx0 = snap_up_to_site(iv.x0, row.x0, row.site_width);
                const DBU sx1 = snap_down_to_site(iv.x1, row.x0, row.site_width);
                if (sx1 <= sx0) continue;
                SubrowSlotView sv;
                sv.row_idx = ridx;
                sv.row_rank = rank;
                sv.row_x0 = row.x0;
                sv.x0 = sx0;
                sv.x1 = sx1;
                sv.y0 = row.y0;
                sv.y1 = row.y1();
                sv.site_width = row.site_width;
                sv.orient = row.orient;
                const int sid = static_cast<int>(subrows.size());
                row_groups[static_cast<size_t>(rank)].subrow_ids.push_back(sid);
                subrows.push_back(std::move(sv));
            }
        }

        // Map placed movable std cells into their containing subrow.
        for (const auto& inst : design.instances) {
            if (inst.is_fixed() || inst.is_macro || inst.status != PlaceStatus::Placed) continue;
            auto it = std::lower_bound(row_groups.begin(), row_groups.end(), inst.y,
                                       [](const RowGroup& g, DBU y) { return g.y0 < y; });
            if (it == row_groups.end() || it->y0 != inst.y) continue;
            for (int sid : it->subrow_ids) {
                SubrowSlotView& sr = subrows[static_cast<size_t>(sid)];
                if (inst.x >= sr.x0 && inst.x + inst.width <= sr.x1) {
                    if (sr.site_width <= 0 || ((inst.x - sr.row_x0) % sr.site_width) == 0) {
                        sr.cells.push_back(inst.id);
                        inst_to_sr[inst.id] = sid;
                    }
                    break;
                }
            }
        }

        for (auto& sr : subrows) {
            std::sort(sr.cells.begin(), sr.cells.end(), [&](ObjId a, ObjId b) {
                return design.instances[a].x < design.instances[b].x;
            });
            // Guard against pre-existing overlaps in dirty inputs: skip subrows that contain overlap.
            for (size_t i = 1; i < sr.cells.size(); ++i) {
                const Instance& prev = design.instances[sr.cells[i - 1]];
                const Instance& cur = design.instances[sr.cells[i]];
                if (prev.x + prev.width > cur.x) {
                    // Mark overlapping cells out of optimization to avoid corrupting state.
                    for (ObjId cid : sr.cells) inst_to_sr[cid] = -1;
                    sr.cells.clear();
                    break;
                }
            }
        }
    }

    inline PointI fast_pin_pos(ObjId pid) const {
        const Pin& pin = design.pins[pid];
        if (pin.inst_id != INVALID_ID && pin.inst_id < design.instances.size()) {
            const Instance& inst = design.instances[pin.inst_id];
            return transform_point(pin.offset, inst.width, inst.height, inst.orient, {inst.x, inst.y});
        }
        if (pin.port_id != INVALID_ID && pin.port_id < design.ports.size()) {
            const Port& port = design.ports[pin.port_id];
            return PointI{port.x, port.y};
        }
        return PointI{0, 0};
    }

    DBU net_hpwl(ObjId nid) const {
        const Net& net = design.nets[nid];
        if (net.pin_ids.size() < 2) return 0;
        DBU minx = std::numeric_limits<DBU>::max();
        DBU maxx = std::numeric_limits<DBU>::lowest();
        DBU miny = minx;
        DBU maxy = maxx;
        bool any = false;
        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const PointI p = fast_pin_pos(pid);
            minx = std::min(minx, p.x);
            maxx = std::max(maxx, p.x);
            miny = std::min(miny, p.y);
            maxy = std::max(maxy, p.y);
            any = true;
        }
        return any ? (maxx - minx) + (maxy - miny) : 0;
    }

    void gather_nets(const ObjId* ids, size_t count) {
        net_scratch.clear();
        if (++cur_stamp == 0) {
            std::fill(net_stamp.begin(), net_stamp.end(), 0);
            cur_stamp = 1;
        }
        for (size_t i = 0; i < count; ++i) {
            const ObjId id = ids[i];
            for (ObjId nid : inst_nets[id]) {
                if (net_stamp[nid] != cur_stamp) {
                    net_stamp[nid] = cur_stamp;
                    net_scratch.push_back(nid);
                }
            }
        }
    }

    DBU sum_scratch_hpwl() const {
        DBU total = 0;
        for (ObjId nid : net_scratch) {
            total += net_hpwl(nid);
        }
        return total;
    }

    bool fence_ok(ObjId inst_id, DBU x, DBU y, DBU w, DBU h) const {
        const Instance& inst = design.instances[inst_id];
        if (inst.region_id == INVALID_ID || inst.region_id >= design.regions.size()) return true;
        const Region& reg = design.regions[inst.region_id];
        if (!reg.is_fence || reg.boxes.empty()) return true;
        const RectI r{x, y, x + w, y + h};
        for (const auto& b : reg.boxes) {
            if (b.contains(r)) return true;
        }
        return false;
    }

    bool compute_optimal_region(ObjId inst_id, DBU& opt_x0, DBU& opt_x1, DBU& opt_y0, DBU& opt_y1) const {
        std::vector<DBU> xs;
        std::vector<DBU> ys;
        xs.reserve(inst_nets[inst_id].size() * 2);
        ys.reserve(inst_nets[inst_id].size() * 2);

        for (ObjId nid : inst_nets[inst_id]) {
            const Net& net = design.nets[nid];
            DBU minx = std::numeric_limits<DBU>::max();
            DBU maxx = std::numeric_limits<DBU>::lowest();
            DBU miny = minx;
            DBU maxy = maxx;
            int other_count = 0;
            for (ObjId pid : net.pin_ids) {
                if (pid >= design.pins.size()) continue;
                if (design.pins[pid].inst_id == inst_id) continue;
                const PointI p = fast_pin_pos(pid);
                minx = std::min(minx, p.x);
                maxx = std::max(maxx, p.x);
                miny = std::min(miny, p.y);
                maxy = std::max(maxy, p.y);
                ++other_count;
            }
            if (other_count > 0) {
                xs.push_back(minx);
                xs.push_back(maxx);
                ys.push_back(miny);
                ys.push_back(maxy);
            }
        }
        if (xs.empty()) return false;
        std::sort(xs.begin(), xs.end());
        std::sort(ys.begin(), ys.end());
        const size_t mx = xs.size() / 2;
        const size_t my = ys.size() / 2;
        opt_x0 = xs[mx > 0 ? mx - 1 : 0];
        opt_x1 = xs[mx];
        opt_y0 = ys[my > 0 ? my - 1 : 0];
        opt_y1 = ys[my];
        return true;
    }

    int find_index_in_sr(const SubrowSlotView& sr, ObjId inst_id) const {
        const DBU tx = design.instances[inst_id].x;
        auto it = std::lower_bound(sr.cells.begin(), sr.cells.end(), tx,
                                   [&](ObjId cid, DBU x) { return design.instances[cid].x < x; });
        while (it != sr.cells.end() && design.instances[*it].x == tx) {
            if (*it == inst_id) return static_cast<int>(it - sr.cells.begin());
            ++it;
        }
        for (size_t i = 0; i < sr.cells.size(); ++i) {
            if (sr.cells[i] == inst_id) return static_cast<int>(i);
        }
        return -1;
    }

    void record_trace(ObjId inst_id, PointI from, PointI to, DBU gain, const char* op) {
        if (traces.size() < MAX_TRACE_SAMPLES) {
            traces.push_back({inst_id, from, to, gain, op});
        }
    }

    // Strict check that placing inst_id at (x, sr) inside [left_lim, right_lim] is legal.
    bool check_slot_legal(ObjId inst_id, const SubrowSlotView& sr, DBU x, DBU left_lim, DBU right_lim) const {
        const Instance& inst = design.instances[inst_id];
        if (inst.height > (sr.y1 - sr.y0)) return false;
        if (sr.site_width > 0 && ((x - sr.row_x0) % sr.site_width) != 0) return false;
        const DBU ew = eff_width(inst, sr.site_width);
        if (x < left_lim || x + inst.width > right_lim || x + ew > right_lim) return false;
        if (x < sr.x0 || x + inst.width > sr.x1) return false;
        if (!fence_ok(inst_id, x, sr.y0, inst.width, inst.height)) return false;
        return true;
    }

    std::pair<DBU, DBU> cell_limits(const SubrowSlotView& sr, int idx) const {
        DBU l = sr.x0;
        if (idx > 0) {
            const Instance& left = design.instances[sr.cells[static_cast<size_t>(idx - 1)]];
            l = left.x + eff_width(left, sr.site_width);
        }
        DBU r = sr.x1;
        if (idx + 1 < static_cast<int>(sr.cells.size())) {
            const Instance& right = design.instances[sr.cells[static_cast<size_t>(idx + 1)]];
            r = right.x;
        }
        return {snap_up_to_site(l, sr.row_x0, sr.site_width), snap_down_to_site(r, sr.row_x0, sr.site_width)};
    }
};

size_t pass_whitespace_opt(DPlaceContext& ctx, const std::vector<ObjId>& movable) {
    size_t accepted = 0;
    for (ObjId cid : movable) {
        const int sid = ctx.inst_to_sr[cid];
        if (sid < 0) continue;
        const SubrowSlotView& sr = ctx.subrows[static_cast<size_t>(sid)];
        const int idx = ctx.find_index_in_sr(sr, cid);
        if (idx < 0) continue;

        const auto [left_lim, right_lim] = ctx.cell_limits(sr, idx);
        Instance& inst = ctx.design.instances[cid];
        const DBU ew = eff_width(inst, sr.site_width);
        const DBU max_x = snap_down_to_site(right_lim - ew, sr.row_x0, sr.site_width);
        if (max_x <= left_lim) continue;

        DBU opt_x0 = 0, opt_x1 = 0, opt_y0 = 0, opt_y1 = 0;
        if (!ctx.compute_optimal_region(cid, opt_x0, opt_x1, opt_y0, opt_y1)) continue;

        const DBU orig_x = inst.x;
        std::array<DBU, 3> cands{
            std::clamp(snap_nearest_to_site((opt_x0 + opt_x1) / 2, sr.row_x0, sr.site_width), left_lim, max_x),
            std::clamp(snap_nearest_to_site(opt_x0, sr.row_x0, sr.site_width), left_lim, max_x),
            std::clamp(snap_nearest_to_site(opt_x1, sr.row_x0, sr.site_width), left_lim, max_x)
        };

        ctx.gather_nets(&cid, 1);
        const DBU base_hpwl = ctx.sum_scratch_hpwl();
        DBU best_x = orig_x;
        DBU best_gain = 0;

        for (DBU nx : cands) {
            if (nx == orig_x) continue;
            if (!ctx.check_slot_legal(cid, sr, nx, left_lim, right_lim)) {
                ++ctx.rejected_illegal;
                continue;
            }
            inst.x = nx;
            const DBU new_hpwl = ctx.sum_scratch_hpwl();
            const DBU gain = base_hpwl - new_hpwl;
            if (gain > best_gain) {
                best_gain = gain;
                best_x = nx;
            }
        }
        inst.x = best_x;
        if (best_gain > 0) {
            ++accepted;
            ctx.record_trace(cid, {orig_x, sr.y0}, {best_x, sr.y0}, best_gain, "whitespace");
        }
    }
    return accepted;
}

size_t pass_window_reorder(DPlaceContext& ctx, int window_size) {
    size_t accepted = 0;
    const int wmax = std::clamp(window_size, 2, 5);

    for (auto& sr : ctx.subrows) {
        const int n = static_cast<int>(sr.cells.size());
        if (n < 2) continue;
        const int wlen = std::min(wmax, n);

        for (int start = 0; start + wlen <= n; ++start) {
            const DBU left_lim = (start == 0)
                                     ? snap_up_to_site(sr.x0, sr.row_x0, sr.site_width)
                                     : snap_up_to_site(
                                           ctx.design.instances[sr.cells[static_cast<size_t>(start - 1)]].x +
                                               eff_width(ctx.design.instances[sr.cells[static_cast<size_t>(start - 1)]],
                                                         sr.site_width),
                                           sr.row_x0, sr.site_width);
            const DBU right_lim = (start + wlen == n)
                                      ? snap_down_to_site(sr.x1, sr.row_x0, sr.site_width)
                                      : snap_down_to_site(
                                            ctx.design.instances[sr.cells[static_cast<size_t>(start + wlen)]].x,
                                            sr.row_x0, sr.site_width);

            std::array<ObjId, 5> orig_ids{};
            std::array<DBU, 5> orig_xs{};
            std::array<int, 5> perm{};
            DBU total_w = 0;
            for (int k = 0; k < wlen; ++k) {
                const ObjId cid = sr.cells[static_cast<size_t>(start + k)];
                orig_ids[static_cast<size_t>(k)] = cid;
                orig_xs[static_cast<size_t>(k)] = ctx.design.instances[cid].x;
                perm[static_cast<size_t>(k)] = k;
                total_w += eff_width(ctx.design.instances[cid], sr.site_width);
            }
            if (total_w > right_lim - left_lim) {
                ++ctx.rejected_illegal;
                continue;
            }

            const DBU raw_anchor = snap_nearest_to_site(orig_xs[0], sr.row_x0, sr.site_width);
            const DBU anchor = std::clamp(raw_anchor, left_lim, snap_down_to_site(right_lim - total_w, sr.row_x0, sr.site_width));

            ctx.gather_nets(orig_ids.data(), static_cast<size_t>(wlen));
            const DBU base_hpwl = ctx.sum_scratch_hpwl();
            DBU best_gain = 0;
            std::array<int, 5> best_perm = perm;
            bool improved = false;

            do {
                DBU cx = anchor;
                bool ok = true;
                for (int k = 0; k < wlen; ++k) {
                    const ObjId cid = orig_ids[static_cast<size_t>(perm[static_cast<size_t>(k)])];
                    const Instance& inst = ctx.design.instances[cid];
                    if (!ctx.fence_ok(cid, cx, sr.y0, inst.width, inst.height)) {
                        ok = false;
                        break;
                    }
                    ctx.design.instances[cid].x = cx;
                    cx += eff_width(inst, sr.site_width);
                }
                if (!ok || cx > right_lim) {
                    ++ctx.rejected_illegal;
                    continue;
                }
                const DBU h = ctx.sum_scratch_hpwl();
                const DBU gain = base_hpwl - h;
                if (gain > best_gain) {
                    best_gain = gain;
                    best_perm = perm;
                    improved = true;
                }
            } while (std::next_permutation(perm.begin(), perm.begin() + wlen));

            if (improved) {
                DBU cx = anchor;
                for (int k = 0; k < wlen; ++k) {
                    const ObjId cid = orig_ids[static_cast<size_t>(best_perm[static_cast<size_t>(k)])];
                    sr.cells[static_cast<size_t>(start + k)] = cid;
                    ctx.design.instances[cid].x = cx;
                    cx += eff_width(ctx.design.instances[cid], sr.site_width);
                }
                ++accepted;
                ctx.record_trace(orig_ids[0], {orig_xs[0], sr.y0}, {ctx.design.instances[orig_ids[0]].x, sr.y0},
                                 best_gain, "reorder");
            } else {
                for (int k = 0; k < wlen; ++k) {
                    ctx.design.instances[orig_ids[static_cast<size_t>(k)]].x = orig_xs[static_cast<size_t>(k)];
                }
            }
        }
    }
    return accepted;
}

size_t pass_adjacent_row(DPlaceContext& ctx, const std::vector<ObjId>& movable) {
    size_t accepted = 0;
    const int num_rows = static_cast<int>(ctx.row_groups.size());

    for (ObjId cid : movable) {
        const int sid_a = ctx.inst_to_sr[cid];
        if (sid_a < 0) continue;
        SubrowSlotView& sr_a = ctx.subrows[static_cast<size_t>(sid_a)];
        const int idx_a = ctx.find_index_in_sr(sr_a, cid);
        if (idx_a < 0) continue;

        DBU opt_x0 = 0, opt_x1 = 0, opt_y0 = 0, opt_y1 = 0;
        const bool has_opt = ctx.compute_optimal_region(cid, opt_x0, opt_x1, opt_y0, opt_y1);
        Instance& inst = ctx.design.instances[cid];
        const DBU orig_x = inst.x;
        const DBU orig_y = inst.y;
        const Orient orig_orient = inst.orient;
        const DBU target_x = has_opt ? (opt_x0 + opt_x1) / 2 : orig_x;

        ctx.gather_nets(&cid, 1);
        const DBU base_hpwl = ctx.sum_scratch_hpwl();

        bool found = false;
        DBU best_gain = 0;
        int best_sid = -1;
        int best_insert_idx = -1;
        DBU best_x = orig_x;

        const std::array<int, 2> target_ranks{sr_a.row_rank - 1, sr_a.row_rank + 1};
        for (int rank : target_ranks) {
            if (rank < 0 || rank >= num_rows) continue;
            for (int sid_t : ctx.row_groups[static_cast<size_t>(rank)].subrow_ids) {
                const SubrowSlotView& sr_t = ctx.subrows[static_cast<size_t>(sid_t)];
                if (inst.height > (sr_t.y1 - sr_t.y0)) continue;
                const DBU ew_t = eff_width(inst, sr_t.site_width);
                if (sr_t.x1 - sr_t.x0 < ew_t) continue;

                // Scan free gaps in target subrow near target_x / orig_x.
                const size_t m = sr_t.cells.size();
                for (size_t gi = 0; gi <= m; ++gi) {
                    const DBU gx0 = (gi == 0)
                                        ? sr_t.x0
                                        : ctx.design.instances[sr_t.cells[gi - 1]].x +
                                              eff_width(ctx.design.instances[sr_t.cells[gi - 1]], sr_t.site_width);
                    const DBU gx1 = (gi == m) ? sr_t.x1 : ctx.design.instances[sr_t.cells[gi]].x;
                    const DBU lo = snap_up_to_site(gx0, sr_t.row_x0, sr_t.site_width);
                    const DBU hi = snap_down_to_site(gx1 - ew_t, sr_t.row_x0, sr_t.site_width);
                    if (hi < lo) continue;

                    const std::array<DBU, 2> tx_cands{
                        std::clamp(snap_nearest_to_site(target_x, sr_t.row_x0, sr_t.site_width), lo, hi),
                        std::clamp(snap_nearest_to_site(orig_x, sr_t.row_x0, sr_t.site_width), lo, hi)
                    };
                    for (DBU nx : tx_cands) {
                        if (!ctx.check_slot_legal(cid, sr_t, nx, lo, snap_down_to_site(gx1, sr_t.row_x0, sr_t.site_width))) {
                            ++ctx.rejected_illegal;
                            continue;
                        }
                        inst.x = nx;
                        inst.y = sr_t.y0;
                        inst.orient = sr_t.orient;
                        const DBU gain = base_hpwl - ctx.sum_scratch_hpwl();
                        if (gain > best_gain) {
                            found = true;
                            best_gain = gain;
                            best_sid = sid_t;
                            best_insert_idx = static_cast<int>(gi);
                            best_x = nx;
                        }
                    }
                }
            }
        }

        if (found) {
            SubrowSlotView& sr_t = ctx.subrows[static_cast<size_t>(best_sid)];
            inst.x = best_x;
            inst.y = sr_t.y0;
            inst.orient = sr_t.orient;
            sr_a.cells.erase(sr_a.cells.begin() + idx_a);
            sr_t.cells.insert(sr_t.cells.begin() + best_insert_idx, cid);
            ctx.inst_to_sr[cid] = best_sid;
            ++accepted;
            ctx.record_trace(cid, {orig_x, orig_y}, {best_x, sr_t.y0}, best_gain, "row_move");
        } else {
            inst.x = orig_x;
            inst.y = orig_y;
            inst.orient = orig_orient;
        }
    }
    return accepted;
}

size_t pass_cell_swap(DPlaceContext& ctx, const std::vector<ObjId>& movable, int max_candidates) {
    size_t accepted = 0;
    const int num_rows = static_cast<int>(ctx.row_groups.size());
    const int cand_cap = std::max(8, max_candidates);
    std::vector<ObjId> cands;
    cands.reserve(static_cast<size_t>(cand_cap));

    for (ObjId a_id : movable) {
        const int sid_a = ctx.inst_to_sr[a_id];
        if (sid_a < 0) continue;
        SubrowSlotView& sr_a = ctx.subrows[static_cast<size_t>(sid_a)];
        const int idx_a = ctx.find_index_in_sr(sr_a, a_id);
        if (idx_a < 0) continue;

        DBU opt_x0 = 0, opt_x1 = 0, opt_y0 = 0, opt_y1 = 0;
        if (!ctx.compute_optimal_region(a_id, opt_x0, opt_x1, opt_y0, opt_y1)) continue;
        const DBU opt_cx = (opt_x0 + opt_x1) / 2;
        const DBU opt_cy = (opt_y0 + opt_y1) / 2;

        // Gather candidates around optimal region (nearest rows first, nearest x within subrow).
        cands.clear();
        auto row_it = std::lower_bound(ctx.row_groups.begin(), ctx.row_groups.end(), opt_cy,
                                       [](const RowGroup& g, DBU y) { return g.y0 < y; });
        int center_rank = (row_it == ctx.row_groups.end()) ? (num_rows - 1)
                                                           : static_cast<int>(row_it - ctx.row_groups.begin());
        for (int dr = 0; dr < num_rows && static_cast<int>(cands.size()) < cand_cap; ++dr) {
            const std::array<int, 2> ranks = (dr == 0) ? std::array<int, 2>{center_rank, -1}
                                                       : std::array<int, 2>{center_rank - dr, center_rank + dr};
            for (int r : ranks) {
                if (r < 0 || r >= num_rows || static_cast<int>(cands.size()) >= cand_cap) continue;
                for (int sid_b : ctx.row_groups[static_cast<size_t>(r)].subrow_ids) {
                    const SubrowSlotView& sr_b = ctx.subrows[static_cast<size_t>(sid_b)];
                    if (sr_b.cells.empty()) continue;
                    auto it = std::lower_bound(sr_b.cells.begin(), sr_b.cells.end(), opt_cx,
                                               [&](ObjId cid, DBU x) { return ctx.design.instances[cid].x < x; });
                    int mid = static_cast<int>(it - sr_b.cells.begin());
                    int left = mid - 1;
                    int right = mid;
                    const int max_per_sr = 12;
                    int added = 0;
                    while ((left >= 0 || right < static_cast<int>(sr_b.cells.size())) &&
                           added < max_per_sr && static_cast<int>(cands.size()) < cand_cap) {
                        ObjId pick = INVALID_ID;
                        if (left >= 0 && right < static_cast<int>(sr_b.cells.size())) {
                            if (std::abs(ctx.design.instances[sr_b.cells[static_cast<size_t>(left)]].x - opt_cx) <=
                                std::abs(ctx.design.instances[sr_b.cells[static_cast<size_t>(right)]].x - opt_cx)) {
                                pick = sr_b.cells[static_cast<size_t>(left--)];
                            } else {
                                pick = sr_b.cells[static_cast<size_t>(right++)];
                            }
                        } else if (left >= 0) {
                            pick = sr_b.cells[static_cast<size_t>(left--)];
                        } else {
                            pick = sr_b.cells[static_cast<size_t>(right++)];
                        }
                        if (pick != a_id) {
                            cands.push_back(pick);
                            ++added;
                        }
                    }
                }
            }
            if (dr >= 6 && !cands.empty()) break;
        }

        Instance& ia = ctx.design.instances[a_id];
        const DBU ax0 = ia.x, ay0 = ia.y;
        const Orient ao0 = ia.orient;
        const auto [a_lim_l, a_lim_r] = ctx.cell_limits(sr_a, idx_a);

        bool found = false;
        DBU best_gain = 0;
        ObjId best_b = INVALID_ID;
        DBU best_ax = ax0, best_bx = 0;

        for (ObjId b_id : cands) {
            const int sid_b = ctx.inst_to_sr[b_id];
            if (sid_b < 0) continue;
            const SubrowSlotView& sr_b = ctx.subrows[static_cast<size_t>(sid_b)];
            const int idx_b = ctx.find_index_in_sr(sr_b, b_id);
            if (idx_b < 0) continue;

            Instance& ib = ctx.design.instances[b_id];
            const DBU bx0 = ib.x, by0 = ib.y;
            const Orient bo0 = ib.orient;

            DBU new_ax = bx0;
            DBU new_bx = ax0;
            bool legal = false;

            if (sid_a == sid_b && std::abs(idx_a - idx_b) == 1) {
                // Adjacent cells in the same subrow: swap inside combined outer span.
                const int lo_i = std::min(idx_a, idx_b);
                const int hi_i = std::max(idx_a, idx_b);
                const DBU span_l = (lo_i == 0)
                                       ? sr_a.x0
                                       : ctx.design.instances[sr_a.cells[static_cast<size_t>(lo_i - 1)]].x +
                                             eff_width(ctx.design.instances[sr_a.cells[static_cast<size_t>(lo_i - 1)]],
                                                       sr_a.site_width);
                const DBU span_r = (hi_i + 1 == static_cast<int>(sr_a.cells.size()))
                                       ? sr_a.x1
                                       : ctx.design.instances[sr_a.cells[static_cast<size_t>(hi_i + 1)]].x;
                const DBU sl = snap_up_to_site(span_l, sr_a.row_x0, sr_a.site_width);
                const DBU sr_lim = snap_down_to_site(span_r, sr_a.row_x0, sr_a.site_width);
                const DBU wa = eff_width(ia, sr_a.site_width);
                const DBU wb = eff_width(ib, sr_a.site_width);
                if (wa + wb <= sr_lim - sl) {
                    const DBU base_x = std::clamp(
                        snap_nearest_to_site(std::min(ax0, bx0), sr_a.row_x0, sr_a.site_width),
                        sl, snap_down_to_site(sr_lim - (wa + wb), sr_a.row_x0, sr_a.site_width));
                    if (idx_a < idx_b) {
                        new_bx = base_x;
                        new_ax = base_x + wb;
                    } else {
                        new_ax = base_x;
                        new_bx = base_x + wa;
                    }
                    legal = ctx.check_slot_legal(a_id, sr_a, new_ax, sl, sr_lim) &&
                            ctx.check_slot_legal(b_id, sr_a, new_bx, sl, sr_lim);
                }
            } else {
                const auto [b_lim_l, b_lim_r] = ctx.cell_limits(sr_b, idx_b);
                const DBU wa_in_b = eff_width(ia, sr_b.site_width);
                const DBU wb_in_a = eff_width(ib, sr_a.site_width);
                if (b_lim_r - b_lim_l >= wa_in_b && a_lim_r - a_lim_l >= wb_in_a) {
                    new_ax = std::clamp(snap_nearest_to_site(bx0, sr_b.row_x0, sr_b.site_width),
                                        b_lim_l, snap_down_to_site(b_lim_r - wa_in_b, sr_b.row_x0, sr_b.site_width));
                    new_bx = std::clamp(snap_nearest_to_site(ax0, sr_a.row_x0, sr_a.site_width),
                                        a_lim_l, snap_down_to_site(a_lim_r - wb_in_a, sr_a.row_x0, sr_a.site_width));
                    legal = ctx.check_slot_legal(a_id, sr_b, new_ax, b_lim_l, b_lim_r) &&
                            ctx.check_slot_legal(b_id, sr_a, new_bx, a_lim_l, a_lim_r);
                }
            }

            if (!legal) {
                ++ctx.rejected_illegal;
                continue;
            }

            std::array<ObjId, 2> pair_ids{a_id, b_id};
            ctx.gather_nets(pair_ids.data(), 2);
            const DBU base_hpwl = ctx.sum_scratch_hpwl();

            ia.x = new_ax; ia.y = by0; ia.orient = bo0;
            ib.x = new_bx; ib.y = ay0; ib.orient = ao0;
            const DBU gain = base_hpwl - ctx.sum_scratch_hpwl();

            ia.x = ax0; ia.y = ay0; ia.orient = ao0;
            ib.x = bx0; ib.y = by0; ib.orient = bo0;

            if (gain > best_gain) {
                found = true;
                best_gain = gain;
                best_b = b_id;
                best_ax = new_ax;
                best_bx = new_bx;
            }
        }

        if (found) {
            const int sid_b = ctx.inst_to_sr[best_b];
            SubrowSlotView& sr_b = ctx.subrows[static_cast<size_t>(sid_b)];
            const int idx_b = ctx.find_index_in_sr(sr_b, best_b);
            Instance& ib = ctx.design.instances[best_b];
            const DBU by0 = ib.y;
            const Orient bo0 = ib.orient;

            ia.x = best_ax; ia.y = by0; ia.orient = bo0;
            ib.x = best_bx; ib.y = ay0; ib.orient = ao0;

            sr_a.cells[static_cast<size_t>(idx_a)] = best_b;
            sr_b.cells[static_cast<size_t>(idx_b)] = a_id;
            ctx.inst_to_sr[a_id] = sid_b;
            ctx.inst_to_sr[best_b] = sid_a;
            ++accepted;
            ctx.record_trace(a_id, {ax0, ay0}, {best_ax, by0}, best_gain, "swap");
        }
    }
    return accepted;
}

} // namespace

DetailedPlaceResult run_detailed_placement(Design& design, const DetailedPlaceParams& params) {
    const auto t0 = std::chrono::steady_clock::now();
    DetailedPlaceResult res;

    const DBU hpwl_before_dbu = design.compute_hpwl(false);
    res.hpwl_before_um = design.tech.dbu_to_um(hpwl_before_dbu);

    DPlaceContext ctx(design);
    std::vector<ObjId> movable;
    movable.reserve(design.instances.size());
    for (const auto& sr : ctx.subrows) {
        for (ObjId cid : sr.cells) movable.push_back(cid);
    }

    std::mt19937 rng(params.seed);
    const int passes = std::max(0, params.max_passes);

    for (int p = 0; p < passes; ++p) {
        std::shuffle(movable.begin(), movable.end(), rng);
        size_t pass_accepted = 0;

        if (params.enable_global_swap) {
            const size_t n = pass_cell_swap(ctx, movable, params.max_candidates);
            res.swaps_accepted += n;
            pass_accepted += n;
        }
        if (params.enable_window_reorder) {
            const size_t n = pass_window_reorder(ctx, params.window_size);
            res.reorders_accepted += n;
            pass_accepted += n;
        }
        if (params.enable_adjacent_row) {
            const size_t n = pass_adjacent_row(ctx, movable);
            res.row_moves_accepted += n;
            pass_accepted += n;
        }
        if (params.enable_whitespace_opt) {
            const size_t n = pass_whitespace_opt(ctx, movable);
            res.whitespace_moves_accepted += n;
            pass_accepted += n;
        }
        if (pass_accepted == 0) break;
    }

    res.total_moves_rejected_illegal = ctx.rejected_illegal;
    res.sample_traces = std::move(ctx.traces);

    const LegalizeResult leg = audit_legality(design, true, true);
    res.final_legal = leg.ok;
    res.ok = leg.ok;

    const DBU hpwl_after_dbu = design.compute_hpwl(false);
    res.hpwl_after_um = design.tech.dbu_to_um(hpwl_after_dbu);
    if (res.hpwl_before_um > 0.0) {
        res.improvement_pct = 100.0 * (res.hpwl_before_um - res.hpwl_after_um) / res.hpwl_before_um;
    }

    std::ostringstream oss;
    oss << "Detailed placement complete: HPWL " << res.hpwl_before_um << " -> " << res.hpwl_after_um
        << " um (" << res.improvement_pct << "%), swaps=" << res.swaps_accepted
        << ", reorders=" << res.reorders_accepted
        << ", row_moves=" << res.row_moves_accepted
        << ", ws_moves=" << res.whitespace_moves_accepted
        << ", legal=" << (res.final_legal ? "true" : "false") << ".";
    if (!res.final_legal) {
        oss << " (" << leg.message << ")";
    }
    res.message = oss.str();

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace edastudio
