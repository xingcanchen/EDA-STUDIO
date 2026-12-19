#include "edastudio/sta.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace edastudio {

namespace {

constexpr double kInf = 1e30;
constexpr double kSlackTol = 1e-12;

struct TimingNode {
    std::string node_name;
    std::string inst_name;
    std::string pin_name;
    std::string cell_name;
    std::string net_name;
    ObjId pin_id = INVALID_ID;
    ObjId inst_id = INVALID_ID;
    ObjId port_id = INVALID_ID;
    ObjId net_id = INVALID_ID;
    PinDir dir = PinDir::Input;
    double cap_pf = 0.0;
    double load_pf = 0.0;
    bool is_clock_pin = false;
    bool is_primary_input = false;
    bool is_primary_output = false;
    bool is_seq_inst = false;
    bool is_seq_q = false;
    bool is_seq_d = false;
    bool is_startpoint = false;
    bool is_endpoint = false;
    PointI loc{0, 0};

    // Launch / capture constraints
    double launch_arr = 0.0;
    double launch_slew = 0.05;
    double setup_req_ns = 0.0;
    double hold_req_ns = 0.0;
    double clk_period_ns = 10.0;
    double clk_uncert_ns = 0.2;
    double clk_slew_ns = 0.05;
    double setup_time_ns = 0.05;
    double hold_time_ns = 0.02;

    // Forward / backward state: Setup (late / max arrival, min required)
    double arr_max = -kInf;
    double slew_max = 0.0;
    double req_min = kInf;
    double slack_setup = kInf;
    int prev_max = -1;
    int prev_edge_max = -1;

    // Forward / backward state: Hold (early / min arrival, max required)
    double arr_min = kInf;
    double slew_min = 0.0;
    double req_max = -kInf;
    double slack_hold = kInf;
    int prev_min = -1;
    int prev_edge_min = -1;
};

struct TimingEdge {
    int from = -1;
    int to = -1;
    bool is_net_arc = false;
    const TimingArc* arc = nullptr; // null for net arcs or fallback linear cell arcs
    double seg_len_um = 0.0;
    double sink_cap_pf = 0.0;
    double delay_max = 0.0;
    double delay_min = 0.0;
    double slew_max = 0.0;
    double slew_min = 0.0;
};

struct ArcEval {
    double delay = 0.0;
    double slew = 0.0;
    bool used_lut = false;
};

std::string to_upper_ascii(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        if (ch >= 'a' && ch <= 'z') {
            ch = static_cast<char>(ch - 'a' + 'A');
        }
    }
    return out;
}

bool looks_like_clock_pin_name(const std::string& name) {
    const std::string u = to_upper_ascii(name);
    return u == "CK" || u == "CLK" || u == "CP" || u == "CLOCK" || u == "G" || u == "GN";
}

bool looks_like_async_pin_name(const std::string& name) {
    const std::string u = to_upper_ascii(name);
    return u == "RN" || u == "SN" || u == "RST" || u == "RSTN" || u == "RESET" ||
           u == "SET" || u == "CLR" || u == "CLRB" || u == "PRE" || u == "PREB";
}

const Cell* lookup_cell(const Design& design, const Instance& inst) {
    if (inst.cell_id != INVALID_ID && inst.cell_id < design.lib.cells.size()) {
        return &design.lib.cells[inst.cell_id];
    }
    if (!inst.cell_name.empty()) {
        ObjId cid = design.lib.find_cell(inst.cell_name);
        if (cid != INVALID_ID && cid < design.lib.cells.size()) {
            return &design.lib.cells[cid];
        }
    }
    return nullptr;
}

ArcEval eval_cell_arc(const TimingArc* arc, double in_slew_ns, double load_pf,
                      bool use_nldm_lut, bool is_late) {
    ArcEval out;
    const double safe_slew = std::max(0.0, in_slew_ns);
    const double safe_load = std::max(0.0, load_pf);

    if (!arc) {
        TimingArc def;
        out.delay = std::max(0.0, def.base_delay_ns + def.delay_per_pf_ns * safe_load);
        out.slew = std::max(0.0, def.base_slew_ns + def.slew_per_pf_ns * safe_load);
        return out;
    }

    const bool has_dr = use_nldm_lut && !arc->cell_rise.empty();
    const bool has_df = use_nldm_lut && !arc->cell_fall.empty();
    if (has_dr || has_df) {
        out.used_lut = true;
        if (has_dr && has_df) {
            const double dr = std::max(0.0, arc->cell_rise.eval(safe_slew, safe_load));
            const double df = std::max(0.0, arc->cell_fall.eval(safe_slew, safe_load));
            out.delay = is_late ? std::max(dr, df) : std::min(dr, df);
        } else if (has_dr) {
            out.delay = std::max(0.0, arc->cell_rise.eval(safe_slew, safe_load));
        } else {
            out.delay = std::max(0.0, arc->cell_fall.eval(safe_slew, safe_load));
        }
    } else {
        out.delay = std::max(0.0, arc->base_delay_ns + arc->delay_per_pf_ns * safe_load);
    }

    const bool has_sr = use_nldm_lut && !arc->rise_transition.empty();
    const bool has_sf = use_nldm_lut && !arc->fall_transition.empty();
    if (has_sr || has_sf) {
        out.used_lut = true;
        if (has_sr && has_sf) {
            const double sr = std::max(0.0, arc->rise_transition.eval(safe_slew, safe_load));
            const double sf = std::max(0.0, arc->fall_transition.eval(safe_slew, safe_load));
            out.slew = is_late ? std::max(sr, sf) : std::min(sr, sf);
        } else if (has_sr) {
            out.slew = std::max(0.0, arc->rise_transition.eval(safe_slew, safe_load));
        } else {
            out.slew = std::max(0.0, arc->fall_transition.eval(safe_slew, safe_load));
        }
    } else {
        out.slew = std::max(0.0, arc->base_slew_ns + arc->slew_per_pf_ns * safe_load);
    }

    if (!std::isfinite(out.delay)) out.delay = 0.0;
    if (!std::isfinite(out.slew)) out.slew = safe_slew;
    return out;
}

