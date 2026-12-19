#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

struct STAParams {
    double default_clock_period_ns = 10.0;
    double default_clock_uncertainty_ns = 0.2;
    double default_input_delay_ns = 0.5;
    double default_output_delay_ns = 0.5;
    double default_input_slew_ns = 0.05;
    double default_output_load_pf = 0.01;
    bool use_nldm_lut = true;
    bool use_elmore_rc = true;
    double wire_r_ohm_per_um = 0.35;
    double wire_c_pf_per_um = 0.00018;
    int top_k_paths = 10;
};

struct TimingPathPoint {
    std::string node_name;
    std::string inst_name;
    std::string pin_name;
    std::string cell_name;
    std::string net_name;
    double arrival_ns = 0.0;
    double required_ns = 0.0;
    double slew_ns = 0.0;
    double load_pf = 0.0;
    double incr_delay_ns = 0.0;
    bool is_net_arc = false;
    PointI loc{0, 0};
};

struct TimingPath {
    std::string startpoint;
    std::string endpoint;
    std::string path_type; // "SETUP" or "HOLD"
    double arrival_ns = 0.0;
    double required_ns = 0.0;
    double slack_ns = 0.0;
    std::vector<TimingPathPoint> points;
};

struct STAResult {
    bool ok = true;
    double clock_period_ns = 10.0;
    double setup_wns_ns = 0.0;
    double setup_tns_ns = 0.0;
    size_t setup_violations = 0;
    double hold_wns_ns = 0.0;
    double hold_tns_ns = 0.0;
    size_t hold_violations = 0;
    size_t num_nodes = 0;
    size_t num_edges = 0;
    size_t num_endpoints = 0;
    bool has_cycle = false;
    bool used_liberty_lut = false;
    std::vector<TimingPath> top_setup_paths;
    std::vector<TimingPath> top_hold_paths;
    std::vector<double> endpoint_slacks_ns;
    std::unordered_map<std::string, double> inst_worst_slack_ns;
    double runtime_ms = 0.0;
    std::vector<std::string> supported_scope;
    std::vector<std::string> unsupported_constraints;
    std::string message;
};

STAResult run_sta(const Design& design, const STAParams& params = {});

} // namespace edastudio
