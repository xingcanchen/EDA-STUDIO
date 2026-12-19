#pragma once

#include "edastudio/db.hpp"
#include <string>
#include <vector>

namespace edastudio {

struct ParseResult {
    bool ok = true;
    std::string format;
    size_t warnings = 0;
    size_t errors = 0;
    std::vector<std::string> messages;
};

// LEF / DEF
ParseResult parse_lef(const std::string& path, Design& design);
ParseResult parse_lef_string(const std::string& content, Design& design, const std::string& source = "<mem>");
ParseResult parse_def(const std::string& path, Design& design);
bool write_def(const std::string& path, const Design& design);

// Liberty (.lib) with NLDM 2D LUT support
ParseResult parse_liberty(const std::string& path, Library& lib);
ParseResult parse_liberty_string(const std::string& content, Library& lib, const std::string& source = "<mem>");

// Structural Verilog & Yosys JSON
ParseResult parse_structural_verilog(const std::string& path, Design& design, const std::string& top_override = "");
ParseResult parse_structural_verilog_string(const std::string& content, Design& design, const std::string& top_override = "");
bool write_structural_verilog(const std::string& path, const Design& design);
ParseResult parse_yosys_json(const std::string& path, Design& design, const std::string& top_override = "");
ParseResult parse_yosys_json_string(const std::string& content, Design& design, const std::string& top_override = "");

// SDC (subset: create_clock, set_input_delay, set_output_delay, set_clock_uncertainty, set_load)
ParseResult parse_sdc(const std::string& path, Design& design);
ParseResult parse_sdc_string(const std::string& content, Design& design);
bool write_sdc(const std::string& path, const Design& design);

// Bookshelf (.aux / .nodes / .nets / .pl / .scl)
ParseResult parse_bookshelf(const std::string& aux_path, Design& design);
bool write_bookshelf(const std::string& out_dir, const std::string& base_name, const Design& design);

// CSV export (instances, nets, metrics)
bool write_instances_csv(const std::string& path, const Design& design);
bool write_nets_csv(const std::string& path, const Design& design);

// SVG vector layout export
bool write_svg(const std::string& path, const Design& design, int width_px = 1600, int height_px = 1200,
               bool draw_nets = false, bool draw_wires = true, bool draw_labels = true);

// Binary GDSII reader & writer (autonomous implementation)
struct GDSStats {
    bool ok = false;
    std::string lib_name;
    size_t structures = 0;
    size_t boundaries = 0;
    size_t paths = 0;
    size_t texts = 0;
    size_t srefs = 0;
    double user_unit = 0.001;
    double db_unit_m = 1e-9;
    std::vector<int16_t> layers_seen;
    std::string error;
};

bool write_gdsii(const std::string& path, const Design& design);
GDSStats inspect_gdsii(const std::string& path);

} // namespace edastudio
