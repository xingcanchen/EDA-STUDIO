#include "edastudio/db.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stack>
#include <unordered_set>

#include "nlohmann/json.hpp"

namespace edastudio {

using json = nlohmann::json;

namespace {

bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string normalize_layer_alias(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (out.size() >= 6 && out.compare(0, 5, "metal") == 0) {
        return "m" + out.substr(5);
    }
    return out;
}

struct IntervalPos {
    size_t i0 = 0;
    size_t i1 = 0;
    double t = 0.0;
};

IntervalPos locate_interval(const std::vector<double>& axis, double x) {
    IntervalPos r;
    const size_t n = axis.size();
    if (n <= 1) return r;
    if (x <= axis.front()) {
        r.i0 = 0; r.i1 = 0; r.t = 0.0;
        return r;
    }
    if (x >= axis.back()) {
        r.i0 = n - 1; r.i1 = n - 1; r.t = 0.0;
        return r;
    }
    auto it = std::upper_bound(axis.begin(), axis.end(), x);
    size_t idx = static_cast<size_t>(it - axis.begin());
    r.i0 = idx - 1;
    r.i1 = idx;
    const double span = axis[r.i1] - axis[r.i0];
    r.t = (span > 1e-18) ? (x - axis[r.i0]) / span : 0.0;
    return r;
}

// Iterative Tarjan SCC to detect combinational loops safely on very deep/large graphs.
void find_combinational_loops_tarjan(
    const Design& design,
    std::vector<std::vector<std::string>>& out_loops,
    size_t& out_count,
    size_t max_recorded_paths = 20)
{
    out_loops.clear();
    out_count = 0;
    const size_t n = design.instances.size();
    if (n == 0) return;

    std::vector<uint8_t> is_seq(n, 0);
    for (size_t i = 0; i < n; ++i) {
        const auto& inst = design.instances[i];
        if (inst.cell_id != INVALID_ID && inst.cell_id < design.lib.cells.size()) {
            const Cell& c = design.lib.cells[inst.cell_id];
            if (c.is_sequential()) is_seq[i] = 1;
        }
    }

    // Build adjacency list: non-sequential driver -> non-sequential sink
    std::vector<std::vector<ObjId>> adj(n);
    std::vector<uint8_t> has_self_loop(n, 0);
    std::vector<ObjId> drivers;
    std::vector<ObjId> sinks;

    for (const auto& net : design.nets) {
        if (net.use == NetUse::Clock || net.use == NetUse::Power || net.use == NetUse::Ground) {
            continue;
        }
        if (net.pin_ids.size() < 2) continue;
        drivers.clear();
        sinks.clear();
        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& p = design.pins[pid];
            if (p.inst_id == INVALID_ID || p.inst_id >= n) continue;
            if (is_seq[p.inst_id]) continue;
            if (p.dir == PinDir::Output || p.dir == PinDir::InOut) {
                drivers.push_back(p.inst_id);
            }
            if (p.dir == PinDir::Input || p.dir == PinDir::InOut) {
                sinks.push_back(p.inst_id);
            }
        }
        if (drivers.empty() || sinks.empty()) continue;
        for (ObjId d : drivers) {
            for (ObjId s : sinks) {
                if (d == s) {
                    // Only flag self-loop if the cell actually has an output->input feedback on same net
                    has_self_loop[d] = 1;
                } else {
                    adj[d].push_back(s);
                }
            }
        }
    }

    std::vector<int32_t> index(n, -1);
    std::vector<int32_t> lowlink(n, 0);
    std::vector<uint8_t> on_stack(n, 0);
    std::vector<ObjId> tarjan_stack;
    tarjan_stack.reserve(std::min<size_t>(n, 1024));
    int32_t current_index = 0;

    struct Frame {
        ObjId v;
        size_t next_edge;
    };
    std::vector<Frame> call_stack;
    call_stack.reserve(std::min<size_t>(n, 1024));

    for (ObjId start = 0; start < static_cast<ObjId>(n); ++start) {
        if (is_seq[start] || index[start] != -1) continue;
        if (adj[start].empty() && !has_self_loop[start]) {
            index[start] = current_index;
            lowlink[start] = current_index;
            ++current_index;
            continue;
        }

        index[start] = lowlink[start] = current_index++;
        tarjan_stack.push_back(start);
        on_stack[start] = 1;
        call_stack.push_back({start, 0});

        while (!call_stack.empty()) {
            Frame& top = call_stack.back();
            if (top.next_edge < adj[top.v].size()) {
                ObjId w = adj[top.v][top.next_edge++];
                if (index[w] == -1) {
                    index[w] = lowlink[w] = current_index++;
                    tarjan_stack.push_back(w);
                    on_stack[w] = 1;
                    call_stack.push_back({w, 0});
                } else if (on_stack[w]) {
                    lowlink[top.v] = std::min(lowlink[top.v], index[w]);
                }
            } else {
                ObjId v = top.v;
                call_stack.pop_back();
                if (!call_stack.empty()) {
                    ObjId parent = call_stack.back().v;
                    lowlink[parent] = std::min(lowlink[parent], lowlink[v]);
                }
                if (lowlink[v] == index[v]) {
                    std::vector<ObjId> scc;
                    while (true) {
                        ObjId w = tarjan_stack.back();
                        tarjan_stack.pop_back();
                        on_stack[w] = 0;
                        scc.push_back(w);
                        if (w == v) break;
                    }
                    if (scc.size() > 1 || (scc.size() == 1 && has_self_loop[scc[0]])) {
                        ++out_count;
                        if (out_loops.size() < max_recorded_paths) {
                            std::vector<std::string> path;
                            path.reserve(std::min<size_t>(scc.size(), 32));
                            for (size_t k = 0; k < scc.size() && k < 32; ++k) {
                                path.push_back(design.instances[scc[k]].name);
                            }
                            out_loops.push_back(std::move(path));
                        }
                    }
                }
            }
        }
    }
}

// JSON helpers
json rect_to_json(const RectI& r) { return json::array({r.x0, r.y0, r.x1, r.y1}); }
RectI rect_from_json(const json& j) {
    if (!j.is_array() || j.size() < 4) return RectI{};
    return RectI{j[0].get<DBU>(), j[1].get<DBU>(), j[2].get<DBU>(), j[3].get<DBU>()};
}
json pt_to_json(const PointI& p) { return json::array({p.x, p.y}); }
PointI pt_from_json(const json& j) {
    if (!j.is_array() || j.size() < 2) return PointI{};
    return PointI{j[0].get<DBU>(), j[1].get<DBU>()};
}

json lut_to_json(const LUT2D& l) {
    return json{{"index_1", l.index_1}, {"index_2", l.index_2}, {"values", l.values}};
}
LUT2D lut_from_json(const json& j) {
    LUT2D l;
    if (!j.is_object()) return l;
    if (j.contains("index_1")) l.index_1 = j["index_1"].get<std::vector<double>>();
    if (j.contains("index_2")) l.index_2 = j["index_2"].get<std::vector<double>>();
    if (j.contains("values")) l.values = j["values"].get<std::vector<double>>();
    return l;
}

} // namespace

// ---------- LUT2D ----------

double LUT2D::eval(double slew, double load) const {
    if (empty()) return 0.0;
    const size_t n1 = index_1.size();
    const size_t n2 = index_2.size();
    const IntervalPos p1 = locate_interval(index_1, slew);
    const IntervalPos p2 = locate_interval(index_2, load);

    auto at = [&](size_t i, size_t j) -> double {
        const size_t idx = i * n2 + j;
        if (idx < values.size()) return values[idx];
        return values.back();
    };

    const double v00 = at(p1.i0, p2.i0);
    const double v01 = at(p1.i0, p2.i1);
    const double v10 = at(p1.i1, p2.i0);
    const double v11 = at(p1.i1, p2.i1);

    const double w0 = (1.0 - p1.t) * v00 + p1.t * v10;
    const double w1 = (1.0 - p1.t) * v01 + p1.t * v11;
    (void)n1;
    return (1.0 - p2.t) * w0 + p2.t * w1;
}