double eval_elmore_delay_ns(double seg_len_um, double sink_cap_pf, const STAParams& params) {
    if (!params.use_elmore_rc || seg_len_um <= 0.0) {
        return 0.0;
    }
    const double r_wire = seg_len_um * std::max(0.0, params.wire_r_ohm_per_um);
    const double c_wire = seg_len_um * std::max(0.0, params.wire_c_pf_per_um);
    const double c_sink = std::max(0.0, sink_cap_pf);
    // Ohm * pF = 1e-12 s = 1e-3 ns
    return std::max(0.0, (0.5 * r_wire * c_wire + r_wire * c_sink) * 1e-3);
}

double eval_net_slew_ns(double in_slew_ns, double net_delay_ns, bool use_elmore_rc) {
    const double safe_in = std::max(0.0, in_slew_ns);
    if (!use_elmore_rc || net_delay_ns <= 0.0) {
        return safe_in;
    }
    const double rc_slew = 2.2 * net_delay_ns;
    return std::sqrt(safe_in * safe_in + rc_slew * rc_slew);
}

TimingPath reconstruct_path(int end_node, bool is_setup,
                            const std::vector<TimingNode>& nodes,
                            const std::vector<TimingEdge>& edges) {
    TimingPath path;
    path.path_type = is_setup ? "SETUP" : "HOLD";
    path.endpoint = nodes[end_node].node_name;
    path.arrival_ns = is_setup ? nodes[end_node].arr_max : nodes[end_node].arr_min;
    path.required_ns = is_setup ? nodes[end_node].req_min : nodes[end_node].req_max;
    path.slack_ns = is_setup ? nodes[end_node].slack_setup : nodes[end_node].slack_hold;

    std::vector<TimingPathPoint> rev_pts;
    std::vector<uint8_t> visited(nodes.size(), 0);

    int cur = end_node;
    while (cur >= 0 && cur < static_cast<int>(nodes.size()) && !visited[cur]) {
        visited[cur] = 1;
        const TimingNode& nd = nodes[cur];
        const int prev = is_setup ? nd.prev_max : nd.prev_min;
        const int pe = is_setup ? nd.prev_edge_max : nd.prev_edge_min;

        TimingPathPoint pt;
        pt.node_name = nd.node_name;
        pt.inst_name = nd.inst_name;
        pt.pin_name = nd.pin_name;
        pt.cell_name = nd.cell_name;
        pt.net_name = nd.net_name;
        pt.arrival_ns = is_setup ? nd.arr_max : nd.arr_min;
        pt.required_ns = is_setup ? nd.req_min : nd.req_max;
        pt.slew_ns = is_setup ? nd.slew_max : nd.slew_min;
        const bool is_driver_like = (nd.dir == PinDir::Output) || nd.is_primary_input;
        pt.load_pf = is_driver_like ? nd.load_pf : nd.cap_pf;
        if (pe >= 0 && pe < static_cast<int>(edges.size())) {
            pt.incr_delay_ns = is_setup ? edges[pe].delay_max : edges[pe].delay_min;
            pt.is_net_arc = edges[pe].is_net_arc;
        } else {
            pt.incr_delay_ns = nd.launch_arr;
            pt.is_net_arc = false;
        }
        pt.loc = nd.loc;
        rev_pts.push_back(std::move(pt));

        if (prev < 0) break;
        cur = prev;
    }

    std::reverse(rev_pts.begin(), rev_pts.end());
    if (!rev_pts.empty()) {
        path.startpoint = rev_pts.front().node_name;
    }
    path.points = std::move(rev_pts);
    return path;
}

void populate_scope_notes(STAResult& res) {
    res.supported_scope = {
        "Single-corner static timing analysis (Setup max / Hold min)",
        "Liberty NLDM 2D LUT (cell_rise, cell_fall, rise_transition, fall_transition)",
        "Linear cell delay/slew fallback when NLDM LUT is unavailable",
        "Pi-model Elmore RC wire delay (0.5 * R*C + R*C_sink)",
        "Basic SDC constraints (create_clock, set_input_delay, set_output_delay, set_clock_uncertainty, set_load)",
        "FF-to-FF, PI-to-FF, FF-to-PO, and PI-to-PO paths via Kahn DAG (broken at sequential Q)"
    };
    res.unsupported_constraints = {
        "Multi-cycle paths (set_multicycle_path)",
        "False paths (set_false_path) and case analysis (set_case_analysis)",
        "On-Chip Variation (OCV / AOCV / POCV) and statistical derating",
        "Crosstalk / Signal Integrity (SI) delta delay",
        "Clock Reconvergence Pessimism Removal (CRPR)",
        "Generated clocks (create_generated_clock) and clock-gating checks",
        "Multi-Corner Multi-Mode (MMMC) and propagated clock-tree latency"
    };
}

} // namespace

