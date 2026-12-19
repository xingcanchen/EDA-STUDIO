#include "edastudio/netlist_checks.hpp"

#include <algorithm>
#include <unordered_set>

namespace edastudio {

namespace {

void tarjan_loops_iterative(const Design& design, std::vector<std::vector<std::string>>& loops) {
    loops.clear();
    const size_t n = design.instances.size();
    if (n == 0) return;

    std::vector<uint8_t> is_seq(n, 0);
    for (size_t i = 0; i < n; ++i) {
        const auto& inst = design.instances[i];
        if (inst.cell_id < design.lib.cells.size() && design.lib.cells[inst.cell_id].is_sequential()) {
            is_seq[i] = 1;
        }
    }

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
            if (p.dir == PinDir::Output || p.dir == PinDir::InOut) drivers.push_back(p.inst_id);
            if (p.dir == PinDir::Input || p.dir == PinDir::InOut) sinks.push_back(p.inst_id);
        }
        for (ObjId d : drivers) {
            for (ObjId s : sinks) {
                if (d == s) {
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
    std::vector<ObjId> tstack;
    int32_t next_idx = 0;

    struct Frame {
        ObjId v;
        size_t ei;
    };
    std::vector<Frame> cstack;

    for (ObjId root = 0; root < static_cast<ObjId>(n); ++root) {
        if (is_seq[root] || index[root] != -1) continue;
        index[root] = lowlink[root] = next_idx++;
        tstack.push_back(root);
        on_stack[root] = 1;
        cstack.push_back({root, 0});

        while (!cstack.empty()) {
            Frame& top = cstack.back();
            if (top.ei < adj[top.v].size()) {
                ObjId w = adj[top.v][top.ei++];
                if (index[w] == -1) {
                    index[w] = lowlink[w] = next_idx++;
                    tstack.push_back(w);
                    on_stack[w] = 1;
                    cstack.push_back({w, 0});
                } else if (on_stack[w]) {
                    lowlink[top.v] = std::min(lowlink[top.v], index[w]);
                }
            } else {
                ObjId v = top.v;
                cstack.pop_back();
                if (!cstack.empty()) {
                    lowlink[cstack.back().v] = std::min(lowlink[cstack.back().v], lowlink[v]);
                }
                if (lowlink[v] == index[v]) {
                    std::vector<ObjId> scc;
                    while (true) {
                        ObjId w = tstack.back();
                        tstack.pop_back();
                        on_stack[w] = 0;
                        scc.push_back(w);
                        if (w == v) break;
                    }
                    if (scc.size() > 1 || (scc.size() == 1 && has_self_loop[scc[0]])) {
                        if (loops.size() < 20) {
                            std::vector<std::string> names;
                            names.reserve(std::min<size_t>(scc.size(), 32));
                            for (size_t k = 0; k < scc.size() && k < 32; ++k) {
                                names.push_back(design.instances[scc[k]].name);
                            }
                            loops.push_back(std::move(names));
                        }
                    }
                }
            }
        }
    }
}

LUT2D make_lut3x3(const std::vector<double>& s, const std::vector<double>& c,
                  double base, double slope_slew, double slope_load) {
    LUT2D lut;
    lut.index_1 = s;
    lut.index_2 = c;
    lut.values.reserve(s.size() * c.size());
    for (double sv : s) {
        for (double cv : c) {
            lut.values.push_back(base + slope_slew * sv + slope_load * cv);
        }
    }
    return lut;
}

TimingArc make_comb_arc(const std::string& from_pin, const std::string& to_pin,
                        const std::string& sense, double base_delay, double k_load,
                        double base_slew, double k_slew_load) {
    TimingArc arc;
    arc.from_pin = from_pin;
    arc.to_pin = to_pin;
    arc.timing_type = "combinational";
    arc.timing_sense = sense;
    arc.base_delay_ns = base_delay;
    arc.delay_per_pf_ns = k_load;
    arc.base_slew_ns = base_slew;
    arc.slew_per_pf_ns = k_slew_load;
    const std::vector<double> slews = {0.01, 0.05, 0.15};
    const std::vector<double> loads = {0.001, 0.010, 0.050};
    arc.cell_rise = make_lut3x3(slews, loads, base_delay, 0.18, k_load);
    arc.cell_fall = make_lut3x3(slews, loads, base_delay * 0.94, 0.16, k_load * 0.92);
    arc.rise_transition = make_lut3x3(slews, loads, base_slew, 0.12, k_slew_load);
    arc.fall_transition = make_lut3x3(slews, loads, base_slew * 0.92, 0.10, k_slew_load * 0.90);
    return arc;
}

CellPinDef make_pin(const std::string& name, PinDir dir, DBU ox, DBU oy,
                    double cap_pf = 0.0015, bool is_clk = false, const std::string& fn = "") {
    CellPinDef p;
    p.name = name;
    p.dir = dir;
    p.cap_pf = (dir == PinDir::Output) ? 0.0 : cap_pf;
    p.is_clock = is_clk;
    p.offset = {ox, oy};
    p.rect = {ox - 35, oy - 35, ox + 35, oy + 35};
    p.layer_idx = 0;
    p.function = fn;
    return p;
}

void add_if_missing(Library& lib, Cell c) {
    if (lib.find_cell(c.name) != INVALID_ID) return;
    lib.add_cell(std::move(c));
}

} // namespace

NetlistCheckReport run_netlist_checks(const Design& design, size_t high_fanout_threshold) {
    NetlistCheckReport rep;
    rep.total_instances = design.instances.size();
    rep.total_nets = design.nets.size();
    rep.total_ports = design.ports.size();
    rep.total_pins = design.pins.size();

    std::unordered_set<std::string> seen_inst;
    seen_inst.reserve(design.instances.size() * 2 + 1);
    for (const auto& inst : design.instances) {
        if (design.lib.find_cell(inst.cell_name) == INVALID_ID &&
            inst.cell_id >= design.lib.cells.size()) {
            rep.unknown_cells.push_back(inst.name + ":" + inst.cell_name);
        }
        if (!seen_inst.insert(inst.name).second) {
            rep.duplicate_instances.push_back(inst.name);
        }
    }

    std::vector<std::pair<std::string, size_t>> fanouts;
    fanouts.reserve(design.nets.size());
    for (const auto& net : design.nets) {
        if (net.pin_ids.empty()) {
            rep.floating_nets.push_back(net.name);
            continue;
        }
        if (net.use == NetUse::Power || net.use == NetUse::Ground) continue;
        if (net.pin_ids.size() == 1) {
            rep.single_pin_nets.push_back(net.name);
        }

        size_t drivers = 0;
        size_t sinks = 0;
        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& p = design.pins[pid];
            if (p.inst_id != INVALID_ID) {
                if (p.dir == PinDir::Output) ++drivers;
                else if (p.dir == PinDir::Input) ++sinks;
            } else if (p.port_id != INVALID_ID) {
                if (p.dir == PinDir::Input) ++drivers;
                else if (p.dir == PinDir::Output) ++sinks;
            }
        }
        if (drivers > 1) {
            rep.multi_driver_nets.push_back(net.name);
        }
        const size_t fo = sinks > 0 ? sinks : (net.pin_ids.size() > 1 ? net.pin_ids.size() - 1 : 0);
        if (fo >= high_fanout_threshold) {
            ++rep.high_fanout_count;
        }
        fanouts.emplace_back(net.name, fo);
    }

    std::sort(fanouts.begin(), fanouts.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    if (fanouts.size() > 20) fanouts.resize(20);
    rep.top_fanout_nets = std::move(fanouts);

    tarjan_loops_iterative(design, rep.combinational_loops);

    rep.ok = rep.unknown_cells.empty() && rep.duplicate_instances.empty() &&
             rep.multi_driver_nets.empty() && rep.combinational_loops.empty();
    return rep;
}

void ensure_generic_stdcell_lib(Library& lib, DBU row_height, DBU site_width) {
    if (lib.name.empty() || lib.name == "default") {
        lib.name = "GenericStdCell45";
    }
    const DBU h = row_height > 0 ? row_height : 1400;
    const DBU sw = site_width > 0 ? site_width : 190;
    const double dbu_scale = static_cast<double>(h) / 1.4; // approx DBU per micron

    auto make_cell = [&](const std::string& name, CellClass cls, int n_sites,
                         double leakage_nw, double internal_pj) {
        Cell c;
        c.name = name;
        c.cell_class = cls;
        c.width = sw * n_sites;
        c.height = h;
        c.area_um2 = (static_cast<double>(c.width) / dbu_scale) *
                     (static_cast<double>(c.height) / dbu_scale);
        c.leakage_nw = leakage_nw;
        c.internal_energy_pj = internal_pj;
        return c;
    };

    // INV
    {
        Cell c = make_cell("INV", CellClass::Inverter, 2, 14.3, 0.0025);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 4, h / 2, 0.0017));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 3) / 4, h / 2, 0.0, false, "!A"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "negative_unate", 0.018, 1.05, 0.009, 0.90));
        add_if_missing(lib, std::move(c));
    }
    // BUF
    {
        Cell c = make_cell("BUF", CellClass::Buffer, 3, 21.4, 0.0038);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 4, h / 2, 0.0018));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 3) / 4, h / 2, 0.0, false, "A"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "positive_unate", 0.026, 0.85, 0.008, 0.72));
        add_if_missing(lib, std::move(c));
    }
    // NAND2
    {
        Cell c = make_cell("NAND2", CellClass::StdCell, 3, 17.5, 0.0035);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 5, h / 3, 0.0016));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 5, (h * 2) / 3, 0.0016));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 4) / 5, h / 2, 0.0, false, "!(A & B)"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "negative_unate", 0.024, 1.15, 0.010, 0.95));
        c.timing_arcs.push_back(make_comb_arc("B", "Y", "negative_unate", 0.026, 1.18, 0.010, 0.96));
        add_if_missing(lib, std::move(c));
    }
    // NOR2
    {
        Cell c = make_cell("NOR2", CellClass::StdCell, 3, 19.2, 0.0037);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 5, h / 3, 0.0016));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 5, (h * 2) / 3, 0.0016));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 4) / 5, h / 2, 0.0, false, "!(A | B)"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "negative_unate", 0.027, 1.25, 0.011, 1.05));
        c.timing_arcs.push_back(make_comb_arc("B", "Y", "negative_unate", 0.029, 1.28, 0.011, 1.06));
        add_if_missing(lib, std::move(c));
    }
    // AND2
    {
        Cell c = make_cell("AND2", CellClass::StdCell, 4, 25.1, 0.0052);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 5, h / 3, 0.0010));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 5, (h * 2) / 3, 0.0010));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 4) / 5, h / 2, 0.0, false, "(A & B)"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "positive_unate", 0.032, 1.15, 0.009, 0.92));
        c.timing_arcs.push_back(make_comb_arc("B", "Y", "positive_unate", 0.034, 1.15, 0.009, 0.92));
        add_if_missing(lib, std::move(c));
    }
    // OR2
    {
        Cell c = make_cell("OR2", CellClass::StdCell, 4, 26.8, 0.0054);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 5, h / 3, 0.0010));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 5, (h * 2) / 3, 0.0010));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 4) / 5, h / 2, 0.0, false, "(A | B)"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "positive_unate", 0.034, 1.18, 0.010, 0.95));
        c.timing_arcs.push_back(make_comb_arc("B", "Y", "positive_unate", 0.036, 1.18, 0.010, 0.95));
        add_if_missing(lib, std::move(c));
    }
    // XOR2
    {
        Cell c = make_cell("XOR2", CellClass::StdCell, 6, 36.2, 0.0078);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 5, h / 3, 0.0014));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 5, (h * 2) / 3, 0.0014));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 4) / 5, h / 2, 0.0, false, "(A ^ B)"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "non_unate", 0.048, 1.25, 0.012, 1.02));
        c.timing_arcs.push_back(make_comb_arc("B", "Y", "non_unate", 0.050, 1.25, 0.012, 1.02));
        add_if_missing(lib, std::move(c));
    }
    // XNOR2
    {
        Cell c = make_cell("XNOR2", CellClass::StdCell, 6, 37.5, 0.0080);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 5, h / 3, 0.0014));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 5, (h * 2) / 3, 0.0014));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 4) / 5, h / 2, 0.0, false, "!(A ^ B)"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "non_unate", 0.050, 1.28, 0.012, 1.05));
        c.timing_arcs.push_back(make_comb_arc("B", "Y", "non_unate", 0.052, 1.28, 0.012, 1.05));
        add_if_missing(lib, std::move(c));
    }
    // MUX2
    {
        Cell c = make_cell("MUX2", CellClass::StdCell, 7, 45.4, 0.0095);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 6, h / 4, 0.0013));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 6, h / 2, 0.0013));
        c.pins.push_back(make_pin("S", PinDir::Input, c.width / 3, (h * 3) / 4, 0.0018));
        c.pins.push_back(make_pin("Y", PinDir::Output, (c.width * 5) / 6, h / 2, 0.0, false, "(S ? B : A)"));
        c.timing_arcs.push_back(make_comb_arc("A", "Y", "positive_unate", 0.052, 1.20, 0.012, 0.98));
        c.timing_arcs.push_back(make_comb_arc("B", "Y", "positive_unate", 0.052, 1.20, 0.012, 0.98));
        c.timing_arcs.push_back(make_comb_arc("S", "Y", "non_unate", 0.064, 1.22, 0.013, 1.00));
        add_if_missing(lib, std::move(c));
    }
    // DFF
    {
        Cell c = make_cell("DFF", CellClass::Sequential, 12, 79.1, 0.0160);
        c.pins.push_back(make_pin("D", PinDir::Input, c.width / 6, (h * 2) / 3, 0.0012));
        c.pins.push_back(make_pin("CLK", PinDir::Input, c.width / 6, h / 3, 0.0015, true));
        c.pins.push_back(make_pin("Q", PinDir::Output, (c.width * 5) / 6, h / 2, 0.0, false, "IQ"));
        const std::vector<double> slews = {0.01, 0.05, 0.15};
        const std::vector<double> loads = {0.001, 0.010, 0.050};
        TimingArc clkq;
        clkq.from_pin = "CLK";
        clkq.to_pin = "Q";
        clkq.timing_type = "rising_edge";
        clkq.timing_sense = "non_unate";
        clkq.base_delay_ns = 0.075;
        clkq.delay_per_pf_ns = 1.25;
        clkq.base_slew_ns = 0.012;
        clkq.slew_per_pf_ns = 1.00;
        clkq.cell_rise = make_lut3x3(slews, loads, 0.075, 0.15, 1.25);
        clkq.cell_fall = make_lut3x3(slews, loads, 0.072, 0.14, 1.20);
        clkq.rise_transition = make_lut3x3(slews, loads, 0.012, 0.08, 1.00);
        clkq.fall_transition = make_lut3x3(slews, loads, 0.011, 0.08, 0.95);
        c.timing_arcs.push_back(std::move(clkq));

        TimingArc setup;
        setup.from_pin = "CLK";
        setup.to_pin = "D";
        setup.timing_type = "setup_rising";
        setup.setup_ns = 0.045;
        c.timing_arcs.push_back(std::move(setup));

        TimingArc hold;
        hold.from_pin = "CLK";
        hold.to_pin = "D";
        hold.timing_type = "hold_rising";
        hold.hold_ns = 0.018;
        c.timing_arcs.push_back(std::move(hold));

        add_if_missing(lib, std::move(c));
    }
    // HA
    {
        Cell c = make_cell("HA", CellClass::StdCell, 8, 52.0, 0.0115);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 6, h / 3, 0.0018));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 6, (h * 2) / 3, 0.0018));
        c.pins.push_back(make_pin("S", PinDir::Output, (c.width * 5) / 6, (h * 2) / 3, 0.0, false, "(A ^ B)"));
        c.pins.push_back(make_pin("CO", PinDir::Output, (c.width * 5) / 6, h / 3, 0.0, false, "(A & B)"));
        c.timing_arcs.push_back(make_comb_arc("A", "S", "non_unate", 0.055, 1.25, 0.012, 1.00));
        c.timing_arcs.push_back(make_comb_arc("B", "S", "non_unate", 0.055, 1.25, 0.012, 1.00));
        c.timing_arcs.push_back(make_comb_arc("A", "CO", "positive_unate", 0.042, 1.15, 0.010, 0.92));
        c.timing_arcs.push_back(make_comb_arc("B", "CO", "positive_unate", 0.042, 1.15, 0.010, 0.92));
        add_if_missing(lib, std::move(c));
    }
    // FA
    {
        Cell c = make_cell("FA", CellClass::StdCell, 14, 92.0, 0.0185);
        c.pins.push_back(make_pin("A", PinDir::Input, c.width / 8, h / 4, 0.0020));
        c.pins.push_back(make_pin("B", PinDir::Input, c.width / 8, h / 2, 0.0020));
        c.pins.push_back(make_pin("CI", PinDir::Input, c.width / 8, (h * 3) / 4, 0.0020));
        c.pins.push_back(make_pin("S", PinDir::Output, (c.width * 7) / 8, (h * 2) / 3, 0.0, false, "(A ^ B ^ CI)"));
        c.pins.push_back(make_pin("CO", PinDir::Output, (c.width * 7) / 8, h / 3, 0.0, false, "(A & B) | (CI & (A ^ B))"));
        c.timing_arcs.push_back(make_comb_arc("A", "S", "non_unate", 0.088, 1.30, 0.014, 1.05));
        c.timing_arcs.push_back(make_comb_arc("B", "S", "non_unate", 0.088, 1.30, 0.014, 1.05));
        c.timing_arcs.push_back(make_comb_arc("CI", "S", "non_unate", 0.072, 1.25, 0.013, 1.02));
        c.timing_arcs.push_back(make_comb_arc("A", "CO", "positive_unate", 0.068, 1.18, 0.012, 0.96));
        c.timing_arcs.push_back(make_comb_arc("B", "CO", "positive_unate", 0.068, 1.18, 0.012, 0.96));
        c.timing_arcs.push_back(make_comb_arc("CI", "CO", "positive_unate", 0.056, 1.15, 0.011, 0.94));
        add_if_missing(lib, std::move(c));
    }
}

} // namespace edastudio
