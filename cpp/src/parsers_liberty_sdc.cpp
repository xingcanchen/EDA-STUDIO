#include "edastudio/parsers.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace edastudio {

namespace {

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

std::string to_lower_sv(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim_sv(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return sv;
}

// Fast zero-allocation scanner for Liberty files (handles 6.7 MB Nangate45 .lib rapidly).
class LibScanner {
public:
    explicit LibScanner(const std::string& buf) : p_(buf.data()), end_(buf.data() + buf.size()) {}

    void skip_ws_and_comments() {
        while (p_ < end_) {
            const char c = *p_;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\\') {
                ++p_;
                continue;
            }
            if (c == '/' && p_ + 1 < end_) {
                if (p_[1] == '*') {
                    p_ += 2;
                    while (p_ + 1 < end_ && !(p_[0] == '*' && p_[1] == '/')) ++p_;
                    p_ = (p_ + 1 < end_) ? p_ + 2 : end_;
                    continue;
                }
                if (p_[1] == '/') {
                    p_ += 2;
                    while (p_ < end_ && *p_ != '\n') ++p_;
                    continue;
                }
            }
            break;
        }
    }

    bool eof() {
        skip_ws_and_comments();
        return p_ >= end_;
    }

    char peek() {
        skip_ws_and_comments();
        return p_ < end_ ? *p_ : '\0';
    }

    char get() {
        skip_ws_and_comments();
        return p_ < end_ ? *p_++ : '\0';
    }

    std::string_view read_ident() {
        skip_ws_and_comments();
        if (p_ >= end_) return {};
        if (*p_ == '"') {
            ++p_;
            const char* s = p_;
            while (p_ < end_ && *p_ != '"') ++p_;
            std::string_view sv(s, static_cast<size_t>(p_ - s));
            if (p_ < end_) ++p_;
            return sv;
        }
        const char* s = p_;
        while (p_ < end_) {
            const char c = *p_;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
                c == '(' || c == ')' || c == '{' || c == '}' ||
                c == ':' || c == ';' || c == ',' || c == '\\') {
                break;
            }
            ++p_;
        }
        return std::string_view(s, static_cast<size_t>(p_ - s));
    }

    // Reads content inside "( ... )" without allocating if not needed; returns raw span.
    std::string_view read_paren_raw() {
        skip_ws_and_comments();
        if (p_ >= end_ || *p_ != '(') return {};
        ++p_;
        const char* s = p_;
        int depth = 1;
        while (p_ < end_ && depth > 0) {
            const char c = *p_;
            if (c == '"') {
                ++p_;
                while (p_ < end_ && *p_ != '"') ++p_;
                if (p_ < end_) ++p_;
                continue;
            }
            if (c == '/' && p_ + 1 < end_ && p_[1] == '*') {
                p_ += 2;
                while (p_ + 1 < end_ && !(p_[0] == '*' && p_[1] == '/')) ++p_;
                p_ = (p_ + 1 < end_) ? p_ + 2 : end_;
                continue;
            }
            if (c == '(') ++depth;
            else if (c == ')') {
                --depth;
                if (depth == 0) {
                    std::string_view sv(s, static_cast<size_t>(p_ - s));
                    ++p_;
                    return sv;
                }
            }
            ++p_;
        }
        return std::string_view(s, static_cast<size_t>(p_ - s));
    }

    // Reads simple attribute value up to ';' or '}' (not consuming '}').
    std::string_view read_attr_value() {
        skip_ws_and_comments();
        const char* s = p_;
        while (p_ < end_) {
            const char c = *p_;
            if (c == ';') {
                std::string_view sv(s, static_cast<size_t>(p_ - s));
                ++p_;
                return trim_sv(sv);
            }
            if (c == '}') {
                return trim_sv(std::string_view(s, static_cast<size_t>(p_ - s)));
            }
            if (c == '"') {
                ++p_;
                while (p_ < end_ && *p_ != '"') ++p_;
                if (p_ < end_) ++p_;
                continue;
            }
            ++p_;
        }
        return trim_sv(std::string_view(s, static_cast<size_t>(p_ - s)));
    }

    void skip_group_body() {
        // Expects opening '{' already consumed.
        int depth = 1;
        while (p_ < end_ && depth > 0) {
            const char c = *p_;
            if (c == '"') {
                ++p_;
                while (p_ < end_ && *p_ != '"') ++p_;
                if (p_ < end_) ++p_;
                continue;
            }
            if (c == '/' && p_ + 1 < end_ && p_[1] == '*') {
                p_ += 2;
                while (p_ + 1 < end_ && !(p_[0] == '*' && p_[1] == '/')) ++p_;
                p_ = (p_ + 1 < end_) ? p_ + 2 : end_;
                continue;
            }
            if (c == '/' && p_ + 1 < end_ && p_[1] == '/') {
                p_ += 2;
                while (p_ < end_ && *p_ != '\n') ++p_;
                continue;
            }
            if (c == '{') ++depth;
            else if (c == '}') --depth;
            ++p_;
        }
    }

