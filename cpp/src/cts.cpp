#include "edastudio/cts.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace edastudio {
namespace {

inline DBU snap_to_grid(DBU v, DBU grid) {
    if (grid <= 1) return v;
    return static_cast<DBU>(std::llround(static_cast<double>(v) / static_cast<double>(grid))) * grid;
}

inline DBU snap_nearest(DBU x, DBU base, DBU step) {
    if (step <= 0) return x;
    const DBU k = static_cast<DBU>(std::llround(static_cast<double>(x - base) / static_cast<double>(step)));
    return base + k * step;
}

struct ClockLayerInfo {
    int h_layer = 0;
    int v_layer = 1;
    DBU h_width = 70;
    DBU v_width = 70;
    DBU via_enc = 20;
    double avg_cap_pf_per_um = 0.00018;
};

ClockLayerInfo pick_clock_layers(const Technology& tech) {
    ClockLayerInfo info;
    std::vector<const Layer*> routing;
    for (const auto& l : tech.layers) {
        if (l.type == LayerType::Routing) routing.push_back(&l);
    }
    if (routing.empty()) return info;

    std::sort(routing.begin(), routing.end(), [](const Layer* a, const Layer* b) {
        return a->metal_index < b->metal_index;
    });

    // Prefer upper layers (M3/M4 when available) for clean clock tree visibility.
    const Layer* hl = nullptr;
    const Layer* vl = nullptr;
    for (auto it = routing.rbegin(); it != routing.rend(); ++it) {
        const Layer* l = *it;
        if (l->metal_index > 4) continue;
        if (!hl && (l->dir == LayerDir::Horizontal || l->dir == LayerDir::Both)) hl = l;
        if (!vl && (l->dir == LayerDir::Vertical || l->dir == LayerDir::Both)) vl = l;
    }
    if (!hl) hl = (routing.size() >= 3) ? routing[2] : routing.front();
    if (!vl) vl = (routing.size() >= 4) ? routing[3] : (routing.size() >= 2 ? routing[1] : routing.back());
    if (hl == vl && routing.size() >= 2) vl = (hl == routing.front()) ? routing.back() : routing.front();

    info.h_layer = hl->metal_index;
    info.v_layer = vl->metal_index;
    info.h_width = hl->width > 0 ? hl->width : 70;
    info.v_width = vl->width > 0 ? vl->width : 70;
    info.via_enc = std::max(hl->via_enclosure, vl->via_enclosure);
    info.avg_cap_pf_per_um = 0.5 * (hl->cap_pf_per_um + vl->cap_pf_per_um);
    if (info.avg_cap_pf_per_um <= 0.0) info.avg_cap_pf_per_um = 0.00018;
    return info;
}

std::vector<ObjId> find_clock_nets(const Design& design) {
    std::vector<ObjId> clk_nets;
    std::unordered_set<ObjId> seen;

    auto add = [&](ObjId nid) {
        if (nid != INVALID_ID && nid < design.nets.size() && seen.insert(nid).second) {
            clk_nets.push_back(nid);
        }
    };

    for (const auto& net : design.nets) {
        if (net.use == NetUse::Clock) add(net.id);
    }
    for (const auto& cdef : design.clocks) {
        ObjId nid = design.find_net(cdef.port_or_pin);
        if (nid != INVALID_ID) {
            add(nid);
            continue;
        }
        ObjId pid = design.find_port(cdef.port_or_pin);
        if (pid != INVALID_ID && pid < design.ports.size()) {
            add(design.ports[pid].net_id);
            continue;
        }
        const size_t slash = cdef.port_or_pin.find('/');
        if (slash != std::string::npos) {
            const std::string iname = cdef.port_or_pin.substr(0, slash);
            const std::string pname = cdef.port_or_pin.substr(slash + 1);
            ObjId iid = design.find_inst(iname);
            if (iid != INVALID_ID) {
                for (ObjId pin_id : design.instances[iid].pin_ids) {
                    if (pin_id < design.pins.size() && design.pins[pin_id].name == pname) {
                        add(design.pins[pin_id].net_id);
                        break;
                    }
                }
            }
        }
    }
    for (const auto& pin : design.pins) {
        if (pin.is_clock) add(pin.net_id);
    }
    // Fallback: sequential instances' clock pins.
    if (clk_nets.empty()) {
        for (const auto& inst : design.instances) {
            const Cell* cell = design.lib.get_cell(inst.cell_id);
            if (!cell || !cell->is_sequential()) continue;
            for (ObjId pin_id : inst.pin_ids) {
                if (pin_id >= design.pins.size()) continue;
                const Pin& p = design.pins[pin_id];
                if (p.is_clock || p.name == "CK" || p.name == "CLK" || p.name == "CP" || p.name == "G") {
                    add(p.net_id);
                }
            }
        }
    }
    return clk_nets;
}

std::string ensure_clock_buffer_cell(Design& design) {
    // Prefer an existing CLKBUF / BUF cell in the library.
    std::string fallback_buf;
    for (const auto& c : design.lib.cells) {
        if (c.cell_class == CellClass::Buffer) {
            if (c.name.find("CLKBUF") != std::string::npos || c.name.find("clkbuf") != std::string::npos) {
                return c.name;
            }
            if (fallback_buf.empty()) fallback_buf = c.name;
        }
    }
    if (!fallback_buf.empty()) return fallback_buf;

    const std::string name = "CLKBUF_X1";
    if (design.lib.find_cell(name) != INVALID_ID) return name;

    Cell buf;
    buf.name = name;
    buf.cell_class = CellClass::Buffer;
    buf.width = design.rows.empty() ? 760 : design.rows[0].site_width * 2;
    buf.height = design.rows.empty() ? 1400 : design.rows[0].site_height;
    buf.area_um2 = design.tech.dbu_to_um(buf.width) * design.tech.dbu_to_um(buf.height);
    buf.internal_energy_pj = 0.015;
    CellPinDef pin_a;
    pin_a.name = "A";
    pin_a.dir = PinDir::Input;
    pin_a.cap_pf = 0.004;
    pin_a.is_clock = true;
    pin_a.offset = {buf.width / 4, buf.height / 2};
    pin_a.layer_idx = 0;
    CellPinDef pin_y;
    pin_y.name = "Y";
    pin_y.dir = PinDir::Output;
    pin_y.cap_pf = 0.002;
    pin_y.is_clock = true;
    pin_y.offset = {(buf.width * 3) / 4, buf.height / 2};
    pin_y.layer_idx = 0;
    buf.pins.push_back(pin_a);
    buf.pins.push_back(pin_y);
    design.lib.add_cell(std::move(buf));
    return name;
}

PointI bbox_center_snapped(const std::vector<CTSNode>& nodes, const std::vector<int>& idxs, DBU mfg) {
    DBU minx = std::numeric_limits<DBU>::max();
    DBU maxx = std::numeric_limits<DBU>::lowest();
    DBU miny = minx;
    DBU maxy = maxx;
    for (int id : idxs) {
        const PointI p = nodes[static_cast<size_t>(id)].pos;
        minx = std::min(minx, p.x);
        maxx = std::max(maxx, p.x);
        miny = std::min(miny, p.y);
        maxy = std::max(maxy, p.y);
    }
    return PointI{snap_to_grid((minx + maxx) / 2, mfg), snap_to_grid((miny + maxy) / 2, mfg)};
}

int build_htree_recursive(std::vector<CTSNode>& nodes,
                          std::vector<int>& sinks,
                          bool split_horiz,
                          int leaf_limit,
                          DBU mfg,
                          int& buf_seq) {
    if (sinks.size() == 1) {
        return sinks[0];
    }

    if (static_cast<int>(sinks.size()) <= leaf_limit) {
        const int bid = static_cast<int>(nodes.size());
        CTSNode buf;
        buf.id = bid;
        buf.pos = bbox_center_snapped(nodes, sinks, mfg);
        buf.is_buffer = true;
        buf.label = "cts_hbuf_" + std::to_string(buf_seq++);
        for (int sid : sinks) {
            nodes[static_cast<size_t>(sid)].parent_id = bid;
            buf.children.push_back(sid);
        }
        nodes.push_back(std::move(buf));
        return bid;
    }

    std::sort(sinks.begin(), sinks.end(), [&](int a, int b) {
        const PointI pa = nodes[static_cast<size_t>(a)].pos;
        const PointI pb = nodes[static_cast<size_t>(b)].pos;
        if (split_horiz) return pa.x != pb.x ? pa.x < pb.x : pa.y < pb.y;
        return pa.y != pb.y ? pa.y < pb.y : pa.x < pb.x;
    });

    const size_t mid = sinks.size() / 2;
    std::vector<int> left(sinks.begin(), sinks.begin() + static_cast<std::ptrdiff_t>(mid));
    std::vector<int> right(sinks.begin() + static_cast<std::ptrdiff_t>(mid), sinks.end());

    const int lc = build_htree_recursive(nodes, left, !split_horiz, leaf_limit, mfg, buf_seq);
    const int rc = build_htree_recursive(nodes, right, !split_horiz, leaf_limit, mfg, buf_seq);

    const PointI lp = nodes[static_cast<size_t>(lc)].pos;
    const PointI rp = nodes[static_cast<size_t>(rc)].pos;
    const int bid = static_cast<int>(nodes.size());
    CTSNode buf;
    buf.id = bid;
    buf.pos = PointI{snap_to_grid((lp.x + rp.x) / 2, mfg), snap_to_grid((lp.y + rp.y) / 2, mfg)};
    buf.is_buffer = true;
    buf.label = "cts_hbuf_" + std::to_string(buf_seq++);
    buf.children.push_back(lc);
    buf.children.push_back(rc);
    nodes[static_cast<size_t>(lc)].parent_id = bid;
    nodes[static_cast<size_t>(rc)].parent_id = bid;
    nodes.push_back(std::move(buf));
    return bid;
}

int build_recursive_clustering(std::vector<CTSNode>& nodes,
                               std::vector<int> frontier,
                               int max_group,
                               DBU mfg,
                               int& buf_seq) {
    if (frontier.empty()) return -1;
    if (frontier.size() == 1) return frontier[0];
    const int limit = std::max(2, max_group);

    while (frontier.size() > 1) {
        if (static_cast<int>(frontier.size()) <= limit) {
            const int bid = static_cast<int>(nodes.size());
            CTSNode buf;
            buf.id = bid;
            buf.pos = bbox_center_snapped(nodes, frontier, mfg);
            buf.is_buffer = true;
            buf.label = "cts_cbuf_" + std::to_string(buf_seq++);
            for (int cid : frontier) {
                nodes[static_cast<size_t>(cid)].parent_id = bid;
                buf.children.push_back(cid);
            }
            nodes.push_back(std::move(buf));
            return bid;
        }

        // Balance cluster count evenly so we avoid tiny leftover groups.
        std::vector<uint8_t> used(frontier.size(), 0);
        size_t remaining = frontier.size();
        std::vector<int> next_frontier;

        // Global centroid of frontier for corner-first seeding.
        double gx = 0.0, gy = 0.0;
        for (int nid : frontier) {
            gx += static_cast<double>(nodes[static_cast<size_t>(nid)].pos.x);
            gy += static_cast<double>(nodes[static_cast<size_t>(nid)].pos.y);
        }
        gx /= static_cast<double>(frontier.size());
        gy /= static_cast<double>(frontier.size());

        while (remaining > 0) {
            const size_t num_groups = (remaining + static_cast<size_t>(limit) - 1) / static_cast<size_t>(limit);
            const size_t target_k = std::min<size_t>(
                static_cast<size_t>(limit),
                (remaining + num_groups - 1) / num_groups);

            // Seed = unused node farthest from frontier centroid.
            size_t seed_i = 0;
            double best_far = -1.0;
            for (size_t i = 0; i < frontier.size(); ++i) {
                if (used[i]) continue;
                const PointI p = nodes[static_cast<size_t>(frontier[i])].pos;
                const double d = std::abs(static_cast<double>(p.x) - gx) + std::abs(static_cast<double>(p.y) - gy);
                if (d > best_far) {
                    best_far = d;
                    seed_i = i;
                }
            }

            used[seed_i] = 1;
            --remaining;
            std::vector<int> cluster{frontier[seed_i]};
            const PointI sp = nodes[static_cast<size_t>(frontier[seed_i])].pos;

            // Gather target_k - 1 nearest unassigned nodes to the seed.
            if (target_k > 1 && remaining > 0) {
                std::vector<std::pair<DBU, size_t>> dists;
                dists.reserve(remaining);
                for (size_t i = 0; i < frontier.size(); ++i) {
                    if (used[i]) continue;
                    const PointI p = nodes[static_cast<size_t>(frontier[i])].pos;
                    dists.push_back({std::abs(p.x - sp.x) + std::abs(p.y - sp.y), i});
                }
                const size_t take = std::min(target_k - 1, dists.size());
                std::partial_sort(dists.begin(), dists.begin() + static_cast<std::ptrdiff_t>(take), dists.end());
                for (size_t t = 0; t < take; ++t) {
                    const size_t idx = dists[t].second;
                    used[idx] = 1;
                    --remaining;
                    cluster.push_back(frontier[idx]);
                }
            }

            const int bid = static_cast<int>(nodes.size());
            CTSNode buf;
            buf.id = bid;
            buf.pos = bbox_center_snapped(nodes, cluster, mfg);
            buf.is_buffer = true;
            buf.label = "cts_cbuf_" + std::to_string(buf_seq++);
            for (int cid : cluster) {
                nodes[static_cast<size_t>(cid)].parent_id = bid;
                buf.children.push_back(cid);
            }
            nodes.push_back(std::move(buf));
            next_frontier.push_back(bid);
        }

        frontier = std::move(next_frontier);
    }

    return frontier[0];
}

void place_clock_buffer_inst(Design& design, const std::string& cell_name, CTSNode& node, int& inst_seq, DBU mfg) {
    std::string inst_name;
    do {
        inst_name = "cts_buf_" + std::to_string(inst_seq++);
    } while (design.find_inst(inst_name) != INVALID_ID);

    ObjId iid = design.add_instance(inst_name, cell_name, "cts");
    Instance& inst = design.instances[iid];
    inst.is_clock_buffer = true;
    inst.status = PlaceStatus::Placed;

    const Cell* cell = design.lib.get_cell(inst.cell_id);
    if (cell) {
        inst.width = cell->width;
        inst.height = cell->height;
    }

    DBU bx = node.pos.x - inst.width / 2;
    DBU by = node.pos.y - inst.height / 2;
    Orient bo = Orient::N;

    if (!design.rows.empty()) {
        size_t best_r = 0;
        DBU best_dy = std::numeric_limits<DBU>::max();
        for (size_t i = 0; i < design.rows.size(); ++i) {
            const DBU dy = std::abs(design.rows[i].y0 - by);
            if (dy < best_dy) {
                best_dy = dy;
                best_r = i;
            }
        }
        const Row& row = design.rows[best_r];
        by = row.y0;
        bo = row.orient;
        bx = std::clamp(snap_nearest(bx, row.x0, row.site_width),
                        row.x0,
                        std::max(row.x0, row.x1() - inst.width));
    }

    const RectI core = design.core_area.empty() ? design.die_area : design.core_area;
    if (!core.empty()) {
        bx = std::clamp(bx, core.x0, std::max(core.x0, core.x1 - inst.width));
        by = std::clamp(by, core.y0, std::max(core.y0, core.y1 - inst.height));
    }

    inst.x = bx;
    inst.y = by;
    inst.orient = bo;

    // Keep CTS node center aligned to the placed buffer (snapped to mfg grid).
    node.pos = PointI{snap_to_grid(inst.x + inst.width / 2, mfg),
                      snap_to_grid(inst.y + inst.height / 2, mfg)};
    node.label = inst_name;
}

void emit_clock_edge_wires(Design& design,
                           ObjId net_id,
                           PointI p0,
                           PointI p1,
                           const ClockLayerInfo& li,
                           DBU mfg) {
    const PointI a{snap_to_grid(p0.x, mfg), snap_to_grid(p0.y, mfg)};
    const PointI b{snap_to_grid(p1.x, mfg), snap_to_grid(p1.y, mfg)};
    if (a == b) return;

    auto emit_seg = [&](int layer_idx, PointI u, PointI v, DBU w) {
        if (u == v) return;
        WireSegment seg;
        seg.id = static_cast<ObjId>(design.wires.size());
        seg.net_id = net_id;
        seg.layer_idx = layer_idx;
        seg.p0 = u;
        seg.p1 = v;
        seg.width = w;
        seg.is_special = true;
        design.wires.push_back(seg);
    };
    auto emit_vias = [&](PointI pos, int l0, int l1) {
        const int lo = std::min(l0, l1);
        const int hi = std::max(l0, l1);
        for (int l = lo; l < hi; ++l) {
            ViaInst via;
            via.id = static_cast<ObjId>(design.vias.size());
            via.net_id = net_id;
            via.lower_layer_idx = l;
            via.upper_layer_idx = l + 1;
            via.pos = pos;
            via.cut_size = std::min(li.h_width, li.v_width);
            via.enclosure = li.via_enc;
            design.vias.push_back(via);
        }
    };

    if (a.y == b.y) {
        emit_seg(li.h_layer, a, b, li.h_width);
    } else if (a.x == b.x) {
        emit_seg(li.v_layer, a, b, li.v_width);
    } else {
        const PointI corner{b.x, a.y};
        emit_seg(li.h_layer, a, corner, li.h_width);
        emit_vias(corner, li.h_layer, li.v_layer);
        emit_seg(li.v_layer, corner, b, li.v_width);
    }
}

void emit_clock_pin_vias(Design& design, ObjId net_id, PointI pos, int pin_layer, const ClockLayerInfo& li, DBU mfg) {
    const int lo = std::min({pin_layer, li.h_layer, li.v_layer});
    const int hi = std::max({pin_layer, li.h_layer, li.v_layer});
    const PointI p{snap_to_grid(pos.x, mfg), snap_to_grid(pos.y, mfg)};
    for (int l = lo; l < hi; ++l) {
        ViaInst via;
        via.id = static_cast<ObjId>(design.vias.size());
        via.net_id = net_id;
        via.lower_layer_idx = l;
        via.upper_layer_idx = l + 1;
        via.pos = p;
        via.cut_size = std::min(li.h_width, li.v_width);
        via.enclosure = li.via_enc;
        design.vias.push_back(via);
    }
}

int get_pin_layer_cts(const Design& design, ObjId pid) {
    if (pid >= design.pins.size()) return 0;
    const Pin& p = design.pins[pid];
    if (p.port_id != INVALID_ID && p.port_id < design.ports.size()) {
        return std::max(0, design.ports[p.port_id].layer_idx);
    }
    if (p.inst_id != INVALID_ID && p.inst_id < design.instances.size()) {
        const Cell* cell = design.lib.get_cell(design.instances[p.inst_id].cell_id);
        if (cell) {
            const int ci = cell->find_pin(p.name);
            if (ci >= 0) return std::max(0, cell->pins[static_cast<size_t>(ci)].layer_idx);
        }
    }
    return 0;
}

} // namespace

