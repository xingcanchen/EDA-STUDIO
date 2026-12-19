#include "edastudio/parsers.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace edastudio {

namespace {

std::string to_upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool read_file_all(const std::string& path, std::string& out) {
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    if (!ifs) return false;
    ifs.seekg(0, std::ios::end);
    const std::streamoff sz = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    if (sz > 0) out.resize(static_cast<size_t>(sz));
    if (sz > 0 && !ifs.read(out.data(), sz)) return false;
    return true;
}

std::vector<std::string> tokenize_lef_def(const std::string& text) {
    std::vector<std::string> toks;
    toks.reserve(text.size() / 6 + 16);
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (std::isspace(ch)) {
            ++i;
            continue;
        }
        if (ch == '#') {
            while (i < n && text[i] != '\n') ++i;
            continue;
        }
        if (ch == ';') {
            toks.emplace_back(";");
            ++i;
            continue;
        }
        if (ch == '"') {
            ++i;
            std::string q;
            while (i < n && text[i] != '"') {
                if (text[i] == '\\' && i + 1 < n) ++i;
                q.push_back(text[i++]);
            }
            if (i < n) ++i;
            toks.push_back(std::move(q));
            continue;
        }
        const size_t start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(text[i])) &&
               text[i] != ';' && text[i] != '#') {
            ++i;
        }
        if (i > start) {
            toks.emplace_back(text, start, i - start);
        }
    }
    return toks;
}

bool parse_double(const std::string& s, double& out) {
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != s.c_str();
}

bool parse_int64(const std::string& s, int64_t& out) {
    char* end = nullptr;
    out = std::strtoll(s.c_str(), &end, 10);
    return end != s.c_str();
}

int infer_metal_index(const std::string& layer_name, int fallback) {
    std::string up = to_upper(layer_name);
    size_t p = up.size();
    while (p > 0 && std::isdigit(static_cast<unsigned char>(up[p - 1]))) --p;
    if (p < up.size()) {
        int v = std::atoi(up.c_str() + p);
        if (v >= 1) return v - 1;
    }
    return fallback;
}

CellClass classify_cell_name(const std::string& name, CellClass cur) {
    if (cur == CellClass::Macro || cur == CellClass::IO ||
        cur == CellClass::Filler || cur == CellClass::Tap || cur == CellClass::Tie) {
        return cur;
    }
    const std::string up = to_upper(name);
    if (up.find("DFF") != std::string::npos || up.find("SDFF") != std::string::npos ||
        up.find("DLH") != std::string::npos || up.find("DLL") != std::string::npos ||
        up.find("LATCH") != std::string::npos) {
        return CellClass::Sequential;
    }
    if (up.rfind("CLKBUF", 0) == 0 || up.rfind("BUF", 0) == 0) {
        return CellClass::Buffer;
    }
    if (up.rfind("INV", 0) == 0) {
        return CellClass::Inverter;
    }
    if (up.rfind("FILL", 0) == 0) {
        return CellClass::Filler;
    }
    if (up.rfind("TAP", 0) == 0) {
        return CellClass::Tap;
    }
    if (up.rfind("TIE", 0) == 0) {
        return CellClass::Tie;
    }
    if (up.find("SRAM") != std::string::npos || up.find("FAKERAM") != std::string::npos) {
        return CellClass::Macro;
    }
    return cur;
}

int layer_idx_for_name(const Technology& tech, const std::string& lname) {
    ObjId lid = tech.find_layer(lname);
    if (lid != INVALID_ID && lid < tech.layers.size()) {
        return tech.layers[lid].metal_index >= 0 ? tech.layers[lid].metal_index : static_cast<int>(lid);
    }
    return std::max(0, infer_metal_index(lname, 0));
}

void skip_to_semicolon(const std::vector<std::string>& toks, size_t& i) {
    while (i < toks.size() && toks[i] != ";") ++i;
    if (i < toks.size() && toks[i] == ";") ++i;
}

} // namespace

// ---------- LEF Parser ----------

ParseResult parse_lef(const std::string& path, Design& design) {
    std::string content;
    if (!read_file_all(path, content)) {
        ParseResult res;
        res.ok = false;
        res.format = "lef";
        res.errors = 1;
        res.messages.push_back("Failed to open LEF file: " + path);
        return res;
    }
    return parse_lef_string(content, design, path);
}

