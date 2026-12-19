#include "edastudio/parsers.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <unordered_map>

namespace edastudio {

namespace {

void ensure_parent_dir(const std::string& path) {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
}

std::string csv_escape(const std::string& s) {
    bool quote = false;
    for (char c : s) {
        if (c == ',' || c == '"' || c == '\n' || c == '\r') { quote = true; break; }
    }
    if (!quote) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string xml_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string trim_str(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

// =====================================================================
// GDSII Big-Endian Binary Helpers & IBM System/360 Excess-64 Real Math
// =====================================================================
//
// GDSII 8-byte floating-point format (IBM System/360 Excess-64, base 16):
//   bit 63     : sign S (0 = positive, 1 = negative)
//   bits 62..56: 7-bit exponent E in excess-64 representation (power of 16)
//   bits 55..0 : 56-bit unsigned fraction F = mantissa / 2^56, normalized to [1/16, 1)
//
//   Value = (-1)^S * (F) * 16^(E - 64)
//   Zero  = all 8 bytes 0x00.
//
// Quick sanity verification:
//   0.001 = 0.256 * 16^(-2) => S=0, E=62 (0x3E), F = round(0.256 * 2^56)
//   1e-9  = 0.268435456 * 16^(-7) => S=0, E=57 (0x39), F = round(0.268435456 * 2^56)
//
std::array<uint8_t, 8> double_to_gds_real(double val) {
    std::array<uint8_t, 8> out{};
    if (val == 0.0 || !std::isfinite(val)) return out;

    uint8_t sign = 0;
    if (val < 0.0) {
        sign = 0x80;
        val = -val;
    }
    int exp = 64;
    while (val >= 1.0 && exp < 127) {
        val /= 16.0;
        ++exp;
    }
    while (val < (1.0 / 16.0) && exp > 0) {
        val *= 16.0;
        --exp;
    }
    if (exp <= 0) return out; // underflow to 0

    // Extract 56 mantissa bits safely without IEEE-double overflow
    uint64_t mant = 0;
    double frac = val;
    for (int bit = 55; bit >= 0; --bit) {
        frac *= 2.0;
        if (frac >= 1.0) {
            mant |= (1ULL << bit);
            frac -= 1.0;
        }
    }
    // Round up if remainder >= 0.5
    if (frac >= 0.5) {
        ++mant;
        if (mant >= (1ULL << 56)) {
            mant >>= 4;
            ++exp;
            if (exp > 127) { exp = 127; mant = (1ULL << 56) - 1; }
        }
    }

    out[0] = static_cast<uint8_t>(sign | (exp & 0x7F));
    for (int b = 0; b < 7; ++b) {
        out[1 + b] = static_cast<uint8_t>((mant >> (48 - 8 * b)) & 0xFF);
    }
    return out;
}

double gds_real_to_double(const uint8_t bytes[8]) {
    uint64_t mant = 0;
    for (int b = 0; b < 7; ++b) {
        mant = (mant << 8) | static_cast<uint64_t>(bytes[1 + b]);
    }
    if (mant == 0 && (bytes[0] & 0x7F) == 0) return 0.0;
    const bool neg = (bytes[0] & 0x80) != 0;
    const int exp = static_cast<int>(bytes[0] & 0x7F) - 64;
    // mant / 2^56 * 16^exp = mant * 2^(4*exp - 56)
    const double val = std::ldexp(static_cast<double>(mant), 4 * exp - 56);
    return neg ? -val : val;
}

void write_be16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

void write_be32(std::vector<uint8_t>& buf, int32_t sv) {
    const uint32_t v = static_cast<uint32_t>(sv);
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(v & 0xFF));
}

uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]));
}

int16_t read_be_i16(const uint8_t* p) {
    return static_cast<int16_t>(read_be16(p));
}

void gds_rec_empty(std::vector<uint8_t>& buf, uint8_t rtype) {
    write_be16(buf, 4);
    buf.push_back(rtype);
    buf.push_back(0x00);
}

void gds_rec_i16(std::vector<uint8_t>& buf, uint8_t rtype, const std::vector<int16_t>& vals) {
    write_be16(buf, static_cast<uint16_t>(4 + 2 * vals.size()));
    buf.push_back(rtype);
    buf.push_back(0x02);
    for (int16_t v : vals) write_be16(buf, static_cast<uint16_t>(v));
}

void gds_rec_i32(std::vector<uint8_t>& buf, uint8_t rtype, const std::vector<int32_t>& vals) {
    write_be16(buf, static_cast<uint16_t>(4 + 4 * vals.size()));
    buf.push_back(rtype);
    buf.push_back(0x03);
    for (int32_t v : vals) write_be32(buf, v);
}

void gds_rec_str(std::vector<uint8_t>& buf, uint8_t rtype, const std::string& s) {
    std::string padded = s.empty() ? "EDA" : s;
    if (padded.size() % 2 != 0) padded.push_back('\0');
    write_be16(buf, static_cast<uint16_t>(4 + padded.size()));
    buf.push_back(rtype);
    buf.push_back(0x06);
    buf.insert(buf.end(), padded.begin(), padded.end());
}

void gds_rec_real8(std::vector<uint8_t>& buf, uint8_t rtype, double a, double b) {
    write_be16(buf, 4 + 16);
    buf.push_back(rtype);
    buf.push_back(0x05);
    auto ra = double_to_gds_real(a);
    auto rb = double_to_gds_real(b);
    buf.insert(buf.end(), ra.begin(), ra.end());
    buf.insert(buf.end(), rb.begin(), rb.end());
}