// ---------- Cell ----------

int Cell::find_pin(const std::string& pin_name) const {
    for (size_t i = 0; i < pins.size(); ++i) {
        if (pins[i].name == pin_name) return static_cast<int>(i);
    }
    return -1;
}

// ---------- Technology ----------

ObjId Technology::find_layer(const std::string& layer_name) const {
    for (const auto& l : layers) {
        if (l.name == layer_name) return l.id;
    }
    const std::string norm = normalize_layer_alias(layer_name);
    for (const auto& l : layers) {
        if (iequals(l.name, layer_name) || normalize_layer_alias(l.name) == norm) {
            return l.id;
        }
    }
    return INVALID_ID;
}

ObjId Technology::find_site(const std::string& site_name) const {
    for (const auto& s : sites) {
        if (s.name == site_name) return s.id;
    }
    for (const auto& s : sites) {
        if (iequals(s.name, site_name)) return s.id;
    }
    return INVALID_ID;
}

void Technology::ensure_default_layers() {
    if (sites.empty()) {
        Site s;
        s.id = 0;
        s.name = "FreePDK45_38x28_10R_NP_162NW_34O";
        s.site_class = "CORE";
        s.width = um_to_dbu(0.19);
        s.height = um_to_dbu(1.40);
        sites.push_back(std::move(s));
    }

    bool has_routing = false;
    for (const auto& l : layers) {
        if (l.type == LayerType::Routing) {
            has_routing = true;
            break;
        }
    }
    if (has_routing) return;

    struct LayerSpec {
        const char* name;
        LayerDir dir;
        int metal_idx;
        double pitch_um;
        double width_um;
        double spacing_um;
        double offset_um;
        double r_ohm_per_um;
        double c_pf_per_um;
        double via_enc_um;
    };
    // Realistic Nangate45-compatible M1..M6 stack (alternating H/V)
    constexpr LayerSpec specs[] = {
        {"metal1", LayerDir::Horizontal, 0, 0.14, 0.07, 0.065, 0.07, 0.38, 0.00018, 0.02},
        {"metal2", LayerDir::Vertical,   1, 0.19, 0.07, 0.070, 0.095, 0.25, 0.00016, 0.02},
        {"metal3", LayerDir::Horizontal, 2, 0.14, 0.07, 0.070, 0.07, 0.25, 0.00015, 0.02},
        {"metal4", LayerDir::Vertical,   3, 0.28, 0.14, 0.140, 0.14, 0.21, 0.00013, 0.03},
        {"metal5", LayerDir::Horizontal, 4, 0.28, 0.14, 0.140, 0.14, 0.21, 0.00012, 0.03},
        {"metal6", LayerDir::Vertical,   5, 0.28, 0.14, 0.140, 0.14, 0.18, 0.00011, 0.03},
    };

    layers.clear();
    for (const auto& sp : specs) {
        Layer l;
        l.id = static_cast<ObjId>(layers.size());
        l.name = sp.name;
        l.type = LayerType::Routing;
        l.dir = sp.dir;
        l.metal_index = sp.metal_idx;
        l.pitch = um_to_dbu(sp.pitch_um);
        l.width = um_to_dbu(sp.width_um);
        l.spacing = um_to_dbu(sp.spacing_um);
        l.offset = um_to_dbu(sp.offset_um);
        l.resistance_ohm_per_um = sp.r_ohm_per_um;
        l.cap_pf_per_um = sp.c_pf_per_um;
        l.via_enclosure = um_to_dbu(sp.via_enc_um);
        layers.push_back(std::move(l));
    }

    if (via_defs.empty()) {
        for (size_t i = 0; i + 1 < layers.size(); ++i) {
            ViaDef vd;
            vd.id = static_cast<ObjId>(via_defs.size());
            vd.name = "via" + std::to_string(i + 1);
            vd.lower_layer = layers[i].id;
            vd.upper_layer = layers[i + 1].id;
            vd.cut_size = (i < 3) ? um_to_dbu(0.07) : um_to_dbu(0.14);
            vd.enclosure_lower = um_to_dbu(0.02);
            vd.enclosure_upper = um_to_dbu(0.02);
            vd.resistance_ohm = (i < 3) ? 5.0 : 3.0;
            via_defs.push_back(std::move(vd));
        }
    }
}

// ---------- Library ----------

ObjId Library::add_cell(Cell c) {
    auto it = cell_by_name.find(c.name);
    if (it != cell_by_name.end() && it->second < cells.size()) {
        c.id = it->second;
        cells[it->second] = std::move(c);
        return it->second;
    }
    const ObjId id = static_cast<ObjId>(cells.size());
    c.id = id;
    cell_by_name[c.name] = id;
    cells.push_back(std::move(c));
    return id;
}

ObjId Library::find_cell(const std::string& name) const {
    auto it = cell_by_name.find(name);
    return it != cell_by_name.end() ? it->second : INVALID_ID;
}

// ---------- SpatialGrid (CSR Uniform Grid) ----------

void SpatialGrid::build(const RectI& bounds, int nx, int ny, const std::vector<RectI>& rects) {
    bounds_ = bounds;
    nx_ = std::max(1, nx);
    ny_ = std::max(1, ny);
    const DBU bw = std::max<DBU>(1, bounds_.width());
    const DBU bh = std::max<DBU>(1, bounds_.height());
    cell_w_ = std::max<DBU>(1, (bw + nx_ - 1) / nx_);
    cell_h_ = std::max<DBU>(1, (bh + ny_ - 1) / ny_);

    const size_t ncells = static_cast<size_t>(nx_) * static_cast<size_t>(ny_);
    std::vector<uint32_t> counts(ncells, 0);

    auto to_cell_range = [&](const RectI& r, int& gx0, int& gy0, int& gx1, int& gy1) {
        gx0 = static_cast<int>(std::clamp<DBU>((r.x0 - bounds_.x0) / cell_w_, 0, nx_ - 1));
        gx1 = static_cast<int>(std::clamp<DBU>((r.x1 - bounds_.x0) / cell_w_, 0, nx_ - 1));
        gy0 = static_cast<int>(std::clamp<DBU>((r.y0 - bounds_.y0) / cell_h_, 0, ny_ - 1));
        gy1 = static_cast<int>(std::clamp<DBU>((r.y1 - bounds_.y0) / cell_h_, 0, ny_ - 1));
        if (gx1 < gx0) std::swap(gx0, gx1);
        if (gy1 < gy0) std::swap(gy0, gy1);
    };

    for (size_t i = 0; i < rects.size(); ++i) {
        if (!rects[i].valid()) continue;
        int gx0, gy0, gx1, gy1;
        to_cell_range(rects[i], gx0, gy0, gx1, gy1);
        for (int y = gy0; y <= gy1; ++y) {
            const size_t row_off = static_cast<size_t>(y) * static_cast<size_t>(nx_);
            for (int x = gx0; x <= gx1; ++x) {
                ++counts[row_off + static_cast<size_t>(x)];
            }
        }
    }

    offsets_.assign(ncells + 1, 0);
    for (size_t c = 0; c < ncells; ++c) {
        offsets_[c + 1] = offsets_[c] + counts[c];
    }

    items_.assign(offsets_.back(), 0);
    std::vector<uint32_t> cursor = offsets_;
    for (size_t i = 0; i < rects.size(); ++i) {
        if (!rects[i].valid()) continue;
        int gx0, gy0, gx1, gy1;
        to_cell_range(rects[i], gx0, gy0, gx1, gy1);
        const ObjId oid = static_cast<ObjId>(i);
        for (int y = gy0; y <= gy1; ++y) {
            const size_t row_off = static_cast<size_t>(y) * static_cast<size_t>(nx_);
            for (int x = gx0; x <= gx1; ++x) {
                items_[cursor[row_off + static_cast<size_t>(x)]++] = oid;
            }
        }
    }
}

