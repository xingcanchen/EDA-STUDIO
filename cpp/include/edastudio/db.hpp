#pragma once

#include "edastudio/types.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace edastudio {

struct LUT2D {
    std::vector<double> index_1; // input slew (ns)
    std::vector<double> index_2; // output load (pF)
    std::vector<double> values;  // row-major [index_1.size() * index_2.size()]

    bool empty() const { return index_1.empty() || index_2.empty() || values.empty(); }
    double eval(double slew, double load) const;
};

struct TimingArc {
    ObjId id = INVALID_ID;
    std::string from_pin;
    std::string to_pin;
    std::string timing_type;   // "combinational", "rising_edge", "setup_rising", "hold_rising", etc.
    std::string timing_sense;  // "positive_unate", "negative_unate", "non_unate"
    double base_delay_ns = 0.05;
    double delay_per_pf_ns = 1.2;
    double base_slew_ns = 0.02;
    double slew_per_pf_ns = 1.0;
    double setup_ns = 0.05;
    double hold_ns = 0.02;
    LUT2D cell_rise;
    LUT2D cell_fall;
    LUT2D rise_transition;
    LUT2D fall_transition;
    bool is_sequential() const {
        return timing_type == "rising_edge" || timing_type == "falling_edge" ||
               timing_type == "preset" || timing_type == "clear";
    }
    bool is_setup() const { return timing_type.find("setup") != std::string::npos; }
    bool is_hold() const { return timing_type.find("hold") != std::string::npos; }
};

struct CellPinDef {
    std::string name;
    PinDir dir = PinDir::Input;
    double cap_pf = 0.002;
    bool is_clock = false;
    PointI offset{0, 0};          // relative to cell origin (DBU)
    RectI rect{0, 0, 100, 100};   // pin access geometry relative to cell origin
    int layer_idx = 0;            // metal layer index (0 = M1)
    std::string function;
};

struct Cell {
    ObjId id = INVALID_ID;
    std::string name;
    std::string site_name = "FreePDK45_38x28_10R_NP_162NW_34O";
    CellClass cell_class = CellClass::StdCell;
    DBU width = 760;
    DBU height = 1400;
    double area_um2 = 0.0;
    double leakage_nw = 1.0;
    double internal_energy_pj = 0.005;
    std::vector<CellPinDef> pins;
    std::vector<TimingArc> timing_arcs;
    std::vector<RectI> obstructions;
    bool is_macro() const { return cell_class == CellClass::Macro; }
    bool is_sequential() const { return cell_class == CellClass::Sequential; }
    int find_pin(const std::string& pin_name) const;
};

struct Site {
    ObjId id = INVALID_ID;
    std::string name;
    std::string site_class = "CORE";
    DBU width = 190;
    DBU height = 1400;
};

struct Layer {
    ObjId id = INVALID_ID;
    std::string name;
    LayerType type = LayerType::Routing;
    LayerDir dir = LayerDir::Horizontal;
    int metal_index = 0; // 0 = M1, 1 = M2, ...
    DBU pitch = 140;
    DBU width = 70;
    DBU spacing = 70;
    DBU offset = 0;
    double resistance_ohm_per_um = 0.35;
    double cap_pf_per_um = 0.00018;
    DBU via_enclosure = 20;
};

struct ViaDef {
    ObjId id = INVALID_ID;
    std::string name;
    ObjId lower_layer = INVALID_ID;
    ObjId upper_layer = INVALID_ID;
    DBU cut_size = 70;
    DBU enclosure_lower = 20;
    DBU enclosure_upper = 20;
    double resistance_ohm = 5.0;
};

struct Technology {
    std::string name = "Nangate45-compat";
    DBU dbu_per_micron = 1000;
    DBU manufacturing_grid = 5;
    double nominal_voltage = 1.1;
    std::vector<Site> sites;
    std::vector<Layer> layers;
    std::vector<ViaDef> via_defs;

    double dbu_to_um(DBU v) const { return static_cast<double>(v) / static_cast<double>(dbu_per_micron); }
    DBU um_to_dbu(double v) const { return static_cast<DBU>(std::llround(v * static_cast<double>(dbu_per_micron))); }
    ObjId find_layer(const std::string& name) const;
    ObjId find_site(const std::string& name) const;
    void ensure_default_layers();
};

struct Library {
    ObjId id = INVALID_ID;
    std::string name = "default";
    std::string source_path;
    double voltage_v = 1.1;
    double temp_c = 25.0;
    std::string time_unit = "ns";
    std::string cap_unit = "pf";
    std::string leakage_unit = "nW";
    std::vector<Cell> cells;
    std::unordered_map<std::string, ObjId> cell_by_name;

    ObjId add_cell(Cell c);
    ObjId find_cell(const std::string& name) const;
    const Cell* get_cell(ObjId id) const { return id < cells.size() ? &cells[id] : nullptr; }
    Cell* get_cell(ObjId id) { return id < cells.size() ? &cells[id] : nullptr; }
};