ParseResult parse_lef_string(const std::string& content, Design& design, const std::string& source) {
    ParseResult res;
    res.format = "lef";
    const auto toks = tokenize_lef_def(content);
    const size_t n = toks.size();
    size_t i = 0;

    int routing_layer_count = 0;
    for (const auto& l : design.tech.layers) {
        if (l.type == LayerType::Routing) ++routing_layer_count;
    }
    // Track whether tech.layers currently contains only synthetic defaults we can replace
    bool saw_real_routing_layer = false;

    auto um_to_dbu = [&](double um) -> DBU {
        return static_cast<DBU>(std::llround(um * static_cast<double>(design.tech.dbu_per_micron)));
    };

    while (i < n) {
        const std::string kw = to_upper(toks[i]);
        if (kw == "VERSION" || kw == "BUSBITCHARS" || kw == "DIVIDERCHAR" ||
            kw == "NAMESCASESENSITIVE" || kw == "USEMINSPACING" || kw == "CLEARANCEMEASURE") {
            ++i;
            skip_to_semicolon(toks, i);
        } else if (kw == "MANUFACTURINGGRID") {
            ++i;
            double grid_um = 0.0;
            if (i < n && parse_double(toks[i], grid_um)) {
                design.tech.manufacturing_grid = std::max<DBU>(1, um_to_dbu(grid_um));
            }
            skip_to_semicolon(toks, i);
        } else if (kw == "UNITS") {
            ++i;
            while (i < n) {
                const std::string uk = to_upper(toks[i]);
                if (uk == "END") {
                    ++i;
                    if (i < n && to_upper(toks[i]) == "UNITS") ++i;
                    break;
                }
                if (uk == "DATABASE" && i + 2 < n && to_upper(toks[i + 1]) == "MICRONS") {
                    int64_t dbu = 1000;
                    if (parse_int64(toks[i + 2], dbu) && dbu > 0) {
                        if (design.lib.cells.empty() && design.instances.empty() && design.rows.empty()) {
                            design.tech.dbu_per_micron = dbu;
                        }
                    }
                    i += 3;
                    if (i < n && toks[i] == ";") ++i;
                } else {
                    ++i;
                    skip_to_semicolon(toks, i);
                }
            }
        } else if (kw == "LAYER") {
            ++i;
            if (i >= n) break;
            const std::string lname = toks[i++];
            Layer layer;
            layer.name = lname;
            layer.type = LayerType::Routing;
            bool is_cut = false;
            bool is_routing = false;
            double cut_width_um = 0.07;
            double cut_res_ohm = 5.0;
            while (i < n) {
                const std::string lk = to_upper(toks[i]);
                if (lk == "END") {
                    ++i;
                    if (i < n) ++i; // layer name
                    break;
                }
                if (lk == "TYPE" && i + 1 < n) {
                    const std::string tv = to_upper(toks[i + 1]);
                    if (tv == "ROUTING") { layer.type = LayerType::Routing; is_routing = true; }
                    else if (tv == "CUT") { layer.type = LayerType::Cut; is_cut = true; }
                    else if (tv == "IMPLANT") layer.type = LayerType::Implant;
                    else if (tv == "OVERLAP") layer.type = LayerType::Overlap;
                    else layer.type = LayerType::Implant; // MASTERSLICE etc.
                    i += 2;
                    skip_to_semicolon(toks, i);
                } else if (lk == "DIRECTION" && i + 1 < n) {
                    const std::string dv = to_upper(toks[i + 1]);
                    if (dv == "HORIZONTAL") layer.dir = LayerDir::Horizontal;
                    else if (dv == "VERTICAL") layer.dir = LayerDir::Vertical;
                    i += 2;
                    skip_to_semicolon(toks, i);
                } else if (lk == "PITCH" && i + 1 < n) {
                    double pv = 0.0;
                    if (parse_double(toks[i + 1], pv)) layer.pitch = um_to_dbu(pv);
                    skip_to_semicolon(toks, i);
                } else if (lk == "WIDTH" && i + 1 < n) {
                    double wv = 0.0;
                    if (parse_double(toks[i + 1], wv)) {
                        layer.width = um_to_dbu(wv);
                        cut_width_um = wv;
                    }
                    skip_to_semicolon(toks, i);
                } else if (lk == "SPACING" && i + 1 < n) {
                    double sv = 0.0;
                    if (parse_double(toks[i + 1], sv)) layer.spacing = um_to_dbu(sv);
                    skip_to_semicolon(toks, i);
                } else if (lk == "OFFSET" && i + 1 < n) {
                    double ov = 0.0;
                    if (parse_double(toks[i + 1], ov)) layer.offset = um_to_dbu(ov);
                    skip_to_semicolon(toks, i);
                } else if (lk == "RESISTANCE") {
                    ++i;
                    if (i < n && to_upper(toks[i]) == "RPERSQ") ++i;
                    double rv = 0.0;
                    if (i < n && parse_double(toks[i], rv)) {
                        cut_res_ohm = rv;
                        const double w_um = design.tech.dbu_to_um(layer.width > 0 ? layer.width : um_to_dbu(0.07));
                        layer.resistance_ohm_per_um = (w_um > 1e-6) ? (rv / w_um) : rv;
                        // Keep resistance numerically well-behaved for unit-length RC estimation
                        if (layer.resistance_ohm_per_um > 20.0) layer.resistance_ohm_per_um = rv;
                    }
                    skip_to_semicolon(toks, i);
                } else if (lk == "CAPACITANCE") {
                    ++i;
                    if (i < n && to_upper(toks[i]) == "CPERSQDIST") ++i;
                    double cv = 0.0;
                    if (i < n && parse_double(toks[i], cv)) {
                        layer.cap_pf_per_um = cv;
                    }
                    skip_to_semicolon(toks, i);
                } else {
                    ++i;
                    skip_to_semicolon(toks, i);
                }
            }

            if (is_routing) {
                if (!saw_real_routing_layer && design.tech.layers.size() == 6 &&
                    design.tech.name == "Nangate45-compat") {
                    design.tech.layers.clear();
                    routing_layer_count = 0;
                }
                saw_real_routing_layer = true;
                layer.metal_index = infer_metal_index(lname, routing_layer_count);
                ObjId existing = design.tech.find_layer(lname);
                if (existing != INVALID_ID && existing < design.tech.layers.size()) {
                    layer.id = existing;
                    design.tech.layers[existing] = std::move(layer);
                } else {
                    layer.id = static_cast<ObjId>(design.tech.layers.size());
                    design.tech.layers.push_back(std::move(layer));
                    ++routing_layer_count;
                }
            } else if (is_cut) {
                const int vidx = infer_metal_index(lname, -1);
                if (vidx >= 0) {
                    ViaDef vd;
                    vd.id = static_cast<ObjId>(design.tech.via_defs.size());
                    vd.name = lname;
                    vd.lower_layer = static_cast<ObjId>(vidx);
                    vd.upper_layer = static_cast<ObjId>(vidx + 1);
                    vd.cut_size = um_to_dbu(cut_width_um);
                    vd.enclosure_lower = um_to_dbu(0.02);
                    vd.enclosure_upper = um_to_dbu(0.02);
                    vd.resistance_ohm = cut_res_ohm;
                    bool updated = false;
                    for (auto& ex : design.tech.via_defs) {
                        if (ex.name == lname) {
                            vd.id = ex.id;
                            ex = vd;
                            updated = true;
                            break;
                        }
                    }
                    if (!updated) design.tech.via_defs.push_back(std::move(vd));
                }
            }
        } else if (kw == "SITE") {
            ++i;
            if (i >= n) break;
            Site site;
            site.name = toks[i++];
            while (i < n) {
                const std::string sk = to_upper(toks[i]);
                if (sk == "END") {
                    ++i;
                    if (i < n) ++i;
                    break;
                }
                if (sk == "CLASS" && i + 1 < n) {
                    site.site_class = to_upper(toks[i + 1]);
                    i += 2;
                    skip_to_semicolon(toks, i);
                } else if (sk == "SIZE" && i + 3 < n) {
                    double sw = 0.0, sh = 0.0;
                    if (parse_double(toks[i + 1], sw) && parse_double(toks[i + 3], sh)) {
                        site.width = um_to_dbu(sw);
                        site.height = um_to_dbu(sh);
                    }
                    skip_to_semicolon(toks, i);
                } else {
                    ++i;
                    skip_to_semicolon(toks, i);
                }
            }
            ObjId existing = design.tech.find_site(site.name);
            if (existing != INVALID_ID && existing < design.tech.sites.size()) {
                site.id = existing;
                design.tech.sites[existing] = std::move(site);
            } else {
                site.id = static_cast<ObjId>(design.tech.sites.size());
                design.tech.sites.push_back(std::move(site));
            }
        } else if (kw == "MACRO") {
            ++i;
            if (i >= n) break;
            const std::string mname = toks[i++];
            const ObjId existing_cid = design.lib.find_cell(mname);
            Cell cell = (existing_cid != INVALID_ID) ? design.lib.cells[existing_cid] : Cell{};
            cell.name = mname;
            cell.obstructions.clear();

            while (i < n) {
                const std::string mk = to_upper(toks[i]);
                if (mk == "END") {
                    ++i;
                    if (i < n && toks[i] == mname) ++i;
                    else if (i < n && to_upper(toks[i]) == to_upper(mname)) ++i;
                    break;
                }
                if (mk == "CLASS" && i + 1 < n) {
                    const std::string c1 = to_upper(toks[i + 1]);
                    const std::string c2 = (i + 2 < n && toks[i + 2] != ";") ? to_upper(toks[i + 2]) : "";
                    if (c1 == "BLOCK" || c1 == "RING") cell.cell_class = CellClass::Macro;
                    else if (c1 == "PAD" || c1 == "COVER") cell.cell_class = CellClass::IO;
                    else if (c2 == "SPACER") cell.cell_class = CellClass::Filler;
                    else if (c2 == "WELLTIE") cell.cell_class = CellClass::Tap;
                    else if (c2 == "TIEHIGH" || c2 == "TIELOW") cell.cell_class = CellClass::Tie;
                    else cell.cell_class = CellClass::StdCell;
                    skip_to_semicolon(toks, i);
                } else if (mk == "SITE" && i + 1 < n) {
                    cell.site_name = toks[i + 1];
                    skip_to_semicolon(toks, i);
                } else if (mk == "SIZE" && i + 3 < n) {
                    double cw = 0.0, ch = 0.0;
                    if (parse_double(toks[i + 1], cw) && parse_double(toks[i + 3], ch)) {
                        cell.width = um_to_dbu(cw);
                        cell.height = um_to_dbu(ch);
                        if (cell.area_um2 <= 0.0) cell.area_um2 = cw * ch;
                    }
                    skip_to_semicolon(toks, i);
                } else if (mk == "PIN" && i + 1 < n) {
                    ++i;
                    const std::string pname = toks[i++];
                    CellPinDef pdef;
                    pdef.name = pname;
                    bool is_pg = false;
                    bool has_geom = false;
                    RectI union_rect{};
                    int cur_layer_idx = 0;

                    while (i < n) {
                        const std::string pk = to_upper(toks[i]);
                        if (pk == "END") {
                            ++i;
                            if (i < n && toks[i] == pname) ++i;
                            else if (i < n && to_upper(toks[i]) == to_upper(pname)) ++i;
                            break;
                        }
                        if (pk == "DIRECTION" && i + 1 < n) {
                            const std::string dv = to_upper(toks[i + 1]);
                            if (dv == "INPUT") pdef.dir = PinDir::Input;
                            else if (dv == "OUTPUT") pdef.dir = PinDir::Output;
                            else if (dv == "INOUT") pdef.dir = PinDir::InOut;
                            else if (dv == "TRISTATE") pdef.dir = PinDir::Output;
                            skip_to_semicolon(toks, i);
                        } else if (pk == "USE" && i + 1 < n) {
                            const std::string uv = to_upper(toks[i + 1]);
                            if (uv == "POWER" || uv == "GROUND") is_pg = true;
                            else if (uv == "CLOCK") pdef.is_clock = true;
                            skip_to_semicolon(toks, i);
                        } else if (pk == "PORT") {
                            ++i;
                            while (i < n) {
                                const std::string rk = to_upper(toks[i]);
                                if (rk == "END") {
                                    ++i;
                                    break;
                                }
                                if (rk == "LAYER" && i + 1 < n) {
                                    cur_layer_idx = layer_idx_for_name(design.tech, toks[i + 1]);
                                    pdef.layer_idx = cur_layer_idx;
                                    skip_to_semicolon(toks, i);
                                } else if (rk == "RECT" && i + 4 < n) {
                                    double x0, y0, x1, y1;
                                    if (parse_double(toks[i + 1], x0) && parse_double(toks[i + 2], y0) &&
                                        parse_double(toks[i + 3], x1) && parse_double(toks[i + 4], y1)) {
                                        RectI r{um_to_dbu(std::min(x0, x1)), um_to_dbu(std::min(y0, y1)),
                                                um_to_dbu(std::max(x0, x1)), um_to_dbu(std::max(y0, y1))};
                                        if (!has_geom) { union_rect = r; has_geom = true; }
                                        else union_rect.unite(r);
                                    }
                                    skip_to_semicolon(toks, i);
                                } else if (rk == "POLYGON") {
                                    ++i;
                                    double minx = 1e30, miny = 1e30, maxx = -1e30, maxy = -1e30;
                                    size_t pts = 0;
                                    while (i + 1 < n && toks[i] != ";" && toks[i + 1] != ";") {
                                        double px = 0.0, py = 0.0;
                                        if (!parse_double(toks[i], px) || !parse_double(toks[i + 1], py)) break;
                                        minx = std::min(minx, px); maxx = std::max(maxx, px);
                                        miny = std::min(miny, py); maxy = std::max(maxy, py);
                                        ++pts;
                                        i += 2;
                                    }
                                    if (pts > 0) {
                                        RectI r{um_to_dbu(minx), um_to_dbu(miny), um_to_dbu(maxx), um_to_dbu(maxy)};
                                        if (!has_geom) { union_rect = r; has_geom = true; }
                                        else union_rect.unite(r);
                                    }
                                    skip_to_semicolon(toks, i);
                                } else {
                                    ++i;
                                    skip_to_semicolon(toks, i);
                                }
                            }
                        } else {
                            ++i;
                            skip_to_semicolon(toks, i);
                        }
                    }

                    if (!is_pg) {
                        if (has_geom) {
                            pdef.rect = union_rect;
                            pdef.offset = {union_rect.cx(), union_rect.cy()};
                        } else {
                            pdef.offset = {cell.width / 2, cell.height / 2};
                            pdef.rect = {pdef.offset.x - 35, pdef.offset.y - 35,
                                         pdef.offset.x + 35, pdef.offset.y + 35};
                        }
                        const int pi = cell.find_pin(pname);
                        if (pi >= 0) {
                            CellPinDef& ex = cell.pins[static_cast<size_t>(pi)];
                            ex.rect = pdef.rect;
                            ex.offset = pdef.offset;
                            ex.layer_idx = pdef.layer_idx;
                            if (ex.dir == PinDir::Input && pdef.dir != PinDir::Input) ex.dir = pdef.dir;
                            if (pdef.is_clock) ex.is_clock = true;
                        } else {
                            cell.pins.push_back(std::move(pdef));
                        }
                    }
                } else if (mk == "OBS") {
                    ++i;
                    while (i < n) {
                        const std::string ok = to_upper(toks[i]);
                        if (ok == "END") {
                            ++i;
                            break;
                        }
                        if (ok == "RECT" && i + 4 < n) {
                            double x0, y0, x1, y1;
                            if (parse_double(toks[i + 1], x0) && parse_double(toks[i + 2], y0) &&
                                parse_double(toks[i + 3], x1) && parse_double(toks[i + 4], y1)) {
                                cell.obstructions.push_back(
                                    RectI{um_to_dbu(std::min(x0, x1)), um_to_dbu(std::min(y0, y1)),
                                          um_to_dbu(std::max(x0, x1)), um_to_dbu(std::max(y0, y1))});
                            }
                            skip_to_semicolon(toks, i);
                        } else if (ok == "POLYGON") {
                            ++i;
                            double minx = 1e30, miny = 1e30, maxx = -1e30, maxy = -1e30;
                            size_t pts = 0;
                            while (i + 1 < n && toks[i] != ";" && toks[i + 1] != ";") {
                                double px = 0.0, py = 0.0;
                                if (!parse_double(toks[i], px) || !parse_double(toks[i + 1], py)) break;
                                minx = std::min(minx, px); maxx = std::max(maxx, px);
                                miny = std::min(miny, py); maxy = std::max(maxy, py);
                                ++pts;
                                i += 2;
                            }
                            if (pts > 0) {
                                cell.obstructions.push_back(
                                    RectI{um_to_dbu(minx), um_to_dbu(miny), um_to_dbu(maxx), um_to_dbu(maxy)});
                            }
                            skip_to_semicolon(toks, i);
                        } else {
                            ++i;
                            skip_to_semicolon(toks, i);
                        }
                    }
                } else {
                    ++i;
                    skip_to_semicolon(toks, i);
                }
            }

            cell.cell_class = classify_cell_name(cell.name, cell.cell_class);
            design.lib.add_cell(std::move(cell));
        } else if (kw == "END" && i + 1 < n && to_upper(toks[i + 1]) == "LIBRARY") {
            break;
        } else if (kw == "VIA" || kw == "VIARULE") {
            ++i;
            if (i >= n) break;
            const std::string vname = toks[i++];
            while (i < n) {
                if (to_upper(toks[i]) == "END") {
                    ++i;
                    if (i < n) ++i;
                    break;
                }
                ++i;
            }
            (void)vname;
        } else if (kw == "SPACING") {
            ++i;
            while (i < n) {
                if (to_upper(toks[i]) == "END") {
                    ++i;
                    if (i < n && to_upper(toks[i]) == "SPACING") ++i;
                    break;
                }
                ++i;
            }
        } else {
            ++i;
            skip_to_semicolon(toks, i);
        }
    }

    design.tech.ensure_default_layers();
    design.sync_instance_sizes_from_lib();
    res.messages.push_back("Parsed LEF '" + source + "': " +
                           std::to_string(design.tech.layers.size()) + " routing layers, " +
                           std::to_string(design.tech.sites.size()) + " sites, " +
                           std::to_string(design.lib.cells.size()) + " cells.");
    return res;
}

