#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

enum class LegalizeAlgo : uint8_t {
    GreedyRow = 0,
    Abacus = 1
};

struct LegalizeParams {
    LegalizeAlgo algo = LegalizeAlgo::Abacus;
    int search_row_window = 24;
    bool respect_blockages = true;
    bool respect_macros = true;
    bool respect_regions = true;
};

struct LegalizeResult {
    bool ok = true;
    std::string algo_name;
    double hpwl_before_um = 0.0;
    double hpwl_after_um = 0.0;
    double total_disp_um = 0.0;
    double avg_disp_um = 0.0;
    double max_disp_um = 0.0;
    size_t overlap_count = 0;
    size_t unplaced_cells = 0;
    size_t row_misaligned = 0;
    size_t site_misaligned = 0;
    size_t out_of_bounds = 0;
    size_t blockage_violations = 0;
    size_t orient_violations = 0;
    double runtime_ms = 0.0;
    std::vector<std::string> unplaced_names;
    std::string message;
};

LegalizeResult run_legalization(Design& design, const LegalizeParams& params = {});
LegalizeResult audit_legality(const Design& design, bool check_blockages = true, bool check_macros = true);

} // namespace edastudio