int32_t clamp_i32(DBU v) {
    return static_cast<int32_t>(std::clamp<DBU>(v, std::numeric_limits<int32_t>::min(),
                                                std::numeric_limits<int32_t>::max()));
}

void gds_emit_boundary_rect(std::vector<uint8_t>& buf, int16_t layer, int16_t datatype, const RectI& r) {
    gds_rec_empty(buf, 0x08); // BOUNDARY
    gds_rec_i16(buf, 0x0D, {layer});
    gds_rec_i16(buf, 0x0E, {datatype});
    const int32_t x0 = clamp_i32(r.x0), y0 = clamp_i32(r.y0);
    const int32_t x1 = clamp_i32(r.x1), y1 = clamp_i32(r.y1);
    gds_rec_i32(buf, 0x10, {x0, y0, x1, y0, x1, y1, x0, y1, x0, y0}); // XY closed
    gds_rec_empty(buf, 0x11); // ENDEL
}

void gds_emit_text(std::vector<uint8_t>& buf, int16_t layer, int16_t texttype, PointI pos, const std::string& str) {
    gds_rec_empty(buf, 0x0C); // TEXT
    gds_rec_i16(buf, 0x0D, {layer});
    gds_rec_i16(buf, 0x16, {texttype});
    gds_rec_i32(buf, 0x10, {clamp_i32(pos.x), clamp_i32(pos.y)});
    gds_rec_str(buf, 0x19, str);
    gds_rec_empty(buf, 0x11); // ENDEL
}

std::string sanitize_gds_name(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$') out.push_back(c);
        else out.push_back('_');
    }
    if (out.empty()) out = "TOP";
    if (out.size() > 32) out.resize(32);
    return out;
}

} // namespace

// =====================================================================
// Bookshelf Parser & Writer
// =====================================================================