void SpatialGrid::query(const RectI& region, std::vector<ObjId>& out) const {
    out.clear();
    if (!built() || !region.valid()) return;

    int gx0 = static_cast<int>(std::clamp<DBU>((region.x0 - bounds_.x0) / cell_w_, 0, nx_ - 1));
    int gx1 = static_cast<int>(std::clamp<DBU>((region.x1 - bounds_.x0) / cell_w_, 0, nx_ - 1));
    int gy0 = static_cast<int>(std::clamp<DBU>((region.y0 - bounds_.y0) / cell_h_, 0, ny_ - 1));
    int gy1 = static_cast<int>(std::clamp<DBU>((region.y1 - bounds_.y0) / cell_h_, 0, ny_ - 1));
    if (gx1 < gx0) std::swap(gx0, gx1);
    if (gy1 < gy0) std::swap(gy0, gy1);

    for (int y = gy0; y <= gy1; ++y) {
        const size_t row_off = static_cast<size_t>(y) * static_cast<size_t>(nx_);
        for (int x = gx0; x <= gx1; ++x) {
            const size_t cid = row_off + static_cast<size_t>(x);
            const uint32_t b = offsets_[cid];
            const uint32_t e = offsets_[cid + 1];
            out.insert(out.end(), items_.begin() + b, items_.begin() + e);
        }
    }

    if (out.size() > 1) {
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
}

// ---------- Design: Entity creation & lookup ----------

ObjId Design::add_instance(const std::string& inst_name, const std::string& cell_name,
                           const std::string& module_path) {
    Instance inst;
    inst.id = static_cast<ObjId>(instances.size());
    inst.name = inst_name;
    inst.cell_name = cell_name;
    inst.module_path = module_path;
    const ObjId cid = lib.find_cell(cell_name);
    if (cid != INVALID_ID && cid < lib.cells.size()) {
        const Cell& c = lib.cells[cid];
        inst.cell_id = cid;
        inst.width = c.width;
        inst.height = c.height;
        inst.is_macro = c.is_macro();
    }
    inst_by_name.emplace(inst.name, inst.id);
    const ObjId id = inst.id;
    instances.push_back(std::move(inst));
    return id;
}

ObjId Design::add_port(const std::string& port_name, PinDir dir) {
    Port p;
    p.id = static_cast<ObjId>(ports.size());
    p.name = port_name;
    p.dir = dir;
    port_by_name.emplace(p.name, p.id);
    const ObjId id = p.id;
    ports.push_back(std::move(p));
    return id;
}

ObjId Design::add_net(const std::string& net_name, NetUse use) {
    Net n;
    n.id = static_cast<ObjId>(nets.size());
    n.name = net_name;
    n.use = use;
    net_by_name.emplace(n.name, n.id);
    const ObjId id = n.id;
    nets.push_back(std::move(n));
    return id;
}

ObjId Design::add_pin_to_inst(ObjId inst_id, const std::string& pin_name, PinDir dir,
                              ObjId net_id, PointI offset, double cap_pf, bool is_clock) {
    if (inst_id >= instances.size()) return INVALID_ID;
    Pin p;
    p.id = static_cast<ObjId>(pins.size());
    p.name = pin_name;
    p.inst_id = inst_id;
    p.port_id = INVALID_ID;
    p.net_id = net_id;
    p.dir = dir;
    p.offset = offset;
    p.cap_pf = cap_pf;
    p.is_clock = is_clock;

    const ObjId pid = p.id;
    pins.push_back(std::move(p));
    instances[inst_id].pin_ids.push_back(pid);
    if (net_id != INVALID_ID && net_id < nets.size()) {
        nets[net_id].pin_ids.push_back(pid);
    }
    return pid;
}

ObjId Design::add_pin_to_port(ObjId port_id, ObjId net_id) {
    if (port_id >= ports.size()) return INVALID_ID;
    Port& port = ports[port_id];
    Pin p;
    p.id = static_cast<ObjId>(pins.size());
    p.name = port.name;
    p.inst_id = INVALID_ID;
    p.port_id = port_id;
    p.net_id = net_id;
    p.dir = port.dir;
    p.offset = {0, 0};
    p.cap_pf = 0.0;
    p.is_clock = false;

    port.net_id = net_id;
    const ObjId pid = p.id;
    pins.push_back(std::move(p));
    if (net_id != INVALID_ID && net_id < nets.size()) {
        nets[net_id].pin_ids.push_back(pid);
    }
    return pid;
}

ObjId Design::add_row(const std::string& row_name, DBU x0, DBU y0, DBU site_w, DBU site_h,
                      int n_sites, Orient orient) {
    Row r;
    r.id = static_cast<ObjId>(rows.size());
    r.name = row_name;
    r.x0 = x0;
    r.y0 = y0;
    r.site_width = site_w;
    r.site_height = site_h;
    r.num_sites = n_sites;
    r.orient = orient;
    if (!tech.sites.empty()) r.site_id = tech.sites[0].id;
    row_by_name.emplace(r.name, r.id);
    const ObjId id = r.id;
    rows.push_back(std::move(r));
    return id;
}

ObjId Design::add_blockage(const std::string& blk_name, BlockageType type, RectI rect, int layer_idx) {
    Blockage b;
    b.id = static_cast<ObjId>(blockages.size());
    b.name = blk_name;
    b.type = type;
    b.rect = rect;
    b.layer_idx = layer_idx;
    const ObjId id = b.id;
    blockages.push_back(std::move(b));
    return id;
}

ObjId Design::add_region(const std::string& reg_name, const std::vector<RectI>& boxes, bool is_fence) {
    Region reg;
    reg.id = static_cast<ObjId>(regions.size());
    reg.name = reg_name;
    reg.boxes = boxes;
    reg.is_fence = is_fence;
    const ObjId id = reg.id;
    regions.push_back(std::move(reg));
    return id;
}

ObjId Design::add_clock(const std::string& clk_name, const std::string& target,
                        double period_ns, double uncertainty_ns) {
    ClockDef c;
    c.id = static_cast<ObjId>(clocks.size());
    c.name = clk_name;
    c.port_or_pin = target;
    c.period_ns = period_ns;
    c.uncertainty_ns = uncertainty_ns;
    c.waveform_rise_ns = 0.0;
    c.waveform_fall_ns = period_ns * 0.5;
    const ObjId id = c.id;
    clocks.push_back(std::move(c));
    return id;
}

ObjId Design::find_inst(const std::string& inst_name) const {
    auto it = inst_by_name.find(inst_name);
    return it != inst_by_name.end() ? it->second : INVALID_ID;
}

ObjId Design::find_net(const std::string& net_name) const {
    auto it = net_by_name.find(net_name);
    return it != net_by_name.end() ? it->second : INVALID_ID;
}

ObjId Design::find_port(const std::string& port_name) const {
    auto it = port_by_name.find(port_name);
    return it != port_by_name.end() ? it->second : INVALID_ID;
}

PointI Design::pin_location(ObjId pin_id) const {
    if (pin_id >= pins.size()) return PointI{0, 0};
    const Pin& p = pins[pin_id];
    if (p.inst_id != INVALID_ID && p.inst_id < instances.size()) {
        const Instance& inst = instances[p.inst_id];
        return transform_point(p.offset, inst.width, inst.height, inst.orient, {inst.x, inst.y});
    }
    if (p.port_id != INVALID_ID && p.port_id < ports.size()) {
        const Port& port = ports[p.port_id];
        return PointI{port.x, port.y};
    }
    return p.offset;
}

void Design::rebuild_maps() {
    lib.cell_by_name.clear();
    lib.cell_by_name.reserve(lib.cells.size());
    for (ObjId i = 0; i < static_cast<ObjId>(lib.cells.size()); ++i) {
        lib.cells[i].id = i;
        lib.cell_by_name.emplace(lib.cells[i].name, i);
    }

    inst_by_name.clear();
    inst_by_name.reserve(instances.size());
    for (ObjId i = 0; i < static_cast<ObjId>(instances.size()); ++i) {
        instances[i].id = i;
        inst_by_name.emplace(instances[i].name, i);
    }

    net_by_name.clear();
    net_by_name.reserve(nets.size());
    for (ObjId i = 0; i < static_cast<ObjId>(nets.size()); ++i) {
        nets[i].id = i;
        net_by_name.emplace(nets[i].name, i);
    }

    port_by_name.clear();
    port_by_name.reserve(ports.size());
    for (ObjId i = 0; i < static_cast<ObjId>(ports.size()); ++i) {
        ports[i].id = i;
        port_by_name.emplace(ports[i].name, i);
    }

    row_by_name.clear();
    row_by_name.reserve(rows.size());
    for (ObjId i = 0; i < static_cast<ObjId>(rows.size()); ++i) {
        rows[i].id = i;
        row_by_name.emplace(rows[i].name, i);
    }
}

void Design::sync_instance_sizes_from_lib() {
    for (auto& inst : instances) {
        ObjId cid = lib.find_cell(inst.cell_name);
        if (cid == INVALID_ID && inst.cell_id < lib.cells.size()) {
            cid = inst.cell_id;
        }
        if (cid == INVALID_ID || cid >= lib.cells.size()) continue;
        const Cell& c = lib.cells[cid];
        inst.cell_id = cid;
        inst.width = c.width;
        inst.height = c.height;
        inst.is_macro = c.is_macro();
        for (ObjId pid : inst.pin_ids) {
            if (pid >= pins.size()) continue;
            Pin& p = pins[pid];
            const int cpi = c.find_pin(p.name);
            if (cpi >= 0) {
                const CellPinDef& cpd = c.pins[static_cast<size_t>(cpi)];
                p.dir = cpd.dir;
                p.offset = cpd.offset;
                p.cap_pf = cpd.cap_pf;
                p.is_clock = cpd.is_clock;
            }
        }
    }
}

void Design::clear_routing() {
    wires.clear();
    vias.clear();
    for (auto& n : nets) {
        n.is_routed = false;
        n.routed_wl = 0;
        n.num_vias = 0;
    }
}

// ---------- Metrics ----------

DBU Design::compute_net_hpwl(ObjId net_id) const {
    if (net_id >= nets.size()) return 0;
    const Net& n = nets[net_id];
    if (n.pin_ids.size() < 2) return 0;
    DBU minx = std::numeric_limits<DBU>::max();
    DBU miny = std::numeric_limits<DBU>::max();
    DBU maxx = std::numeric_limits<DBU>::min();
    DBU maxy = std::numeric_limits<DBU>::min();
    size_t valid_cnt = 0;
    for (ObjId pid : n.pin_ids) {
        if (pid >= pins.size()) continue;
        const PointI pt = pin_location(pid);
        minx = std::min(minx, pt.x);
        miny = std::min(miny, pt.y);
        maxx = std::max(maxx, pt.x);
        maxy = std::max(maxy, pt.y);
        ++valid_cnt;
    }
    if (valid_cnt < 2) return 0;
    return (maxx - minx) + (maxy - miny);
}

DBU Design::compute_hpwl(bool include_clock) const {
    DBU total = 0;
    for (ObjId nid = 0; nid < static_cast<ObjId>(nets.size()); ++nid) {
        const Net& n = nets[nid];
        if (n.use == NetUse::Power || n.use == NetUse::Ground) continue;
        if (!include_clock && n.use == NetUse::Clock) continue;
        total += compute_net_hpwl(nid);
    }
    return total;
}

double Design::total_cell_area_um2() const {
    double total = 0.0;
    for (const auto& inst : instances) {
        if (inst.is_macro) continue;
        if (inst.width > 0 && inst.height > 0) {
            total += tech.dbu_to_um(inst.width) * tech.dbu_to_um(inst.height);
        } else if (inst.cell_id < lib.cells.size()) {
            total += lib.cells[inst.cell_id].area_um2;
        }
    }
    return total;
}

double Design::total_macro_area_um2() const {
    double total = 0.0;
    for (const auto& inst : instances) {
        if (!inst.is_macro) continue;
        if (inst.width > 0 && inst.height > 0) {
            total += tech.dbu_to_um(inst.width) * tech.dbu_to_um(inst.height);
        } else if (inst.cell_id < lib.cells.size()) {
            total += lib.cells[inst.cell_id].area_um2;
        }
    }
    return total;
}

double Design::core_area_um2() const {
    return tech.dbu_to_um(core_area.width()) * tech.dbu_to_um(core_area.height());
}

double Design::utilization() const {
    const double core = core_area_um2();
    if (core <= 1e-12) return 0.0;
    return (total_cell_area_um2() + total_macro_area_um2()) / core;
}

double Design::total_routed_wl_um() const {
    if (!wires.empty()) {
        DBU sig = 0;
        DBU all = 0;
        for (const auto& w : wires) {
            const DBU len = w.length();
            all += len;
            if (!w.is_special) sig += len;
        }
        return tech.dbu_to_um(sig > 0 ? sig : all);
    }
    DBU total = 0;
    for (const auto& n : nets) {
        total += n.routed_wl;
    }
    return tech.dbu_to_um(total);
}

size_t Design::movable_instance_count() const {
    size_t cnt = 0;
    for (const auto& inst : instances) {
        if (!inst.is_fixed()) ++cnt;
    }
    return cnt;
}

size_t Design::sequential_instance_count() const {
    size_t cnt = 0;
    for (const auto& inst : instances) {
        if (inst.cell_id < lib.cells.size() && lib.cells[inst.cell_id].is_sequential()) {
            ++cnt;
        }
    }
    return cnt;
}

size_t Design::macro_count() const {
    size_t cnt = 0;
    for (const auto& inst : instances) {
        if (inst.is_macro) ++cnt;
    }
    return cnt;
}

// ---------- Spatial queries ----------

SpatialGrid Design::build_instance_grid(int nx, int ny) const {
    RectI bounds = die_area;
    bounds.unite(core_area);
    std::vector<RectI> rects;
    rects.reserve(instances.size());
    for (const auto& inst : instances) {
        RectI b = inst.bbox();
        bounds.unite(b);
        rects.push_back(b);
    }
    SpatialGrid grid;
    grid.build(bounds, nx, ny, rects);
    return grid;
}

// ---------- Validation ----------

IntegrityReport Design::validate(bool check_overlap, bool check_loops) const {
    IntegrityReport rep;

    // 1. Unknown cells & duplicate instances
    std::unordered_set<std::string> seen_names;
    seen_names.reserve(instances.size() * 2 + 1);
    size_t placed_count = 0;
    for (const auto& inst : instances) {
        if (lib.find_cell(inst.cell_name) == INVALID_ID && inst.cell_id >= lib.cells.size()) {
            ++rep.unknown_cells;
            if (rep.unknown_cells <= 50) {
                rep.add("ERROR", "UNKNOWN_CELL",
                        "Instance '" + inst.name + "' references unknown cell '" + inst.cell_name + "'",
                        inst.name);
            }
        }
        if (!seen_names.insert(inst.name).second) {
            ++rep.duplicate_instances;
            if (rep.duplicate_instances <= 50) {
                rep.add("ERROR", "DUPLICATE_INSTANCE",
                        "Duplicate instance name '" + inst.name + "'", inst.name);
            }
        }
        if (inst.status != PlaceStatus::Unplaced) {
            ++placed_count;
            if (die_area.valid() && !die_area.empty() && !die_area.contains(inst.bbox())) {
                ++rep.out_of_bounds_instances;
                if (rep.out_of_bounds_instances <= 50) {
                    rep.add("ERROR", "OUT_OF_BOUNDS",
                            "Instance '" + inst.name + "' extends outside die area", inst.name);
                }
            }
        }
    }

    // 2. Floating nets & multi-driver nets
    for (const auto& net : nets) {
        if (net.pin_ids.empty()) {
            ++rep.floating_nets;
            if (rep.floating_nets <= 50) {
                rep.add("WARNING", "FLOATING_NET",
                        "Net '" + net.name + "' has no connected pins", net.name);
            }
            continue;
        }
        if (net.use == NetUse::Power || net.use == NetUse::Ground) continue;
        size_t driver_count = 0;
        for (ObjId pid : net.pin_ids) {
            if (pid >= pins.size()) continue;
            const Pin& p = pins[pid];
            if (p.inst_id != INVALID_ID) {
                if (p.dir == PinDir::Output) ++driver_count;
            } else if (p.port_id != INVALID_ID) {
                if (p.dir == PinDir::Input) ++driver_count;
            }
        }
        if (driver_count > 1) {
            ++rep.multi_driver_nets;
            if (rep.multi_driver_nets <= 50) {
                rep.add("ERROR", "MULTI_DRIVER",
                        "Net '" + net.name + "' has " + std::to_string(driver_count) + " drivers",
                        net.name);
            }
        }
    }

    // 3. Overlap check using CSR SpatialGrid (fast on 100K-1M instances)
    if (check_overlap && placed_count > 1) {
        const int gdim = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(placed_count))), 16, 256);
        std::vector<RectI> placed_rects;
        std::vector<ObjId> placed_ids;
        placed_rects.reserve(placed_count);
        placed_ids.reserve(placed_count);
        RectI bounds = die_area;
        bool first_rect = !bounds.valid() || bounds.empty();
        for (ObjId i = 0; i < static_cast<ObjId>(instances.size()); ++i) {
            const auto& inst = instances[i];
            if (inst.status == PlaceStatus::Unplaced) continue;
            RectI b = inst.bbox();
            if (b.empty()) continue;
            if (first_rect) {
                bounds = b;
                first_rect = false;
            } else {
                bounds.unite(b);
            }
            placed_rects.push_back(b);
            placed_ids.push_back(i);
        }

        if (placed_rects.size() > 1) {
            SpatialGrid grid;
            grid.build(bounds, gdim, gdim, placed_rects);
            std::vector<ObjId> candidates;
            constexpr size_t MAX_OVERLAP_COUNT = 1000000;
            for (size_t a = 0; a < placed_rects.size() && rep.overlapping_pairs < MAX_OVERLAP_COUNT; ++a) {
                grid.query(placed_rects[a], candidates);
                for (ObjId b : candidates) {
                    if (b <= a) continue;
                    if (placed_rects[a].intersects_strict(placed_rects[b])) {
                        ++rep.overlapping_pairs;
                        if (rep.overlapping_pairs <= 50) {
                            const auto& ia = instances[placed_ids[a]];
                            const auto& ib = instances[placed_ids[b]];
                            rep.add("ERROR", "OVERLAP",
                                    "Overlap between '" + ia.name + "' and '" + ib.name + "'", ia.name);
                        }
                        if (rep.overlapping_pairs >= MAX_OVERLAP_COUNT) break;
                    }
                }
            }
        }
    }

    // 4. Combinational loops (iterative Tarjan SCC)
    if (check_loops) {
        find_combinational_loops_tarjan(*this, rep.loop_paths, rep.combinational_loops, 20);
        for (size_t i = 0; i < rep.loop_paths.size(); ++i) {
            std::ostringstream oss;
            oss << "Combinational loop detected (" << rep.loop_paths[i].size() << " cells): ";
            for (size_t k = 0; k < rep.loop_paths[i].size(); ++k) {
                if (k) oss << " -> ";
                oss << rep.loop_paths[i][k];
            }
            rep.add("ERROR", "COMB_LOOP", oss.str(), rep.loop_paths[i][0]);
        }
    }

    return rep;
}

