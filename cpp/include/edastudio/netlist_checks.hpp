#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

struct NetlistCheckReport {
    size_t total_instances = 0;
    size_t total_nets = 0;
    size_t total_ports = 0;
    size_t total_pins = 0;
    std::vector<std::string> unknown_cells;
    std::vector<std::string> duplicate_instances;
    std::vector<std::string> floating_nets;
    std::vector<std::string> single_pin_nets;
    std::vector<std::string> multi_driver_nets;
    std::vector<std::vector<std::string>> combinational_loops;
    size_t high_fanout_count = 0;
    std::vector<std::pair<std::string, size_t>> top_fanout_nets;
    bool ok = true;
};

NetlistCheckReport run_netlist_checks(const Design& design, size_t high_fanout_threshold = 16);

// Helper to create a minimal fallback generic library when no .lib is supplied
void ensure_generic_stdcell_lib(Library& lib, DBU row_height = 1400, DBU site_width = 190);

} // namespace edastudio