// ---------- DEF Parser ----------

ParseResult parse_def(const std::string& path, Design& design) {
    ParseResult res;
    res.format = "def";
    std::string content;
    if (!read_file_all(path, content)) {
        res.ok = false;
        res.errors = 1;
        res.messages.push_back("Failed to open DEF file: " + path);
        return res;
    }

    const auto toks = tokenize_lef_def(content);
    const size_t n = toks.size();
    size_t i = 0;
    double scale = 1.0;

    auto sc = [&](int64_t v) -> DBU {
        return static_cast<DBU>(std::llround(static_cast<double>(v) * scale));
    };

    auto parse_pt = [&](size_t& idx, PointI& pt) -> bool {
        if (idx + 3 < n && toks[idx] == "(" && toks[idx + 3] == ")") {
            int64_t x = 0, y = 0;
            if (parse_int64(toks[idx + 1], x) && parse_int64(toks[idx + 2], y)) {
                pt = {sc(x), sc(y)};
                idx += 4;
                return true;
            }
        }
        return false;
    };

    while (i < n) {
        const std::string kw = to_upper(toks[i]);
        if (kw == "VERSION" || kw == "DIVIDERCHAR" || kw == "BUSBITCHARS" || kw == "TECHNOLOGY") {
            ++i;
            skip_to_semicolon(toks, i);
        } else if (kw == "DESIGN" && i + 1 < n) {
            design.name = toks[i + 1];
            design.top_module = toks[i + 1];
            skip_to_semicolon(toks, i);
        } else if (kw == "UNITS" && i + 3 < n && to_upper(toks[i + 1]) == "DISTANCE" &&
                   to_upper(toks[i + 2]) == "MICRONS") {
            int64_t def_units = 1000;
            if (parse_int64(toks[i + 3], def_units) && def_units > 0) {
                if (design.lib.cells.empty() && design.rows.empty() && design.instances.empty()) {
                    design.tech.dbu_per_micron = def_units;
                    scale = 1.0;
                } else {
                    scale = static_cast<double>(design.tech.dbu_per_micron) / static_cast<double>(def_units);
                }
            }
            skip_to_semicolon(toks, i);
        } else if (kw == "DIEAREA") {
            ++i;
            DBU minx = std::numeric_limits<DBU>::max();
            DBU miny = std::numeric_limits<DBU>::max();
            DBU maxx = std::numeric_limits<DBU>::min();
            DBU maxy = std::numeric_limits<DBU>::min();
            size_t pts = 0;
            while (i < n && toks[i] != ";") {
                PointI pt;
                if (parse_pt(i, pt)) {
                    minx = std::min(minx, pt.x); maxx = std::max(maxx, pt.x);
                    miny = std::min(miny, pt.y); maxy = std::max(maxy, pt.y);
                    ++pts;
                } else {
                    ++i;
                }
            }
            if (pts >= 2) {
                design.die_area = {minx, miny, maxx, maxy};
                if (design.rows.empty()) {
                    design.core_area = design.die_area;
                }
            }
            skip_to_semicolon(toks, i);
        } else if (kw == "ROW" && i + 5 < n) {
            ++i;
            const std::string rname = toks[i++];
            const std::string sname = toks[i++];
            int64_t x0 = 0, y0 = 0;
            parse_int64(toks[i++], x0);
            parse_int64(toks[i++], y0);
            Orient ori = str_to_orient(to_upper(toks[i++]));
            int n_sites = 1;
            DBU step_x = 190, site_h = 1400;
            ObjId sid = design.tech.find_site(sname);
            if (sid != INVALID_ID && sid < design.tech.sites.size()) {
                step_x = design.tech.sites[sid].width;
                site_h = design.tech.sites[sid].height;
            }
            while (i < n && toks[i] != ";") {
                const std::string rk = to_upper(toks[i]);
                if (rk == "DO" && i + 3 < n) {
                    int64_t nx = 1;
                    parse_int64(toks[i + 1], nx);
                    n_sites = static_cast<int>(nx);
                    i += 4;
                } else if (rk == "STEP" && i + 2 < n) {
                    int64_t sx = 0, sy = 0;
                    parse_int64(toks[i + 1], sx);
                    parse_int64(toks[i + 2], sy);
                    if (sx > 0) step_x = sc(sx);
                    if (sy > 0) site_h = sc(sy);
                    i += 3;
                } else {
                    ++i;
                }
            }
            ObjId rid = design.add_row(rname, sc(x0), sc(y0), step_x, site_h, n_sites, ori);
            if (sid != INVALID_ID) design.rows[rid].site_id = sid;
            skip_to_semicolon(toks, i);
        } else if (kw == "TRACKS" && i + 6 < n) {
            ++i;
            Track tr;
            const std::string dir_s = to_upper(toks[i++]);
            tr.dir = (dir_s == "X") ? LayerDir::Vertical : LayerDir::Horizontal;
            int64_t start = 0, count = 0, step = 140;
            parse_int64(toks[i++], start);
            tr.start = sc(start);
            if (i < n && to_upper(toks[i]) == "DO") ++i;
            if (i < n) parse_int64(toks[i++], count);
            tr.count = static_cast<int>(count);
            if (i < n && to_upper(toks[i]) == "STEP") ++i;
            if (i < n) parse_int64(toks[i++], step);
            tr.step = sc(step);
            if (i < n && to_upper(toks[i]) == "LAYER" && i + 1 < n) {
                tr.layer_idx = layer_idx_for_name(design.tech, toks[i + 1]);
            }
            tr.id = static_cast<ObjId>(design.tracks.size());
            design.tracks.push_back(std::move(tr));
            skip_to_semicolon(toks, i);
        } else if (kw == "COMPONENTS") {
            ++i;
            skip_to_semicolon(toks, i);
            while (i < n) {
                if (to_upper(toks[i]) == "END") {
                    ++i;
                    if (i < n && to_upper(toks[i]) == "COMPONENTS") ++i;
                    break;
                }
                if (toks[i] == "-" && i + 2 < n) {
                    ++i;
                    const std::string iname = toks[i++];
                    const std::string cname = toks[i++];
                    ObjId iid = design.find_inst(iname);
                    if (iid == INVALID_ID) iid = design.add_instance(iname, cname);
                    Instance& inst = design.instances[iid];
                    while (i < n && toks[i] != ";") {
                        if (toks[i] == "+" && i + 1 < n) {
                            const std::string opt = to_upper(toks[i + 1]);
                            i += 2;
                            if (opt == "PLACED" || opt == "FIXED" || opt == "COVER" || opt == "UNPLACED") {
                                if (opt == "PLACED") inst.status = PlaceStatus::Placed;
                                else if (opt == "FIXED") inst.status = PlaceStatus::Fixed;
                                else if (opt == "COVER") inst.status = PlaceStatus::Locked;
                                else inst.status = PlaceStatus::Unplaced;
                                PointI pt;
                                if (parse_pt(i, pt)) {
                                    inst.x = pt.x;
                                    inst.y = pt.y;
                                }
                                if (i < n && toks[i] != "+" && toks[i] != ";") {
                                    inst.orient = str_to_orient(to_upper(toks[i++]));
                                }
                            }
                        } else {
                            ++i;
                        }
                    }
                    if (i < n && toks[i] == ";") ++i;
                } else {
                    ++i;
                }
            }
        } else if (kw == "PINS") {
            ++i;
            skip_to_semicolon(toks, i);
            while (i < n) {
                if (to_upper(toks[i]) == "END") {
                    ++i;
                    if (i < n && to_upper(toks[i]) == "PINS") ++i;
                    break;
                }
                if (toks[i] == "-" && i + 1 < n) {
                    ++i;
                    const std::string pname = toks[i++];
                    std::string net_name = pname;
                    PinDir pdir = PinDir::Input;
                    NetUse nuse = NetUse::Signal;
                    int lidx = 1;
                    bool has_rect = false;
                    RectI prect{};
                    bool has_pos = false;
                    PointI pos{};
                    Orient ori = Orient::N;
                    bool fixed = false;
                    while (i < n && toks[i] != ";") {
                        if (toks[i] == "+" && i + 1 < n) {
                            const std::string opt = to_upper(toks[i + 1]);
                            i += 2;
                            if (opt == "NET" && i < n) net_name = toks[i++];
                            else if (opt == "DIRECTION" && i < n) {
                                const std::string ds = to_upper(toks[i++]);
                                if (ds == "OUTPUT") pdir = PinDir::Output;
                                else if (ds == "INOUT") pdir = PinDir::InOut;
                                else pdir = PinDir::Input;
                            } else if (opt == "USE" && i < n) {
                                const std::string us = to_upper(toks[i++]);
                                if (us == "CLOCK") nuse = NetUse::Clock;
                                else if (us == "POWER") nuse = NetUse::Power;
                                else if (us == "GROUND") nuse = NetUse::Ground;
                                else if (us == "RESET") nuse = NetUse::Reset;
                            } else if (opt == "LAYER" && i < n) {
                                lidx = layer_idx_for_name(design.tech, toks[i++]);
                                PointI a, b;
                                if (parse_pt(i, a) && parse_pt(i, b)) {
                                    prect = {std::min(a.x, b.x), std::min(a.y, b.y),
                                             std::max(a.x, b.x), std::max(a.y, b.y)};
                                    has_rect = true;
                                }
                            } else if (opt == "PLACED" || opt == "FIXED" || opt == "COVER") {
                                fixed = (opt == "FIXED" || opt == "COVER");
                                if (parse_pt(i, pos)) has_pos = true;
                                if (i < n && toks[i] != "+" && toks[i] != ";") {
                                    ori = str_to_orient(to_upper(toks[i++]));
                                }
                            }
                        } else {
                            ++i;
                        }
                    }
                    if (i < n && toks[i] == ";") ++i;

                    ObjId pid = design.find_port(pname);
                    if (pid == INVALID_ID) pid = design.add_port(pname, pdir);
                    Port& port = design.ports[pid];
                    port.dir = pdir;
                    port.layer_idx = lidx;
                    port.orient = ori;
                    if (has_rect) {
                        port.width = std::max<DBU>(70, prect.width());
                        port.height = std::max<DBU>(70, prect.height());
                    }
                    if (has_pos) {
                        port.x = pos.x;
                        port.y = pos.y;
                        port.placed = true;
                        port.fixed = fixed;
                    }
                    ObjId nid = design.find_net(net_name);
                    if (nid == INVALID_ID) nid = design.add_net(net_name, nuse);
                    else if (nuse != NetUse::Signal) design.nets[nid].use = nuse;
                    if (port.net_id == INVALID_ID) design.add_pin_to_port(pid, nid);
                } else {
                    ++i;
                }
            }
        } else if (kw == "NETS" || kw == "SPECIALNETS") {
            const bool is_special = (kw == "SPECIALNETS");
            ++i;
            skip_to_semicolon(toks, i);
            while (i < n) {
                if (to_upper(toks[i]) == "END") {
                    ++i;
                    if (i < n) ++i;
                    break;
                }
                if (toks[i] == "-" && i + 1 < n) {
                    ++i;
                    const std::string nname = toks[i++];
                    ObjId nid = design.find_net(nname);
                    if (nid == INVALID_ID) nid = design.add_net(nname, NetUse::Signal);

                    while (i < n && toks[i] != ";") {
                        if (toks[i] == "(" && i + 3 < n && toks[i + 3] == ")") {
                            const std::string obj = toks[i + 1];
                            const std::string pin_name = toks[i + 2];
                            i += 4;
                            if (to_upper(obj) == "PIN") {
                                ObjId port_id = design.find_port(pin_name);
                                if (port_id != INVALID_ID && design.ports[port_id].net_id == INVALID_ID) {
                                    design.add_pin_to_port(port_id, nid);
                                }
                            } else if (obj != "*") {
                                ObjId iid = design.find_inst(obj);
                                if (iid != INVALID_ID) {
                                    const Instance& inst = design.instances[iid];
                                    PinDir pdir = PinDir::Input;
                                    PointI off{inst.width / 2, inst.height / 2};
                                    double cap = 0.002;
                                    bool is_clk = false;
                                    if (inst.cell_id < design.lib.cells.size()) {
                                        const Cell& cell = design.lib.cells[inst.cell_id];
                                        const int cpi = cell.find_pin(pin_name);
                                        if (cpi >= 0) {
                                            const auto& cpd = cell.pins[static_cast<size_t>(cpi)];
                                            pdir = cpd.dir;
                                            off = cpd.offset;
                                            cap = cpd.cap_pf;
                                            is_clk = cpd.is_clock;
                                        }
                                    }
                                    design.add_pin_to_inst(iid, pin_name, pdir, nid, off, cap, is_clk);
                                }
                            }
                        } else if (toks[i] == "+" && i + 1 < n) {
                            const std::string opt = to_upper(toks[i + 1]);
                            i += 2;
                            if (opt == "USE" && i < n) {
                                const std::string us = to_upper(toks[i++]);
                                if (us == "CLOCK") design.nets[nid].use = NetUse::Clock;
                                else if (us == "POWER") design.nets[nid].use = NetUse::Power;
                                else if (us == "GROUND") design.nets[nid].use = NetUse::Ground;
                                else if (us == "RESET") design.nets[nid].use = NetUse::Reset;
                            } else if (opt == "WEIGHT" && i < n) {
                                double w = 1.0;
                                if (parse_double(toks[i++], w)) design.nets[nid].weight = w;
                            } else if (opt == "ROUTED" || opt == "FIXED" || opt == "COVER") {
                                int cur_layer = 0;
                                DBU cur_width = 70;
                                bool first_in_seg = true;
                                PointI prev_pt{0, 0};
                                bool have_prev = false;
                                while (i < n && toks[i] != ";" && toks[i] != "+") {
                                    const std::string rt = to_upper(toks[i]);
                                    if (rt == "NEW") {
                                        ++i;
                                        first_in_seg = true;
                                        have_prev = false;
                                        continue;
                                    }
                                    if (first_in_seg) {
                                        cur_layer = layer_idx_for_name(design.tech, toks[i++]);
                                        if (cur_layer >= 0 && static_cast<size_t>(cur_layer) < design.tech.layers.size()) {
                                            cur_width = design.tech.layers[static_cast<size_t>(cur_layer)].width;
                                        }
                                        // Optional explicit width (common in SPECIALNETS)
                                        int64_t ew = 0;
                                        if (i < n && toks[i] != "(" && parse_int64(toks[i], ew) && ew > 0) {
                                            cur_width = sc(ew);
                                            ++i;
                                        }
                                        first_in_seg = false;
                                        continue;
                                    }
                                    if (toks[i] == "(" && i + 3 < n && toks[i + 3] == ")") {
                                        int64_t px = 0, py = 0;
                                        PointI cur_pt = prev_pt;
                                        if (toks[i + 1] != "*" && parse_int64(toks[i + 1], px)) cur_pt.x = sc(px);
                                        if (toks[i + 2] != "*" && parse_int64(toks[i + 2], py)) cur_pt.y = sc(py);
                                        i += 4;
                                        if (have_prev && cur_pt != prev_pt) {
                                            WireSegment ws;
                                            ws.id = static_cast<ObjId>(design.wires.size());
                                            ws.net_id = nid;
                                            ws.layer_idx = cur_layer;
                                            ws.p0 = prev_pt;
                                            ws.p1 = cur_pt;
                                            ws.width = cur_width;
                                            ws.is_special = is_special ||
                                                            design.nets[nid].use == NetUse::Clock ||
                                                            design.nets[nid].use == NetUse::Power ||
                                                            design.nets[nid].use == NetUse::Ground;
                                            design.nets[nid].routed_wl += ws.length();
                                            design.nets[nid].is_routed = true;
                                            design.wires.push_back(std::move(ws));
                                        }
                                        prev_pt = cur_pt;
                                        have_prev = true;
                                    } else {
                                        // Via reference name
                                        if (have_prev && rt.find("VIA") != std::string::npos) {
                                            ViaInst vi;
                                            vi.id = static_cast<ObjId>(design.vias.size());
                                            vi.net_id = nid;
                                            vi.lower_layer_idx = cur_layer;
                                            vi.upper_layer_idx = cur_layer + 1;
                                            vi.pos = prev_pt;
                                            vi.cut_size = 70;
                                            vi.enclosure = 20;
                                            design.vias.push_back(std::move(vi));
                                            ++design.nets[nid].num_vias;
                                        }
                                        ++i;
                                    }
                                }
                            }
                        } else {
                            ++i;
                        }
                    }
                    if (i < n && toks[i] == ";") ++i;
                } else {
                    ++i;
                }
            }
        } else if (kw == "BLOCKAGES") {
            ++i;
            skip_to_semicolon(toks, i);
            size_t bidx = 0;
            while (i < n) {
                if (to_upper(toks[i]) == "END") {
                    ++i;
                    if (i < n && to_upper(toks[i]) == "BLOCKAGES") ++i;
                    break;
                }
                if (toks[i] == "-" && i + 1 < n) {
                    ++i;
                    BlockageType btype = BlockageType::Placement;
                    int lidx = -1;
                    if (to_upper(toks[i]) == "PLACEMENT") {
                        btype = BlockageType::Placement;
                        ++i;
                    } else if (to_upper(toks[i]) == "LAYER" && i + 1 < n) {
                        btype = BlockageType::Routing;
                        lidx = layer_idx_for_name(design.tech, toks[i + 1]);
                        i += 2;
                    }
                    while (i < n && toks[i] != ";") {
                        if (to_upper(toks[i]) == "RECT") {
                            ++i;
                            PointI a, b;
                            if (parse_pt(i, a) && parse_pt(i, b)) {
                                RectI r{std::min(a.x, b.x), std::min(a.y, b.y),
                                        std::max(a.x, b.x), std::max(a.y, b.y)};
                                design.add_blockage("blk_" + std::to_string(bidx++), btype, r, lidx);
                            }
                        } else {
                            ++i;
                        }
                    }
                    if (i < n && toks[i] == ";") ++i;
                } else {
                    ++i;
                }
            }
        } else if (kw == "END" && i + 1 < n && to_upper(toks[i + 1]) == "DESIGN") {
            break;
        } else {
            ++i;
            skip_to_semicolon(toks, i);
        }
    }

    if (!design.rows.empty() && design.core_area.empty()) {
        RectI cb = design.rows[0].bbox();
        for (size_t r = 1; r < design.rows.size(); ++r) cb.unite(design.rows[r].bbox());
        design.core_area = cb;
    } else if (!design.rows.empty()) {
        RectI cb = design.rows[0].bbox();
        for (size_t r = 1; r < design.rows.size(); ++r) cb.unite(design.rows[r].bbox());
        design.core_area = cb;
    }

    design.tech.ensure_default_layers();
    design.sync_instance_sizes_from_lib();
    design.rebuild_maps();
    res.messages.push_back("Parsed DEF '" + path + "': " +
                           std::to_string(design.instances.size()) + " instances, " +
                           std::to_string(design.ports.size()) + " ports, " +
                           std::to_string(design.nets.size()) + " nets.");
    return res;
}