// ---------- Serialization ----------

std::string Design::to_json_string() const {
    json j;
    j["name"] = name;
    j["top_module"] = top_module;
    j["source_info"] = source_info;
    j["license_info"] = license_info;
    j["flow_provenance"] = flow_provenance;
    j["die_area"] = rect_to_json(die_area);
    j["core_area"] = rect_to_json(core_area);

    // Tech
    json jt;
    jt["name"] = tech.name;
    jt["dbu_per_micron"] = tech.dbu_per_micron;
    jt["manufacturing_grid"] = tech.manufacturing_grid;
    jt["nominal_voltage"] = tech.nominal_voltage;
    jt["sites"] = json::array();
    for (const auto& s : tech.sites) {
        jt["sites"].push_back({{"id", s.id}, {"name", s.name}, {"site_class", s.site_class},
                               {"width", s.width}, {"height", s.height}});
    }
    jt["layers"] = json::array();
    for (const auto& l : tech.layers) {
        jt["layers"].push_back({
            {"id", l.id}, {"name", l.name}, {"type", static_cast<int>(l.type)},
            {"dir", static_cast<int>(l.dir)}, {"metal_index", l.metal_index},
            {"pitch", l.pitch}, {"width", l.width}, {"spacing", l.spacing}, {"offset", l.offset},
            {"resistance_ohm_per_um", l.resistance_ohm_per_um},
            {"cap_pf_per_um", l.cap_pf_per_um}, {"via_enclosure", l.via_enclosure}
        });
    }
    jt["via_defs"] = json::array();
    for (const auto& v : tech.via_defs) {
        jt["via_defs"].push_back({
            {"id", v.id}, {"name", v.name}, {"lower_layer", v.lower_layer}, {"upper_layer", v.upper_layer},
            {"cut_size", v.cut_size}, {"enclosure_lower", v.enclosure_lower},
            {"enclosure_upper", v.enclosure_upper}, {"resistance_ohm", v.resistance_ohm}
        });
    }
    j["tech"] = std::move(jt);

    // Library
    json jl;
    jl["id"] = lib.id;
    jl["name"] = lib.name;
    jl["source_path"] = lib.source_path;
    jl["voltage_v"] = lib.voltage_v;
    jl["temp_c"] = lib.temp_c;
    jl["time_unit"] = lib.time_unit;
    jl["cap_unit"] = lib.cap_unit;
    jl["leakage_unit"] = lib.leakage_unit;
    jl["cells"] = json::array();
    for (const auto& c : lib.cells) {
        json jc;
        jc["id"] = c.id;
        jc["name"] = c.name;
        jc["site_name"] = c.site_name;
        jc["cell_class"] = static_cast<int>(c.cell_class);
        jc["width"] = c.width;
        jc["height"] = c.height;
        jc["area_um2"] = c.area_um2;
        jc["leakage_nw"] = c.leakage_nw;
        jc["internal_energy_pj"] = c.internal_energy_pj;
        jc["pins"] = json::array();
        for (const auto& cp : c.pins) {
            jc["pins"].push_back({
                {"name", cp.name}, {"dir", static_cast<int>(cp.dir)}, {"cap_pf", cp.cap_pf},
                {"is_clock", cp.is_clock}, {"offset", pt_to_json(cp.offset)},
                {"rect", rect_to_json(cp.rect)}, {"layer_idx", cp.layer_idx}, {"function", cp.function}
            });
        }
        jc["timing_arcs"] = json::array();
        for (const auto& ta : c.timing_arcs) {
            jc["timing_arcs"].push_back({
                {"id", ta.id}, {"from_pin", ta.from_pin}, {"to_pin", ta.to_pin},
                {"timing_type", ta.timing_type}, {"timing_sense", ta.timing_sense},
                {"base_delay_ns", ta.base_delay_ns}, {"delay_per_pf_ns", ta.delay_per_pf_ns},
                {"base_slew_ns", ta.base_slew_ns}, {"slew_per_pf_ns", ta.slew_per_pf_ns},
                {"setup_ns", ta.setup_ns}, {"hold_ns", ta.hold_ns},
                {"cell_rise", lut_to_json(ta.cell_rise)}, {"cell_fall", lut_to_json(ta.cell_fall)},
                {"rise_transition", lut_to_json(ta.rise_transition)},
                {"fall_transition", lut_to_json(ta.fall_transition)}
            });
        }
        jc["obstructions"] = json::array();
        for (const auto& ob : c.obstructions) {
            jc["obstructions"].push_back(rect_to_json(ob));
        }
        jl["cells"].push_back(std::move(jc));
    }
    j["lib"] = std::move(jl);

    // Instances
    j["instances"] = json::array();
    for (const auto& inst : instances) {
        j["instances"].push_back({
            {"id", inst.id}, {"name", inst.name}, {"module_path", inst.module_path},
            {"cell_id", inst.cell_id}, {"cell_name", inst.cell_name},
            {"x", inst.x}, {"y", inst.y}, {"width", inst.width}, {"height", inst.height},
            {"orient", static_cast<int>(inst.orient)}, {"status", static_cast<int>(inst.status)},
            {"is_macro", inst.is_macro}, {"is_clock_buffer", inst.is_clock_buffer},
            {"halo_x", inst.halo_x}, {"halo_y", inst.halo_y}, {"region_id", inst.region_id},
            {"pin_ids", inst.pin_ids}, {"attrs", inst.attrs}
        });
    }

    j["ports"] = json::array();
    for (const auto& p : ports) {
        j["ports"].push_back({
            {"id", p.id}, {"name", p.name}, {"dir", static_cast<int>(p.dir)}, {"net_id", p.net_id},
            {"x", p.x}, {"y", p.y}, {"width", p.width}, {"height", p.height},
            {"layer_idx", p.layer_idx}, {"orient", static_cast<int>(p.orient)},
            {"placed", p.placed}, {"fixed", p.fixed}
        });
    }

    j["pins"] = json::array();
    for (const auto& p : pins) {
        j["pins"].push_back({
            {"id", p.id}, {"name", p.name}, {"inst_id", p.inst_id}, {"port_id", p.port_id},
            {"net_id", p.net_id}, {"dir", static_cast<int>(p.dir)}, {"offset", pt_to_json(p.offset)},
            {"cap_pf", p.cap_pf}, {"is_clock", p.is_clock}
        });
    }

    j["nets"] = json::array();
    for (const auto& n : nets) {
        j["nets"].push_back({
            {"id", n.id}, {"name", n.name}, {"use", static_cast<int>(n.use)}, {"weight", n.weight},
            {"pin_ids", n.pin_ids}, {"is_routed", n.is_routed},
            {"routed_wl", n.routed_wl}, {"num_vias", n.num_vias}
        });
    }

    j["terminals"] = json::array();
    for (const auto& t : terminals) {
        j["terminals"].push_back({
            {"id", t.id}, {"name", t.name}, {"port_id", t.port_id}, {"net_id", t.net_id},
            {"rect", rect_to_json(t.rect)}, {"layer_idx", t.layer_idx}
        });
    }

    j["macros"] = json::array();
    for (const auto& m : macros) {
        j["macros"].push_back({
            {"inst_id", m.inst_id}, {"halo_left", m.halo_left}, {"halo_right", m.halo_right},
            {"halo_bottom", m.halo_bottom}, {"halo_top", m.halo_top}, {"allow_rotate", m.allow_rotate}
        });
    }

    j["rows"] = json::array();
    for (const auto& r : rows) {
        j["rows"].push_back({
            {"id", r.id}, {"name", r.name}, {"site_id", r.site_id}, {"x0", r.x0}, {"y0", r.y0},
            {"site_width", r.site_width}, {"site_height", r.site_height},
            {"num_sites", r.num_sites}, {"orient", static_cast<int>(r.orient)}
        });
    }

    j["tracks"] = json::array();
    for (const auto& tr : tracks) {
        j["tracks"].push_back({
            {"id", tr.id}, {"layer_idx", tr.layer_idx}, {"dir", static_cast<int>(tr.dir)},
            {"start", tr.start}, {"count", tr.count}, {"step", tr.step}
        });
    }

    j["wires"] = json::array();
    for (const auto& w : wires) {
        j["wires"].push_back({
            {"id", w.id}, {"net_id", w.net_id}, {"layer_idx", w.layer_idx},
            {"p0", pt_to_json(w.p0)}, {"p1", pt_to_json(w.p1)},
            {"width", w.width}, {"is_special", w.is_special}
        });
    }

    j["vias"] = json::array();
    for (const auto& v : vias) {
        j["vias"].push_back({
            {"id", v.id}, {"net_id", v.net_id}, {"lower_layer_idx", v.lower_layer_idx},
            {"upper_layer_idx", v.upper_layer_idx}, {"pos", pt_to_json(v.pos)},
            {"cut_size", v.cut_size}, {"enclosure", v.enclosure}
        });
    }

    j["blockages"] = json::array();
    for (const auto& b : blockages) {
        j["blockages"].push_back({
            {"id", b.id}, {"name", b.name}, {"type", static_cast<int>(b.type)},
            {"rect", rect_to_json(b.rect)}, {"layer_idx", b.layer_idx}
        });
    }

    j["regions"] = json::array();
    for (const auto& r : regions) {
        json boxes = json::array();
        for (const auto& bx : r.boxes) boxes.push_back(rect_to_json(bx));
        j["regions"].push_back({
            {"id", r.id}, {"name", r.name}, {"boxes", std::move(boxes)},
            {"is_fence", r.is_fence}, {"member_insts", r.member_insts}
        });
    }

    j["clocks"] = json::array();
    for (const auto& c : clocks) {
        j["clocks"].push_back({
            {"id", c.id}, {"name", c.name}, {"port_or_pin", c.port_or_pin},
            {"period_ns", c.period_ns}, {"uncertainty_ns", c.uncertainty_ns},
            {"transition_ns", c.transition_ns}, {"waveform_rise_ns", c.waveform_rise_ns},
            {"waveform_fall_ns", c.waveform_fall_ns}
        });
    }

    j["io_constraints"] = json::array();
    for (const auto& io : io_constraints) {
        j["io_constraints"].push_back({
            {"port_name", io.port_name}, {"is_input", io.is_input},
            {"clock_name", io.clock_name}, {"delay_ns", io.delay_ns}, {"load_pf", io.load_pf}
        });
    }

    j["hierarchy"] = json::array();
    for (const auto& h : hierarchy) {
        j["hierarchy"].push_back({
            {"name", h.name}, {"parent", h.parent},
            {"child_modules", h.child_modules}, {"instances", h.instances}
        });
    }

    return j.dump(2);
}