struct Instance {
    ObjId id = INVALID_ID;
    std::string name;
    std::string module_path; // hierarchy path e.g. "top/u_alu"
    ObjId cell_id = INVALID_ID;
    std::string cell_name;
    DBU x = 0;
    DBU y = 0;
    DBU width = 0;
    DBU height = 0;
    Orient orient = Orient::N;
    PlaceStatus status = PlaceStatus::Unplaced;
    bool is_macro = false;
    bool is_clock_buffer = false;
    DBU halo_x = 0;
    DBU halo_y = 0;
    ObjId region_id = INVALID_ID;
    std::vector<ObjId> pin_ids;
    std::unordered_map<std::string, std::string> attrs;

    RectI bbox() const {
        return RectI{x, y, x + rotated_width(width, height, orient), y + rotated_height(width, height, orient)};
    }
    RectI bbox_with_halo() const {
        RectI r = bbox();
        r.expand(0);
        r.x0 -= halo_x; r.x1 += halo_x; r.y0 -= halo_y; r.y1 += halo_y;
        return r;
    }
    PointI center() const { RectI b = bbox(); return PointI{b.cx(), b.cy()}; }
    bool is_fixed() const { return status == PlaceStatus::Fixed || status == PlaceStatus::Locked; }
};

struct Port {
    ObjId id = INVALID_ID;
    std::string name;
    PinDir dir = PinDir::Input;
    ObjId net_id = INVALID_ID;
    DBU x = 0;
    DBU y = 0;
    DBU width = 140;
    DBU height = 140;
    int layer_idx = 1;
    Orient orient = Orient::N;
    bool placed = false;
    bool fixed = false;
};

struct Pin {
    ObjId id = INVALID_ID;
    std::string name;
    ObjId inst_id = INVALID_ID; // INVALID_ID if primary port terminal
    ObjId port_id = INVALID_ID;
    ObjId net_id = INVALID_ID;
    PinDir dir = PinDir::Input;
    PointI offset{0, 0};
    double cap_pf = 0.002;
    bool is_clock = false;
};

struct Net {
    ObjId id = INVALID_ID;
    std::string name;
    NetUse use = NetUse::Signal;
    double weight = 1.0;
    std::vector<ObjId> pin_ids;
    bool is_routed = false;
    DBU routed_wl = 0;
    int num_vias = 0;
};

struct Terminal {
    ObjId id = INVALID_ID;
    std::string name;
    ObjId port_id = INVALID_ID;
    ObjId net_id = INVALID_ID;
    RectI rect;
    int layer_idx = 1;
};

struct MacroSpec {
    ObjId inst_id = INVALID_ID;
    DBU halo_left = 0, halo_right = 0, halo_bottom = 0, halo_top = 0;
    bool allow_rotate = true;
};

struct Row {
    ObjId id = INVALID_ID;
    std::string name;
    ObjId site_id = INVALID_ID;
    DBU x0 = 0;
    DBU y0 = 0;
    DBU site_width = 190;
    DBU site_height = 1400;
    int num_sites = 0;
    Orient orient = Orient::N;

    DBU x1() const { return x0 + static_cast<DBU>(num_sites) * site_width; }
    DBU y1() const { return y0 + site_height; }
    RectI bbox() const { return RectI{x0, y0, x1(), y1()}; }
};

struct Track {
    ObjId id = INVALID_ID;
    int layer_idx = 0;
    LayerDir dir = LayerDir::Horizontal;
    DBU start = 0;
    int count = 0;
    DBU step = 140;
};

struct WireSegment {
    ObjId id = INVALID_ID;
    ObjId net_id = INVALID_ID;
    int layer_idx = 0; // 0 = M1, 1 = M2...
    PointI p0;
    PointI p1;
    DBU width = 70;
    bool is_special = false; // clock / power

    RectI bbox() const {
        DBU hw = width / 2;
        return RectI{std::min(p0.x, p1.x) - hw, std::min(p0.y, p1.y) - hw,
                     std::max(p0.x, p1.x) + hw, std::max(p0.y, p1.y) + hw};
    }
    DBU length() const { return std::abs(p1.x - p0.x) + std::abs(p1.y - p0.y); }
};

struct ViaInst {
    ObjId id = INVALID_ID;
    ObjId net_id = INVALID_ID;
    int lower_layer_idx = 0;
    int upper_layer_idx = 1;
    PointI pos;
    DBU cut_size = 70;
    DBU enclosure = 20;

    RectI cut_bbox() const {
        DBU h = cut_size / 2;
        return RectI{pos.x - h, pos.y - h, pos.x + h, pos.y + h};
    }
    RectI metal_bbox() const {
        DBU h = cut_size / 2 + enclosure;
        return RectI{pos.x - h, pos.y - h, pos.x + h, pos.y + h};
    }
};