// ---------- DEF Writer ----------

bool write_def(const std::string& path, const Design& design) {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;

    const std::string dname = design.name.empty() ? "design" : design.name;
    ofs << "VERSION 5.8 ;\n";
    ofs << "DIVIDERCHAR \"/\" ;\n";
    ofs << "BUSBITCHARS \"[]\" ;\n";
    ofs << "DESIGN " << dname << " ;\n";
    ofs << "UNITS DISTANCE MICRONS " << design.tech.dbu_per_micron << " ;\n\n";

    ofs << "DIEAREA ( " << design.die_area.x0 << " " << design.die_area.y0 << " ) "
        << "( " << design.die_area.x1 << " " << design.die_area.y1 << " ) ;\n\n";

    for (const auto& r : design.rows) {
        std::string sname = "FreePDK45_38x28_10R_NP_162NW_34O";
        if (r.site_id < design.tech.sites.size()) sname = design.tech.sites[r.site_id].name;
        else if (!design.tech.sites.empty()) sname = design.tech.sites[0].name;
        ofs << "ROW " << r.name << " " << sname << " " << r.x0 << " " << r.y0 << " "
            << orient_to_str(r.orient) << " DO " << r.num_sites << " BY 1 STEP "
            << r.site_width << " 0 ;\n";
    }
    if (!design.rows.empty()) ofs << "\n";

    for (const auto& tr : design.tracks) {
        std::string lname = "metal" + std::to_string(tr.layer_idx + 1);
        if (tr.layer_idx >= 0 && static_cast<size_t>(tr.layer_idx) < design.tech.layers.size()) {
            lname = design.tech.layers[static_cast<size_t>(tr.layer_idx)].name;
        }
        ofs << "TRACKS " << (tr.dir == LayerDir::Vertical ? "X" : "Y") << " "
            << tr.start << " DO " << tr.count << " STEP " << tr.step << " LAYER " << lname << " ;\n";
    }
    if (!design.tracks.empty()) ofs << "\n";

    if (!design.blockages.empty()) {
        ofs << "BLOCKAGES " << design.blockages.size() << " ;\n";
        for (const auto& b : design.blockages) {
            if (b.type == BlockageType::Routing && b.layer_idx >= 0) {
                std::string lname = "metal" + std::to_string(b.layer_idx + 1);
                if (static_cast<size_t>(b.layer_idx) < design.tech.layers.size()) {
                    lname = design.tech.layers[static_cast<size_t>(b.layer_idx)].name;
                }
                ofs << "  - LAYER " << lname << " RECT ( " << b.rect.x0 << " " << b.rect.y0
                    << " ) ( " << b.rect.x1 << " " << b.rect.y1 << " ) ;\n";
            } else {
                ofs << "  - PLACEMENT RECT ( " << b.rect.x0 << " " << b.rect.y0
                    << " ) ( " << b.rect.x1 << " " << b.rect.y1 << " ) ;\n";
            }
        }
        ofs << "END BLOCKAGES\n\n";
    }

    ofs << "COMPONENTS " << design.instances.size() << " ;\n";
    for (const auto& inst : design.instances) {
        ofs << "  - " << inst.name << " " << inst.cell_name;
        if (inst.status == PlaceStatus::Unplaced) {
            ofs << " + UNPLACED";
        } else {
            const char* st = (inst.status == PlaceStatus::Fixed) ? "FIXED" :
                             (inst.status == PlaceStatus::Locked ? "COVER" : "PLACED");
            ofs << " + " << st << " ( " << inst.x << " " << inst.y << " ) "
                << orient_to_str(inst.orient);
        }
        ofs << " ;\n";
    }
    ofs << "END COMPONENTS\n\n";

    ofs << "PINS " << design.ports.size() << " ;\n";
    for (const auto& port : design.ports) {
        const char* dir_s = (port.dir == PinDir::Output) ? "OUTPUT" :
                            (port.dir == PinDir::InOut ? "INOUT" : "INPUT");
        std::string nname = (port.net_id < design.nets.size()) ? design.nets[port.net_id].name : port.name;
        std::string lname = "metal" + std::to_string(port.layer_idx + 1);
        if (port.layer_idx >= 0 && static_cast<size_t>(port.layer_idx) < design.tech.layers.size()) {
            lname = design.tech.layers[static_cast<size_t>(port.layer_idx)].name;
        }
        ofs << "  - " << port.name << " + NET " << nname << " + DIRECTION " << dir_s;
        ofs << " + LAYER " << lname << " ( 0 0 ) ( " << port.width << " " << port.height << " )";
        if (port.placed) {
            ofs << " + " << (port.fixed ? "FIXED" : "PLACED") << " ( " << port.x << " " << port.y
                << " ) " << orient_to_str(port.orient);
        }
        ofs << " ;\n";
    }
    ofs << "END PINS\n\n";

    // Index wires & vias per net for fast emission
    std::vector<std::vector<size_t>> wires_by_net(design.nets.size());
    std::vector<std::vector<size_t>> vias_by_net(design.nets.size());
    for (size_t wi = 0; wi < design.wires.size(); ++wi) {
        ObjId nid = design.wires[wi].net_id;
        if (nid < wires_by_net.size()) wires_by_net[nid].push_back(wi);
    }
    for (size_t vi = 0; vi < design.vias.size(); ++vi) {
        ObjId nid = design.vias[vi].net_id;
        if (nid < vias_by_net.size()) vias_by_net[nid].push_back(vi);
    }

    auto layer_name_for = [&](int idx) -> std::string {
        if (idx >= 0 && static_cast<size_t>(idx) < design.tech.layers.size()) {
            return design.tech.layers[static_cast<size_t>(idx)].name;
        }
        return "metal" + std::to_string(std::max(0, idx) + 1);
    };

    auto net_use_str = [](NetUse u) -> const char* {
        switch (u) {
            case NetUse::Clock: return "CLOCK";
            case NetUse::Power: return "POWER";
            case NetUse::Ground: return "GROUND";
            case NetUse::Reset: return "RESET";
            default: return "SIGNAL";
        }
    };

    std::vector<size_t> sig_nets;
    std::vector<size_t> spc_nets;
    for (size_t ni = 0; ni < design.nets.size(); ++ni) {
        if (design.nets[ni].use == NetUse::Power || design.nets[ni].use == NetUse::Ground) {
            spc_nets.push_back(ni);
        } else {
            sig_nets.push_back(ni);
        }
    }

    if (!spc_nets.empty()) {
        ofs << "SPECIALNETS " << spc_nets.size() << " ;\n";
        for (size_t ni : spc_nets) {
            const Net& net = design.nets[ni];
            ofs << "  - " << net.name;
            for (ObjId pid : net.pin_ids) {
                if (pid >= design.pins.size()) continue;
                const Pin& pin = design.pins[pid];
                if (pin.inst_id < design.instances.size()) {
                    ofs << " ( " << design.instances[pin.inst_id].name << " " << pin.name << " )";
                } else if (pin.port_id < design.ports.size()) {
                    ofs << " ( PIN " << design.ports[pin.port_id].name << " )";
                }
            }
            ofs << " + USE " << net_use_str(net.use);
            if (!wires_by_net[ni].empty()) {
                for (size_t k = 0; k < wires_by_net[ni].size(); ++k) {
                    const WireSegment& w = design.wires[wires_by_net[ni][k]];
                    ofs << (k == 0 ? "\n    + ROUTED " : "\n      NEW ")
                        << layer_name_for(w.layer_idx) << " " << w.width
                        << " ( " << w.p0.x << " " << w.p0.y << " ) ( " << w.p1.x << " " << w.p1.y << " )";
                }
            }
            ofs << " ;\n";
        }
        ofs << "END SPECIALNETS\n\n";
    }

    ofs << "NETS " << sig_nets.size() << " ;\n";
    for (size_t ni : sig_nets) {
        const Net& net = design.nets[ni];
        ofs << "  - " << net.name;
        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& pin = design.pins[pid];
            if (pin.inst_id < design.instances.size()) {
                ofs << " ( " << design.instances[pin.inst_id].name << " " << pin.name << " )";
            } else if (pin.port_id < design.ports.size()) {
                ofs << " ( PIN " << design.ports[pin.port_id].name << " )";
            }
        }
        if (net.use != NetUse::Signal) ofs << " + USE " << net_use_str(net.use);
        if (!wires_by_net[ni].empty()) {
            bool first = true;
            for (size_t wi : wires_by_net[ni]) {
                const WireSegment& w = design.wires[wi];
                ofs << (first ? "\n    + ROUTED " : "\n      NEW ")
                    << layer_name_for(w.layer_idx)
                    << " ( " << w.p0.x << " " << w.p0.y << " ) ( " << w.p1.x << " " << w.p1.y << " )";
                first = false;
            }
            for (size_t vi : vias_by_net[ni]) {
                const ViaInst& v = design.vias[vi];
                ofs << "\n      NEW " << layer_name_for(v.lower_layer_idx)
                    << " ( " << v.pos.x << " " << v.pos.y << " ) via" << (v.lower_layer_idx + 1);
            }
        }
        ofs << " ;\n";
    }
    ofs << "END NETS\n\n";
    ofs << "END DESIGN\n";
    return ofs.good();
}

} // namespace edastudio