    void consume_optional_semicolon() {
        skip_ws_and_comments();
        if (p_ < end_ && *p_ == ';') ++p_;
    }

private:
    const char* p_;
    const char* end_;
};

std::string unquote_sv(std::string_view sv) {
    sv = trim_sv(sv);
    if (sv.size() >= 2 && sv.front() == '"' && sv.back() == '"') {
        sv.remove_prefix(1);
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

void extract_floats(std::string_view raw, std::vector<double>& out, double scale = 1.0) {
    const char* p = raw.data();
    const char* end = p + raw.size();
    while (p < end) {
        const char c = *p;
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            char* next = nullptr;
            const double v = std::strtod(p, &next);
            if (next != p) {
                out.push_back(v * scale);
                p = next;
                continue;
            }
        }
        ++p;
    }
}

double parse_first_float(std::string_view raw, double fallback = 0.0) {
    std::string s = unquote_sv(raw);
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    return end != s.c_str() ? v : fallback;
}

double parse_unit_prefix_scale(std::string_view raw, const char* target_unit_kind) {
    // e.g. "1ns" -> ns scale 1.0; "1ps" -> 0.001; "1nW" -> 1.0; "1uW" -> 1000.0
    const std::string s = to_lower_sv(unquote_sv(raw));
    char* end = nullptr;
    double val = std::strtod(s.c_str(), &end);
    if (end == s.c_str()) val = 1.0;
    std::string_view unit(end);
    unit = trim_sv(unit);
    if (std::strcmp(target_unit_kind, "time") == 0) {
        if (unit == "ps") return val * 0.001;
        if (unit == "us") return val * 1000.0;
        if (unit == "ms") return val * 1e6;
        return val; // ns
    }
    if (std::strcmp(target_unit_kind, "leakage") == 0) {
        if (unit == "pw") return val * 0.001;
        if (unit == "uw") return val * 1000.0;
        if (unit == "mw") return val * 1e6;
        if (unit == "w") return val * 1e9;
        return val; // nw
    }
    return val;
}

CellClass refine_lib_cell_class(const std::string& name, CellClass cur, bool has_ff, bool has_mem) {
    if (has_mem) return CellClass::Macro;
    if (has_ff) return CellClass::Sequential;
    if (cur == CellClass::Macro || cur == CellClass::Sequential || cur == CellClass::IO) return cur;
    std::string up = name;
    for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (up.find("DFF") != std::string::npos || up.find("SDFF") != std::string::npos ||
        up.find("DLH") != std::string::npos || up.find("DLL") != std::string::npos ||
        up.find("LATCH") != std::string::npos) return CellClass::Sequential;
    if (up.rfind("CLKBUF", 0) == 0 || up.rfind("BUF", 0) == 0) return CellClass::Buffer;
    if (up.rfind("INV", 0) == 0) return CellClass::Inverter;
    if (up.rfind("FILL", 0) == 0) return CellClass::Filler;
    if (up.rfind("TAP", 0) == 0) return CellClass::Tap;
    if (up.rfind("TIE", 0) == 0) return CellClass::Tie;
    return cur;
}

struct LUTTemplate {
    std::vector<double> index_1;
    std::vector<double> index_2;
};

void parse_lut_group(LibScanner& sc, LUT2D& lut, double scale_i1, double scale_i2, double scale_val,
                     const std::unordered_map<std::string, LUTTemplate>& templates,
                     std::string_view tmpl_name) {
    while (!sc.eof()) {
        if (sc.peek() == '}') { sc.get(); break; }
        std::string_view kw = sc.read_ident();
        if (kw.empty()) break;
        const char ch = sc.peek();
        if (ch == '(') {
            std::string_view args = sc.read_paren_raw();
            if (sc.peek() == '{') {
                sc.get();
                sc.skip_group_body();
            } else {
                sc.consume_optional_semicolon();
                if (kw == "index_1") {
                    lut.index_1.clear();
                    extract_floats(args, lut.index_1, scale_i1);
                } else if (kw == "index_2") {
                    lut.index_2.clear();
                    extract_floats(args, lut.index_2, scale_i2);
                } else if (kw == "values") {
                    lut.values.clear();
                    extract_floats(args, lut.values, scale_val);
                }
            }
        } else if (ch == ':') {
            sc.get();
            sc.read_attr_value();
        } else {
            sc.consume_optional_semicolon();
        }
    }

    // Inherit indices from template if omitted
    if (lut.index_1.empty() && !tmpl_name.empty()) {
        auto it = templates.find(std::string(trim_sv(tmpl_name)));
        if (it != templates.end()) {
            lut.index_1 = it->second.index_1;
            for (double& v : lut.index_1) v *= scale_i1;
        }
    }
    if (lut.index_2.empty() && !tmpl_name.empty()) {
        auto it = templates.find(std::string(trim_sv(tmpl_name)));
        if (it != templates.end() && !it->second.index_2.empty()) {
            lut.index_2 = it->second.index_2;
            for (double& v : lut.index_2) v *= scale_i2;
        }
    }
    // Handle scalar or 1D LUT tables cleanly
    if (!lut.values.empty()) {
        if (lut.index_1.empty()) lut.index_1.push_back(0.0);
        if (lut.index_2.empty()) {
            if (lut.values.size() == lut.index_1.size()) {
                lut.index_2.push_back(0.0);
            } else {
                lut.index_2.push_back(0.0);
            }
        }
    }
}

void summarize_arc_linear(TimingArc& arc) {
    if (arc.is_setup() || arc.is_hold()) return;
    const LUT2D& d = !arc.cell_rise.empty() ? arc.cell_rise : arc.cell_fall;
    if (!d.empty()) {
        const size_t n2 = d.index_2.size();
        const size_t row = d.index_1.size() / 2;
        if (row * n2 < d.values.size()) {
            const double v0 = d.values[row * n2];
            arc.base_delay_ns = std::max(0.001, v0);
            if (n2 >= 2 && row * n2 + (n2 - 1) < d.values.size()) {
                const double dc = d.index_2.back() - d.index_2.front();
                const double dv = d.values[row * n2 + (n2 - 1)] - v0;
                if (dc > 1e-9 && dv >= 0.0) arc.delay_per_pf_ns = dv / dc;
            }
        }
    }
    const LUT2D& s = !arc.rise_transition.empty() ? arc.rise_transition : arc.fall_transition;
    if (!s.empty()) {
        const size_t n2 = s.index_2.size();
        const size_t row = s.index_1.size() / 2;
        if (row * n2 < s.values.size()) {
            const double v0 = s.values[row * n2];
            arc.base_slew_ns = std::max(0.001, v0);
            if (n2 >= 2 && row * n2 + (n2 - 1) < s.values.size()) {
                const double dc = s.index_2.back() - s.index_2.front();
                const double dv = s.values[row * n2 + (n2 - 1)] - v0;
                if (dc > 1e-9 && dv >= 0.0) arc.slew_per_pf_ns = dv / dc;
            }
        }
    }
}

double avg_vec(const std::vector<double>& v) {
    if (v.empty()) return 0.0;
    double s = 0.0;
    for (double x : v) s += x;
    return s / static_cast<double>(v.size());
}

} // namespace