struct Blockage {
    ObjId id = INVALID_ID;
    std::string name;
    BlockageType type = BlockageType::Placement;
    RectI rect;
    int layer_idx = -1; // -1 means all layers
};

struct Region {
    ObjId id = INVALID_ID;
    std::string name;
    std::vector<RectI> boxes;
    bool is_fence = false;
    std::vector<ObjId> member_insts;
};

struct ClockDef {
    ObjId id = INVALID_ID;
    std::string name;
    std::string port_or_pin;
    double period_ns = 10.0;
    double uncertainty_ns = 0.2;
    double transition_ns = 0.05;
    double waveform_rise_ns = 0.0;
    double waveform_fall_ns = 5.0;
};

struct IOConstraint {
    std::string port_name;
    bool is_input = true;
    std::string clock_name;
    double delay_ns = 0.5;
    double load_pf = 0.01;
};

struct HierModule {
    std::string name;
    std::string parent;
    std::vector<std::string> child_modules;
    std::vector<std::string> instances;
};

class SpatialGrid {
public:
    void build(const RectI& bounds, int nx, int ny, const std::vector<RectI>& rects);
    void query(const RectI& region, std::vector<ObjId>& out) const;
    int nx() const { return nx_; }
    int ny() const { return ny_; }
    bool built() const { return !offsets_.empty(); }
private:
    RectI bounds_{};
    int nx_ = 0, ny_ = 0;
    DBU cell_w_ = 1, cell_h_ = 1;
    std::vector<uint32_t> offsets_;
    std::vector<ObjId> items_;
};

class Design {
public:
    std::string name = "untitled";
    std::string top_module;
    std::string source_info;
    std::string license_info;
    std::vector<std::string> flow_provenance; // explicit [AUTONOMOUS] / [EXTERNAL: ...] log

    Technology tech;
    Library lib;

    RectI die_area{0, 0, 100000, 100000};
    RectI core_area{10000, 10000, 90000, 90000};

    std::vector<Instance> instances;
    std::vector<Port> ports;
    std::vector<Pin> pins;
    std::vector<Net> nets;
    std::vector<Terminal> terminals;
    std::vector<MacroSpec> macros;
    std::vector<Row> rows;
    std::vector<Track> tracks;
    std::vector<WireSegment> wires;
    std::vector<ViaInst> vias;
    std::vector<Blockage> blockages;
    std::vector<Region> regions;
    std::vector<ClockDef> clocks;
    std::vector<IOConstraint> io_constraints;
    std::vector<HierModule> hierarchy;

    std::unordered_map<std::string, ObjId> inst_by_name;
    std::unordered_map<std::string, ObjId> net_by_name;
    std::unordered_map<std::string, ObjId> port_by_name;
    std::unordered_map<std::string, ObjId> row_by_name;

    // Entity creation & lookup
    ObjId add_instance(const std::string& name, const std::string& cell_name,
                       const std::string& module_path = "");
    ObjId add_port(const std::string& name, PinDir dir);
    ObjId add_net(const std::string& name, NetUse use = NetUse::Signal);
    ObjId add_pin_to_inst(ObjId inst_id, const std::string& pin_name, PinDir dir,
                          ObjId net_id = INVALID_ID, PointI offset = {0, 0}, double cap_pf = 0.002,
                          bool is_clock = false);
    ObjId add_pin_to_port(ObjId port_id, ObjId net_id);
    ObjId add_row(const std::string& name, DBU x0, DBU y0, DBU site_w, DBU site_h, int n_sites, Orient orient);
    ObjId add_blockage(const std::string& name, BlockageType type, RectI rect, int layer_idx = -1);
    ObjId add_region(const std::string& name, const std::vector<RectI>& boxes, bool is_fence = false);
    ObjId add_clock(const std::string& name, const std::string& target, double period_ns, double uncertainty_ns = 0.2);

    ObjId find_inst(const std::string& name) const;
    ObjId find_net(const std::string& name) const;
    ObjId find_port(const std::string& name) const;

    PointI pin_location(ObjId pin_id) const;
    void rebuild_maps();
    void sync_instance_sizes_from_lib();
    void clear_routing();

    // Metrics
    DBU compute_hpwl(bool include_clock = false) const;
    DBU compute_net_hpwl(ObjId net_id) const;
    double total_cell_area_um2() const;
    double total_macro_area_um2() const;
    double core_area_um2() const;
    double utilization() const;
    double total_routed_wl_um() const;
    size_t movable_instance_count() const;
    size_t sequential_instance_count() const;
    size_t macro_count() const;

    // Spatial queries
    SpatialGrid build_instance_grid(int nx = 64, int ny = 64) const;

    // Validation & Serialization
    IntegrityReport validate(bool check_overlap = true, bool check_loops = true) const;
    std::string to_json_string() const;
    bool save_json(const std::string& path) const;
    static Design load_json(const std::string& path);
    static Design from_json_string(const std::string& json_str);
    void clone_placement_from(const Design& other);
};

} // namespace edastudio