ParseResult parse_bookshelf(const std::string& aux_path, Design& design) {
    ParseResult res;
    res.format = "bookshelf";
    std::filesystem::path ap(aux_path);
    std::ifstream afs(ap);
    if (!afs) {
        res.ok = false;
        res.errors = 1;
        res.messages.push_back("Failed to open Bookshelf .aux file: " + aux_path);
        return res;
    }
    const auto base_dir = ap.parent_path();
    std::string line, nodes_f, nets_f, pl_f, scl_f;
    while (std::getline(afs, line)) {
        line = trim_str(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t colon = line.find(':');
        if (colon != std::string::npos) line = line.substr(colon + 1);
        std::istringstream iss(line);
        std::string tok;
        while (iss >> tok) {
            const auto ext = std::filesystem::path(tok).extension().string();
            if (ext == ".nodes") nodes_f = tok;
            else if (ext == ".nets") nets_f = tok;
            else if (ext == ".pl") pl_f = tok;
            else if (ext == ".scl") scl_f = tok;
        }
    }
    design.name = ap.stem().string();
    design.top_module = design.name;

    // Inspect .scl first to determine if classic small-integer grid scaling is needed
    struct RawRow { DBU coord = 0, h = 1400, sw = 190, x0 = 0; int ns = 0; Orient ori = Orient::N; };
    std::vector<RawRow> raw_rows;
    if (!scl_f.empty()) {
        std::ifstream sfs(base_dir / scl_f);
        RawRow cur;
        bool in_row = false;
        while (std::getline(sfs, line)) {
            line = trim_str(line);
            if (line.empty() || line[0] == '#') continue;
            std::istringstream iss(line);
            std::string kw;
            iss >> kw;
            if (kw == "CoreRow") { cur = RawRow{}; in_row = true; }
            else if (in_row && kw == "Coordinate") { std::string c; iss >> c >> cur.coord; }
            else if (in_row && kw == "Height") { std::string c; iss >> c >> cur.h; }
            else if (in_row && kw == "Sitewidth") { std::string c; iss >> c >> cur.sw; }
            else if (in_row && kw == "Sitespacing") {
                std::string c; DBU sp = 0; iss >> c >> sp;
                if (sp > 0) cur.sw = sp;
            } else if (in_row && kw == "Siteorient") {
                std::string c, o; iss >> c >> o;
                cur.ori = str_to_orient(o);
            } else if (in_row && kw == "SubrowOrigin") {
                std::string c, ns_kw, c2;
                iss >> c >> cur.x0 >> ns_kw >> c2 >> cur.ns;
            } else if (in_row && kw == "End") {
                raw_rows.push_back(cur);
                in_row = false;
            }
        }
    }

    // Roundtrip-preserving scale: keep 1:1 if row heights are already DBU-sized (>= 200)
    DBU scale = 1;
    if (!raw_rows.empty() && raw_rows[0].h > 0 && raw_rows[0].h < 200) {
        scale = std::max<DBU>(1, 1400 / raw_rows[0].h);
    }

    for (size_t i = 0; i < raw_rows.size(); ++i) {
        const auto& rr = raw_rows[i];
        design.add_row("row_" + std::to_string(i), rr.x0 * scale, rr.coord * scale,
                       std::max<DBU>(1, rr.sw * scale), std::max<DBU>(1, rr.h * scale),
                       rr.ns, rr.ori);
    }

    const DBU row_h = raw_rows.empty() ? 1400 : (raw_rows[0].h * scale);

    // .nodes
    std::unordered_map<std::string, ObjId> term_port_map;
    std::unordered_map<std::string, bool> node_is_term_ni;
    if (!nodes_f.empty()) {
        std::ifstream nfs(base_dir / nodes_f);
        if (!nfs) {
            res.ok = false; ++res.errors;
            res.messages.push_back("Failed to open .nodes: " + nodes_f);
            return res;
        }
        while (std::getline(nfs, line)) {
            line = trim_str(line);
            if (line.empty() || line[0] == '#' || line.rfind("UCLA", 0) == 0 ||
                line.rfind("NumNodes", 0) == 0 || line.rfind("NumTerminals", 0) == 0) {
                continue;
            }
            std::istringstream iss(line);
            std::string name, flag;
            double wd = 0, hd = 0;
            if (!(iss >> name >> wd >> hd)) continue;
            iss >> flag;
            const DBU w = std::max<DBU>(1, static_cast<DBU>(std::llround(wd * scale)));
            const DBU h = std::max<DBU>(1, static_cast<DBU>(std::llround(hd * scale)));
            const bool is_term = (flag == "terminal" || flag == "terminal_NI");
            if (flag == "terminal_NI") node_is_term_ni[name] = true;

            const std::string cname = (is_term ? "BS_MACRO_" : "BS_CELL_") +
                                      std::to_string(w) + "x" + std::to_string(h);
            if (design.lib.find_cell(cname) == INVALID_ID) {
                Cell c;
                c.name = cname;
                c.width = w;
                c.height = h;
                c.area_um2 = design.tech.dbu_to_um(w) * design.tech.dbu_to_um(h);
                c.cell_class = (is_term || h > row_h * 3 / 2) ? CellClass::Macro : CellClass::StdCell;
                design.lib.add_cell(std::move(c));
            }
            const ObjId iid = design.add_instance(name, cname);
            design.instances[iid].status = is_term ? PlaceStatus::Fixed : PlaceStatus::Unplaced;
            if (is_term) design.instances[iid].is_macro = true;
        }
    }

    // .pl
    if (!pl_f.empty()) {
        std::ifstream pfs(base_dir / pl_f);
        while (std::getline(pfs, line)) {
            line = trim_str(line);
            if (line.empty() || line[0] == '#' || line.rfind("UCLA", 0) == 0) continue;
            std::istringstream iss(line);
            std::string name, colon, ori_s, fixed_s;
            double xd = 0, yd = 0;
            if (!(iss >> name >> xd >> yd)) continue;
            iss >> colon >> ori_s >> fixed_s;
            const ObjId iid = design.find_inst(name);
            if (iid == INVALID_ID) continue;
            Instance& inst = design.instances[iid];
            inst.x = static_cast<DBU>(std::llround(xd * scale));
            inst.y = static_cast<DBU>(std::llround(yd * scale));
            inst.orient = str_to_orient(ori_s);
            if (fixed_s.find("FIXED") != std::string::npos) {
                inst.status = PlaceStatus::Fixed;
            } else {
                inst.status = PlaceStatus::Placed;
            }
        }
    }

    // .nets
    if (!nets_f.empty()) {
        std::ifstream nfs(base_dir / nets_f);
        size_t net_idx = 0;
        while (std::getline(nfs, line)) {
            line = trim_str(line);
            if (line.empty() || line[0] == '#' || line.rfind("UCLA", 0) == 0 ||
                line.rfind("NumNets", 0) == 0 || line.rfind("NumPins", 0) == 0) {
                continue;
            }
            if (line.rfind("NetDegree", 0) == 0) {
                std::istringstream iss(line);
                std::string kw, colon, nname;
                int deg = 0;
                iss >> kw >> colon >> deg >> nname;
                if (nname.empty()) nname = "n" + std::to_string(net_idx);
                ++net_idx;
                const ObjId nid = design.add_net(nname, NetUse::Signal);
                int read_pins = 0;
                while (read_pins < deg && std::getline(nfs, line)) {
                    line = trim_str(line);
                    if (line.empty() || line[0] == '#') continue;
                    std::istringstream piss(line);
                    std::string node_name, dir_s, c2;
                    double ox = 0.0, oy = 0.0;
                    if (!(piss >> node_name >> dir_s)) continue;
                    const bool has_off = (piss >> c2 >> ox >> oy) && (c2 == ":");
                    PinDir pdir = PinDir::Input;
                    if (dir_s == "O") pdir = PinDir::Output;
                    else if (dir_s == "B") pdir = PinDir::InOut;
                    const ObjId iid = design.find_inst(node_name);
                    if (iid != INVALID_ID) {
                        const Instance& inst = design.instances[iid];
                        PointI off{inst.width / 2, inst.height / 2};
                        if (has_off) {
                            off.x = std::clamp<DBU>(inst.width / 2 + static_cast<DBU>(std::llround(ox * scale)), 0, inst.width);
                            off.y = std::clamp<DBU>(inst.height / 2 + static_cast<DBU>(std::llround(oy * scale)), 0, inst.height);
                        }
                        design.add_pin_to_inst(iid, "P" + std::to_string(inst.pin_ids.size()), pdir, nid, off);
                    }
                    ++read_pins;
                }
            }
        }
    }

    if (!design.rows.empty()) {
        RectI core = design.rows[0].bbox();
        for (size_t i = 1; i < design.rows.size(); ++i) core.unite(design.rows[i].bbox());
        design.core_area = core;
        RectI die = core;
        die.expand(std::max<DBU>(row_h * 2, 2000));
        for (const auto& inst : design.instances) {
            if (inst.status != PlaceStatus::Unplaced) die.unite(inst.bbox());
        }
        design.die_area = die;
    }

    (void)term_port_map;
    design.tech.ensure_default_layers();
    design.rebuild_maps();
    res.messages.push_back("Parsed Bookshelf '" + aux_path + "': " +
                           std::to_string(design.instances.size()) + " nodes, " +
                           std::to_string(design.nets.size()) + " nets, " +
                           std::to_string(design.rows.size()) + " rows.");
    return res;
}

bool write_bookshelf(const std::string& out_dir, const std::string& base_name, const Design& design) {
    std::error_code ec;
    std::filesystem::path dir(out_dir);
    std::filesystem::create_directories(dir, ec);
    const std::string b = base_name.empty() ? (design.name.empty() ? "design" : design.name) : base_name;

    {
        std::ofstream aux(dir / (b + ".aux"), std::ios::binary | std::ios::trunc);
        if (!aux) return false;
        aux << "RowBasedPlacement : " << b << ".nodes " << b << ".nets "
            << b << ".pl " << b << ".scl\n";
    }
    {
        std::ofstream nodes(dir / (b + ".nodes"), std::ios::binary | std::ios::trunc);
        if (!nodes) return false;
        size_t n_terms = 0;
        for (const auto& inst : design.instances) if (inst.is_fixed()) ++n_terms;
        nodes << "UCLA nodes 1.0\n";
        nodes << "NumNodes : " << design.instances.size() << "\n";
        nodes << "NumTerminals : " << n_terms << "\n\n";
        for (const auto& inst : design.instances) {
            nodes << inst.name << "\t" << inst.width << "\t" << inst.height;
            if (inst.is_fixed()) nodes << "\tterminal";
            nodes << "\n";
        }
    }
    {
        std::ofstream pl(dir / (b + ".pl"), std::ios::binary | std::ios::trunc);
        if (!pl) return false;
        pl << "UCLA pl 1.0\n\n";
        for (const auto& inst : design.instances) {
            pl << inst.name << "\t" << inst.x << "\t" << inst.y
               << "\t: " << orient_to_str(inst.orient);
            if (inst.is_fixed()) pl << " /FIXED";
            pl << "\n";
        }
    }
    {
        std::ofstream nets(dir / (b + ".nets"), std::ios::binary | std::ios::trunc);
        if (!nets) return false;
        size_t total_pins = 0;
        size_t num_nets = 0;
        for (const auto& n : design.nets) {
            size_t np = 0;
            for (ObjId pid : n.pin_ids) {
                if (pid < design.pins.size() && design.pins[pid].inst_id < design.instances.size()) ++np;
            }
            if (np > 0) { ++num_nets; total_pins += np; }
        }
        nets << "UCLA nets 1.0\n";
        nets << "NumNets : " << num_nets << "\n";
        nets << "NumPins : " << total_pins << "\n\n";
        for (const auto& n : design.nets) {
            std::vector<ObjId> inst_pins;
            for (ObjId pid : n.pin_ids) {
                if (pid < design.pins.size() && design.pins[pid].inst_id < design.instances.size()) {
                    inst_pins.push_back(pid);
                }
            }
            if (inst_pins.empty()) continue;
            nets << "NetDegree : " << inst_pins.size() << " " << n.name << "\n";
            for (ObjId pid : inst_pins) {
                const Pin& p = design.pins[pid];
                const Instance& inst = design.instances[p.inst_id];
                const char* ds = (p.dir == PinDir::Output) ? "O" :
                                 (p.dir == PinDir::InOut ? "B" : "I");
                const DBU dx = p.offset.x - inst.width / 2;
                const DBU dy = p.offset.y - inst.height / 2;
                nets << "\t" << inst.name << "\t" << ds << " : " << dx << " " << dy << "\n";
            }
        }
    }
    {
        std::ofstream scl(dir / (b + ".scl"), std::ios::binary | std::ios::trunc);
        if (!scl) return false;
        scl << "UCLA scl 1.0\n";
        scl << "NumRows : " << design.rows.size() << "\n\n";
        for (const auto& r : design.rows) {
            scl << "CoreRow Horizontal\n"
                << "  Coordinate   : " << r.y0 << "\n"
                << "  Height       : " << r.site_height << "\n"
                << "  Sitewidth    : " << r.site_width << "\n"
                << "  Sitespacing  : " << r.site_width << "\n"
                << "  Siteorient   : " << orient_to_str(r.orient) << "\n"
                << "  Sitesymmetry : Y\n"
                << "  SubrowOrigin : " << r.x0 << " NumSites : " << r.num_sites << "\n"
                << "End\n";
        }
    }
    return true;
}

// =====================================================================
// CSV Writers
// =====================================================================

bool write_instances_csv(const std::string& path, const Design& design) {
    ensure_parent_dir(path);
    std::ofstream ofs(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs << "id,name,module_path,cell_name,x_dbu,y_dbu,x_um,y_um,width_um,height_um,orient,status,is_macro,num_pins\n";
    ofs << std::fixed << std::setprecision(4);
    for (const auto& inst : design.instances) {
        const char* st = (inst.status == PlaceStatus::Unplaced) ? "UNPLACED" :
                         (inst.status == PlaceStatus::Fixed ? "FIXED" :
                          (inst.status == PlaceStatus::Locked ? "LOCKED" : "PLACED"));
        ofs << inst.id << ","
            << csv_escape(inst.name) << ","
            << csv_escape(inst.module_path) << ","
            << csv_escape(inst.cell_name) << ","
            << inst.x << "," << inst.y << ","
            << design.tech.dbu_to_um(inst.x) << ","
            << design.tech.dbu_to_um(inst.y) << ","
            << design.tech.dbu_to_um(inst.width) << ","
            << design.tech.dbu_to_um(inst.height) << ","
            << orient_to_str(inst.orient) << ","
            << st << ","
            << (inst.is_macro ? 1 : 0) << ","
            << inst.pin_ids.size() << "\n";
    }
    return ofs.good();
}

bool write_nets_csv(const std::string& path, const Design& design) {
    ensure_parent_dir(path);
    std::ofstream ofs(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs << "id,name,use,num_pins,weight,hpwl_um,is_routed,routed_wl_um,num_vias\n";
    ofs << std::fixed << std::setprecision(4);
    for (const auto& n : design.nets) {
        const char* use_s = "SIGNAL";
        if (n.use == NetUse::Clock) use_s = "CLOCK";
        else if (n.use == NetUse::Power) use_s = "POWER";
        else if (n.use == NetUse::Ground) use_s = "GROUND";
        else if (n.use == NetUse::Reset) use_s = "RESET";
        ofs << n.id << ","
            << csv_escape(n.name) << ","
            << use_s << ","
            << n.pin_ids.size() << ","
            << n.weight << ","
            << design.tech.dbu_to_um(design.compute_net_hpwl(n.id)) << ","
            << (n.is_routed ? 1 : 0) << ","
            << design.tech.dbu_to_um(n.routed_wl) << ","
            << n.num_vias << "\n";
    }
    return ofs.good();
}

// =====================================================================
// SVG Precision Dark Vector Layout Writer
// =====================================================================

bool write_svg(const std::string& path, const Design& design, int width_px, int height_px,
               bool draw_nets, bool draw_wires, bool draw_labels) {
    ensure_parent_dir(path);
    std::ofstream ofs(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!ofs) return false;

    width_px = std::max(320, width_px);
    height_px = std::max(240, height_px);
    const double pad_l = 48.0, pad_r = 48.0, pad_t = 68.0, pad_b = 58.0;

    RectI view = design.die_area;
    if (view.empty()) view = design.core_area;
    for (const auto& inst : design.instances) {
        if (inst.status != PlaceStatus::Unplaced) view.unite(inst.bbox());
    }
    if (view.empty()) view = {0, 0, 100000, 100000};

    const double vw = static_cast<double>(std::max<DBU>(1, view.width()));
    const double vh = static_cast<double>(std::max<DBU>(1, view.height()));
    const double avail_w = width_px - pad_l - pad_r;
    const double avail_h = height_px - pad_t - pad_b;
    const double scale = std::min(avail_w / vw, avail_h / vh);
    const double off_x = pad_l + (avail_w - vw * scale) * 0.5;
    const double off_y = pad_t + (avail_h - vh * scale) * 0.5;

    auto sx = [&](DBU x) { return off_x + (static_cast<double>(x - view.x0) * scale); };
    auto sy = [&](DBU y) { return off_y + (static_cast<double>(view.y1 - y) * scale); };

    ofs << std::fixed << std::setprecision(2);
    ofs << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << width_px
        << "\" height=\"" << height_px << "\" viewBox=\"0 0 " << width_px << " " << height_px << "\">\n";
    ofs << "<defs>\n"
        << "  <style>\n"
        << "    text { font-family: 'SF Pro Display', 'Segoe UI', Inter, sans-serif; }\n"
        << "  </style>\n"
        << "</defs>\n";
    ofs << "<rect width=\"" << width_px << "\" height=\"" << height_px << "\" fill=\"#0B0F17\"/>\n";

    // Title bar
    ofs << "<text x=\"" << pad_l << "\" y=\"32\" fill=\"#F1F5F9\" font-size=\"18\" font-weight=\"600\">"
        << xml_escape(design.name.empty() ? "EDA STUDIO Layout" : design.name) << "</text>\n";
    ofs << "<text x=\"" << pad_l << "\" y=\"52\" fill=\"#94A3B8\" font-size=\"11\">"
        << design.instances.size() << " insts  |  "
        << design.nets.size() << " nets  |  "
        << design.ports.size() << " IO  |  "
        << std::setprecision(1) << (design.utilization() * 100.0) << "% util  |  HPWL "
        << design.tech.dbu_to_um(design.compute_hpwl(false)) << " um</text>\n"
        << std::setprecision(2);

    // Die & core frames
    ofs << "<rect x=\"" << sx(design.die_area.x0) << "\" y=\"" << sy(design.die_area.y1)
        << "\" width=\"" << (design.die_area.width() * scale)
        << "\" height=\"" << (design.die_area.height() * scale)
        << "\" fill=\"#0E1420\" stroke=\"#334155\" stroke-width=\"1.5\" rx=\"2\"/>\n";

    // Rows
    for (size_t i = 0; i < design.rows.size(); ++i) {
        const RectI rb = design.rows[i].bbox();
        ofs << "<rect x=\"" << sx(rb.x0) << "\" y=\"" << sy(rb.y1)
            << "\" width=\"" << (rb.width() * scale)
            << "\" height=\"" << (rb.height() * scale)
            << "\" fill=\"" << ((i & 1) ? "#111A2B" : "#0F1624")
            << "\" stroke=\"#1E293B\" stroke-width=\"0.35\"/>\n";
    }

    // Core outline
    ofs << "<rect x=\"" << sx(design.core_area.x0) << "\" y=\"" << sy(design.core_area.y1)
        << "\" width=\"" << (design.core_area.width() * scale)
        << "\" height=\"" << (design.core_area.height() * scale)
        << "\" fill=\"none\" stroke=\"#475569\" stroke-width=\"1.0\" stroke-dasharray=\"5,4\"/>\n";

    // Blockages
    for (const auto& b : design.blockages) {
        const char* fill = (b.type == BlockageType::Routing) ? "rgba(245,158,11,0.18)" : "rgba(239,68,68,0.16)";
        const char* stroke = (b.type == BlockageType::Routing) ? "#F59E0B" : "#EF4444";
        ofs << "<rect x=\"" << sx(b.rect.x0) << "\" y=\"" << sy(b.rect.y1)
            << "\" width=\"" << (b.rect.width() * scale)
            << "\" height=\"" << (b.rect.height() * scale)
            << "\" fill=\"" << fill << "\" stroke=\"" << stroke << "\" stroke-width=\"0.8\"/>\n";
    }

    // Optional ratnest
    if (draw_nets) {
        size_t drawn = 0;
        ofs << "<g stroke=\"#38BDF8\" stroke-opacity=\"0.18\" stroke-width=\"0.6\">\n";
        for (const auto& net : design.nets) {
            if (drawn > 8000) break;
            if (net.use == NetUse::Power || net.use == NetUse::Ground || net.pin_ids.size() < 2) continue;
            if (net.pin_ids.size() > 64) continue;
            const PointI p0 = design.pin_location(net.pin_ids[0]);
            for (size_t k = 1; k < net.pin_ids.size(); ++k) {
                const PointI pk = design.pin_location(net.pin_ids[k]);
                ofs << "<line x1=\"" << sx(p0.x) << "\" y1=\"" << sy(p0.y)
                    << "\" x2=\"" << sx(pk.x) << "\" y2=\"" << sy(pk.y) << "\"/>\n";
                ++drawn;
            }
        }
        ofs << "</g>\n";
    }

    // Standard cells (drawn first), then macros on top
    for (const auto& inst : design.instances) {
        if (inst.is_macro || inst.status == PlaceStatus::Unplaced) continue;
        const RectI b = inst.bbox();
        const char* fill = "#1D4ED8";
        const char* stroke = "#3B82F6";
        double fop = 0.55;
        if (inst.cell_id < design.lib.cells.size()) {
            const CellClass cc = design.lib.cells[inst.cell_id].cell_class;
            if (cc == CellClass::Sequential) { fill = "#7C3AED"; stroke = "#A78BFA"; fop = 0.68; }
            else if (cc == CellClass::Buffer || cc == CellClass::Inverter) { fill = "#059669"; stroke = "#34D399"; fop = 0.62; }
            else if (cc == CellClass::Filler || cc == CellClass::Tap) { fill = "#1E293B"; stroke = "#334155"; fop = 0.4; }
        }
        ofs << "<rect x=\"" << sx(b.x0) << "\" y=\"" << sy(b.y1)
            << "\" width=\"" << std::max(0.6, b.width() * scale)
            << "\" height=\"" << std::max(0.6, b.height() * scale)
            << "\" fill=\"" << fill << "\" fill-opacity=\"" << fop
            << "\" stroke=\"" << stroke << "\" stroke-width=\"0.4\"/>\n";
    }

    for (const auto& inst : design.instances) {
        if (!inst.is_macro || inst.status == PlaceStatus::Unplaced) continue;
        const RectI b = inst.bbox();
        if (inst.halo_x > 0 || inst.halo_y > 0) {
            const RectI bh = inst.bbox_with_halo();
            ofs << "<rect x=\"" << sx(bh.x0) << "\" y=\"" << sy(bh.y1)
                << "\" width=\"" << (bh.width() * scale)
                << "\" height=\"" << (bh.height() * scale)
                << "\" fill=\"none\" stroke=\"#6366F1\" stroke-opacity=\"0.45\" stroke-dasharray=\"3,2\" stroke-width=\"0.8\"/>\n";
        }
        ofs << "<rect x=\"" << sx(b.x0) << "\" y=\"" << sy(b.y1)
            << "\" width=\"" << std::max(1.5, b.width() * scale)
            << "\" height=\"" << std::max(1.5, b.height() * scale)
            << "\" fill=\"#1E293B\" stroke=\"#818CF8\" stroke-width=\"1.4\" rx=\"1.5\"/>\n";
        if (draw_labels) {
            ofs << "<text x=\"" << sx(b.cx()) << "\" y=\"" << sy(b.cy())
                << "\" fill=\"#E2E8F0\" font-size=\"9\" text-anchor=\"middle\" dominant-baseline=\"middle\">"
                << xml_escape(inst.name) << "</text>\n";
        }
    }

    // Routed wires & vias
    static constexpr const char* layer_colors[6] = {
        "#22D3EE", "#38BDF8", "#60A5FA", "#A78BFA", "#F472B6", "#FBBF24"
    };
    if (draw_wires && !design.wires.empty()) {
        ofs << "<g stroke-linecap=\"round\">\n";
        for (const auto& w : design.wires) {
            const int lidx = std::max(0, w.layer_idx) % 6;
            const double sw = std::max(w.is_special ? 1.6 : 0.9, w.width * scale);
            ofs << "<line x1=\"" << sx(w.p0.x) << "\" y1=\"" << sy(w.p0.y)
                << "\" x2=\"" << sx(w.p1.x) << "\" y2=\"" << sy(w.p1.y)
                << "\" stroke=\"" << layer_colors[lidx]
                << "\" stroke-opacity=\"" << (w.is_special ? 0.92 : 0.72)
                << "\" stroke-width=\"" << sw << "\"/>\n";
        }
        ofs << "</g>\n";
        for (const auto& v : design.vias) {
            const double s = std::max(1.4, (v.cut_size + 2 * v.enclosure) * scale);
            ofs << "<rect x=\"" << (sx(v.pos.x) - s * 0.5) << "\" y=\"" << (sy(v.pos.y) - s * 0.5)
                << "\" width=\"" << s << "\" height=\"" << s
                << "\" fill=\"#F8FAFC\" fill-opacity=\"0.82\"/>\n";
        }
    }

    // IO ports
    for (const auto& port : design.ports) {
        if (!port.placed) continue;
        const char* col = (port.dir == PinDir::Output) ? "#F59E0B" :
                          (port.dir == PinDir::InOut ? "#10B981" : "#38BDF8");
        ofs << "<rect x=\"" << (sx(port.x) - 2.5) << "\" y=\"" << (sy(port.y) - 2.5)
            << "\" width=\"5\" height=\"5\" fill=\"" << col << "\" stroke=\"#0B0F17\" stroke-width=\"0.6\"/>\n";
    }

    // Optional stdcell labels (only when design is compact so output remains readable)
    if (draw_labels && design.instances.size() <= 120) {
        for (const auto& inst : design.instances) {
            if (inst.is_macro || inst.status == PlaceStatus::Unplaced) continue;
            const RectI b = inst.bbox();
            if (b.width() * scale < 26.0 || b.height() * scale < 10.0) continue;
            ofs << "<text x=\"" << sx(b.cx()) << "\" y=\"" << sy(b.cy())
                << "\" fill=\"#E2E8F0\" font-size=\"7\" text-anchor=\"middle\" dominant-baseline=\"middle\">"
                << xml_escape(inst.name) << "</text>\n";
        }
    }

    // Legend bar
    const double ly = height_px - 26.0;
    struct Leg { const char* col; const char* lbl; };
    constexpr Leg legs[] = {
        {"#3B82F6", "Comb"}, {"#A78BFA", "Seq/FF"}, {"#34D399", "Buf/Inv"},
        {"#818CF8", "Macro"}, {"#22D3EE", "M1"}, {"#38BDF8", "M2"},
        {"#60A5FA", "M3"}, {"#F472B6", "M5"}, {"#FBBF24", "M6"}
    };
    double lx = pad_l;
    for (const auto& lg : legs) {
        ofs << "<rect x=\"" << lx << "\" y=\"" << (ly - 7) << "\" width=\"10\" height=\"10\" rx=\"1.5\" fill=\"" << lg.col << "\"/>\n";
        ofs << "<text x=\"" << (lx + 14) << "\" y=\"" << (ly + 1) << "\" fill=\"#94A3B8\" font-size=\"10\">" << lg.lbl << "</text>\n";
        lx += 72.0;
    }

    ofs << "</svg>\n";
    return ofs.good();
}

// =====================================================================
// Autonomous Binary GDSII Writer & Record-Level Inspector
// =====================================================================

bool write_gdsii(const std::string& path, const Design& design) {
    ensure_parent_dir(path);
    std::vector<uint8_t> buf;
    buf.reserve(4096 + design.instances.size() * 64 + design.wires.size() * 64);

    const std::string lib_name = sanitize_gds_name(design.name.empty() ? "EDA_STUDIO_LIB" : design.name);
    const std::string top_name = sanitize_gds_name(design.top_module.empty() ? lib_name : design.top_module);

    const std::vector<int16_t> ts = {126, 1, 1, 0, 0, 0, 126, 1, 1, 0, 0, 0};

    // GDSII stream header
    gds_rec_i16(buf, 0x00, {600});            // HEADER v6.0
    gds_rec_i16(buf, 0x01, ts);               // BGNLIB
    gds_rec_str(buf, 0x02, lib_name);         // LIBNAME

    const double user_unit = 1.0 / static_cast<double>(std::max<DBU>(1, design.tech.dbu_per_micron));
    const double db_unit_m = user_unit * 1e-6; // e.g. 1000 DBU/um -> 1e-9 m (1 nm)
    gds_rec_real8(buf, 0x03, user_unit, db_unit_m); // UNITS

    gds_rec_i16(buf, 0x05, ts);               // BGNSTR
    gds_rec_str(buf, 0x06, top_name);         // STRNAME

    // Layer convention:
    //   235/0: Die boundary
    //   100/0: Comb stdcell placement, 100/1: Seq, 100/2: Buf/Inv
    //   101/0: Macro bbox
    //   102/0: Blockage
    //   11+l / 0: Metal routing (M1=11, M2=12, ...)
    //   11+l / 1: IO Port shape + TEXT
    //   51+l / 0: Via cuts
    if (design.die_area.valid() && !design.die_area.empty()) {
        gds_emit_boundary_rect(buf, 235, 0, design.die_area);
    }

    for (const auto& blk : design.blockages) {
        if (!blk.rect.empty()) {
            gds_emit_boundary_rect(buf, 102, 0, blk.rect);
        }
    }

    for (const auto& inst : design.instances) {
        if (inst.status == PlaceStatus::Unplaced) continue;
        const RectI b = inst.bbox();
        if (b.empty()) continue;
        int16_t lay = 100;
        int16_t dt = 0;
        if (inst.is_macro) {
            lay = 101;
        } else if (inst.cell_id < design.lib.cells.size()) {
            const CellClass cc = design.lib.cells[inst.cell_id].cell_class;
            if (cc == CellClass::Sequential) dt = 1;
            else if (cc == CellClass::Buffer || cc == CellClass::Inverter) dt = 2;
        }
        gds_emit_boundary_rect(buf, lay, dt, b);
        if (inst.is_macro || design.instances.size() <= 1000) {
            gds_emit_text(buf, lay, 1, b.cx() == 0 && b.cy() == 0 ? PointI{b.x0, b.y0} : PointI{b.cx(), b.cy()}, inst.name);
        }
    }

    for (const auto& w : design.wires) {
        const int16_t lay = static_cast<int16_t>(11 + std::max(0, w.layer_idx));
        const int16_t dt = w.is_special ? 2 : 0;
        gds_rec_empty(buf, 0x09); // PATH
        gds_rec_i16(buf, 0x0D, {lay});
        gds_rec_i16(buf, 0x0E, {dt});
        gds_rec_i32(buf, 0x0F, {clamp_i32(std::max<DBU>(1, w.width))}); // WIDTH
        gds_rec_i32(buf, 0x10, {clamp_i32(w.p0.x), clamp_i32(w.p0.y),
                                clamp_i32(w.p1.x), clamp_i32(w.p1.y)}); // XY
        gds_rec_empty(buf, 0x11); // ENDEL
    }

    for (const auto& v : design.vias) {
        const int16_t lay = static_cast<int16_t>(51 + std::max(0, v.lower_layer_idx));
        gds_emit_boundary_rect(buf, lay, 0, v.cut_bbox());
    }

    for (const auto& port : design.ports) {
        if (!port.placed) continue;
        const int16_t lay = static_cast<int16_t>(11 + std::max(0, port.layer_idx));
        const DBU hw = std::max<DBU>(35, port.width / 2);
        const DBU hh = std::max<DBU>(35, port.height / 2);
        gds_emit_boundary_rect(buf, lay, 1, RectI{port.x - hw, port.y - hh, port.x + hw, port.y + hh});
        gds_emit_text(buf, lay, 0, PointI{port.x, port.y}, port.name);
    }

    gds_rec_empty(buf, 0x07); // ENDSTR
    gds_rec_empty(buf, 0x04); // ENDLIB

    std::ofstream ofs(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    return ofs.good();
}

GDSStats inspect_gdsii(const std::string& path) {
    GDSStats st;
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    if (!ifs) {
        st.error = "Failed to open GDSII file: " + path;
        return st;
    }
    ifs.seekg(0, std::ios::end);
    const std::streamoff fsz = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    if (fsz < 4) {
        st.error = "GDSII file too small.";
        return st;
    }
    std::vector<uint8_t> data(static_cast<size_t>(fsz));
    if (!ifs.read(reinterpret_cast<char*>(data.data()), fsz)) {
        st.error = "Failed to read GDSII bytes.";
        return st;
    }

    std::set<int16_t> layers;
    size_t pos = 0;
    bool saw_endlib = false;
    while (pos + 4 <= data.size()) {
        const uint16_t rlen = read_be16(&data[pos]);
        const uint8_t rtype = data[pos + 2];
        const uint8_t dtype = data[pos + 3];
        if (rlen < 4 || (rlen % 2) != 0 || pos + rlen > data.size()) {
            st.error = "Corrupt GDSII record at byte offset " + std::to_string(pos);
            st.ok = false;
            return st;
        }
        const uint8_t* payload = &data[pos + 4];
        const size_t plen = static_cast<size_t>(rlen - 4);

        switch (rtype) {
            case 0x02: // LIBNAME
                if (dtype == 0x06) {
                    std::string s(reinterpret_cast<const char*>(payload), plen);
                    while (!s.empty() && s.back() == '\0') s.pop_back();
                    st.lib_name = std::move(s);
                }
                break;
            case 0x03: // UNITS
                if (dtype == 0x05 && plen >= 16) {
                    st.user_unit = gds_real_to_double(payload);
                    st.db_unit_m = gds_real_to_double(payload + 8);
                }
                break;
            case 0x04: saw_endlib = true; break;
            case 0x05: ++st.structures; break;
            case 0x08: ++st.boundaries; break;
            case 0x09: ++st.paths; break;
            case 0x0A: ++st.srefs; break;
            case 0x0C: ++st.texts; break;
            case 0x0D: // LAYER
                if (dtype == 0x02 && plen >= 2) layers.insert(read_be_i16(payload));
                break;
            default: break;
        }

        pos += rlen;
        if (saw_endlib) break;
    }

    st.layers_seen.assign(layers.begin(), layers.end());
    st.ok = saw_endlib;
    if (!saw_endlib) st.error = "Missing ENDLIB record.";
    return st;
}

} // namespace edastudio