// ---------- Liberty Parser ----------

ParseResult parse_liberty(const std::string& path, Library& lib) {
    std::string content;
    if (!read_file_all(path, content)) {
        ParseResult res;
        res.ok = false;
        res.format = "liberty";
        res.errors = 1;
        res.messages.push_back("Failed to open Liberty file: " + path);
        return res;
    }
    return parse_liberty_string(content, lib, path);
}

ParseResult parse_liberty_string(const std::string& content, Library& lib, const std::string& source) {
    ParseResult res;
    res.format = "liberty";
    lib.source_path = source;

    LibScanner sc(content);
    double time_scale = 1.0;     // to ns
    double cap_scale = 1.0;      // to pF
    double leakage_scale = 1.0;  // to nW
    double energy_scale = 1.0;   // to pJ (set to 0.001 when cap unit is fF, matching Nangate45/fakeram45 fJ tables)
    std::unordered_map<std::string, LUTTemplate> templates;

    size_t cells_parsed = 0;

    while (!sc.eof()) {
        std::string_view kw = sc.read_ident();
        if (kw != "library") {
            if (sc.peek() == '(') sc.read_paren_raw();
            if (sc.peek() == '{') { sc.get(); sc.skip_group_body(); }
            else if (sc.peek() == ':') { sc.get(); sc.read_attr_value(); }
            else sc.consume_optional_semicolon();
            continue;
        }
        lib.name = unquote_sv(sc.read_paren_raw());
        if (sc.peek() != '{') continue;
        sc.get();

        while (!sc.eof()) {
            if (sc.peek() == '}') { sc.get(); break; }
            std::string_view lkw = sc.read_ident();
            if (lkw.empty()) break;
            const char ch = sc.peek();
            if (ch == ':') {
                sc.get();
                std::string_view val = sc.read_attr_value();
                if (lkw == "time_unit") {
                    time_scale = parse_unit_prefix_scale(val, "time");
                    lib.time_unit = "ns";
                } else if (lkw == "leakage_power_unit") {
                    leakage_scale = parse_unit_prefix_scale(val, "leakage");
                    lib.leakage_unit = "nW";
                } else if (lkw == "nom_voltage") {
                    lib.voltage_v = parse_first_float(val, 1.1);
                } else if (lkw == "nom_temperature") {
                    lib.temp_c = parse_first_float(val, 25.0);
                }
            } else if (ch == '(') {
                std::string_view args = sc.read_paren_raw();
                if (sc.peek() == '{') {
                    sc.get();
                    if (lkw == "lu_table_template") {
                        LUTTemplate tmpl;
                        while (!sc.eof()) {
                            if (sc.peek() == '}') { sc.get(); break; }
                            std::string_view tkw = sc.read_ident();
                            if (tkw.empty()) break;
                            if (sc.peek() == '(') {
                                std::string_view targs = sc.read_paren_raw();
                                if (sc.peek() == '{') { sc.get(); sc.skip_group_body(); }
                                else {
                                    sc.consume_optional_semicolon();
                                    if (tkw == "index_1") extract_floats(targs, tmpl.index_1, 1.0);
                                    else if (tkw == "index_2") extract_floats(targs, tmpl.index_2, 1.0);
                                }
                            } else if (sc.peek() == ':') {
                                sc.get();
                                sc.read_attr_value();
                            } else sc.consume_optional_semicolon();
                        }
                        templates[unquote_sv(args)] = std::move(tmpl);
                    } else if (lkw == "cell") {
                        const std::string cname = unquote_sv(args);
                        const ObjId existing_id = lib.find_cell(cname);
                        Cell cell = (existing_id != INVALID_ID) ? lib.cells[existing_id] : Cell{};
                        cell.name = cname;
                        cell.timing_arcs.clear();
                        bool has_ff = false;
                        bool has_mem = false;
                        bool has_existing_geom = (existing_id != INVALID_ID && cell.width > 0 && cell.height > 0);
                        double energy_sum = 0.0;
                        size_t energy_cnt = 0;

                        while (!sc.eof()) {
                            if (sc.peek() == '}') { sc.get(); break; }
                            std::string_view ckw = sc.read_ident();
                            if (ckw.empty()) break;
                            const char cch = sc.peek();
                            if (cch == ':') {
                                sc.get();
                                std::string_view val = sc.read_attr_value();
                                if (ckw == "area") {
                                    cell.area_um2 = parse_first_float(val, cell.area_um2);
                                } else if (ckw == "cell_leakage_power") {
                                    cell.leakage_nw = parse_first_float(val, 0.0) * leakage_scale;
                                }
                            } else if (cch == '(') {
                                std::string_view cargs = sc.read_paren_raw();
                                if (sc.peek() == '{') {
                                    sc.get();
                                    if (ckw == "ff" || ckw == "latch") {
                                        has_ff = true;
                                        sc.skip_group_body();
                                    } else if (ckw == "memory") {
                                        has_mem = true;
                                        sc.skip_group_body();
                                    } else if (ckw == "pin" || ckw == "bus") {
                                        const std::string pname = unquote_sv(cargs);
                                        const int exist_pi = cell.find_pin(pname);
                                        CellPinDef pdef = (exist_pi >= 0) ? cell.pins[static_cast<size_t>(exist_pi)] : CellPinDef{};
                                        pdef.name = pname;

                                        while (!sc.eof()) {
                                            if (sc.peek() == '}') { sc.get(); break; }
                                            std::string_view pkw = sc.read_ident();
                                            if (pkw.empty()) break;
                                            const char pch = sc.peek();
                                            if (pch == ':') {
                                                sc.get();
                                                std::string_view pval = sc.read_attr_value();
                                                if (pkw == "direction") {
                                                    const std::string ds = to_lower_sv(unquote_sv(pval));
                                                    if (ds == "output") pdef.dir = PinDir::Output;
                                                    else if (ds == "inout") pdef.dir = PinDir::InOut;
                                                    else if (ds == "internal") pdef.dir = PinDir::Internal;
                                                    else pdef.dir = PinDir::Input;
                                                } else if (pkw == "capacitance") {
                                                    pdef.cap_pf = parse_first_float(pval, 0.0) * cap_scale;
                                                } else if (pkw == "clock") {
                                                    pdef.is_clock = (to_lower_sv(unquote_sv(pval)) == "true");
                                                } else if (pkw == "function") {
                                                    pdef.function = unquote_sv(pval);
                                                }
                                            } else if (pch == '(') {
                                                sc.read_paren_raw();
                                                if (sc.peek() == '{') {
                                                    sc.get();
                                                    if (pkw == "timing") {
                                                        TimingArc arc;
                                                        arc.id = static_cast<ObjId>(cell.timing_arcs.size());
                                                        arc.to_pin = pname;
                                                        arc.timing_type = "combinational";
                                                        LUT2D rise_c, fall_c;

                                                        while (!sc.eof()) {
                                                            if (sc.peek() == '}') { sc.get(); break; }
                                                            std::string_view akw = sc.read_ident();
                                                            if (akw.empty()) break;
                                                            const char ach = sc.peek();
                                                            if (ach == ':') {
                                                                sc.get();
                                                                std::string_view aval = sc.read_attr_value();
                                                                if (akw == "related_pin") arc.from_pin = unquote_sv(aval);
                                                                else if (akw == "timing_type") arc.timing_type = unquote_sv(aval);
                                                                else if (akw == "timing_sense") arc.timing_sense = unquote_sv(aval);
                                                            } else if (ach == '(') {
                                                                std::string_view tname = sc.read_paren_raw();
                                                                if (sc.peek() == '{') {
                                                                    sc.get();
                                                                    if (akw == "cell_rise") {
                                                                        parse_lut_group(sc, arc.cell_rise, time_scale, cap_scale, time_scale, templates, tname);
                                                                    } else if (akw == "cell_fall") {
                                                                        parse_lut_group(sc, arc.cell_fall, time_scale, cap_scale, time_scale, templates, tname);
                                                                    } else if (akw == "rise_transition") {
                                                                        parse_lut_group(sc, arc.rise_transition, time_scale, cap_scale, time_scale, templates, tname);
                                                                    } else if (akw == "fall_transition") {
                                                                        parse_lut_group(sc, arc.fall_transition, time_scale, cap_scale, time_scale, templates, tname);
                                                                    } else if (akw == "rise_constraint") {
                                                                        parse_lut_group(sc, rise_c, time_scale, time_scale, time_scale, templates, tname);
                                                                    } else if (akw == "fall_constraint") {
                                                                        parse_lut_group(sc, fall_c, time_scale, time_scale, time_scale, templates, tname);
                                                                    } else {
                                                                        sc.skip_group_body();
                                                                    }
                                                                } else {
                                                                    sc.consume_optional_semicolon();
                                                                }
                                                            } else {
                                                                sc.consume_optional_semicolon();
                                                            }
                                                        }

                                                        if (arc.is_setup()) {
                                                            double v = 0.0;
                                                            if (!rise_c.values.empty()) v = std::max(v, avg_vec(rise_c.values));
                                                            if (!fall_c.values.empty()) v = std::max(v, avg_vec(fall_c.values));
                                                            arc.setup_ns = v;
                                                        } else if (arc.is_hold()) {
                                                            double v = 0.0;
                                                            if (!rise_c.values.empty()) v = std::max(v, avg_vec(rise_c.values));
                                                            if (!fall_c.values.empty()) v = std::max(v, avg_vec(fall_c.values));
                                                            arc.hold_ns = v;
                                                        } else {
                                                            summarize_arc_linear(arc);
                                                        }
                                                        cell.timing_arcs.push_back(std::move(arc));
                                                    } else if (pkw == "internal_power") {
                                                        while (!sc.eof()) {
                                                            if (sc.peek() == '}') { sc.get(); break; }
                                                            std::string_view ikw = sc.read_ident();
                                                            if (ikw.empty()) break;
                                                            if (sc.peek() == '(') {
                                                                std::string_view itname = sc.read_paren_raw();
                                                                if (sc.peek() == '{') {
                                                                    sc.get();
                                                                    if (ikw == "rise_power" || ikw == "fall_power") {
                                                                        LUT2D plut;
                                                                        parse_lut_group(sc, plut, time_scale, cap_scale, energy_scale, templates, itname);
                                                                        if (!plut.values.empty()) {
                                                                            energy_sum += std::abs(avg_vec(plut.values));
                                                                            ++energy_cnt;
                                                                        }
                                                                    } else {
                                                                        sc.skip_group_body();
                                                                    }
                                                                } else sc.consume_optional_semicolon();
                                                            } else if (sc.peek() == ':') {
                                                                sc.get();
                                                                sc.read_attr_value();
                                                            } else sc.consume_optional_semicolon();
                                                        }
                                                    } else {
                                                        sc.skip_group_body();
                                                    }
                                                } else {
                                                    sc.consume_optional_semicolon();
                                                }
                                            } else {
                                                sc.consume_optional_semicolon();
                                            }
                                        }

                                        if (exist_pi >= 0) {
                                            cell.pins[static_cast<size_t>(exist_pi)] = std::move(pdef);
                                        } else {
                                            cell.pins.push_back(std::move(pdef));
                                        }
                                    } else {
                                        sc.skip_group_body();
                                    }
                                } else {
                                    sc.consume_optional_semicolon();
                                }
                            } else {
                                sc.consume_optional_semicolon();
                            }
                        }

                        if (!has_existing_geom && cell.area_um2 > 0.0) {
                            // Default 1000 DBU/um estimate when .lib is loaded without LEF
                            if (has_mem) {
                                const double side = std::sqrt(cell.area_um2);
                                cell.width = std::max<DBU>(1000, static_cast<DBU>(std::llround(side * 1000.0)));
                                cell.height = std::max<DBU>(1000, static_cast<DBU>(std::llround(side * 1000.0)));
                            } else {
                                cell.height = 1400;
                                cell.width = std::max<DBU>(190, static_cast<DBU>(std::llround((cell.area_um2 / 1.4) * 1000.0)));
                            }
                        }
                        if (energy_cnt > 0) {
                            cell.internal_energy_pj = energy_sum / static_cast<double>(energy_cnt);
                        }
                        cell.cell_class = refine_lib_cell_class(cell.name, cell.cell_class, has_ff, has_mem);
                        lib.add_cell(std::move(cell));
                        ++cells_parsed;
                    } else {
                        sc.skip_group_body();
                    }
                } else {
                    sc.consume_optional_semicolon();
                    if (lkw == "capacitive_load_unit") {
                        // capacitive_load_unit (1, ff) ;
                        const std::string astr = to_lower_sv(args);
                        const size_t comma = astr.find(',');
                        double num = 1.0;
                        std::string unit = "pf";
                        if (comma != std::string::npos) {
                            num = std::strtod(astr.substr(0, comma).c_str(), nullptr);
                            unit = std::string(trim_sv(std::string_view(astr).substr(comma + 1)));
                        }
                        if (unit == "ff") {
                            cap_scale = num * 0.001;
                            energy_scale = 0.001; // Nangate45 / fakeram45 internal_power tables are in fJ -> pJ
                        } else if (unit == "nf") {
                            cap_scale = num * 1000.0;
                            energy_scale = 1.0;
                        } else {
                            cap_scale = num;
                            energy_scale = 1.0;
                        }
                        lib.cap_unit = "pf";
                    }
                }
            } else {
                sc.consume_optional_semicolon();
            }
        }
    }

    res.messages.push_back("Parsed Liberty '" + source + "': " + std::to_string(cells_parsed) + " cells.");
    return res;
}

