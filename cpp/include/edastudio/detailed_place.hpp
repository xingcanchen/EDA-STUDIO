#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

struct DetailedPlaceParams {
    int max_passes = 3;
    bool enable_global_swap = true;
    bool enable_window_reorder = true;
    int window_size = 4;            // <= 5 exact permutation
    bool enable_adjacent_row = true;
    bool enable_whitespace_opt = true;
    int max_candidates = 80;
    uint32_t seed = 42;
};

struct MoveTrace {
    ObjId inst_id = INVALID_ID;
    PointI from;
    PointI to;
    DBU hpwl_gain = 0;
    std::string op;
};

struct DetailedPlaceResult {
    bool ok = true;
    double hpwl_before_um = 0.0;
    double hpwl_after_um = 0.0;
    double improvement_pct = 0.0;
    size_t swaps_accepted = 0;
    size_t reorders_accepted = 0;
    size_t row_moves_accepted = 0;
    size_t whitespace_moves_accepted = 0;
    size_t total_moves_rejected_illegal = 0;
    bool final_legal = true;
    double runtime_ms = 0.0;
    std::vector<MoveTrace> sample_traces;
    std::string message;
};

DetailedPlaceResult run_detailed_placement(Design& design, const DetailedPlaceParams& params = {});

} // namespace edastudio
