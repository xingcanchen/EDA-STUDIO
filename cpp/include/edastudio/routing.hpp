#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

enum class RouteAlgo : uint8_t {
    Manhattan = 0,
    Lee = 1,
    AStar = 2,
    MazeRR = 3
};

enum class NetDecompAlgo : uint8_t {
    MST = 0,
    SteinerApprox = 1 // Iterated 1-Steiner / Hanan-grid approximation
};

struct GlobalRouteParams {
    RouteAlgo algo = RouteAlgo::AStar;
    NetDecompAlgo decomp = NetDecompAlgo::SteinerApprox;
    int gcell_nx = 24;
    int gcell_ny = 24;
    int num_layers = 4;             // >= 2 routing layers
    int h_capacity = 12;
    int v_capacity = 12;
    double via_cost = 1.8;
    double congestion_weight = 3.0;
    double history_cost_inc = 0.8;
    double wrong_way_penalty = 3.5;
    int max_rr_iters = 12;
    bool route_clock_nets = false;
    std::string net_order = "hpwl_asc"; // "hpwl_asc", "hpwl_desc", "fanout_asc", "input"
    bool record_frames = true;
};

struct GRouteIterRecord {
    int iter = 0;
    double total_wl_um = 0.0;
    int total_overflow = 0;
    int max_overflow = 0;
    int via_count = 0;
    int routed_nets = 0;
    int unrouted_nets = 0;
};

struct GRouteResult {
    bool ok = true;
    std::string algo_name;
    double total_wl_um = 0.0;
    int total_overflow = 0;
    int max_overflow = 0;
    int routed_nets = 0;
    int unrouted_nets = 0;
    int via_count = 0;
    int gcell_nx = 0;
    int gcell_ny = 0;
    int num_layers = 0;
    double runtime_ms = 0.0;
    std::vector<float> congestion_map; // max demand/cap per (y,x)
    std::vector<std::string> failed_nets;
    std::vector<GRouteIterRecord> history;
    std::string message;
};

struct DetailedRouteParams {
    int num_layers = 4;
    DBU track_pitch_dbu = 0; // 0 = auto from tech layer pitch (scaled if needed for visual clarity)
    DBU wire_width_dbu = 0;
    DBU min_spacing_dbu = 0;
    int max_search_expansions = 25000;
    int max_reroute_passes = 2;
    bool route_clock_nets = false;
};

struct DetailedRouteResult {
    bool ok = true;
    int routed_nets = 0;
    int unrouted_nets = 0;
    int wire_segments = 0;
    int via_count = 0;
    double total_wl_um = 0.0;
    double runtime_ms = 0.0;
    std::vector<std::string> failed_nets;
    std::string message;
};

struct DRCViolation {
    std::string rule;     // "MIN_WIDTH", "MIN_SPACING", "SHORT", "OPEN_NET", "OFF_GRID", "VIA_ENCLOSURE"
    std::string severity; // "ERROR", "WARNING"
    int layer_idx = 0;
    std::string net_a;
    std::string net_b;
    RectI bbox;
    std::string message;
};

struct DRCReport {
    bool ok = true;
    bool is_signoff = false; // ALWAYS false — educational DRC only!
    size_t min_width_count = 0;
    size_t min_spacing_count = 0;
    size_t short_count = 0;
    size_t open_net_count = 0;
    size_t off_grid_count = 0;
    size_t via_enclosure_count = 0;
    std::vector<DRCViolation> violations;
    double runtime_ms = 0.0;
    std::string disclaimer = "Educational/Research DRC only — NOT foundry sign-off DRC.";
};

GRouteResult run_global_routing(Design& design, const GlobalRouteParams& params = {});
GRouteResult route_single_net_global(Design& design, ObjId net_id, const GlobalRouteParams& params = {});
DetailedRouteResult run_detailed_routing(Design& design, const DetailedRouteParams& params = {});
DRCReport run_educational_drc(const Design& design, bool check_connectivity = true);

} // namespace edastudio