// =====================================================================
// SDC Parser & Writer
// =====================================================================

namespace {

std::vector<std::string> split_sdc_commands(const std::string& raw) {
    // Strip comments and join backslash-continued lines
    std::string clean;
    clean.reserve(raw.size());
    std::istringstream iss(raw);
    std::string line;
    std::string accum;
    while (std::getline(iss, line)) {
        // Remove # comment outside quotes
        bool in_q = false;
        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '"') in_q = !in_q;
            else if (line[i] == '#' && !in_q) {
                line.resize(i);
                break;
            }
        }
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        if (!line.empty() && line.back() == '\\') {
            line.pop_back();
            accum += line;
            accum.push_back(' ');
            continue;
        }
        accum += line;
        if (!accum.empty()) {
            clean += accum;
            clean.push_back('\n');
            accum.clear();
        }
    }
    if (!accum.empty()) clean += accum;

    std::vector<std::string> cmds;
    std::string cur;
    int bdepth = 0, cdepth = 0;
    for (char ch : clean) {
        if (ch == '[') ++bdepth;
        else if (ch == ']') bdepth = std::max(0, bdepth - 1);
        else if (ch == '{') ++cdepth;
        else if (ch == '}') cdepth = std::max(0, cdepth - 1);
        if ((ch == '\n' || ch == ';') && bdepth == 0 && cdepth == 0) {
            std::string_view sv = trim_sv(cur);
            if (!sv.empty()) cmds.emplace_back(sv);
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    std::string_view sv = trim_sv(cur);
    if (!sv.empty()) cmds.emplace_back(sv);
    return cmds;
}

std::vector<std::string> tokenize_sdc_cmd(const std::string& cmd) {
    std::vector<std::string> toks;
    const size_t n = cmd.size();
    size_t i = 0;
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(cmd[i]))) ++i;
        if (i >= n) break;
        if (cmd[i] == '[' || cmd[i] == '{') {
            const char open = cmd[i];
            const char close = (open == '[') ? ']' : '}';
            int depth = 0;
            const size_t start = i;
            while (i < n) {
                if (cmd[i] == open) ++depth;
                else if (cmd[i] == close) {
                    --depth;
                    if (depth == 0) { ++i; break; }
                }
                ++i;
            }
            toks.emplace_back(cmd, start, i - start);
        } else if (cmd[i] == '"') {
            ++i;
            const size_t start = i;
            while (i < n && cmd[i] != '"') ++i;
            toks.emplace_back(cmd, start, i - start);
            if (i < n) ++i;
        } else {
            const size_t start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(cmd[i]))) ++i;
            toks.emplace_back(cmd, start, i - start);
        }
    }
    return toks;
}

