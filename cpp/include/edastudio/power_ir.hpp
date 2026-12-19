#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <unordered_map>
#include <vector>

namespace edastudio {

struct PowerParams {
    double voltage_v = 1.1;
    double frequency_ghz = 0.25;
    double switching_activity = 0.15;
    double clock_activity = 2.0; // clock toggles twice per cycle
    double default_load_pf = 0.005;
    double leakage_scale = 1.0;
    int heatmap_nx = 20;
    int heatmap_ny = 20;
    // IR Drop resistive mesh params
    bool solve_ir_drop = true;
    int grid_nx = 16;
    int grid_ny = 16;
    double sheet_resistance_ohm_per_sq = 0.25;
    double stripe_width_um = 1.0;
    std::string pad_mode = "perimeter"; // "perimeter", "corners", "top_bottom"
};

struct ModulePower {
    std::string module_path;
    size_t inst_count = 0;
    double dynamic_mw = 0.0;
    double leakage_mw = 0.0;
    double clock_mw = 0.0;
    double total_mw = 0.0;
};

struct InstPower {
    ObjId inst_id = INVALID_ID;
    std::string name;
    double dynamic_uw = 0.0;
    double leakage_uw = 0.0;
    double clock_uw = 0.0;
    double total_uw = 0.0;
};

struct PowerIRResult {
    bool ok = true;
    double voltage_v = 1.1;
    double frequency_ghz = 0.25;
    double total_power_mw = 0.0;
    double dynamic_power_mw = 0.0;
    double internal_power_mw = 0.0;
    double switching_power_mw = 0.0;
    double leakage_power_mw = 0.0;
    double clock_power_mw = 0.0;
    bool used_liberty_data = false;
    std::vector<ModulePower> module_breakdown;
    std::vector<InstPower> top_instances;
    int heatmap_nx = 0;
    int heatmap_ny = 0;
    std::vector<float> power_heatmap_mw;
    // IR Drop results
    bool ir_solved = false;
    int grid_nx = 0;
    int grid_ny = 0;
    double vdd_min_v = 1.1;
    double max_ir_drop_mv = 0.0;
    double avg_ir_drop_mv = 0.0;
    double peak_current_ma = 0.0;
    std::vector<float> voltage_map_v;    // [grid_ny * grid_nx]
    std::vector<float> ir_drop_map_mv;   // [grid_ny * grid_nx]
    std::vector<float> current_map_ma;   // [grid_ny * grid_nx]
    double runtime_ms = 0.0;
    std::string model_note = "Engineering approximation (not foundry sign-off IR/EM).";
};

PowerIRResult run_power_ir(const Design& design, const PowerParams& params = {});

} // namespace edastudio
