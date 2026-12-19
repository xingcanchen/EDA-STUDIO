#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

enum class CTSAlgo : uint8_t {
    HTree = 0,
    RecursiveClustering = 1
};

struct CTSParams {
    CTSAlgo algo = CTSAlgo::RecursiveClustering;
    int max_fanout = 8;
    int max_cluster_size = 6;
    double buffer_delay_ns = 0.045;
    double wire_delay_ns_per_um = 0.00018;
    double buffer_cap_pf = 0.004;
    double buffer_internal_pj = 0.015;
    double voltage_v = 1.1;
    double frequency_ghz = 0.25;
    bool insert_buffers = true;
    bool write_wires_to_design = true;
};

struct CTSNode {
    int id = 0;
    int parent_id = -1;
    PointI pos{0, 0};
    bool is_source = false;
    bool is_buffer = false;
    bool is_sink = false;
    std::string label;
    double latency_ns = 0.0;
    int depth = 0;
    std::vector<int> children;
};

struct CTSResult {
    bool ok = true;
    std::string algo_name;
    double clock_wl_um = 0.0;
    double max_latency_ns = 0.0;
    double min_latency_ns = 0.0;
    double clock_skew_ns = 0.0;
    int buffer_count = 0;
    int sink_count = 0;
    int max_fanout_observed = 0;
    double estimated_clock_power_mw = 0.0;
    double runtime_ms = 0.0;
    std::vector<CTSNode> tree_nodes;
    std::string message;
};

CTSResult run_cts(Design& design, const CTSParams& params = {});

} // namespace edastudio