STAResult run_sta(const Design& design, const STAParams& params) {
    const auto t0 = std::chrono::steady_clock::now();

    STAResult res;
    populate_scope_notes(res);

    // 1. Resolve clocks and IO constraints
    double primary_period_ns = params.default_clock_period_ns > 0.0 ? params.default_clock_period_ns : 10.0;
    double primary_uncert_ns = std::max(0.0, params.default_clock_uncertainty_ns);
    double primary_clk_slew_ns = std::max(0.0, params.default_input_slew_ns);

    std::unordered_map<std::string, ClockDef> clock_by_name;
    std::unordered_map<std::string, bool> clock_targets;
    if (!design.clocks.empty()) {
        const ClockDef& c0 = design.clocks.front();
        if (c0.period_ns > 0.0) primary_period_ns = c0.period_ns;
        primary_uncert_ns = std::max(0.0, c0.uncertainty_ns);
        primary_clk_slew_ns = std::max(0.0, c0.transition_ns);
        for (const auto& clk : design.clocks) {
            clock_by_name[clk.name] = clk;
            if (!clk.port_or_pin.empty()) {
                clock_targets[clk.port_or_pin] = true;
            }
        }
    }
    res.clock_period_ns = primary_period_ns;

    std::unordered_map<std::string, IOConstraint> in_constraints;
    std::unordered_map<std::string, IOConstraint> out_constraints;
    for (const auto& ioc : design.io_constraints) {
        if (ioc.is_input) {
            in_constraints[ioc.port_name] = ioc;
        } else {
            out_constraints[ioc.port_name] = ioc;
        }
    }

    auto resolve_clock = [&](const std::string& clk_name, double& period_ns,
                             double& uncert_ns, double& clk_slew_ns) {
        period_ns = primary_period_ns;
        uncert_ns = primary_uncert_ns;
        clk_slew_ns = primary_clk_slew_ns;
        auto it = clock_by_name.find(clk_name);
        if (it != clock_by_name.end()) {
            if (it->second.period_ns > 0.0) period_ns = it->second.period_ns;
            uncert_ns = std::max(0.0, it->second.uncertainty_ns);
            clk_slew_ns = std::max(0.0, it->second.transition_ns);
        }
    };

    // 2. Build timing graph nodes (all pins + any primary ports lacking a Pin object)
    std::vector<TimingNode> nodes;
    nodes.reserve(design.pins.size() + design.ports.size());

    std::vector<int> pin_to_node(design.pins.size(), -1);
    std::vector<int> port_to_node(design.ports.size(), -1);
    std::vector<std::vector<int>> inst_nodes(design.instances.size());
    std::vector<std::vector<int>> net_nodes(design.nets.size());

    auto make_node_from_pin = [&](const Pin& pin) -> int {
        TimingNode nd;
        nd.pin_id = pin.id;
        nd.inst_id = pin.inst_id;
        nd.port_id = pin.port_id;
        nd.net_id = pin.net_id;
        nd.pin_name = pin.name;
        nd.dir = pin.dir;
        nd.cap_pf = std::max(0.0, pin.cap_pf);
        nd.is_clock_pin = pin.is_clock;
        nd.loc = design.pin_location(pin.id);

        if (pin.net_id != INVALID_ID && pin.net_id < design.nets.size()) {
            const Net& net = design.nets[pin.net_id];
            nd.net_name = net.name;
            if (net.use == NetUse::Clock) {
                nd.is_clock_pin = true;
            }
        }

        if (pin.inst_id == INVALID_ID) {
            if (pin.port_id != INVALID_ID && pin.port_id < design.ports.size()) {
                const Port& port = design.ports[pin.port_id];
                nd.node_name = port.name;
                nd.pin_name = port.name;
                nd.dir = port.dir;
                nd.is_primary_input = (port.dir == PinDir::Input);
                nd.is_primary_output = (port.dir == PinDir::Output);
                if (clock_targets.count(port.name) > 0) {
                    nd.is_clock_pin = true;
                }
            } else {
                nd.node_name = pin.name.empty() ? ("pin_" + std::to_string(pin.id)) : pin.name;
            }
        } else if (pin.inst_id < design.instances.size()) {
            const Instance& inst = design.instances[pin.inst_id];
            nd.inst_name = inst.name;
            nd.cell_name = inst.cell_name;
            nd.node_name = inst.name + "/" + pin.name;
            if (clock_targets.count(nd.node_name) > 0) {
                nd.is_clock_pin = true;
            }
            const Cell* cell = lookup_cell(design, inst);
            if (cell) {
                const int cp_idx = cell->find_pin(pin.name);
                if (cp_idx >= 0 && cp_idx < static_cast<int>(cell->pins.size())) {
                    const CellPinDef& cpd = cell->pins[cp_idx];
                    if (cpd.is_clock) nd.is_clock_pin = true;
                    if (nd.cap_pf <= 0.0 && cpd.cap_pf > 0.0) {
                        nd.cap_pf = cpd.cap_pf;
                    }
                }
            }
        } else {
            nd.node_name = pin.name;
        }

        nd.clk_period_ns = primary_period_ns;
        nd.clk_uncert_ns = primary_uncert_ns;
        nd.clk_slew_ns = primary_clk_slew_ns;

        const int id = static_cast<int>(nodes.size());
        nodes.push_back(std::move(nd));
        return id;
    };

    for (size_t i = 0; i < design.pins.size(); ++i) {
        const Pin& pin = design.pins[i];
        const int nid = make_node_from_pin(pin);
        pin_to_node[i] = nid;
        if (pin.inst_id != INVALID_ID && pin.inst_id < design.instances.size()) {
            inst_nodes[pin.inst_id].push_back(nid);
        } else if (pin.port_id != INVALID_ID && pin.port_id < design.ports.size()) {
            port_to_node[pin.port_id] = nid;
        }
        if (pin.net_id != INVALID_ID && pin.net_id < design.nets.size()) {
            net_nodes[pin.net_id].push_back(nid);
        }
    }

    // Add primary ports that do not have a dedicated Pin entry
    for (size_t p = 0; p < design.ports.size(); ++p) {
        if (port_to_node[p] >= 0) continue;
        const Port& port = design.ports[p];
        TimingNode nd;
        nd.node_name = port.name;
        nd.pin_name = port.name;
        nd.port_id = port.id;
        nd.net_id = port.net_id;
        nd.dir = port.dir;
        nd.is_primary_input = (port.dir == PinDir::Input);
        nd.is_primary_output = (port.dir == PinDir::Output);
        nd.loc = PointI{port.x, port.y};
        if (clock_targets.count(port.name) > 0) {
            nd.is_clock_pin = true;
        }
        if (port.net_id != INVALID_ID && port.net_id < design.nets.size()) {
            nd.net_name = design.nets[port.net_id].name;
            if (design.nets[port.net_id].use == NetUse::Clock) {
                nd.is_clock_pin = true;
            }
        }
        nd.clk_period_ns = primary_period_ns;
        nd.clk_uncert_ns = primary_uncert_ns;
        nd.clk_slew_ns = primary_clk_slew_ns;

        const int nid = static_cast<int>(nodes.size());
        nodes.push_back(std::move(nd));
        port_to_node[p] = nid;
        if (port.net_id != INVALID_ID && port.net_id < design.nets.size()) {
            net_nodes[port.net_id].push_back(nid);
        }
    }

    // Apply primary port constraints & loads
    for (size_t p = 0; p < design.ports.size(); ++p) {
        const int nid = port_to_node[p];
        if (nid < 0) continue;
        TimingNode& nd = nodes[nid];
        const Port& port = design.ports[p];

        if (nd.is_primary_input && !nd.is_clock_pin) {
            nd.is_startpoint = true;
            nd.launch_arr = std::max(0.0, params.default_input_delay_ns);
            nd.launch_slew = std::max(0.0, params.default_input_slew_ns);
            auto it = in_constraints.find(port.name);
            if (it != in_constraints.end()) {
                nd.launch_arr = it->second.delay_ns;
                resolve_clock(it->second.clock_name, nd.clk_period_ns, nd.clk_uncert_ns, nd.clk_slew_ns);
            }
        }
        if (nd.is_primary_output) {
            nd.is_endpoint = true;
            double out_delay_ns = params.default_output_delay_ns;
            double out_load_pf = params.default_output_load_pf;
            auto it = out_constraints.find(port.name);
            if (it != out_constraints.end()) {
                out_delay_ns = it->second.delay_ns;
                out_load_pf = std::max(0.0, it->second.load_pf);
                resolve_clock(it->second.clock_name, nd.clk_period_ns, nd.clk_uncert_ns, nd.clk_slew_ns);
            }
            nd.cap_pf = std::max(0.0, out_load_pf);
            nd.setup_req_ns = nd.clk_period_ns - out_delay_ns - nd.clk_uncert_ns;
            nd.hold_req_ns = nd.clk_uncert_ns;
        }
    }

    // 3. Classify sequential pins (startpoints / endpoints) and collect cell arcs
    std::vector<TimingEdge> edges;
    edges.reserve(design.pins.size() * 2);

    // First compute driver net loads so sequential CK->Q launch evaluation can use real Q load
    struct NetInfo {
        double wl_um = 0.0;
        double c_wire_pf = 0.0;
        double sink_cap_pf = 0.0;
        double total_load_pf = 0.0;
        std::vector<int> drivers;
        std::vector<int> sinks;
        bool skip = false;
    };
    std::vector<NetInfo> net_infos(design.nets.size());

    for (size_t net_id = 0; net_id < design.nets.size(); ++net_id) {
        const Net& net = design.nets[net_id];
        NetInfo& ni = net_infos[net_id];
        if (net.use == NetUse::Power || net.use == NetUse::Ground) {
            ni.skip = true;
            continue;
        }

        // Gather nodes via net_nodes (deduplicating any double registration)
        std::vector<int> members = net_nodes[net_id];
        for (ObjId pid : net.pin_ids) {
            if (pid < pin_to_node.size() && pin_to_node[pid] >= 0) {
                members.push_back(pin_to_node[pid]);
            }
        }
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());

        for (int nid : members) {
            const TimingNode& nd = nodes[nid];
            if (nd.inst_id == INVALID_ID) {
                // Primary port
                if (nd.dir == PinDir::Input) {
                    ni.drivers.push_back(nid);
                } else if (nd.dir == PinDir::Output) {
                    ni.sinks.push_back(nid);
                }
            } else {
                // Instance pin
                if (nd.dir == PinDir::Output) {
                    ni.drivers.push_back(nid);
                } else if (nd.dir == PinDir::Input) {
                    ni.sinks.push_back(nid);
                }
            }
        }

        // Handle InOut pins cleanly without introducing self-loops
        for (int nid : members) {
            if (nodes[nid].dir == PinDir::InOut) {
                if (ni.drivers.empty()) {
                    ni.drivers.push_back(nid);
                } else {
                    ni.sinks.push_back(nid);
                }
            }
        }

        if (net.is_routed && net.routed_wl > 0) {
            ni.wl_um = design.tech.dbu_to_um(net.routed_wl);
        } else {
            ni.wl_um = design.tech.dbu_to_um(design.compute_net_hpwl(static_cast<ObjId>(net_id)));
        }
        ni.wl_um = std::max(0.0, ni.wl_um);
        ni.c_wire_pf = ni.wl_um * std::max(0.0, params.wire_c_pf_per_um);

        for (int s : ni.sinks) {
            ni.sink_cap_pf += std::max(0.0, nodes[s].cap_pf);
        }
        ni.total_load_pf = ni.sink_cap_pf + ni.c_wire_pf;

        for (int d : ni.drivers) {
            nodes[d].load_pf = ni.total_load_pf;
        }
    }

    // Build cell arcs and classify sequential Q/D pins
    for (size_t inst_id = 0; inst_id < design.instances.size(); ++inst_id) {
        const Instance& inst = design.instances[inst_id];
        const Cell* cell = lookup_cell(design, inst);
        const std::vector<int>& nids = inst_nodes[inst_id];
        if (nids.empty()) continue;

        bool has_seq_arc = false;
        bool has_comb_arc = false;
        bool has_check_arc = false;
        if (cell) {
            for (const auto& arc : cell->timing_arcs) {
                if (arc.is_sequential()) has_seq_arc = true;
                else if (arc.is_setup() || arc.is_hold()) has_check_arc = true;
                else has_comb_arc = true;
            }
        }

        const bool is_seq = (cell && cell->is_sequential()) || has_seq_arc || has_check_arc;

        std::unordered_map<std::string, int> pin_map;
        for (int nid : nids) {
            pin_map[nodes[nid].pin_name] = nid;
            nodes[nid].is_seq_inst = is_seq;
        }

        if (is_seq) {
            // Identify clock pin(s), Q output startpoints, and D input endpoints
            bool any_marked_clk = false;
            for (int nid : nids) {
                if (nodes[nid].is_clock_pin) any_marked_clk = true;
            }
            if (!any_marked_clk) {
                for (int nid : nids) {
                    if (nodes[nid].dir == PinDir::Input && looks_like_clock_pin_name(nodes[nid].pin_name)) {
                        nodes[nid].is_clock_pin = true;
                        any_marked_clk = true;
                    }
                }
            }

            // Collect explicit setup/hold checks per D pin
            std::unordered_map<std::string, double> explicit_setup;
            std::unordered_map<std::string, double> explicit_hold;
            std::unordered_map<std::string, const TimingArc*> seq_launch_arc;
            if (cell) {
                for (const auto& arc : cell->timing_arcs) {
                    if (arc.is_setup() && !arc.to_pin.empty()) {
                        auto it = explicit_setup.find(arc.to_pin);
                        if (it == explicit_setup.end() || arc.setup_ns > it->second) {
                            explicit_setup[arc.to_pin] = arc.setup_ns;
                        }
                    } else if (arc.is_hold() && !arc.to_pin.empty()) {
                        auto it = explicit_hold.find(arc.to_pin);
                        if (it == explicit_hold.end() || arc.hold_ns > it->second) {
                            explicit_hold[arc.to_pin] = arc.hold_ns;
                        }
                    } else if (arc.is_sequential() && !arc.to_pin.empty()) {
                        if (seq_launch_arc.find(arc.to_pin) == seq_launch_arc.end()) {
                            seq_launch_arc[arc.to_pin] = &arc;
                        }
                    }
                }
            }

            // Check whether there is a non-async data input pin
            bool has_non_async_input = false;
            for (int nid : nids) {
                const TimingNode& nd = nodes[nid];
                if (nd.dir == PinDir::Input && !nd.is_clock_pin && !looks_like_async_pin_name(nd.pin_name)) {
                    has_non_async_input = true;
                }
            }

            for (int nid : nids) {
                TimingNode& nd = nodes[nid];
                if (nd.dir == PinDir::Output) {
                    // Sequential Q output: break cycle by making it a launch startpoint
                    nd.is_seq_q = true;
                    nd.is_startpoint = true;
                    auto it_arc = seq_launch_arc.find(nd.pin_name);
                    if (it_arc != seq_launch_arc.end()) {
                        ArcEval ev = eval_cell_arc(it_arc->second, nd.clk_slew_ns, nd.load_pf,
                                                   params.use_nldm_lut, true);
                        if (ev.used_lut) res.used_liberty_lut = true;
                        nd.launch_arr = ev.delay;
                        nd.launch_slew = ev.slew;
                    } else {
                        nd.launch_arr = 0.0;
                        nd.launch_slew = nd.clk_slew_ns;
                    }
                } else if (nd.dir == PinDir::Input && !nd.is_clock_pin) {
                    const bool is_explicit_data =
                        explicit_setup.count(nd.pin_name) > 0 || explicit_hold.count(nd.pin_name) > 0;
                    const bool is_async = looks_like_async_pin_name(nd.pin_name);
                    if (!is_explicit_data && has_non_async_input && is_async) {
                        continue;
                    }
                    if (!is_explicit_data && nd.net_id != INVALID_ID &&
                        nd.net_id < design.nets.size() &&
                        design.nets[nd.net_id].use == NetUse::Reset) {
                        continue;
                    }
                    nd.is_seq_d = true;
                    nd.is_endpoint = true;
                    const double su = explicit_setup.count(nd.pin_name) ? explicit_setup[nd.pin_name] : 0.05;
                    const double ho = explicit_hold.count(nd.pin_name) ? explicit_hold[nd.pin_name] : 0.02;
                    nd.setup_time_ns = su;
                    nd.hold_time_ns = ho;
                    nd.setup_req_ns = nd.clk_period_ns - su - nd.clk_uncert_ns;
                    nd.hold_req_ns = ho + nd.clk_uncert_ns;
                }
            }
            // Note: intentionally do NOT add CK->Q or D->Q edges so FF->comb->FF is acyclic
            continue;
        }

        // Combinational instance: add cell arcs
        if (cell && has_comb_arc) {
            for (const auto& arc : cell->timing_arcs) {
                if (arc.is_sequential() || arc.is_setup() || arc.is_hold()) continue;
                auto it_from = pin_map.find(arc.from_pin);
                auto it_to = pin_map.find(arc.to_pin);
                if (it_from == pin_map.end() || it_to == pin_map.end()) continue;
                if (it_from->second == it_to->second) continue;

                TimingEdge e;
                e.from = it_from->second;
                e.to = it_to->second;
                e.is_net_arc = false;
                e.arc = &arc;
                edges.push_back(e);
            }
        } else {
            // Fallback linear arcs between every input and every output pin
            for (int u : nids) {
                if (nodes[u].dir != PinDir::Input && nodes[u].dir != PinDir::InOut) continue;
                if (nodes[u].is_clock_pin) continue;
                for (int v : nids) {
                    if (u == v) continue;
                    if (nodes[v].dir != PinDir::Output && nodes[v].dir != PinDir::InOut) continue;
                    TimingEdge e;
                    e.from = u;
                    e.to = v;
                    e.is_net_arc = false;
                    e.arc = nullptr;
                    edges.push_back(e);
                }
            }
        }
    }

    // 4. Add net arcs (driver -> sink) with segment length for Elmore RC delay
    for (size_t net_id = 0; net_id < design.nets.size(); ++net_id) {
        const Net& net = design.nets[net_id];
        const NetInfo& ni = net_infos[net_id];
        if (ni.skip || net.use == NetUse::Clock) continue;

        const size_t num_sinks = ni.sinks.size();
        for (int u : ni.drivers) {
            for (int v : ni.sinks) {
                if (u == v) continue;
                const PointI dl = nodes[u].loc;
                const PointI sl = nodes[v].loc;
                const double manh_um =
                    design.tech.dbu_to_um(std::abs(dl.x - sl.x) + std::abs(dl.y - sl.y));

                double seg_len_um = 0.0;
                if (num_sinks == 1) {
                    seg_len_um = ni.wl_um;
                } else if (manh_um > 0.0) {
                    seg_len_um = manh_um;
                } else if (net.is_routed && net.routed_wl > 0 && num_sinks > 0) {
                    seg_len_um = ni.wl_um / static_cast<double>(num_sinks);
                }

                TimingEdge e;
                e.from = u;
                e.to = v;
                e.is_net_arc = true;
                e.arc = nullptr;
                e.seg_len_um = std::max(0.0, seg_len_um);
                e.sink_cap_pf = std::max(0.0, nodes[v].cap_pf);
                edges.push_back(e);
            }
        }
    }

    const int n_nodes = static_cast<int>(nodes.size());
    res.num_nodes = nodes.size();
    res.num_edges = edges.size();

    // 5. Build adjacency lists and run Kahn topological sort (graceful cycle breaking)
    std::vector<std::vector<int>> out_adj(n_nodes);
    std::vector<std::vector<int>> in_adj(n_nodes);
    std::vector<int> indeg(n_nodes, 0);

    for (size_t ei = 0; ei < edges.size(); ++ei) {
        const int u = edges[ei].from;
        const int v = edges[ei].to;
        out_adj[u].push_back(static_cast<int>(ei));
        in_adj[v].push_back(static_cast<int>(ei));
        indeg[v]++;
    }

    std::vector<int> topo;
    topo.reserve(n_nodes);
    std::vector<uint8_t> in_topo(n_nodes, 0);
    std::queue<int> q;

    for (int i = 0; i < n_nodes; ++i) {
        if (indeg[i] == 0) {
            q.push(i);
        }
    }

    auto drain_queue = [&]() {
        while (!q.empty()) {
            const int u = q.front();
            q.pop();
            if (in_topo[u]) continue;
            in_topo[u] = 1;
            topo.push_back(u);
            for (int ei : out_adj[u]) {
                const int v = edges[ei].to;
                if (!in_topo[v]) {
                    indeg[v]--;
                    if (indeg[v] == 0) {
                        q.push(v);
                    }
                }
            }
        }
    };

    drain_queue();

    if (static_cast<int>(topo.size()) < n_nodes) {
        res.has_cycle = true;
        // Break cycles gracefully by popping remaining nodes with lowest residual indegree
        while (static_cast<int>(topo.size()) < n_nodes) {
            int best_u = -1;
            int best_deg = std::numeric_limits<int>::max();
            for (int i = 0; i < n_nodes; ++i) {
                if (!in_topo[i] && indeg[i] < best_deg) {
                    best_deg = indeg[i];
                    best_u = i;
                }
            }
            if (best_u < 0) break;
            indeg[best_u] = 0;
            q.push(best_u);
            drain_queue();
        }
    }

    // 6. Forward propagation (Setup = max arrival/slew, Hold = min arrival/slew)
    for (int i = 0; i < n_nodes; ++i) {
        TimingNode& nd = nodes[i];
        if (nd.is_startpoint) {
            nd.arr_max = nd.launch_arr;
            nd.slew_max = nd.launch_slew;
            nd.arr_min = nd.launch_arr;
            nd.slew_min = nd.launch_slew;
        }
    }

    for (int u : topo) {
        const TimingNode& un = nodes[u];
        const bool reach_max = (un.arr_max > -kInf * 0.5);
        const bool reach_min = (un.arr_min < kInf * 0.5);

        for (int ei : out_adj[u]) {
            TimingEdge& e = edges[ei];
            const int v = e.to;
            TimingNode& vn = nodes[v];

            if (e.is_net_arc) {
                const double d_net = eval_elmore_delay_ns(e.seg_len_um, e.sink_cap_pf, params);
                e.delay_max = d_net;
                e.delay_min = d_net;
                if (reach_max) {
                    const double s_out = eval_net_slew_ns(un.slew_max, d_net, params.use_elmore_rc);
                    e.slew_max = s_out;
                    const double cand = un.arr_max + d_net;
                    if (cand > vn.arr_max || (std::abs(cand - vn.arr_max) <= 1e-15 && s_out > vn.slew_max)) {
                        vn.arr_max = cand;
                        vn.slew_max = s_out;
                        vn.prev_max = u;
                        vn.prev_edge_max = ei;
                    }
                }
                if (reach_min) {
                    const double s_out = eval_net_slew_ns(un.slew_min, d_net, params.use_elmore_rc);
                    e.slew_min = s_out;
                    const double cand = un.arr_min + d_net;
                    if (cand < vn.arr_min || (std::abs(cand - vn.arr_min) <= 1e-15 && s_out < vn.slew_min)) {
                        vn.arr_min = cand;
                        vn.slew_min = s_out;
                        vn.prev_min = u;
                        vn.prev_edge_min = ei;
                    }
                }
            } else {
                const double out_load = vn.load_pf;
                if (reach_max) {
                    ArcEval ev = eval_cell_arc(e.arc, un.slew_max, out_load, params.use_nldm_lut, true);
                    if (ev.used_lut) res.used_liberty_lut = true;
                    e.delay_max = ev.delay;
                    e.slew_max = ev.slew;
                    const double cand = un.arr_max + ev.delay;
                    if (cand > vn.arr_max || (std::abs(cand - vn.arr_max) <= 1e-15 && ev.slew > vn.slew_max)) {
                        vn.arr_max = cand;
                        vn.slew_max = ev.slew;
                        vn.prev_max = u;
                        vn.prev_edge_max = ei;
                    }
                } else {
                    ArcEval ev = eval_cell_arc(e.arc, params.default_input_slew_ns, out_load,
                                               params.use_nldm_lut, true);
                    if (ev.used_lut) res.used_liberty_lut = true;
                    e.delay_max = ev.delay;
                    e.slew_max = ev.slew;
                }

                if (reach_min) {
                    ArcEval ev = eval_cell_arc(e.arc, un.slew_min, out_load, params.use_nldm_lut, false);
                    if (ev.used_lut) res.used_liberty_lut = true;
                    e.delay_min = ev.delay;
                    e.slew_min = ev.slew;
                    const double cand = un.arr_min + ev.delay;
                    if (cand < vn.arr_min || (std::abs(cand - vn.arr_min) <= 1e-15 && ev.slew < vn.slew_min)) {
                        vn.arr_min = cand;
                        vn.slew_min = ev.slew;
                        vn.prev_min = u;
                        vn.prev_edge_min = ei;
                    }
                } else {
                    ArcEval ev = eval_cell_arc(e.arc, params.default_input_slew_ns, out_load,
                                               params.use_nldm_lut, false);
                    if (ev.used_lut) res.used_liberty_lut = true;
                    e.delay_min = ev.delay;
                    e.slew_min = ev.slew;
                }
            }
        }
    }

    // 7. Backward propagation (Setup = min required, Hold = max required)
    for (int i = 0; i < n_nodes; ++i) {
        TimingNode& nd = nodes[i];
        if (nd.is_endpoint) {
            nd.req_min = nd.setup_req_ns;
            nd.req_max = nd.hold_req_ns;
        }
    }

    for (auto it = topo.rbegin(); it != topo.rend(); ++it) {
        const int v = *it;
        const TimingNode& vn = nodes[v];
        const bool has_req_min = (vn.req_min < kInf * 0.5);
        const bool has_req_max = (vn.req_max > -kInf * 0.5);

        if (!has_req_min && !has_req_max) continue;

        for (int ei : in_adj[v]) {
            const TimingEdge& e = edges[ei];
            const int u = e.from;
            TimingNode& un = nodes[u];
            if (has_req_min) {
                un.req_min = std::min(un.req_min, vn.req_min - e.delay_max);
            }
            if (has_req_max) {
                un.req_max = std::max(un.req_max, vn.req_max - e.delay_min);
            }
        }
    }

    // 8. Compute slacks, WNS, TNS, violation counts, and heatmap instance slacks
    std::vector<int> setup_endpoints;
    std::vector<int> hold_endpoints;
    double worst_setup_slack = kInf;
    double worst_hold_slack = kInf;

    for (int i = 0; i < n_nodes; ++i) {
        TimingNode& nd = nodes[i];
        if (nd.arr_max > -kInf * 0.5 && nd.req_min < kInf * 0.5) {
            nd.slack_setup = nd.req_min - nd.arr_max;
            if (!nd.inst_name.empty()) {
                auto it = res.inst_worst_slack_ns.find(nd.inst_name);
                if (it == res.inst_worst_slack_ns.end() || nd.slack_setup < it->second) {
                    res.inst_worst_slack_ns[nd.inst_name] = nd.slack_setup;
                }
            }
        }
        if (nd.arr_min < kInf * 0.5 && nd.req_max > -kInf * 0.5) {
            nd.slack_hold = nd.arr_min - nd.req_max;
        }

        if (nd.is_endpoint) {
            const bool valid_su = (nd.slack_setup < kInf * 0.5);
            const bool valid_ho = (nd.slack_hold < kInf * 0.5);
            if (valid_su) {
                setup_endpoints.push_back(i);
                res.endpoint_slacks_ns.push_back(nd.slack_setup);
                worst_setup_slack = std::min(worst_setup_slack, nd.slack_setup);
                if (nd.slack_setup < -kSlackTol) {
                    res.setup_tns_ns += nd.slack_setup;
                    res.setup_violations++;
                }
            }
            if (valid_ho) {
                hold_endpoints.push_back(i);
                worst_hold_slack = std::min(worst_hold_slack, nd.slack_hold);
                if (nd.slack_hold < -kSlackTol) {
                    res.hold_tns_ns += nd.slack_hold;
                    res.hold_violations++;
                }
            }
        }
    }

    res.num_endpoints = setup_endpoints.size();
    res.setup_wns_ns = (worst_setup_slack < 0.0) ? worst_setup_slack : 0.0;
    res.hold_wns_ns = (worst_hold_slack < 0.0) ? worst_hold_slack : 0.0;

    // 9. Reconstruct top-K setup and hold paths
    const int k = std::max(0, params.top_k_paths);

    std::sort(setup_endpoints.begin(), setup_endpoints.end(), [&](int a, int b) {
        return nodes[a].slack_setup < nodes[b].slack_setup;
    });
    const int k_su = std::min(k, static_cast<int>(setup_endpoints.size()));
    res.top_setup_paths.reserve(k_su);
    for (int i = 0; i < k_su; ++i) {
        res.top_setup_paths.push_back(reconstruct_path(setup_endpoints[i], true, nodes, edges));
    }

    std::sort(hold_endpoints.begin(), hold_endpoints.end(), [&](int a, int b) {
        return nodes[a].slack_hold < nodes[b].slack_hold;
    });
    const int k_ho = std::min(k, static_cast<int>(hold_endpoints.size()));
    res.top_hold_paths.reserve(k_ho);
    for (int i = 0; i < k_ho; ++i) {
        res.top_hold_paths.push_back(reconstruct_path(hold_endpoints[i], false, nodes, edges));
    }

    std::ostringstream oss;
    oss << "STA complete: nodes=" << res.num_nodes
        << ", edges=" << res.num_edges
        << ", endpoints=" << res.num_endpoints
        << ", setup_WNS=" << res.setup_wns_ns << " ns"
        << " (" << res.setup_violations << " viol)"
        << ", hold_WNS=" << res.hold_wns_ns << " ns"
        << " (" << res.hold_violations << " viol)";
    if (res.has_cycle) {
        oss << " [WARNING: combinational cycle detected and broken gracefully]";
    }
    res.message = oss.str();

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace edastudio