CTSResult run_cts(Design& design, const CTSParams& params) {
    const auto t0 = std::chrono::steady_clock::now();
    CTSResult res;
    res.algo_name = (params.algo == CTSAlgo::HTree) ? "HTree" : "RecursiveClustering";

    const std::vector<ObjId> clk_nets = find_clock_nets(design);
    if (clk_nets.empty()) {
        res.ok = false;
        res.message = "No clock net or sequential clock sinks found in design.";
        const auto t1 = std::chrono::steady_clock::now();
        res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    }

    const DBU mfg = std::max<DBU>(1, design.tech.manufacturing_grid);
    const ClockLayerInfo li = pick_clock_layers(design.tech);

    // Clear prior special wires belonging to these clock nets so re-runs stay clean.
    if (params.write_wires_to_design) {
        const std::unordered_set<ObjId> clk_set(clk_nets.begin(), clk_nets.end());
        std::vector<WireSegment> kept_w;
        kept_w.reserve(design.wires.size());
        for (const auto& w : design.wires) {
            if (!(w.is_special && clk_set.count(w.net_id))) kept_w.push_back(w);
        }
        std::vector<ViaInst> kept_v;
        kept_v.reserve(design.vias.size());
        for (const auto& v : design.vias) {
            if (!clk_set.count(v.net_id)) kept_v.push_back(v);
        }
        design.wires = std::move(kept_w);
        design.vias = std::move(kept_v);
    }

    std::string buf_cell_name;
    if (params.insert_buffers) {
        buf_cell_name = ensure_clock_buffer_cell(design);
    }

    double total_sink_cap_pf = 0.0;
    double global_min_lat = std::numeric_limits<double>::infinity();
    double global_max_lat = 0.0;
    int buf_seq = 0;
    int inst_seq = 0;

    for (ObjId nid : clk_nets) {
        const Net& net = design.nets[nid];
        PointI source_pos{};
        int source_layer = 0;
        bool has_source = false;
        std::vector<ObjId> sink_pids;

        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& p = design.pins[pid];
            if (!has_source && ((p.port_id != INVALID_ID && p.dir == PinDir::Input) ||
                                (p.inst_id != INVALID_ID && p.dir == PinDir::Output))) {
                source_pos = design.pin_location(pid);
                source_layer = get_pin_layer_cts(design, pid);
                has_source = true;
            } else {
                sink_pids.push_back(pid);
            }
        }
        if (sink_pids.empty()) continue;
        if (!has_source) {
            const RectI core = design.core_area.empty() ? design.die_area : design.core_area;
            source_pos = PointI{core.cx(), core.y1};
            source_layer = li.h_layer;
        }
        if (params.write_wires_to_design) {
            emit_clock_pin_vias(design, nid, source_pos, source_layer, li, mfg);
            for (ObjId spid : sink_pids) {
                emit_clock_pin_vias(design, nid, design.pin_location(spid), get_pin_layer_cts(design, spid), li, mfg);
            }
        }

        std::vector<CTSNode> local_nodes;
        CTSNode src;
        src.id = 0;
        src.parent_id = -1;
        src.pos = PointI{snap_to_grid(source_pos.x, mfg), snap_to_grid(source_pos.y, mfg)};
        src.is_source = true;
        src.label = net.name + "_src";
        local_nodes.push_back(std::move(src));

        std::vector<int> sink_ids;
        sink_ids.reserve(sink_pids.size());
        for (ObjId pid : sink_pids) {
            const Pin& p = design.pins[pid];
            const PointI pt = design.pin_location(pid);
            const int sid = static_cast<int>(local_nodes.size());
            CTSNode sn;
            sn.id = sid;
            sn.pos = PointI{snap_to_grid(pt.x, mfg), snap_to_grid(pt.y, mfg)};
            sn.is_sink = true;
            sn.label = (p.inst_id != INVALID_ID && p.inst_id < design.instances.size())
                           ? (design.instances[p.inst_id].name + "/" + p.name)
                           : p.name;
            local_nodes.push_back(std::move(sn));
            sink_ids.push_back(sid);
            total_sink_cap_pf += p.cap_pf > 0.0 ? p.cap_pf : 0.002;
        }

        const int group_limit = std::max(2, std::min(params.max_fanout, params.max_cluster_size));
        int root_child = -1;
        if (params.algo == CTSAlgo::HTree) {
            root_child = build_htree_recursive(local_nodes, sink_ids, true, group_limit, mfg, buf_seq);
        } else {
            root_child = build_recursive_clustering(local_nodes, sink_ids, group_limit, mfg, buf_seq);
        }
        if (root_child >= 0) {
            local_nodes[0].children.push_back(root_child);
            local_nodes[static_cast<size_t>(root_child)].parent_id = 0;
        }

        // Optionally insert real buffer instances before latency & wiring calculation so
        // physical coordinates match exactly.
        if (params.insert_buffers) {
            for (auto& node : local_nodes) {
                if (node.is_buffer) {
                    place_clock_buffer_inst(design, buf_cell_name, node, inst_seq, mfg);
                }
            }
        }

        // Top-down DFS traversal to compute exact latencies, skew, WL, fanout, and emit wires.
        std::vector<int> stack{0};
        local_nodes[0].latency_ns = 0.0;
        local_nodes[0].depth = 0;
        DBU net_wl_dbu = 0;

        while (!stack.empty()) {
            const int u = stack.back();
            stack.pop_back();
            const CTSNode& nu = local_nodes[static_cast<size_t>(u)];
            if (!nu.is_sink) {
                res.max_fanout_observed = std::max(res.max_fanout_observed, static_cast<int>(nu.children.size()));
            }
            if (nu.is_buffer) ++res.buffer_count;
            if (nu.is_sink) {
                ++res.sink_count;
                global_min_lat = std::min(global_min_lat, nu.latency_ns);
                global_max_lat = std::max(global_max_lat, nu.latency_ns);
            } else if (!nu.is_source && params.write_wires_to_design && li.h_layer != li.v_layer) {
                emit_clock_pin_vias(design, nid, nu.pos, li.h_layer, li, mfg);
            }
            for (int v : nu.children) {
                CTSNode& nv = local_nodes[static_cast<size_t>(v)];
                const DBU dist_dbu = std::abs(nv.pos.x - nu.pos.x) + std::abs(nv.pos.y - nu.pos.y);
                net_wl_dbu += dist_dbu;
                const double dist_um = design.tech.dbu_to_um(dist_dbu);
                const double seg_delay = dist_um * params.wire_delay_ns_per_um;
                const double buf_delay = nv.is_buffer ? params.buffer_delay_ns : 0.0;
                nv.latency_ns = nu.latency_ns + seg_delay + buf_delay;
                nv.depth = nu.depth + 1;
                if (params.write_wires_to_design) {
                    emit_clock_edge_wires(design, nid, nu.pos, nv.pos, li, mfg);
                }
                stack.push_back(v);
            }
        }

        res.clock_wl_um += design.tech.dbu_to_um(net_wl_dbu);
        if (params.write_wires_to_design) {
            design.nets[nid].is_routed = true;
            design.nets[nid].routed_wl = net_wl_dbu;
        }

        // Remap local IDs into global res.tree_nodes vector.
        const int id_offset = static_cast<int>(res.tree_nodes.size());
        for (auto& node : local_nodes) {
            node.id += id_offset;
            if (node.parent_id >= 0) node.parent_id += id_offset;
            for (int& c : node.children) c += id_offset;
            res.tree_nodes.push_back(std::move(node));
        }
    }

    if (res.sink_count == 0) {
        res.ok = false;
        res.message = "Clock net(s) found but contain zero sinks.";
        const auto t1 = std::chrono::steady_clock::now();
        res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    }

    res.min_latency_ns = global_min_lat;
    res.max_latency_ns = global_max_lat;
    res.clock_skew_ns = global_max_lat - global_min_lat;

    // P_dyn [mW] = C_total [pF] * V^2 [V^2] * f [GHz] + N_buf * E_int [pJ] * f [GHz]
    const double wire_cap_pf = res.clock_wl_um * li.avg_cap_pf_per_um;
    const double buf_cap_pf = static_cast<double>(res.buffer_count) * params.buffer_cap_pf;
    const double total_cap_pf = wire_cap_pf + buf_cap_pf + total_sink_cap_pf;
    const double v2 = params.voltage_v * params.voltage_v;
    const double internal_mw = static_cast<double>(res.buffer_count) * params.buffer_internal_pj * params.frequency_ghz;
    res.estimated_clock_power_mw = total_cap_pf * v2 * params.frequency_ghz + internal_mw;
    res.ok = true;

    std::ostringstream oss;
    oss << res.algo_name << " CTS complete: sinks=" << res.sink_count
        << ", buffers=" << res.buffer_count
        << ", max_fanout=" << res.max_fanout_observed
        << ", WL=" << res.clock_wl_um << " um"
        << ", skew=" << res.clock_skew_ns << " ns"
        << ", power=" << res.estimated_clock_power_mw << " mW.";
    res.message = oss.str();

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace edastudio
