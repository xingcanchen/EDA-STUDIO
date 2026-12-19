#include "edastudio/cts.hpp"
#include "edastudio/db.hpp"
#include "edastudio/detailed_place.hpp"
#include "edastudio/floorplan.hpp"
#include "edastudio/legalization.hpp"
#include "edastudio/netlist_checks.hpp"
#include "edastudio/parsers.hpp"
#include "edastudio/placement.hpp"
#include "edastudio/power_ir.hpp"
#include "edastudio/routing.hpp"
#include "edastudio/sta.hpp"
#include "edastudio/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace edastudio;

namespace {

int g_checks_passed = 0;
int g_checks_failed = 0;
int g_tests_passed = 0;
int g_tests_failed = 0;
int g_current_test_fails = 0;

void fail_check(const char* expr, int line, const std::string& detail = "") {
    g_checks_failed++;
    g_current_test_fails++;
    std::cerr << "  [FAIL] line " << line << ": " << expr;
    if (!detail.empty()) {
        std::cerr << " (" << detail << ")";
    }
    std::cerr << "\n";
}

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (cond) {                                                                                \
            g_checks_passed++;                                                                     \
        } else {                                                                                   \
            fail_check(#cond, __LINE__);                                                           \
        }                                                                                          \
    } while (0)

#define CHECK_MSG(cond, msg)                                                                       \
    do {                                                                                           \
        if (cond) {                                                                                \
            g_checks_passed++;                                                                     \
        } else {                                                                                   \
            std::ostringstream _oss;                                                               \
            _oss << msg;                                                                           \
            fail_check(#cond, __LINE__, _oss.str());                                               \
        }                                                                                          \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                      \
    do {                                                                                           \
        const double _a = static_cast<double>(a);                                                  \
        const double _b = static_cast<double>(b);                                                  \
        const double _t = static_cast<double>(tol);                                                \
        if (std::isfinite(_a) && std::isfinite(_b) && std::abs(_a - _b) <= _t) {                   \
            g_checks_passed++;                                                                     \
        } else {                                                                                   \
            std::ostringstream _oss;                                                               \
            _oss << std::setprecision(12) << "got=" << _a << ", expected=" << _b                   \
                 << ", diff=" << std::abs(_a - _b) << ", tol=" << _t;                              \
            fail_check(#a " ~= " #b, __LINE__, _oss.str());                                        \
        }                                                                                          \
    } while (0)

void run_test(const std::string& name, const std::function<void()>& fn) {
    g_current_test_fails = 0;
    try {
        fn();
    } catch (const std::exception& e) {
        fail_check("unexpected exception", __LINE__, e.what());
    } catch (...) {
        fail_check("unexpected non-std exception", __LINE__);
    }
    if (g_current_test_fails == 0) {
        g_tests_passed++;
        std::cout << "[PASS] " << name << "\n";
    } else {
        g_tests_failed++;
        std::cout << "[FAIL] " << name << " (" << g_current_test_fails << " checks failed)\n";
    }
}

void populate_basic_cells(Library& lib) {
    Cell inv;
    inv.name = "INV_X1";
    inv.cell_class = CellClass::Inverter;
    inv.width = 760;
    inv.height = 1400;
    inv.area_um2 = 0.76 * 1.4;
    inv.leakage_nw = 2.5;
    inv.internal_energy_pj = 0.008;
    inv.pins = {
        {"A", PinDir::Input, 0.002, false, {190, 700}, {150, 650, 230, 750}, 0, ""},
        {"Y", PinDir::Output, 0.001, false, {570, 700}, {530, 650, 610, 750}, 0, "!A"}
    };
    TimingArc inv_arc;
    inv_arc.from_pin = "A";
    inv_arc.to_pin = "Y";
    inv_arc.timing_type = "combinational";
    inv_arc.timing_sense = "negative_unate";
    inv_arc.base_delay_ns = 0.04;
    inv_arc.delay_per_pf_ns = 1.5;
    inv_arc.base_slew_ns = 0.02;
    inv_arc.slew_per_pf_ns = 0.9;
    inv.timing_arcs.push_back(inv_arc);
    lib.add_cell(inv);

    Cell buf;
    buf.name = "BUF_X1";
    buf.cell_class = CellClass::Buffer;
    buf.width = 1140;
    buf.height = 1400;
    buf.area_um2 = 1.14 * 1.4;
    buf.leakage_nw = 4.0;
    buf.internal_energy_pj = 0.012;
    buf.pins = {
        {"A", PinDir::Input, 0.003, false, {190, 700}, {150, 650, 230, 750}, 0, ""},
        {"Y", PinDir::Output, 0.001, false, {950, 700}, {910, 650, 990, 750}, 0, "A"}
    };
    TimingArc buf_arc;
    buf_arc.from_pin = "A";
    buf_arc.to_pin = "Y";
    buf_arc.timing_type = "combinational";
    buf_arc.timing_sense = "positive_unate";
    buf_arc.base_delay_ns = 0.05;
    buf_arc.delay_per_pf_ns = 1.2;
    buf.timing_arcs.push_back(buf_arc);
    lib.add_cell(buf);

    Cell dff;
    dff.name = "DFF_X1";
    dff.cell_class = CellClass::Sequential;
    dff.width = 1900;
    dff.height = 1400;
    dff.area_um2 = 1.9 * 1.4;
    dff.leakage_nw = 10.0;
    dff.internal_energy_pj = 0.030;
    dff.pins = {
        {"CK", PinDir::Input, 0.003, true, {380, 700}, {340, 650, 420, 750}, 0, ""},
        {"D", PinDir::Input, 0.002, false, {760, 700}, {720, 650, 800, 750}, 0, ""},
        {"Q", PinDir::Output, 0.001, false, {1520, 700}, {1480, 650, 1560, 750}, 0, ""}
    };
    TimingArc cq;
    cq.from_pin = "CK";
    cq.to_pin = "Q";
    cq.timing_type = "rising_edge";
    cq.base_delay_ns = 0.09;
    cq.delay_per_pf_ns = 1.5;
    TimingArc su;
    su.from_pin = "CK";
    su.to_pin = "D";
    su.timing_type = "setup_rising";
    su.setup_ns = 0.06;
    TimingArc ho;
    ho.from_pin = "CK";
    ho.to_pin = "D";
    ho.timing_type = "hold_rising";
    ho.hold_ns = 0.025;
    dff.timing_arcs = {cq, su, ho};
    lib.add_cell(dff);
}

Design make_stdcell_chain_design(int num_inv = 10, int num_rows = 4, int sites_per_row = 40) {
    Design d;
    d.name = "stdcell_chain";
    d.tech.dbu_per_micron = 1000;
    d.tech.manufacturing_grid = 5;
    d.tech.ensure_default_layers();
    populate_basic_cells(d.lib);

    const DBU site_w = 190;
    const DBU row_h = 1400;
    const DBU margin = 2000;
    const DBU core_w = static_cast<DBU>(sites_per_row) * site_w;
    const DBU core_h = static_cast<DBU>(num_rows) * row_h;

    d.core_area = RectI{margin, margin, margin + core_w, margin + core_h};
    d.die_area = RectI{0, 0, d.core_area.x1 + margin, d.core_area.y1 + margin};

    for (int r = 0; r < num_rows; ++r) {
        Orient ori = (r % 2 == 0) ? Orient::N : Orient::FS;
        d.add_row("ROW_" + std::to_string(r), d.core_area.x0,
                  d.core_area.y0 + static_cast<DBU>(r) * row_h,
                  site_w, row_h, sites_per_row, ori);
    }

    ObjId p_in = d.add_port("in0", PinDir::Input);
    d.ports[p_in].x = 0;
    d.ports[p_in].y = d.die_area.cy();
    d.ports[p_in].placed = true;
    d.ports[p_in].fixed = true;

    ObjId p_out = d.add_port("out0", PinDir::Output);
    d.ports[p_out].x = d.die_area.x1;
    d.ports[p_out].y = d.die_area.cy();
    d.ports[p_out].placed = true;
    d.ports[p_out].fixed = true;

    ObjId prev_net = d.add_net("n0");
    d.add_pin_to_port(p_in, prev_net);

    for (int i = 0; i < num_inv; ++i) {
        ObjId iid = d.add_instance("u" + std::to_string(i), "INV_X1", "top");
        d.instances[iid].x = d.core_area.x0 + static_cast<DBU>((i * 5) % (sites_per_row - 5)) * site_w;
        d.instances[iid].y = d.core_area.y0 + static_cast<DBU>(i % num_rows) * row_h;
        d.instances[iid].status = PlaceStatus::Placed;
        d.instances[iid].orient = ((i % num_rows) % 2 == 0) ? Orient::N : Orient::FS;

        ObjId next_net = d.add_net("n" + std::to_string(i + 1));
        d.add_pin_to_inst(iid, "A", PinDir::Input, prev_net, {190, 700}, 0.002, false);
        d.add_pin_to_inst(iid, "Y", PinDir::Output, next_net, {570, 700}, 0.001, false);
        prev_net = next_net;
    }
    d.add_pin_to_port(p_out, prev_net);
    d.add_clock("clk", "clk", 4.0, 0.1);
    d.sync_instance_sizes_from_lib();
    d.rebuild_maps();
    return d;
}

// 1. DBU <-> um, all 8 Orient transforms, RectI overlap/intersection
void test_geometry_and_orient() {
    Technology tech;
    tech.dbu_per_micron = 1000;
    CHECK_NEAR(tech.dbu_to_um(2500), 2.5, 1e-12);
    CHECK(tech.um_to_dbu(1.234) == 1234);
    CHECK(tech.um_to_dbu(-0.5) == -500);

    const DBU w = 100;
    const DBU h = 200;
    const PointI origin{10, 20};
    const PointI p{30, 40};
    const RectI r{10, 20, 60, 120};

    const std::vector<Orient> all_orients = {
        Orient::N, Orient::S, Orient::E, Orient::W,
        Orient::FN, Orient::FS, Orient::FE, Orient::FW
    };

    for (Orient o : all_orients) {
        CHECK(str_to_orient(orient_to_str(o)) == o);
        const DBU rw = rotated_width(w, h, o);
        const DBU rh = rotated_height(w, h, o);
        const PointI tp = transform_point(p, w, h, o, origin);
        CHECK(tp.x >= origin.x && tp.x <= origin.x + rw);
        CHECK(tp.y >= origin.y && tp.y <= origin.y + rh);

        const RectI tr = transform_rect(r, w, h, o, origin);
        CHECK(tr.valid());
        CHECK(tr.area() == r.area());
        CHECK(tr.x0 >= origin.x && tr.x1 <= origin.x + rw);
        CHECK(tr.y0 >= origin.y && tr.y1 <= origin.y + rh);
    }

    CHECK(transform_point(p, w, h, Orient::N, origin) == (PointI{40, 60}));
    CHECK(transform_point(p, w, h, Orient::FN, origin) == (PointI{80, 60}));
    CHECK(transform_point(p, w, h, Orient::S, origin) == (PointI{80, 180}));
    CHECK(transform_point(p, w, h, Orient::FS, origin) == (PointI{40, 180}));
    CHECK(transform_point(p, w, h, Orient::E, origin) == (PointI{50, 90}));
    CHECK(transform_point(p, w, h, Orient::FE, origin) == (PointI{50, 50}));
    CHECK(transform_point(p, w, h, Orient::W, origin) == (PointI{170, 50}));
    CHECK(transform_point(p, w, h, Orient::FW, origin) == (PointI{170, 90}));

    RectI a{0, 0, 100, 100};
    RectI b{50, 60, 150, 160};
    RectI c{100, 0, 200, 100};
    CHECK(a.intersects(b));
    CHECK(a.intersects_strict(b));
    CHECK(a.intersection(b) == (RectI{50, 60, 100, 100}));
    CHECK(a.overlap_area(b) == 2000);
    CHECK(a.intersects(c));
    CHECK(!a.intersects_strict(c));
    CHECK(a.overlap_area(c) == 0);
}

// 2. LUT2D bilinear interpolation
void test_lut2d() {
    LUT2D lut;
    lut.index_1 = {0.0, 0.5, 1.0};
    lut.index_2 = {0.0, 0.1, 0.2};
    auto f = [](double s, double l) { return 0.1 + 2.0 * s + 10.0 * l + 5.0 * s * l; };
    for (double s : lut.index_1) {
        for (double l : lut.index_2) {
            lut.values.push_back(f(s, l));
        }
    }
    CHECK(!lut.empty());
    // Exact corners
    CHECK_NEAR(lut.eval(0.0, 0.0), f(0.0, 0.0), 1e-12);
    CHECK_NEAR(lut.eval(1.0, 0.2), f(1.0, 0.2), 1e-12);
    CHECK_NEAR(lut.eval(0.5, 0.1), f(0.5, 0.1), 1e-12);
    // Midpoints & interior
    CHECK_NEAR(lut.eval(0.25, 0.05), f(0.25, 0.05), 1e-12);
    CHECK_NEAR(lut.eval(0.75, 0.15), f(0.75, 0.15), 1e-12);
    CHECK_NEAR(lut.eval(0.37, 0.123), f(0.37, 0.123), 1e-12);
    // Boundary clamping
    CHECK_NEAR(lut.eval(-1.0, -0.5), f(0.0, 0.0), 1e-12);
    CHECK_NEAR(lut.eval(5.0, 1.0), f(1.0, 0.2), 1e-12);
    CHECK_NEAR(lut.eval(-0.5, 0.1), f(0.0, 0.1), 1e-12);
}

// 3. SpatialGrid exact match vs brute-force O(N^2)
void test_spatial_grid() {
    std::mt19937 rng(12345);
    std::uniform_int_distribution<DBU> pos_dist(0, 9000);
    std::uniform_int_distribution<DBU> size_dist(50, 1000);

    const RectI bounds{0, 0, 10000, 10000};
    std::vector<RectI> rects;
    rects.reserve(200);
    for (int i = 0; i < 200; ++i) {
        const DBU x0 = pos_dist(rng);
        const DBU y0 = pos_dist(rng);
        const DBU x1 = std::min<DBU>(10000, x0 + size_dist(rng));
        const DBU y1 = std::min<DBU>(10000, y0 + size_dist(rng));
        rects.push_back(RectI{x0, y0, x1, y1});
    }

    SpatialGrid grid;
    grid.build(bounds, 16, 16, rects);
    CHECK(grid.built());

    std::vector<ObjId> got;
    std::vector<ObjId> expected;
    for (int q = 0; q < 50; ++q) {
        const DBU x0 = pos_dist(rng);
        const DBU y0 = pos_dist(rng);
        const RectI query{x0, y0, std::min<DBU>(10000, x0 + size_dist(rng)),
                          std::min<DBU>(10000, y0 + size_dist(rng))};

        got.clear();
        grid.query(query, got);
        std::sort(got.begin(), got.end());
        got.erase(std::unique(got.begin(), got.end()), got.end());

        // Narrow-phase filter: SpatialGrid is a broad-phase CSR bucket index
        std::vector<ObjId> narrowed;
        narrowed.reserve(got.size());
        for (ObjId id : got) {
            if (id < rects.size() && rects[id].intersects(query)) {
                narrowed.push_back(id);
            }
        }

        expected.clear();
        for (size_t i = 0; i < rects.size(); ++i) {
            if (rects[i].intersects(query)) {
                expected.push_back(static_cast<ObjId>(i));
            }
        }
        CHECK_MSG(narrowed == expected, "query=" << q << " narrowed_sz=" << narrowed.size()
                                                 << " raw_sz=" << got.size()
                                                 << " exp_sz=" << expected.size());
    }
}

// 4. Design JSON save/load round-trip
void test_json_roundtrip() {
    Design d = make_stdcell_chain_design(6, 3, 30);
    LUT2D lut;
    lut.index_1 = {0.01, 0.1};
    lut.index_2 = {0.001, 0.02};
    lut.values = {0.05, 0.08, 0.07, 0.12};
    d.lib.cells[0].timing_arcs[0].cell_rise = lut;
    d.wires.push_back(WireSegment{0, 0, 1, {1000, 2000}, {3000, 2000}, 70, false});
    d.vias.push_back(ViaInst{0, 0, 0, 1, {1000, 2000}, 70, 20});
    d.add_blockage("blk0", BlockageType::Placement, {5000, 2000, 6000, 3400}, -1);
    d.io_constraints.push_back(IOConstraint{"in0", true, "clk", 0.35, 0.01});

    const auto tmp = std::filesystem::temp_directory_path() / "edastudio_test_roundtrip.json";
    CHECK(d.save_json(tmp.string()));

    Design d2 = Design::load_json(tmp.string());
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    CHECK(d2.name == d.name);
    CHECK(d2.die_area == d.die_area);
    CHECK(d2.core_area == d.core_area);
    CHECK(d2.instances.size() == d.instances.size());
    CHECK(d2.nets.size() == d.nets.size());
    CHECK(d2.ports.size() == d.ports.size());
    CHECK(d2.pins.size() == d.pins.size());
    CHECK(d2.rows.size() == d.rows.size());
    CHECK(d2.wires.size() == d.wires.size());
    CHECK(d2.vias.size() == d.vias.size());
    CHECK(d2.blockages.size() == d.blockages.size());
    CHECK(d2.clocks.size() == d.clocks.size());
    CHECK(d2.io_constraints.size() == d.io_constraints.size());

    for (size_t i = 0; i < d.instances.size() && i < d2.instances.size(); ++i) {
        CHECK(d2.instances[i].name == d.instances[i].name);
        CHECK(d2.instances[i].x == d.instances[i].x);
        CHECK(d2.instances[i].y == d.instances[i].y);
        CHECK(d2.instances[i].orient == d.instances[i].orient);
    }
    if (!d2.lib.cells.empty() && !d2.lib.cells[0].timing_arcs.empty()) {
        CHECK_NEAR(d2.lib.cells[0].timing_arcs[0].cell_rise.eval(0.055, 0.0105),
                   d.lib.cells[0].timing_arcs[0].cell_rise.eval(0.055, 0.0105), 1e-9);
    }
}

// 5. Tarjan SCC combinational loop detection (3-gate loop caught, FF loop allowed)
void test_tarjan_loops() {
    // A: 3-inverter combinational loop
    Design d_loop;
    populate_basic_cells(d_loop.lib);
    ObjId g1 = d_loop.add_instance("g1", "INV_X1");
    ObjId g2 = d_loop.add_instance("g2", "INV_X1");
    ObjId g3 = d_loop.add_instance("g3", "INV_X1");
    ObjId n1 = d_loop.add_net("n1");
    ObjId n2 = d_loop.add_net("n2");
    ObjId n3 = d_loop.add_net("n3");
    d_loop.add_pin_to_inst(g1, "Y", PinDir::Output, n1);
    d_loop.add_pin_to_inst(g2, "A", PinDir::Input, n1);
    d_loop.add_pin_to_inst(g2, "Y", PinDir::Output, n2);
    d_loop.add_pin_to_inst(g3, "A", PinDir::Input, n2);
    d_loop.add_pin_to_inst(g3, "Y", PinDir::Output, n3);
    d_loop.add_pin_to_inst(g1, "A", PinDir::Input, n3);
    d_loop.rebuild_maps();

    NetlistCheckReport rep_loop = run_netlist_checks(d_loop);
    CHECK(!rep_loop.combinational_loops.empty());
    CHECK(!rep_loop.ok);

    // B: Valid FF feedback loop (ff1/Q -> inv1 -> ff1/D)
    Design d_ff;
    populate_basic_cells(d_ff.lib);
    ObjId p_clk = d_ff.add_port("clk", PinDir::Input);
    ObjId n_clk = d_ff.add_net("clk", NetUse::Clock);
    d_ff.add_pin_to_port(p_clk, n_clk);

    ObjId ff1 = d_ff.add_instance("ff1", "DFF_X1");
    ObjId inv1 = d_ff.add_instance("inv1", "INV_X1");
    ObjId n_q = d_ff.add_net("q");
    ObjId n_d = d_ff.add_net("d");
    d_ff.add_pin_to_inst(ff1, "CK", PinDir::Input, n_clk, {0, 0}, 0.003, true);
    d_ff.add_pin_to_inst(ff1, "Q", PinDir::Output, n_q);
    d_ff.add_pin_to_inst(inv1, "A", PinDir::Input, n_q);
    d_ff.add_pin_to_inst(inv1, "Y", PinDir::Output, n_d);
    d_ff.add_pin_to_inst(ff1, "D", PinDir::Input, n_d);
    d_ff.rebuild_maps();

    NetlistCheckReport rep_ff = run_netlist_checks(d_ff);
    CHECK(rep_ff.combinational_loops.empty());
    CHECK(rep_ff.ok);
}

// 6. Multi-driver, floating net, unknown cell, duplicate instance detection
void test_netlist_faults() {
    Design d;
    populate_basic_cells(d.lib);
    ObjId i1 = d.add_instance("u1", "INV_X1");
    ObjId i2 = d.add_instance("u2", "INV_X1");
    ObjId p_in = d.add_port("in", PinDir::Input);

    // Multi-driver net
    ObjId n_multi = d.add_net("n_multi");
    ObjId n_in = d.add_net("n_in");
    d.add_pin_to_port(p_in, n_in);
    d.add_pin_to_inst(i1, "A", PinDir::Input, n_in);
    d.add_pin_to_inst(i2, "A", PinDir::Input, n_in);
    d.add_pin_to_inst(i1, "Y", PinDir::Output, n_multi);
    d.add_pin_to_inst(i2, "Y", PinDir::Output, n_multi);

    // Floating net
    d.add_net("n_float");

    // Unknown cell instance
    Instance bad_cell;
    bad_cell.id = static_cast<ObjId>(d.instances.size());
    bad_cell.name = "u_unknown";
    bad_cell.cell_name = "NO_SUCH_CELL_XYZ";
    bad_cell.cell_id = INVALID_ID;
    d.instances.push_back(bad_cell);

    // Duplicate instance name
    Instance dup;
    dup.id = static_cast<ObjId>(d.instances.size());
    dup.name = "u1";
    dup.cell_name = "INV_X1";
    dup.cell_id = d.lib.find_cell("INV_X1");
    d.instances.push_back(dup);

    NetlistCheckReport rep = run_netlist_checks(d);
    CHECK(!rep.multi_driver_nets.empty());
    CHECK(!rep.floating_nets.empty());
    CHECK(!rep.unknown_cells.empty());
    CHECK(!rep.duplicate_instances.empty());
    CHECK(!rep.ok);
}

// 7. Structural Verilog parser + hierarchy flatten
void test_verilog_parser() {
    const std::string verilog = R"(
module sub_inv(input A, output Y);
    INV_X1 g0 (.A(A), .Y(Y));
endmodule

module top(input in0, output out0);
    wire w0;
    sub_inv u1 (.A(in0), .Y(w0));
    sub_inv u2 (.A(w0), .Y(out0));
endmodule
)";
    Design d;
    populate_basic_cells(d.lib);
    ParseResult pr = parse_structural_verilog_string(verilog, d, "top");
    CHECK(pr.ok);
    CHECK(pr.errors == 0);
    CHECK(d.instances.size() == 2);
    CHECK(d.ports.size() == 2);
    CHECK(d.nets.size() >= 3);
    CHECK(!d.hierarchy.empty());
}

// 8. Finite-difference gradient checks for AnalyticalLSE & AnalyticalWA
void test_placement_gradients() {
    Design d = make_stdcell_chain_design(12, 4, 40);
    std::mt19937 rng(7);
    std::uniform_int_distribution<DBU> dx(d.core_area.x0, d.core_area.x1 - 1000);
    std::uniform_int_distribution<DBU> dy(d.core_area.y0, d.core_area.y1 - 1400);
    for (auto& inst : d.instances) {
        inst.x = dx(rng);
        inst.y = dy(rng);
    }

    GradCheckResult g_lse = check_placement_gradients(d, PlacementAlgo::AnalyticalLSE, 2.0, 1e-3, 24);
    CHECK_MSG(g_lse.ok && g_lse.num_checked > 0 && g_lse.max_rel_error < 1e-3,
              "LSE max_rel_error=" << g_lse.max_rel_error << " checked=" << g_lse.num_checked);

    GradCheckResult g_wa = check_placement_gradients(d, PlacementAlgo::AnalyticalWA, 2.0, 1e-3, 24);
    CHECK_MSG(g_wa.ok && g_wa.num_checked > 0 && g_wa.max_rel_error < 1e-3,
              "WA max_rel_error=" << g_wa.max_rel_error << " checked=" << g_wa.num_checked);
}

// 9. Floorplan (BStarTreeSA & SequencePairSA) on 4-macro synthetic design
void test_floorplan() {
    auto make_4macro_design = []() {
        Design d;
        d.name = "macro4";
        d.tech.dbu_per_micron = 1000;
        d.tech.ensure_default_layers();
        populate_basic_cells(d.lib);

        Cell macro;
        macro.name = "SRAM_10x8";
        macro.cell_class = CellClass::Macro;
        macro.width = 10000;
        macro.height = 8000;
        macro.area_um2 = 80.0;
        macro.pins = {
            {"A", PinDir::Input, 0.01, false, {0, 4000}, {0, 3900, 200, 4100}, 1, ""},
            {"Y", PinDir::Output, 0.01, false, {10000, 4000}, {9800, 3900, 10000, 4100}, 1, ""}
        };
        d.lib.add_cell(macro);

        std::vector<ObjId> ms;
        for (int i = 0; i < 4; ++i) {
            ObjId mid = d.add_instance("m" + std::to_string(i), "SRAM_10x8");
            d.instances[mid].is_macro = true;
            d.macros.push_back(MacroSpec{mid, 1000, 1000, 1000, 1000, true});
            ms.push_back(mid);
        }
        for (int i = 0; i < 3; ++i) {
            ObjId nid = d.add_net("mn" + std::to_string(i));
            d.add_pin_to_inst(ms[i], "Y", PinDir::Output, nid, {10000, 4000}, 0.01);
            d.add_pin_to_inst(ms[i + 1], "A", PinDir::Input, nid, {0, 4000}, 0.01);
        }
        for (int i = 0; i < 4; ++i) {
            ObjId sid = d.add_instance("s" + std::to_string(i), "INV_X1");
            ObjId nid = d.add_net("sn" + std::to_string(i));
            d.add_pin_to_inst(sid, "Y", PinDir::Output, nid, {570, 700}, 0.001);
            d.add_pin_to_inst(ms[i], "A", PinDir::Input, nid, {0, 4000}, 0.01);
        }
        d.sync_instance_sizes_from_lib();
        d.rebuild_maps();
        return d;
    };

    for (MacroAlgo algo : {MacroAlgo::BStarTreeSA, MacroAlgo::SequencePairSA}) {
        Design d = make_4macro_design();
        FloorplanParams fp;
        fp.macro_algo = algo;
        fp.core_utilization = 0.45;
        fp.macro_halo_um = 1.0;
        fp.sa_iterations = 350;
        fp.seed = 42;
        FloorplanResult res = run_floorplan(d, fp, false);
        CHECK_MSG(res.ok, res.algo_name << " failed: " << res.message);
        CHECK_MSG(res.overlap_um2 < 1e-6, res.algo_name << " overlap=" << res.overlap_um2);
        CHECK_MSG(res.boundary_viol_um2 < 1e-6, res.algo_name << " bound=" << res.boundary_viol_um2);
        CHECK(res.num_rows > 0 && !d.rows.empty());
    }
}

// 10. Global placement (all 4) + Legalization (Abacus & GreedyRow) + Infeasible test
void test_placement_and_legalization() {
    for (PlacementAlgo palgo : {PlacementAlgo::Random, PlacementAlgo::Quadratic,
                                PlacementAlgo::AnalyticalLSE, PlacementAlgo::AnalyticalWA}) {
        Design d = make_stdcell_chain_design(16, 4, 48);
        PlacementParams pp;
        pp.algo = palgo;
        pp.max_iters = 40;
        pp.grid_nx = 8;
        pp.grid_ny = 8;
        pp.record_frames = false;
        PlacementResult pr = run_global_placement(d, pp);
        CHECK_MSG(pr.ok, pr.algo_name << " msg=" << pr.message);
        CHECK(std::isfinite(pr.hpwl_after_um) && pr.hpwl_after_um >= 0.0);
    }

    for (LegalizeAlgo lalgo : {LegalizeAlgo::Abacus, LegalizeAlgo::GreedyRow}) {
        Design d = make_stdcell_chain_design(16, 4, 48);
        PlacementParams pp;
        pp.algo = PlacementAlgo::AnalyticalWA;
        pp.max_iters = 30;
        pp.grid_nx = 8;
        pp.grid_ny = 8;
        pp.record_frames = false;
        run_global_placement(d, pp);

        LegalizeParams lp;
        lp.algo = lalgo;
        LegalizeResult lr = run_legalization(d, lp);
        CHECK_MSG(lr.ok, lr.algo_name << " msg=" << lr.message);
        CHECK(lr.overlap_count == 0);
        CHECK(lr.unplaced_cells == 0);
        CHECK(lr.row_misaligned == 0);
        CHECK(lr.site_misaligned == 0);
        CHECK(lr.out_of_bounds == 0);

        LegalizeResult audit = audit_legality(d);
        CHECK(audit.ok && audit.overlap_count == 0 && audit.unplaced_cells == 0);
    }

    // Infeasible legalization: total cell width > row capacity; must fail & keep all instances
    for (LegalizeAlgo lalgo : {LegalizeAlgo::Abacus, LegalizeAlgo::GreedyRow}) {
        Design d;
        d.tech.dbu_per_micron = 1000;
        populate_basic_cells(d.lib);
        // 1 row of width 40 * 190 = 7600 DBU; 10 BUF_X1 cells of width 1140 => 11400 DBU > 7600!
        d.core_area = RectI{0, 0, 7600, 1400};
        d.die_area = RectI{0, 0, 7600, 1400};
        d.add_row("R0", 0, 0, 190, 1400, 40, Orient::N);
        for (int i = 0; i < 10; ++i) {
            ObjId id = d.add_instance("b" + std::to_string(i), "BUF_X1");
            d.instances[id].x = static_cast<DBU>(i * 380);
            d.instances[id].y = 0;
            d.instances[id].status = PlaceStatus::Placed;
        }
        d.sync_instance_sizes_from_lib();
        d.rebuild_maps();

        LegalizeParams lp;
        lp.algo = lalgo;
        LegalizeResult lr = run_legalization(d, lp);
        CHECK_MSG(!lr.ok, lr.algo_name << " should fail on infeasible row capacity");
        CHECK(lr.unplaced_cells > 0);
        CHECK(d.instances.size() == 10); // cells must NOT be dropped
    }
}

// 11. Detailed placement: HPWL never worsens, final_legal == true
void test_detailed_placement() {
    Design d = make_stdcell_chain_design(12, 4, 48);
    // Deliberately scramble legalized positions across sites to leave clear HPWL gain
    for (size_t i = 0; i < d.instances.size(); ++i) {
        const size_t rev = d.instances.size() - 1 - i;
        d.instances[i].x = d.core_area.x0 + static_cast<DBU>((rev * 5) % 40) * 190;
        d.instances[i].y = d.core_area.y0 + static_cast<DBU>(rev % 4) * 1400;
        d.instances[i].orient = ((rev % 4) % 2 == 0) ? Orient::N : Orient::FS;
        d.instances[i].status = PlaceStatus::Placed;
    }
    LegalizeParams lp;
    lp.algo = LegalizeAlgo::Abacus;
    LegalizeResult lr = run_legalization(d, lp);
    CHECK(lr.ok);

    DetailedPlaceParams dp;
    dp.max_passes = 3;
    DetailedPlaceResult dr = run_detailed_placement(d, dp);
    CHECK(dr.ok);
    CHECK(dr.hpwl_after_um <= dr.hpwl_before_um + 1e-6);
    CHECK(dr.final_legal);
    LegalizeResult audit = audit_legality(d);
    CHECK(audit.ok && audit.overlap_count == 0);
}

// 12. Global routing (all 4), Detailed routing, and all 6 Educational DRC rules
void test_routing_and_drc() {
    for (RouteAlgo ralgo : {RouteAlgo::Manhattan, RouteAlgo::Lee,
                            RouteAlgo::AStar, RouteAlgo::MazeRR}) {
        Design d = make_stdcell_chain_design(6, 3, 40);
        LegalizeResult lr = run_legalization(d);
        CHECK(lr.ok);

        GlobalRouteParams gp;
        gp.algo = ralgo;
        gp.gcell_nx = 12;
        gp.gcell_ny = 12;
        gp.num_layers = 4;
        gp.max_rr_iters = 5;
        gp.record_frames = false;
        GRouteResult gr = run_global_routing(d, gp);
        CHECK_MSG(gr.ok, gr.algo_name << " msg=" << gr.message);
        CHECK(gr.routed_nets > 0);
        CHECK(gr.total_wl_um > 0.0);
    }

    Design d_dr = make_stdcell_chain_design(6, 3, 40);
    run_legalization(d_dr);
    DetailedRouteParams drp;
    drp.num_layers = 4;
    DetailedRouteResult drr = run_detailed_routing(d_dr, drp);
    CHECK_MSG(drr.ok, drr.message);
    CHECK(drr.wire_segments > 0);
    CHECK(drr.total_wl_um > 0.0);

    // Explicit synthetic injection of all 6 Educational DRC rules
    Design drc_d;
    drc_d.tech.dbu_per_micron = 1000;
    drc_d.tech.manufacturing_grid = 5;
    drc_d.tech.ensure_default_layers();
    if (drc_d.tech.layers.size() >= 2) {
        drc_d.tech.layers[0].width = 70;
        drc_d.tech.layers[0].spacing = 70;
        drc_d.tech.layers[0].via_enclosure = 20;
        drc_d.tech.layers[1].width = 70;
        drc_d.tech.layers[1].spacing = 70;
        drc_d.tech.layers[1].via_enclosure = 20;
    }
    drc_d.die_area = RectI{0, 0, 20000, 20000};
    populate_basic_cells(drc_d.lib);

    ObjId na = drc_d.add_net("n_width");
    ObjId nb = drc_d.add_net("n_sp_a");
    ObjId nc = drc_d.add_net("n_sp_b");
    ObjId nd = drc_d.add_net("n_sh_a");
    ObjId ne = drc_d.add_net("n_sh_b");
    ObjId nf = drc_d.add_net("n_open");
    ObjId ng = drc_d.add_net("n_offgrid");
    ObjId nh = drc_d.add_net("n_via");

    // 1. MIN_WIDTH (width 30 < 70)
    drc_d.wires.push_back(WireSegment{0, na, 0, {500, 500}, {1500, 500}, 30, false});
    // 2. MIN_SPACING (center diff 100, half-widths 35+35=70 => gap 30 < 70)
    drc_d.wires.push_back(WireSegment{1, nb, 0, {3000, 500}, {4000, 500}, 70, false});
    drc_d.wires.push_back(WireSegment{2, nc, 0, {3000, 600}, {4000, 600}, 70, false});
    // 3. SHORT (crossing wires on same layer 0)
    drc_d.wires.push_back(WireSegment{3, nd, 0, {6000, 500}, {7000, 500}, 70, false});
    drc_d.wires.push_back(WireSegment{4, ne, 0, {6500, 0}, {6500, 1000}, 70, false});
    // 4. OPEN_NET (2 pins separated with no wires)
    ObjId oi1 = drc_d.add_instance("oi1", "INV_X1");
    ObjId oi2 = drc_d.add_instance("oi2", "INV_X1");
    drc_d.instances[oi1].x = 9000;
    drc_d.instances[oi1].y = 500;
    drc_d.instances[oi1].status = PlaceStatus::Placed;
    drc_d.instances[oi2].x = 13000;
    drc_d.instances[oi2].y = 500;
    drc_d.instances[oi2].status = PlaceStatus::Placed;
    drc_d.add_pin_to_inst(oi1, "Y", PinDir::Output, nf, {0, 0}, 0.001);
    drc_d.add_pin_to_inst(oi2, "A", PinDir::Input, nf, {0, 0}, 0.002);
    // 5. OFF_GRID (x = 1003 not divisible by 5)
    drc_d.wires.push_back(WireSegment{5, ng, 1, {1003, 5000}, {2003, 5000}, 70, false});
    // 6. VIA_ENCLOSURE (enclosure 5 < 20)
    drc_d.vias.push_back(ViaInst{0, nh, 0, 1, {5000, 5000}, 70, 5});

    DRCReport drc = run_educational_drc(drc_d, true);
    CHECK(!drc.is_signoff);
    CHECK(!drc.ok);
    CHECK_MSG(drc.min_width_count > 0, "min_width=" << drc.min_width_count);
    CHECK_MSG(drc.min_spacing_count > 0, "min_spacing=" << drc.min_spacing_count);
    CHECK_MSG(drc.short_count > 0, "short=" << drc.short_count);
    CHECK_MSG(drc.open_net_count > 0, "open_net=" << drc.open_net_count);
    CHECK_MSG(drc.off_grid_count > 0, "off_grid=" << drc.off_grid_count);
    CHECK_MSG(drc.via_enclosure_count > 0, "via_enclosure=" << drc.via_enclosure_count);
}

// 13. Exact analytical STA test (linear + Elmore RC + FF setup/hold + NLDM LUT)
void test_sta_analytical() {
    Design d;
    d.tech.dbu_per_micron = 1000;
    d.tech.ensure_default_layers();

    // FF cell
    Cell ff;
    ff.name = "FF";
    ff.cell_class = CellClass::Sequential;
    ff.pins = {
        {"CK", PinDir::Input, 0.003, true, {0, 0}, {0, 0, 10, 10}, 0, ""},
        {"D", PinDir::Input, 0.004, false, {0, 0}, {0, 0, 10, 10}, 0, ""},
        {"Q", PinDir::Output, 0.001, false, {0, 0}, {0, 0, 10, 10}, 0, ""}
    };
    TimingArc cq;
    cq.from_pin = "CK";
    cq.to_pin = "Q";
    cq.timing_type = "rising_edge";
    cq.base_delay_ns = 0.10;
    cq.delay_per_pf_ns = 2.0;
    cq.base_slew_ns = 0.03;
    cq.slew_per_pf_ns = 1.0;
    TimingArc su;
    su.from_pin = "CK";
    su.to_pin = "D";
    su.timing_type = "setup_rising";
    su.setup_ns = 0.08;
    TimingArc ho;
    ho.from_pin = "CK";
    ho.to_pin = "D";
    ho.timing_type = "hold_rising";
    ho.hold_ns = 0.03;
    ff.timing_arcs = {cq, su, ho};
    d.lib.add_cell(ff);

    // Gate 1
    Cell g1c;
    g1c.name = "G1";
    g1c.cell_class = CellClass::Buffer;
    g1c.pins = {
        {"A", PinDir::Input, 0.010, false, {0, 0}, {0, 0, 10, 10}, 0, ""},
        {"Y", PinDir::Output, 0.001, false, {0, 0}, {0, 0, 10, 10}, 0, ""}
    };
    TimingArc g1a;
    g1a.from_pin = "A";
    g1a.to_pin = "Y";
    g1a.timing_type = "combinational";
    g1a.base_delay_ns = 0.20;
    g1a.delay_per_pf_ns = 5.0;
    g1c.timing_arcs.push_back(g1a);
    d.lib.add_cell(g1c);

    // Gate 2
    Cell g2c;
    g2c.name = "G2";
    g2c.cell_class = CellClass::Buffer;
    g2c.pins = {
        {"A", PinDir::Input, 0.006, false, {0, 0}, {0, 0, 10, 10}, 0, ""},
        {"Y", PinDir::Output, 0.001, false, {0, 0}, {0, 0, 10, 10}, 0, ""}
    };
    TimingArc g2a;
    g2a.from_pin = "A";
    g2a.to_pin = "Y";
    g2a.timing_type = "combinational";
    g2a.base_delay_ns = 0.15;
    g2a.delay_per_pf_ns = 4.0;
    g2c.timing_arcs.push_back(g2a);
    d.lib.add_cell(g2c);

    ObjId p_clk = d.add_port("clk", PinDir::Input);
    ObjId n_clk = d.add_net("clk", NetUse::Clock);
    d.add_pin_to_port(p_clk, n_clk);
    d.add_clock("clk", "clk", 2.0, 0.1);

    ObjId ff1 = d.add_instance("ff1", "FF");
    ObjId g1 = d.add_instance("g1", "G1");
    ObjId g2 = d.add_instance("g2", "G2");
    ObjId ff2 = d.add_instance("ff2", "FF");
    // Exact distances: L1=100um, L2=200um, L3=100um
    d.instances[ff1].x = 0;      d.instances[ff1].y = 0; d.instances[ff1].status = PlaceStatus::Placed;
    d.instances[g1].x = 100000;  d.instances[g1].y = 0;  d.instances[g1].status = PlaceStatus::Placed;
    d.instances[g2].x = 300000;  d.instances[g2].y = 0;  d.instances[g2].status = PlaceStatus::Placed;
    d.instances[ff2].x = 400000; d.instances[ff2].y = 0; d.instances[ff2].status = PlaceStatus::Placed;

    ObjId n1 = d.add_net("n1");
    ObjId n2 = d.add_net("n2");
    ObjId n3 = d.add_net("n3");
    d.add_pin_to_inst(ff1, "CK", PinDir::Input, n_clk, {0, 0}, 0.003, true);
    d.add_pin_to_inst(ff1, "Q", PinDir::Output, n1, {0, 0}, 0.001, false);
    d.add_pin_to_inst(g1, "A", PinDir::Input, n1, {0, 0}, 0.010, false);
    d.add_pin_to_inst(g1, "Y", PinDir::Output, n2, {0, 0}, 0.001, false);
    d.add_pin_to_inst(g2, "A", PinDir::Input, n2, {0, 0}, 0.006, false);
    d.add_pin_to_inst(g2, "Y", PinDir::Output, n3, {0, 0}, 0.001, false);
    d.add_pin_to_inst(ff2, "D", PinDir::Input, n3, {0, 0}, 0.004, false);
    d.add_pin_to_inst(ff2, "CK", PinDir::Input, n_clk, {0, 0}, 0.003, true);
    d.rebuild_maps();

    STAParams sp;
    sp.use_nldm_lut = false;
    sp.use_elmore_rc = true;
    sp.wire_r_ohm_per_um = 0.35;
    sp.wire_c_pf_per_um = 0.00018;
    STAResult res = run_sta(d, sp);

    const double wr = sp.wire_r_ohm_per_um;
    const double wc = sp.wire_c_pf_per_um;
    const double cw1 = 100.0 * wc, load1 = 0.010 + cw1;
    const double cw2 = 200.0 * wc, load2 = 0.006 + cw2;
    const double cw3 = 100.0 * wc, load3 = 0.004 + cw3;

    const double d_cq = 0.10 + 2.0 * load1;
    const double d_w1 = (0.5 * 100.0 * wr * cw1 + 100.0 * wr * 0.010) * 1e-3;
    const double d_g1 = 0.20 + 5.0 * load2;
    const double d_w2 = (0.5 * 200.0 * wr * cw2 + 200.0 * wr * 0.006) * 1e-3;
    const double d_g2 = 0.15 + 4.0 * load3;
    const double d_w3 = (0.5 * 100.0 * wr * cw3 + 100.0 * wr * 0.004) * 1e-3;

    const double arr_exp = d_cq + d_w1 + d_g1 + d_w2 + d_g2 + d_w3;
    const double req_su_exp = 2.0 - 0.08 - 0.1;
    const double req_ho_exp = 0.03 + 0.1;
    const double slk_su_exp = req_su_exp - arr_exp;
    const double slk_ho_exp = arr_exp - req_ho_exp;

    CHECK(res.ok);
    CHECK(!res.has_cycle);
    CHECK(!res.used_liberty_lut);
    CHECK(!res.top_setup_paths.empty());
    CHECK(!res.top_hold_paths.empty());

    if (!res.top_setup_paths.empty()) {
        CHECK_NEAR(res.top_setup_paths[0].arrival_ns, arr_exp, 1e-6);
        CHECK_NEAR(res.top_setup_paths[0].required_ns, req_su_exp, 1e-6);
        CHECK_NEAR(res.top_setup_paths[0].slack_ns, slk_su_exp, 1e-6);
    }
    if (!res.top_hold_paths.empty()) {
        CHECK_NEAR(res.top_hold_paths[0].arrival_ns, arr_exp, 1e-6);
        CHECK_NEAR(res.top_hold_paths[0].required_ns, req_ho_exp, 1e-6);
        CHECK_NEAR(res.top_hold_paths[0].slack_ns, slk_ho_exp, 1e-6);
    }

    // NLDM 2D LUT test
    LUT2D lut_r;
    lut_r.index_1 = {0.0, 0.2};
    lut_r.index_2 = {0.0, 0.1};
    lut_r.values = {0.10, 0.30, 0.20, 0.40};
    d.lib.cells[1].timing_arcs[0].cell_rise = lut_r;
    sp.use_nldm_lut = true;
    STAResult res_lut = run_sta(d, sp);
    CHECK(res_lut.used_liberty_lut);
    CHECK(!res_lut.top_setup_paths.empty());
}

// 14. Exact Power & IR Drop conservation + closed-form 3x3 mesh check
void test_power_and_ir_drop() {
    // 1 cell at exact center (50um, 50um) on 100um x 100um die, 5x5 & 3x3 meshes
    Design d;
    d.tech.dbu_per_micron = 1000;
    d.die_area = RectI{0, 0, 100000, 100000};
    d.core_area = d.die_area;
    d.lib.voltage_v = 1.0;

    Cell c;
    c.name = "LOAD";
    c.cell_class = CellClass::StdCell;
    c.width = 0;
    c.height = 0;
    c.leakage_nw = 1e6;          // exactly 1.0 mW at V = V_nom
    c.internal_energy_pj = 0.0;
    d.lib.add_cell(c);

    ObjId id = d.add_instance("u_load", "LOAD");
    d.instances[id].x = 50000;
    d.instances[id].y = 50000;
    d.instances[id].status = PlaceStatus::Placed;
    d.sync_instance_sizes_from_lib();
    d.rebuild_maps();

    // Closed-form 3x3 mesh with perimeter pads:
    // dx = dy = 50 um, R_seg = 0.25 * 50 / 1.0 = 12.5 ohm, 4 parallel paths => R_eq = 3.125 ohm
    PowerParams pp3;
    pp3.voltage_v = 1.0;
    pp3.frequency_ghz = 1.0;
    pp3.switching_activity = 0.0;
    pp3.solve_ir_drop = true;
    pp3.grid_nx = 3;
    pp3.grid_ny = 3;
    pp3.sheet_resistance_ohm_per_sq = 0.25;
    pp3.stripe_width_um = 1.0;
    pp3.pad_mode = "perimeter";

    PowerIRResult r3 = run_power_ir(d, pp3);
    CHECK(r3.ok);
    CHECK(r3.ir_solved);
    CHECK(r3.used_liberty_data);
    CHECK_NEAR(r3.total_power_mw, 1.0, 1e-6);

    double sum_i = 0.0;
    for (float ci : r3.current_map_ma) sum_i += ci;
    CHECK_NEAR(sum_i, r3.total_power_mw / pp3.voltage_v, 1e-5);
    CHECK_NEAR(r3.ir_drop_map_mv[4], 3.125, 1e-4);
    CHECK_NEAR(r3.vdd_min_v, 1.0 - 0.003125, 1e-5);
    CHECK_NEAR(r3.max_ir_drop_mv, 3.125, 1e-4);

    // 5x5 mesh: pads == Vdd, center (2,2) == max IR drop
    PowerParams pp5 = pp3;
    pp5.grid_nx = 5;
    pp5.grid_ny = 5;
    PowerIRResult r5 = run_power_ir(d, pp5);
    CHECK(r5.ir_solved);
    for (int iy = 0; iy < 5; ++iy) {
        for (int ix = 0; ix < 5; ++ix) {
            if (ix == 0 || ix == 4 || iy == 0 || iy == 4) {
                CHECK_NEAR(r5.voltage_map_v[iy * 5 + ix], 1.0, 1e-6);
                CHECK_NEAR(r5.ir_drop_map_mv[iy * 5 + ix], 0.0, 1e-6);
            }
        }
    }
    const double center_drop = r5.ir_drop_map_mv[2 * 5 + 2];
    CHECK(center_drop > 0.0);
    CHECK_NEAR(center_drop, r5.max_ir_drop_mv, 1e-5);

    // Switching + internal analytical check:
    // alpha=0.2, C=0.05 pF, V=1.0 V, f=0.5 GHz => P_sw = 0.5*0.2*0.05*1*0.5 = 0.0025 mW
    // E_int=0.04 pJ => P_int = 0.04*0.2*0.5 = 0.004 mW
    Design d2;
    d2.tech.dbu_per_micron = 1000;
    d2.die_area = RectI{0, 0, 10000, 10000};
    d2.core_area = d2.die_area;
    d2.lib.voltage_v = 1.0;
    Cell drv;
    drv.name = "DRV";
    drv.leakage_nw = 0.0;
    drv.internal_energy_pj = 0.04;
    d2.lib.add_cell(drv);
    ObjId di1 = d2.add_instance("d1", "DRV");
    ObjId di2 = d2.add_instance("d2", "DRV");
    d2.instances[di1].x = 1000; d2.instances[di1].y = 1000; d2.instances[di1].status = PlaceStatus::Placed;
    d2.instances[di2].x = 1000; d2.instances[di2].y = 1000; d2.instances[di2].status = PlaceStatus::Placed;
    ObjId net = d2.add_net("sig");
    d2.add_pin_to_inst(di1, "Y", PinDir::Output, net, {0, 0}, 0.0);
    d2.add_pin_to_inst(di2, "A", PinDir::Input, net, {0, 0}, 0.05);
    d2.rebuild_maps();

    PowerParams pp2;
    pp2.voltage_v = 1.0;
    pp2.frequency_ghz = 0.5;
    pp2.switching_activity = 0.2;
    pp2.solve_ir_drop = false;
    PowerIRResult rp2 = run_power_ir(d2, pp2);
    CHECK_NEAR(rp2.switching_power_mw, 0.0025, 1e-7);
    CHECK_NEAR(rp2.internal_power_mw, 2.0 * 0.004, 1e-7);
    CHECK_NEAR(rp2.total_power_mw, 0.0025 + 0.008, 1e-7);
}

// 15. CTS (HTree & RecursiveClustering)
void test_cts() {
    auto make_cts_design = []() {
        Design d;
        d.tech.dbu_per_micron = 1000;
        d.tech.ensure_default_layers();
        d.die_area = RectI{0, 0, 100000, 100000};
        d.core_area = RectI{5000, 5000, 95000, 95000};
        populate_basic_cells(d.lib);

        ObjId p_clk = d.add_port("clk", PinDir::Input);
        d.ports[p_clk].x = 0;
        d.ports[p_clk].y = 50000;
        d.ports[p_clk].placed = true;
        d.ports[p_clk].fixed = true;
        ObjId n_clk = d.add_net("clk", NetUse::Clock);
        d.add_pin_to_port(p_clk, n_clk);
        d.add_clock("clk", "clk", 4.0, 0.1);

        for (int i = 0; i < 8; ++i) {
            ObjId fid = d.add_instance("ff" + std::to_string(i), "DFF_X1");
            d.instances[fid].x = 15000 + (i % 4) * 20000;
            d.instances[fid].y = 20000 + (i / 4) * 50000;
            d.instances[fid].status = PlaceStatus::Placed;
            d.add_pin_to_inst(fid, "CK", PinDir::Input, n_clk, {380, 700}, 0.003, true);
        }
        d.sync_instance_sizes_from_lib();
        d.rebuild_maps();
        return d;
    };

    for (CTSAlgo algo : {CTSAlgo::HTree, CTSAlgo::RecursiveClustering}) {
        Design d = make_cts_design();
        CTSParams cp;
        cp.algo = algo;
        CTSResult cr = run_cts(d, cp);
        CHECK_MSG(cr.ok, cr.algo_name << " msg=" << cr.message);
        CHECK(cr.sink_count == 8);
        CHECK(std::isfinite(cr.clock_skew_ns) && cr.clock_skew_ns >= 0.0);
        CHECK(cr.max_latency_ns > 0.0);
        CHECK(cr.clock_wl_um > 0.0);
    }
}

// 16. Binary GDSII write + inspect_gdsii round-trip
void test_gdsii_roundtrip() {
    Design d = make_stdcell_chain_design(4, 2, 24);
    d.wires.push_back(WireSegment{0, 0, 0, {2000, 2000}, {6000, 2000}, 70, false});
    d.wires.push_back(WireSegment{1, 1, 1, {6000, 2000}, {6000, 4800}, 70, false});
    d.vias.push_back(ViaInst{0, 0, 0, 1, {6000, 2000}, 70, 20});

    const auto tmp = std::filesystem::temp_directory_path() / "edastudio_test_layout.gds";
    CHECK(write_gdsii(tmp.string(), d));

    GDSStats stats = inspect_gdsii(tmp.string());
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    CHECK_MSG(stats.ok, stats.error);
    CHECK(stats.structures >= 1);
    CHECK(stats.boundaries >= d.instances.size());
    CHECK(stats.paths >= d.wires.size());
    CHECK(!stats.layers_seen.empty());
}

} // namespace

int main() {
    std::cout << "=== EDA STUDIO C++20 Core Unit Tests ===\n";

    run_test("1. Geometry & 8 Orient Transforms", test_geometry_and_orient);
    run_test("2. LUT2D Bilinear Interpolation", test_lut2d);
    run_test("3. SpatialGrid vs Brute-Force", test_spatial_grid);
    run_test("4. Design JSON Round-Trip", test_json_roundtrip);
    run_test("5. Tarjan SCC Combinational Loops", test_tarjan_loops);
    run_test("6. Netlist Fault Detection", test_netlist_faults);
    run_test("7. Structural Verilog Parser & Flatten", test_verilog_parser);
    run_test("8. Placement Gradient Checks (LSE/WA)", test_placement_gradients);
    run_test("9. Floorplan (B*Tree & SeqPair SA)", test_floorplan);
    run_test("10. Global Placement & Legalization", test_placement_and_legalization);
    run_test("11. Detailed Placement", test_detailed_placement);
    run_test("12. Routing & 6 Educational DRC Rules", test_routing_and_drc);
    run_test("13. Exact Analytical STA & NLDM LUT", test_sta_analytical);
    run_test("14. Exact Power & Static IR Drop Mesh", test_power_and_ir_drop);
    run_test("15. CTS (H-Tree & Recursive Clustering)", test_cts);
    run_test("16. Binary GDSII Round-Trip", test_gdsii_roundtrip);

    std::cout << "\nSummary: " << g_tests_passed << " passed, " << g_tests_failed << " failed ("
              << g_checks_passed << " checks ok, " << g_checks_failed << " checks failed)\n";
    return (g_tests_failed == 0 && g_checks_failed == 0) ? 0 : 1;
}
