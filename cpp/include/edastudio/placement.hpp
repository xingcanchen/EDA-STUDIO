#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

enum class PlacementAlgo : uint8_t {
    Random = 0,
    Quadratic = 1,
    AnalyticalLSE = 2,
    AnalyticalWA = 3
};

struct PlacementParams {
    PlacementAlgo algo = PlacementAlgo::AnalyticalWA;
    int max_iters = 150;
    double target_density = 0.70;
    int grid_nx = 16;
    int grid_ny = 16;
    double gamma_ratio = 0.04;        // smoothing parameter gamma relative to die size
    double initial_lambda = 1e-4;
    double lambda_growth = 1.08;
    double learning_rate = 0.08;      // relative step for Nesterov/GD
    bool use_nesterov = true;
    bool use_electrostatic = true;    // DCT/spectral electrostatic density model vs Gaussian penalty
    int quad_outer_iters = 6;         // B2B / anchor iterations for quadratic placement
    double quad_anchor_weight = 0.05;
    double convergence_overflow = 0.12;
    uint32_t seed = 42;
    int num_threads = 0;              // 0 = OpenMP default
    int record_every = 5;
    bool record_frames = true;
};

struct PlacementIterRecord {
    int iter = 0;
    double hpwl_um = 0.0;
    double smooth_wl_um = 0.0;
    double overflow = 0.0;
    double max_density = 0.0;
    double lambda = 0.0;
    double grad_norm = 0.0;
    double avg_disp_um = 0.0;
};

struct PlacementFrame {
    int iter = 0;
    double hpwl_um = 0.0;
    double overflow = 0.0;
    std::vector<float> xs_um;
    std::vector<float> ys_um;
    std::vector<float> density_grid; // row-major [grid_ny * grid_nx]
    int grid_nx = 0;
    int grid_ny = 0;
};

struct PlacementResult {
    bool ok = true;
    std::string algo_name;
    std::string backend = "CPU-C++20-OpenMP";
    double hpwl_before_um = 0.0;
    double hpwl_after_um = 0.0;
    double overflow_final = 0.0;
    double max_density_final = 0.0;
    double total_disp_um = 0.0;
    double avg_disp_um = 0.0;
    double max_disp_um = 0.0;
    int iters_run = 0;
    bool converged = false;
    double runtime_ms = 0.0;
    int grid_nx = 0;
    int grid_ny = 0;
    std::vector<float> final_density_grid;
    std::vector<PlacementIterRecord> history;
    std::vector<PlacementFrame> frames;
    std::string message;
};

struct GradCheckResult {
    bool ok = true;
    double max_rel_error = 0.0;
    double max_abs_error = 0.0;
    double analytic_norm = 0.0;
    double fd_norm = 0.0;
    int num_checked = 0;
    std::string wirelength_model;
};

PlacementResult run_global_placement(Design& design, const PlacementParams& params);

// Finite-difference gradient verification for LSE / WA wirelength & density penalty
GradCheckResult check_placement_gradients(const Design& design, PlacementAlgo algo,
                                          double gamma_um = 5.0, double eps_um = 1e-3, int max_vars = 40);

// Standalone utility to compute bin density grid from current instance positions
std::vector<float> compute_density_grid(const Design& design, int nx, int ny);

} // namespace edastudio