std::vector<std::string> unwrap_tcl_targets(const std::string& tok) {
    std::string s = tok;
    while (s.size() >= 2 && ((s.front() == '[' && s.back() == ']') || (s.front() == '{' && s.back() == '}'))) {
        s = std::string(trim_sv(std::string_view(s).substr(1, s.size() - 2)));
    }
    const auto inner = tokenize_sdc_cmd(s);
    std::vector<std::string> targets;
    for (size_t i = 0; i < inner.size(); ++i) {
        const std::string& t = inner[i];
        if (i == 0 && (t == "get_ports" || t == "get_pins" || t == "get_clocks" || t == "all_inputs" || t == "all_outputs")) {
            continue;
        }
        if (!t.empty() && t[0] == '-') continue;
        std::string u = t;
        if (u.size() >= 2 && u.front() == '{' && u.back() == '}') {
            auto sub = unwrap_tcl_targets(u);
            targets.insert(targets.end(), sub.begin(), sub.end());
        } else {
            targets.push_back(std::move(u));
        }
    }
    return targets;
}

} // namespace

ParseResult parse_sdc(const std::string& path, Design& design) {
    std::string content;
    if (!read_file_all(path, content)) {
        ParseResult res;
        res.ok = false;
        res.format = "sdc";
        res.errors = 1;
        res.messages.push_back("Failed to open SDC file: " + path);
        return res;
    }
    return parse_sdc_string(content, design);
}