bool Design::save_json(const std::string& path) const {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    const std::string data = to_json_string();
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    return ofs.good();
}

Design Design::from_json_string(const std::string& json_str) {
    Design d;
    json j = json::parse(json_str);
    d.name = j.value("name", "untitled");
    d.top_module = j.value("top_module", "");
    d.source_info = j.value("source_info", "");
    d.license_info = j.value("license_info", "");
    if (j.contains("flow_provenance")) {
        d.flow_provenance = j["flow_provenance"].get<std::vector<std::string>>();
    }
    if (j.contains("die_area")) d.die_area = rect_from_json(j["die_area"]);
    if (j.contains("core_area")) d.core_area = rect_from_json(j["core_area"]);

    if (j.contains("tech")) {
        const auto& jt = j["tech"];
        d.tech.name = jt.value("name", d.tech.name);
        d.tech.dbu_per_micron = jt.value("dbu_per_micron", d.tech.dbu_per_micron);
        d.tech.manufacturing_grid = jt.value("manufacturing_grid", d.tech.manufacturing_grid);
        d.tech.nominal_voltage = jt.value("nominal_voltage", d.tech.nominal_voltage);
        if (jt.contains("sites")) {
            for (const auto& js : jt["sites"]) {
                Site s;
                s.id = js.value("id", static_cast<ObjId>(d.tech.sites.size()));
                s.name = js.value("name", "");
                s.site_class = js.value("site_class", "CORE");
                s.width = js.value("width", 190LL);
                s.height = js.value("height", 1400LL);
                d.tech.sites.push_back(std::move(s));
            }
        }
        if (jt.contains("layers")) {
            for (const auto& jl : jt["layers"]) {
                Layer l;
                l.id = jl.value("id", static_cast<ObjId>(d.tech.layers.size()));
                l.name = jl.value("name", "");
                l.type = static_cast<LayerType>(jl.value("type", 0));
                l.dir = static_cast<LayerDir>(jl.value("dir", 0));
                l.metal_index = jl.value("metal_index", 0);
                l.pitch = jl.value("pitch", 140LL);
                l.width = jl.value("width", 70LL);
                l.spacing = jl.value("spacing", 70LL);
                l.offset = jl.value("offset", 0LL);
                l.resistance_ohm_per_um = jl.value("resistance_ohm_per_um", 0.35);
                l.cap_pf_per_um = jl.value("cap_pf_per_um", 0.00018);
                l.via_enclosure = jl.value("via_enclosure", 20LL);
                d.tech.layers.push_back(std::move(l));
            }
        }
        if (jt.contains("via_defs")) {
            for (const auto& jv : jt["via_defs"]) {
                ViaDef v;
                v.id = jv.value("id", static_cast<ObjId>(d.tech.via_defs.size()));
                v.name = jv.value("name", "");
                v.lower_layer = jv.value("lower_layer", INVALID_ID);
                v.upper_layer = jv.value("upper_layer", INVALID_ID);
                v.cut_size = jv.value("cut_size", 70LL);
                v.enclosure_lower = jv.value("enclosure_lower", 20LL);
                v.enclosure_upper = jv.value("enclosure_upper", 20LL);
                v.resistance_ohm = jv.value("resistance_ohm", 5.0);
                d.tech.via_defs.push_back(std::move(v));
            }
        }
    }

    if (j.contains("lib")) {
        const auto& jl = j["lib"];
        d.lib.id = jl.value("id", INVALID_ID);
        d.lib.name = jl.value("name", "default");
        d.lib.source_path = jl.value("source_path", "");
        d.lib.voltage_v = jl.value("voltage_v", 1.1);
        d.lib.temp_c = jl.value("temp_c", 25.0);
        d.lib.time_unit = jl.value("time_unit", "ns");
        d.lib.cap_unit = jl.value("cap_unit", "pf");
        d.lib.leakage_unit = jl.value("leakage_unit", "nW");
        if (jl.contains("cells")) {
            for (const auto& jc : jl["cells"]) {
                Cell c;
                c.id = jc.value("id", static_cast<ObjId>(d.lib.cells.size()));
                c.name = jc.value("name", "");
                c.site_name = jc.value("site_name", "FreePDK45_38x28_10R_NP_162NW_34O");
                c.cell_class = static_cast<CellClass>(jc.value("cell_class", 0));
                c.width = jc.value("width", 760LL);
                c.height = jc.value("height", 1400LL);
                c.area_um2 = jc.value("area_um2", 0.0);
                c.leakage_nw = jc.value("leakage_nw", 1.0);
                c.internal_energy_pj = jc.value("internal_energy_pj", 0.005);
                if (jc.contains("pins")) {
                    for (const auto& jp : jc["pins"]) {
                        CellPinDef cp;
                        cp.name = jp.value("name", "");
                        cp.dir = static_cast<PinDir>(jp.value("dir", 0));
                        cp.cap_pf = jp.value("cap_pf", 0.002);
                        cp.is_clock = jp.value("is_clock", false);
                        if (jp.contains("offset")) cp.offset = pt_from_json(jp["offset"]);
                        if (jp.contains("rect")) cp.rect = rect_from_json(jp["rect"]);
                        cp.layer_idx = jp.value("layer_idx", 0);
                        cp.function = jp.value("function", "");
                        c.pins.push_back(std::move(cp));
                    }
                }
                if (jc.contains("timing_arcs")) {
                    for (const auto& jt : jc["timing_arcs"]) {
                        TimingArc ta;
                        ta.id = jt.value("id", INVALID_ID);
                        ta.from_pin = jt.value("from_pin", "");
                        ta.to_pin = jt.value("to_pin", "");
                        ta.timing_type = jt.value("timing_type", "");
                        ta.timing_sense = jt.value("timing_sense", "");
                        ta.base_delay_ns = jt.value("base_delay_ns", 0.05);
                        ta.delay_per_pf_ns = jt.value("delay_per_pf_ns", 1.2);
                        ta.base_slew_ns = jt.value("base_slew_ns", 0.02);
                        ta.slew_per_pf_ns = jt.value("slew_per_pf_ns", 1.0);
                        ta.setup_ns = jt.value("setup_ns", 0.05);
                        ta.hold_ns = jt.value("hold_ns", 0.02);
                        if (jt.contains("cell_rise")) ta.cell_rise = lut_from_json(jt["cell_rise"]);
                        if (jt.contains("cell_fall")) ta.cell_fall = lut_from_json(jt["cell_fall"]);
                        if (jt.contains("rise_transition")) ta.rise_transition = lut_from_json(jt["rise_transition"]);
                        if (jt.contains("fall_transition")) ta.fall_transition = lut_from_json(jt["fall_transition"]);
                        c.timing_arcs.push_back(std::move(ta));
                    }
                }
                if (jc.contains("obstructions")) {
                    for (const auto& ob : jc["obstructions"]) {
                        c.obstructions.push_back(rect_from_json(ob));
                    }
                }
                d.lib.cells.push_back(std::move(c));
            }
        }
    }

    if (j.contains("instances")) {
        for (const auto& ji : j["instances"]) {
            Instance inst;
            inst.id = ji.value("id", static_cast<ObjId>(d.instances.size()));
            inst.name = ji.value("name", "");
            inst.module_path = ji.value("module_path", "");
            inst.cell_id = ji.value("cell_id", INVALID_ID);
            inst.cell_name = ji.value("cell_name", "");
            inst.x = ji.value("x", 0LL);
            inst.y = ji.value("y", 0LL);
            inst.width = ji.value("width", 0LL);
            inst.height = ji.value("height", 0LL);
            inst.orient = static_cast<Orient>(ji.value("orient", 0));
            inst.status = static_cast<PlaceStatus>(ji.value("status", 0));
            inst.is_macro = ji.value("is_macro", false);
            inst.is_clock_buffer = ji.value("is_clock_buffer", false);
            inst.halo_x = ji.value("halo_x", 0LL);
            inst.halo_y = ji.value("halo_y", 0LL);
            inst.region_id = ji.value("region_id", INVALID_ID);
            if (ji.contains("pin_ids")) inst.pin_ids = ji["pin_ids"].get<std::vector<ObjId>>();
            if (ji.contains("attrs")) {
                inst.attrs = ji["attrs"].get<std::unordered_map<std::string, std::string>>();
            }
            d.instances.push_back(std::move(inst));
        }
    }

    if (j.contains("ports")) {
        for (const auto& jp : j["ports"]) {
            Port p;
            p.id = jp.value("id", static_cast<ObjId>(d.ports.size()));
            p.name = jp.value("name", "");
            p.dir = static_cast<PinDir>(jp.value("dir", 0));
            p.net_id = jp.value("net_id", INVALID_ID);
            p.x = jp.value("x", 0LL);
            p.y = jp.value("y", 0LL);
            p.width = jp.value("width", 140LL);
            p.height = jp.value("height", 140LL);
            p.layer_idx = jp.value("layer_idx", 1);
            p.orient = static_cast<Orient>(jp.value("orient", 0));
            p.placed = jp.value("placed", false);
            p.fixed = jp.value("fixed", false);
            d.ports.push_back(std::move(p));
        }
    }

    if (j.contains("pins")) {
        for (const auto& jp : j["pins"]) {
            Pin p;
            p.id = jp.value("id", static_cast<ObjId>(d.pins.size()));
            p.name = jp.value("name", "");
            p.inst_id = jp.value("inst_id", INVALID_ID);
            p.port_id = jp.value("port_id", INVALID_ID);
            p.net_id = jp.value("net_id", INVALID_ID);
            p.dir = static_cast<PinDir>(jp.value("dir", 0));
            if (jp.contains("offset")) p.offset = pt_from_json(jp["offset"]);
            p.cap_pf = jp.value("cap_pf", 0.002);
            p.is_clock = jp.value("is_clock", false);
            d.pins.push_back(std::move(p));
        }
    }

    if (j.contains("nets")) {
        for (const auto& jn : j["nets"]) {
            Net n;
            n.id = jn.value("id", static_cast<ObjId>(d.nets.size()));
            n.name = jn.value("name", "");
            n.use = static_cast<NetUse>(jn.value("use", 0));
            n.weight = jn.value("weight", 1.0);
            if (jn.contains("pin_ids")) n.pin_ids = jn["pin_ids"].get<std::vector<ObjId>>();
            n.is_routed = jn.value("is_routed", false);
            n.routed_wl = jn.value("routed_wl", 0LL);
            n.num_vias = jn.value("num_vias", 0);
            d.nets.push_back(std::move(n));
        }
    }

    if (j.contains("terminals")) {
        for (const auto& jt : j["terminals"]) {
            Terminal t;
            t.id = jt.value("id", static_cast<ObjId>(d.terminals.size()));
            t.name = jt.value("name", "");
            t.port_id = jt.value("port_id", INVALID_ID);
            t.net_id = jt.value("net_id", INVALID_ID);
            if (jt.contains("rect")) t.rect = rect_from_json(jt["rect"]);
            t.layer_idx = jt.value("layer_idx", 1);
            d.terminals.push_back(std::move(t));
        }
    }

    if (j.contains("macros")) {
        for (const auto& jm : j["macros"]) {
            MacroSpec m;
            m.inst_id = jm.value("inst_id", INVALID_ID);
            m.halo_left = jm.value("halo_left", 0LL);
            m.halo_right = jm.value("halo_right", 0LL);
            m.halo_bottom = jm.value("halo_bottom", 0LL);
            m.halo_top = jm.value("halo_top", 0LL);
            m.allow_rotate = jm.value("allow_rotate", true);
            d.macros.push_back(std::move(m));
        }
    }

    if (j.contains("rows")) {
        for (const auto& jr : j["rows"]) {
            Row r;
            r.id = jr.value("id", static_cast<ObjId>(d.rows.size()));
            r.name = jr.value("name", "");
            r.site_id = jr.value("site_id", INVALID_ID);
            r.x0 = jr.value("x0", 0LL);
            r.y0 = jr.value("y0", 0LL);
            r.site_width = jr.value("site_width", 190LL);
            r.site_height = jr.value("site_height", 1400LL);
            r.num_sites = jr.value("num_sites", 0);
            r.orient = static_cast<Orient>(jr.value("orient", 0));
            d.rows.push_back(std::move(r));
        }
    }

    if (j.contains("tracks")) {
        for (const auto& jt : j["tracks"]) {
            Track tr;
            tr.id = jt.value("id", static_cast<ObjId>(d.tracks.size()));
            tr.layer_idx = jt.value("layer_idx", 0);
            tr.dir = static_cast<LayerDir>(jt.value("dir", 0));
            tr.start = jt.value("start", 0LL);
            tr.count = jt.value("count", 0);
            tr.step = jt.value("step", 140LL);
            d.tracks.push_back(std::move(tr));
        }
    }

    if (j.contains("wires")) {
        for (const auto& jw : j["wires"]) {
            WireSegment w;
            w.id = jw.value("id", static_cast<ObjId>(d.wires.size()));
            w.net_id = jw.value("net_id", INVALID_ID);
            w.layer_idx = jw.value("layer_idx", 0);
            if (jw.contains("p0")) w.p0 = pt_from_json(jw["p0"]);
            if (jw.contains("p1")) w.p1 = pt_from_json(jw["p1"]);
            w.width = jw.value("width", 70LL);
            w.is_special = jw.value("is_special", false);
            d.wires.push_back(std::move(w));
        }
    }

    if (j.contains("vias")) {
        for (const auto& jv : j["vias"]) {
            ViaInst v;
            v.id = jv.value("id", static_cast<ObjId>(d.vias.size()));
            v.net_id = jv.value("net_id", INVALID_ID);
            v.lower_layer_idx = jv.value("lower_layer_idx", 0);
            v.upper_layer_idx = jv.value("upper_layer_idx", 1);
            if (jv.contains("pos")) v.pos = pt_from_json(jv["pos"]);
            v.cut_size = jv.value("cut_size", 70LL);
            v.enclosure = jv.value("enclosure", 20LL);
            d.vias.push_back(std::move(v));
        }
    }

    if (j.contains("blockages")) {
        for (const auto& jb : j["blockages"]) {
            Blockage b;
            b.id = jb.value("id", static_cast<ObjId>(d.blockages.size()));
            b.name = jb.value("name", "");
            b.type = static_cast<BlockageType>(jb.value("type", 0));
            if (jb.contains("rect")) b.rect = rect_from_json(jb["rect"]);
            b.layer_idx = jb.value("layer_idx", -1);
            d.blockages.push_back(std::move(b));
        }
    }

    if (j.contains("regions")) {
        for (const auto& jr : j["regions"]) {
            Region r;
            r.id = jr.value("id", static_cast<ObjId>(d.regions.size()));
            r.name = jr.value("name", "");
            if (jr.contains("boxes")) {
                for (const auto& bx : jr["boxes"]) r.boxes.push_back(rect_from_json(bx));
            }
            r.is_fence = jr.value("is_fence", false);
            if (jr.contains("member_insts")) r.member_insts = jr["member_insts"].get<std::vector<ObjId>>();
            d.regions.push_back(std::move(r));
        }
    }

    if (j.contains("clocks")) {
        for (const auto& jc : j["clocks"]) {
            ClockDef c;
            c.id = jc.value("id", static_cast<ObjId>(d.clocks.size()));
            c.name = jc.value("name", "");
            c.port_or_pin = jc.value("port_or_pin", "");
            c.period_ns = jc.value("period_ns", 10.0);
            c.uncertainty_ns = jc.value("uncertainty_ns", 0.2);
            c.transition_ns = jc.value("transition_ns", 0.05);
            c.waveform_rise_ns = jc.value("waveform_rise_ns", 0.0);
            c.waveform_fall_ns = jc.value("waveform_fall_ns", c.period_ns * 0.5);
            d.clocks.push_back(std::move(c));
        }
    }

    if (j.contains("io_constraints")) {
        for (const auto& ji : j["io_constraints"]) {
            IOConstraint io;
            io.port_name = ji.value("port_name", "");
            io.is_input = ji.value("is_input", true);
            io.clock_name = ji.value("clock_name", "");
            io.delay_ns = ji.value("delay_ns", 0.5);
            io.load_pf = ji.value("load_pf", 0.01);
            d.io_constraints.push_back(std::move(io));
        }
    }

    if (j.contains("hierarchy")) {
        for (const auto& jh : j["hierarchy"]) {
            HierModule h;
            h.name = jh.value("name", "");
            h.parent = jh.value("parent", "");
            if (jh.contains("child_modules")) h.child_modules = jh["child_modules"].get<std::vector<std::string>>();
            if (jh.contains("instances")) h.instances = jh["instances"].get<std::vector<std::string>>();
            d.hierarchy.push_back(std::move(h));
        }
    }

    d.rebuild_maps();
    return d;
}

Design Design::load_json(const std::string& path) {
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    if (!ifs) return Design{};
    std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return from_json_string(content);
}

void Design::clone_placement_from(const Design& other) {
    die_area = other.die_area;
    core_area = other.core_area;
    rows = other.rows;
    row_by_name = other.row_by_name;
    blockages = other.blockages;
    regions = other.regions;

    for (auto& inst : instances) {
        const ObjId oid = other.find_inst(inst.name);
        if (oid == INVALID_ID || oid >= other.instances.size()) continue;
        const Instance& src = other.instances[oid];
        inst.x = src.x;
        inst.y = src.y;
        inst.orient = src.orient;
        inst.status = src.status;
    }
    for (auto& port : ports) {
        const ObjId opid = other.find_port(port.name);
        if (opid == INVALID_ID || opid >= other.ports.size()) continue;
        const Port& src = other.ports[opid];
        port.x = src.x;
        port.y = src.y;
        port.width = src.width;
        port.height = src.height;
        port.layer_idx = src.layer_idx;
        port.orient = src.orient;
        port.placed = src.placed;
        port.fixed = src.fixed;
    }
}

} // namespace edastudio
