#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

enum class MacroAlgo : uint8_t {
    BStarTreeSA = 0,
    SequencePairSA = 1
};

struct FloorplanParams {
    double aspect_ratio = 1.0;        // height / width
    double core_utilization = 0.55;   // target stdcell + macro area / core area
    double core_margin_um = 4.0;
    double row_height_um = 1.4;
    double site_width_um = 0.19;
    double macro_halo_um = 2.0;
    bool auto_die_from_util = true;
    double fixed_die_w_um = 100.0;
    double fixed_die_h_um = 100.0;
    MacroAlgo macro_algo = MacroAlgo::BStarTreeSA;
    int sa_iterations = 600;
    double sa_t0 = 1.0;
    double sa_cooling = 0.992;
    uint32_t seed = 42;
    double w_area = 0.35;
    double w_hpwl = 0.40;
    double w_overlap = 2.0;
    double w_boundary = 2.0;
    double w_spacing = 0.25;
    double w_congestion = 0.10;
    bool generate_tracks = true;
    bool place_io_pins = true;
};

struct FloorplanIterRecord {
    int iter = 0;
    double temp = 0.0;
    double cost = 0.0;
    double best_cost = 0.0;
    double area_um2 = 0.0;
    double hpwl_um = 0.0;
    double overlap_um2 = 0.0;
    double boundary_viol_um2 = 0.0;
};

struct MacroFrame {
    int iter = 0;
    std::vector<ObjId> inst_ids;
    std::vector<DBU> xs, ys;
    std::vector<Orient> orients;
};

struct FloorplanResult {
    bool ok = true;
    std::string algo_name;
    double die_w_um = 0.0;
    double die_h_um = 0.0;
    double core_w_um = 0.0;
    double core_h_um = 0.0;
    double actual_util = 0.0;
    double usable_area_um2 = 0.0;
    double total_cell_area_um2 = 0.0;
    double total_macro_area_um2 = 0.0;
    double hpwl_um = 0.0;
    double overlap_um2 = 0.0;
    double boundary_viol_um2 = 0.0;
    double congestion_est = 0.0;
    int num_rows = 0;
    int num_io_placed = 0;
    double runtime_ms = 0.0;
    std::vector<FloorplanIterRecord> history;
    std::vector<MacroFrame> frames;
    std::string message;
};

void build_rows_and_tracks(Design& design, const FloorplanParams& params);
void place_io_pins_perimeter(Design& design, bool spread_evenly = true);
FloorplanResult run_floorplan(Design& design, const FloorplanParams& params, bool record_frames = true);

} // namespace edastudio