ParseResult parse_sdc_string(const std::string& content, Design& design) {
    ParseResult res;
    res.format = "sdc";
    const auto cmds = split_sdc_commands(content);

    for (const auto& cmd : cmds) {
        const auto toks = tokenize_sdc_cmd(cmd);
        if (toks.empty()) continue;
        const std::string& kw = toks[0];

        if (kw == "create_clock") {
            std::string cname;
            double period = 10.0;
            double w_rise = 0.0, w_fall = -1.0;
            std::vector<std::string> targets;
            for (size_t i = 1; i < toks.size(); ++i) {
                if (toks[i] == "-name" && i + 1 < toks.size()) cname = toks[++i];
                else if (toks[i] == "-period" && i + 1 < toks.size()) period = std::strtod(toks[++i].c_str(), nullptr);
                else if (toks[i] == "-waveform" && i + 1 < toks.size()) {
                    std::vector<double> wf;
                    extract_floats(toks[++i], wf, 1.0);
                    if (wf.size() >= 2) { w_rise = wf[0]; w_fall = wf[1]; }
                } else if (!toks[i].empty() && toks[i][0] == '-') {
                    if (i + 1 < toks.size() && toks[i + 1][0] != '-') ++i;
                } else {
                    auto t = unwrap_tcl_targets(toks[i]);
                    targets.insert(targets.end(), t.begin(), t.end());
                }
            }
            const std::string target = targets.empty() ? cname : targets.front();
            if (cname.empty()) cname = target.empty() ? "clk" : target;
            const ObjId cid = design.add_clock(cname, target, period, 0.2);
            design.clocks[cid].waveform_rise_ns = w_rise;
            design.clocks[cid].waveform_fall_ns = (w_fall >= 0.0) ? w_fall : (period * 0.5);
            const ObjId nid = design.find_net(target);
            if (nid != INVALID_ID) design.nets[nid].use = NetUse::Clock;
        } else if (kw == "set_clock_uncertainty") {
            double unc = 0.2;
            std::vector<std::string> targets;
            for (size_t i = 1; i < toks.size(); ++i) {
                if (toks[i] == "-setup" || toks[i] == "-hold" || toks[i] == "-rise" || toks[i] == "-fall") continue;
                if (toks[i] == "-from" || toks[i] == "-to") {
                    if (i + 1 < toks.size()) ++i;
                    continue;
                }
                char* end = nullptr;
                const double v = std::strtod(toks[i].c_str(), &end);
                if (end != toks[i].c_str() && *end == '\0') {
                    unc = v;
                } else {
                    auto t = unwrap_tcl_targets(toks[i]);
                    targets.insert(targets.end(), t.begin(), t.end());
                }
            }
            if (targets.empty()) {
                for (auto& c : design.clocks) c.uncertainty_ns = unc;
            } else {
                for (const auto& t : targets) {
                    for (auto& c : design.clocks) {
                        if (c.name == t || c.port_or_pin == t) c.uncertainty_ns = unc;
                    }
                }
            }
        } else if (kw == "set_input_delay" || kw == "set_output_delay") {
            const bool is_in = (kw == "set_input_delay");
            std::string clk_name;
            double delay = 0.0;
            std::vector<std::string> targets;
            for (size_t i = 1; i < toks.size(); ++i) {
                if (toks[i] == "-clock" && i + 1 < toks.size()) clk_name = toks[++i];
                else if (toks[i] == "-max" || toks[i] == "-min" || toks[i] == "-rise" || toks[i] == "-fall") continue;
                else if (!toks[i].empty() && toks[i][0] == '-') continue;
                else {
                    char* end = nullptr;
                    const double v = std::strtod(toks[i].c_str(), &end);
                    if (end != toks[i].c_str() && *end == '\0') delay = v;
                    else {
                        auto t = unwrap_tcl_targets(toks[i]);
                        targets.insert(targets.end(), t.begin(), t.end());
                    }
                }
            }
            for (const auto& pn : targets) {
                IOConstraint io;
                io.port_name = pn;
                io.is_input = is_in;
                io.clock_name = clk_name;
                io.delay_ns = delay;
                design.io_constraints.push_back(std::move(io));
            }
        } else if (kw == "set_load") {
            double load_pf = 0.01;
            std::vector<std::string> targets;
            for (size_t i = 1; i < toks.size(); ++i) {
                if (toks[i] == "-pin_load" || toks[i] == "-wire_load" || toks[i] == "-max" || toks[i] == "-min") continue;
                char* end = nullptr;
                const double v = std::strtod(toks[i].c_str(), &end);
                if (end != toks[i].c_str() && *end == '\0') load_pf = v;
                else {
                    auto t = unwrap_tcl_targets(toks[i]);
                    targets.insert(targets.end(), t.begin(), t.end());
                }
            }
            for (const auto& pn : targets) {
                bool found = false;
                for (auto& io : design.io_constraints) {
                    if (io.port_name == pn) {
                        io.load_pf = load_pf;
                        found = true;
                    }
                }
                if (!found) {
                    IOConstraint io;
                    io.port_name = pn;
                    io.is_input = false;
                    io.load_pf = load_pf;
                    design.io_constraints.push_back(std::move(io));
                }
            }
        }
    }

    res.messages.push_back("Parsed SDC: " + std::to_string(design.clocks.size()) + " clocks, " +
                           std::to_string(design.io_constraints.size()) + " IO constraints.");
    return res;
}

bool write_sdc(const std::string& path, const Design& design) {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs << "# Exported by EDA STUDIO\n";
    for (const auto& c : design.clocks) {
        ofs << "create_clock -name " << c.name << " -period " << c.period_ns
            << " -waveform {" << c.waveform_rise_ns << " " << c.waveform_fall_ns << "}"
            << " [get_ports {" << c.port_or_pin << "}]\n";
        ofs << "set_clock_uncertainty " << c.uncertainty_ns << " [get_clocks {" << c.name << "}]\n";
    }
    for (const auto& io : design.io_constraints) {
        if (io.is_input) {
            ofs << "set_input_delay " << io.delay_ns;
            if (!io.clock_name.empty()) ofs << " -clock " << io.clock_name;
            ofs << " [get_ports {" << io.port_name << "}]\n";
        } else {
            ofs << "set_output_delay " << io.delay_ns;
            if (!io.clock_name.empty()) ofs << " -clock " << io.clock_name;
            ofs << " [get_ports {" << io.port_name << "}]\n";
            if (io.load_pf > 0.0) {
                ofs << "set_load " << io.load_pf << " [get_ports {" << io.port_name << "}]\n";
            }
        }
    }
    return ofs.good();
}

} // namespace edastudio
