#include "edastudio/parsers.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "nlohmann/json.hpp"

namespace edastudio {

using json = nlohmann::json;

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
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

NetUse infer_net_use(const std::string& net_name, bool is_clock_pin = false) {
    if (is_clock_pin) return NetUse::Clock;
    const std::string lo = to_lower(net_name);
    if (lo == "clk" || lo == "clock" || lo == "ck" || lo == "gclk" ||
        lo.rfind("clk_", 0) == 0 || lo.rfind("clock_", 0) == 0 ||
        (lo.size() > 4 && lo.compare(lo.size() - 4, 4, "_clk") == 0) ||
        (lo.size() > 4 && lo.compare(lo.size() - 4, 4, "/clk") == 0)) {
        return NetUse::Clock;
    }
    if (lo == "vdd" || lo == "vcc" || lo == "__const_1__" || lo == "1'b1") return NetUse::Power;
    if (lo == "vss" || lo == "gnd" || lo == "__const_0__" || lo == "1'b0") return NetUse::Ground;
    if (lo == "rst" || lo == "reset" || lo == "rst_n" || lo == "resetn" || lo == "reset_n" ||
        lo == "areset" || lo == "sreset") {
        return NetUse::Reset;
    }
    return NetUse::Signal;
}

PinDir infer_pin_dir(const Cell* cell, const std::string& pin_name, const std::string& explicit_dir = "") {
    if (!explicit_dir.empty()) {
        const std::string lo = to_lower(explicit_dir);
        if (lo == "output") return PinDir::Output;
        if (lo == "inout") return PinDir::InOut;
        if (lo == "input") return PinDir::Input;
    }
    if (cell) {
        const int cpi = cell->find_pin(pin_name);
        if (cpi >= 0) return cell->pins[static_cast<size_t>(cpi)].dir;
    }
    const std::string lo = to_lower(pin_name);
    if (lo == "y" || lo == "z" || lo == "zn" || lo == "q" || lo == "qn" ||
        lo == "co" || lo == "cout" || lo == "s" || lo == "so" || lo == "o" ||
        lo == "out" || lo == "do" || lo == "rd_out" || lo == "sum") {
        return PinDir::Output;
    }
    return PinDir::Input;
}

// =====================================================================
// Structural Verilog Tokenizer & Hierarchical Flattening Parser
// =====================================================================

std::string strip_verilog_comments(const std::string& src) {
    std::string out;
    out.reserve(src.size());
    const size_t n = src.size();
    size_t i = 0;
    while (i < n) {
        if (src[i] == '/' && i + 1 < n && src[i + 1] == '/') {
            i += 2;
            while (i < n && src[i] != '\n') ++i;
            continue;
        }
        if (src[i] == '/' && i + 1 < n && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) {
                if (src[i] == '\n') out.push_back('\n');
                ++i;
            }
            if (i + 1 < n) i += 2;
            continue;
        }
        out.push_back(src[i++]);
    }
    return out;
}

std::vector<std::string> tokenize_verilog(const std::string& raw) {
    const std::string text = strip_verilog_comments(raw);
    std::vector<std::string> toks;
    toks.reserve(text.size() / 4 + 16);
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (std::isspace(ch)) {
            ++i;
            continue;
        }
        // Compiler directives (`timescale etc.) — skip line
        if (ch == '`') {
            while (i < n && text[i] != '\n') ++i;
            continue;
        }
        // Escaped Verilog identifier \foo[0] ... terminated by whitespace
        if (ch == '\\') {
            ++i;
            const size_t start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
            if (i > start) toks.emplace_back(text, start, i - start);
            continue;
        }
        if (ch == '"') {
            ++i;
            const size_t start = i;
            while (i < n && text[i] != '"') {
                if (text[i] == '\\' && i + 1 < n) ++i;
                ++i;
            }
            toks.emplace_back(text, start, i - start);
            if (i < n) ++i;
            continue;
        }
        if (std::strchr("()[],;:{}.=#@", static_cast<char>(ch))) {
            toks.emplace_back(1, static_cast<char>(ch));
            ++i;
            continue;
        }
        const size_t start = i;
        while (i < n && !std::isspace(static_cast<unsigned char>(text[i])) &&
               !std::strchr("()[],;:{}.=#@\"", text[i])) {
            ++i;
        }
        if (i > start) toks.emplace_back(text, start, i - start);
    }
    return toks;
}

struct VPortDecl {
    std::string name;
    PinDir dir = PinDir::Input;
    int msb = 0;
    int lsb = 0;
    bool is_vec = false;
    int width() const { return is_vec ? (std::abs(msb - lsb) + 1) : 1; }
    std::vector<std::string> bit_names() const {
        std::vector<std::string> bits;
        if (!is_vec) {
            bits.push_back(name);
            return bits;
        }
        const int step = (msb >= lsb) ? -1 : 1;
        for (int b = msb; ; b += step) {
            bits.push_back(name + "[" + std::to_string(b) + "]");
            if (b == lsb) break;
        }
        return bits;
    }
};

struct VWireRange {
    int msb = 0;
    int lsb = 0;
    bool is_vec = false;
};

struct VAssign {
    std::vector<std::string> lhs;
    std::vector<std::string> rhs;
};

struct VInst {
    std::string cell_type;
    std::string name;
    bool named = true;
    std::vector<std::pair<std::string, std::vector<std::string>>> named_conns;
    std::vector<std::vector<std::string>> pos_conns;
};

struct VModule {
    std::string name;
    std::vector<std::string> port_order;
    std::unordered_map<std::string, VPortDecl> ports;
    std::unordered_map<std::string, VWireRange> wires;
    std::vector<VAssign> assigns;
    std::vector<VInst> insts;
};

bool parse_int_token(const std::string& s, int& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    if (end == s.c_str() || *end != '\0') return false;
    out = static_cast<int>(v);
    return true;
}

bool parse_range(const std::vector<std::string>& toks, size_t& i, int& msb, int& lsb) {
    if (i < toks.size() && toks[i] == "[") {
        size_t j = i + 1;
        int a = 0, b = 0;
        if (j + 3 < toks.size() && parse_int_token(toks[j], a) && toks[j + 1] == ":" &&
            parse_int_token(toks[j + 2], b) && toks[j + 3] == "]") {
            msb = a;
            lsb = b;
            i = j + 4;
            return true;
        }
        // Skip arbitrary range expression if not literal integers
        while (j < toks.size() && toks[j] != "]") ++j;
        if (j < toks.size()) i = j + 1;
        msb = 0; lsb = 0;
        return false;
    }
    return false;
}

std::vector<std::string> expand_const_literal(const std::string& lit) {
    // Handles 1'b0, 1'b1, 4'hA, 4'd5, 0, 1
    std::vector<std::string> bits;
    const size_t q = lit.find('\'');
    if (q != std::string::npos && q + 2 < lit.size()) {
        int width = std::atoi(lit.substr(0, q).c_str());
        if (width <= 0) width = 1;
        const char base = static_cast<char>(std::tolower(static_cast<unsigned char>(lit[q + 1])));
        const std::string val = lit.substr(q + 2);
        std::string bin;
        if (base == 'b') {
            for (char c : val) if (c != '_') bin.push_back(c);
        } else if (base == 'h') {
            for (char c : val) {
                if (c == '_') continue;
                int v = -1;
                if (c >= '0' && c <= '9') v = c - '0';
                else if (c >= 'a' && c <= 'f') v = 10 + (c - 'a');
                else if (c >= 'A' && c <= 'F') v = 10 + (c - 'A');
                if (v < 0) bin += "xxxx";
                else {
                    for (int k = 3; k >= 0; --k) bin.push_back(((v >> k) & 1) ? '1' : '0');
                }
            }
        } else if (base == 'd') {
            unsigned long long num = std::strtoull(val.c_str(), nullptr, 10);
            for (int k = width - 1; k >= 0; --k) bin.push_back(((num >> k) & 1ULL) ? '1' : '0');
        }
        while (static_cast<int>(bin.size()) < width) bin.insert(bin.begin(), '0');
        if (static_cast<int>(bin.size()) > width) bin = bin.substr(bin.size() - static_cast<size_t>(width));
        for (char c : bin) {
            if (c == '1') bits.push_back("1'b1");
            else if (c == '0') bits.push_back("1'b0");
            else bits.push_back("1'bx");
        }
        return bits;
    }
    if (lit == "0") return {"1'b0"};
    if (lit == "1") return {"1'b1"};
    return {};
}

// Parse a Verilog signal expression (MSB-first list of scalar net tokens)
std::vector<std::string> parse_v_expr(const std::vector<std::string>& toks, size_t& i,
                                      const VModule& mod) {
    std::vector<std::string> out;
    if (i >= toks.size()) return out;

    if (toks[i] == "{") {
        ++i;
        while (i < toks.size() && toks[i] != "}") {
            if (toks[i] == ",") { ++i; continue; }
            auto sub = parse_v_expr(toks, i, mod);
            out.insert(out.end(), sub.begin(), sub.end());
        }
        if (i < toks.size() && toks[i] == "}") ++i;
        return out;
    }

    const std::string tok = toks[i++];
    auto cbits = expand_const_literal(tok);
    if (!cbits.empty()) return cbits;

    if (i < toks.size() && toks[i] == "[") {
        size_t j = i + 1;
        int a = 0, b = 0;
        if (j + 1 < toks.size() && parse_int_token(toks[j], a) && toks[j + 1] == "]") {
            i = j + 2;
            out.push_back(tok + "[" + std::to_string(a) + "]");
            return out;
        }
        if (j + 3 < toks.size() && parse_int_token(toks[j], a) && toks[j + 1] == ":" &&
            parse_int_token(toks[j + 2], b) && toks[j + 3] == "]") {
            i = j + 4;
            const int step = (a >= b) ? -1 : 1;
            for (int k = a; ; k += step) {
                out.push_back(tok + "[" + std::to_string(k) + "]");
                if (k == b) break;
            }
            return out;
        }
        while (j < toks.size() && toks[j] != "]") ++j;
        if (j < toks.size()) i = j + 1;
        out.push_back(tok);
        return out;
    }

    // Bare vector identifier expands to declared MSB..LSB bits
    auto pit = mod.ports.find(tok);
    if (pit != mod.ports.end() && pit->second.is_vec) {
        return pit->second.bit_names();
    }
    auto wit = mod.wires.find(tok);
    if (wit != mod.wires.end() && wit->second.is_vec) {
        const int step = (wit->second.msb >= wit->second.lsb) ? -1 : 1;
        for (int k = wit->second.msb; ; k += step) {
            out.push_back(tok + "[" + std::to_string(k) + "]");
            if (k == wit->second.lsb) break;
        }
        return out;
    }
    out.push_back(tok);
    return out;
}

bool is_dir_kw(const std::string& t) {
    return t == "input" || t == "output" || t == "inout";
}

PinDir kw_to_dir(const std::string& t) {
    if (t == "output") return PinDir::Output;
    if (t == "inout") return PinDir::InOut;
    return PinDir::Input;
}

bool is_net_decl_kw(const std::string& t) {
    return t == "wire" || t == "reg" || t == "logic" || t == "tri" ||
           t == "supply0" || t == "supply1" || t == "signed";
}

struct UnionFindStr {
    std::unordered_map<std::string, std::string> parent;
    std::string find(const std::string& x) {
        auto it = parent.find(x);
        if (it == parent.end()) return x;
        if (it->second == x) return x;
        it->second = find(it->second);
        return it->second;
    }
    void unite(const std::string& a, const std::string& b) {
        std::string ra = find(a);
        std::string rb = find(b);
        if (ra == rb) return;
        // Prefer real port/named nets over generated hierarchical nets
        if (ra == "1'b0" || ra == "1'b1") parent[rb] = ra;
        else if (rb == "1'b0" || rb == "1'b1") parent[ra] = rb;
        else if (ra.find('/') != std::string::npos && rb.find('/') == std::string::npos) parent[ra] = rb;
        else parent[rb] = ra;
    }
};

void skip_balanced_parens(const std::vector<std::string>& toks, size_t& i) {
    if (i >= toks.size() || toks[i] != "(") return;
    int depth = 0;
    while (i < toks.size()) {
        if (toks[i] == "(") ++depth;
        else if (toks[i] == ")") {
            --depth;
            if (depth == 0) { ++i; break; }
        }
        ++i;
    }
}

void flatten_verilog_module(
    const VModule& mod,
    const std::string& hier_path,
    const std::string& parent_path,
    const std::unordered_map<std::string, VModule>& modules,
    const std::unordered_map<std::string, std::string>& port_bindings,
    Design& design,
    UnionFindStr& net_uf,
    std::unordered_map<std::string, ObjId>& leaf_net_cache,
    std::vector<std::tuple<ObjId, std::string, PinDir, std::string, bool>>& pending_conns,
    int depth)
{
    if (depth > 64) return;
    HierModule hm;
    hm.name = hier_path;
    hm.parent = parent_path;

    auto resolve_sig = [&](const std::string& sig) -> std::string {
        if (sig == "1'b0" || sig == "1'b1" || sig == "1'bx") return sig;
        auto bit = port_bindings.find(sig);
        if (bit != port_bindings.end()) return bit->second;
        if (parent_path.empty()) return sig; // top-level net keeps clean name
        return hier_path + "/" + sig;
    };

    // Process continuous assign aliases
    for (const auto& asg : mod.assigns) {
        const size_t cnt = std::min(asg.lhs.size(), asg.rhs.size());
        for (size_t k = 0; k < cnt; ++k) {
            const std::string l = resolve_sig(asg.lhs[asg.lhs.size() - 1 - k]);
            const std::string r = resolve_sig(asg.rhs[asg.rhs.size() - 1 - k]);
            net_uf.unite(l, r);
        }
    }

    for (const auto& inst : mod.insts) {
        auto mit = modules.find(inst.cell_type);
        const bool is_submod = (mit != modules.end()) &&
                               (design.lib.find_cell(inst.cell_type) == INVALID_ID);
        const std::string full_name = parent_path.empty() ? inst.name : (hier_path + "/" + inst.name);

        if (is_submod) {
            const VModule& sub = mit->second;
            hm.child_modules.push_back(full_name);
            std::unordered_map<std::string, std::string> child_bind;

            if (inst.named) {
                for (const auto& [pin_name, expr_bits] : inst.named_conns) {
                    auto pit = sub.ports.find(pin_name);
                    if (pit == sub.ports.end()) continue;
                    const auto fbits = pit->second.bit_names();
                    const size_t cnt = std::min(fbits.size(), expr_bits.size());
                    for (size_t k = 0; k < cnt; ++k) {
                        const std::string& fbit = fbits[fbits.size() - 1 - k];
                        const std::string& abit = expr_bits[expr_bits.size() - 1 - k];
                        child_bind[fbit] = resolve_sig(abit);
                    }
                }
            } else {
                for (size_t pi = 0; pi < inst.pos_conns.size() && pi < sub.port_order.size(); ++pi) {
                    auto pit = sub.ports.find(sub.port_order[pi]);
                    if (pit == sub.ports.end()) continue;
                    const auto fbits = pit->second.bit_names();
                    const auto& expr_bits = inst.pos_conns[pi];
                    const size_t cnt = std::min(fbits.size(), expr_bits.size());
                    for (size_t k = 0; k < cnt; ++k) {
                        child_bind[fbits[fbits.size() - 1 - k]] =
                            resolve_sig(expr_bits[expr_bits.size() - 1 - k]);
                    }
                }
            }

            flatten_verilog_module(sub, full_name, hier_path, modules, child_bind,
                                   design, net_uf, leaf_net_cache, pending_conns, depth + 1);
        } else {
            // Leaf gate/cell instance
            const ObjId iid = design.add_instance(full_name, inst.cell_type, parent_path.empty() ? mod.name : hier_path);
            hm.instances.push_back(full_name);
            const Cell* cell = (design.instances[iid].cell_id < design.lib.cells.size())
                                   ? &design.lib.cells[design.instances[iid].cell_id]
                                   : nullptr;
            if (cell && (cell->cell_class == CellClass::Buffer || cell->name.find("CLKBUF") != std::string::npos)) {
                design.instances[iid].is_clock_buffer = (cell->name.find("CLK") != std::string::npos);
            }

            auto connect_pin = [&](const std::string& pname, const std::vector<std::string>& bits) {
                if (bits.empty()) return;
                if (bits.size() == 1 || (cell && cell->find_pin(pname) >= 0)) {
                    const std::string net_s = resolve_sig(bits.back());
                    const PinDir pdir = infer_pin_dir(cell, pname);
                    bool is_clk = false;
                    if (cell) {
                        int cpi = cell->find_pin(pname);
                        if (cpi >= 0) is_clk = cell->pins[static_cast<size_t>(cpi)].is_clock;
                    }
                    pending_conns.emplace_back(iid, pname, pdir, net_s, is_clk);
                } else {
                    for (size_t k = 0; k < bits.size(); ++k) {
                        const int bit_idx = static_cast<int>(bits.size() - 1 - k);
                        const std::string bpname = pname + "[" + std::to_string(bit_idx) + "]";
                        const std::string net_s = resolve_sig(bits[k]);
                        const PinDir pdir = infer_pin_dir(cell, bpname);
                        pending_conns.emplace_back(iid, bpname, pdir, net_s, false);
                    }
                }
            };

            if (inst.named) {
                for (const auto& [pname, bits] : inst.named_conns) {
                    connect_pin(pname, bits);
                }
            } else {
                for (size_t pi = 0; pi < inst.pos_conns.size(); ++pi) {
                    std::string pname = (cell && pi < cell->pins.size())
                                            ? cell->pins[pi].name
                                            : ("P" + std::to_string(pi));
                    connect_pin(pname, inst.pos_conns[pi]);
                }
            }
        }
    }

    (void)leaf_net_cache;
    design.hierarchy.push_back(std::move(hm));
}

} // namespace

ParseResult parse_structural_verilog(const std::string& path, Design& design,
                                     const std::string& top_override) {
    std::string content;
    if (!read_file_all(path, content)) {
        ParseResult res;
        res.ok = false;
        res.format = "verilog";
        res.errors = 1;
        res.messages.push_back("Failed to open Verilog file: " + path);
        return res;
    }
    ParseResult res = parse_structural_verilog_string(content, design, top_override);
    if (res.ok && design.source_info.empty()) design.source_info = path;
    return res;
}

ParseResult parse_structural_verilog_string(const std::string& content, Design& design,
                                            const std::string& top_override) {
    ParseResult res;
    res.format = "verilog";
    const auto toks = tokenize_verilog(content);
    const size_t n = toks.size();
    size_t i = 0;

    std::unordered_map<std::string, VModule> modules;
    std::vector<std::string> module_order;
    std::unordered_set<std::string> instantiated_types;

    while (i < n) {
        if (toks[i] != "module" || i + 1 >= n) {
            ++i;
            continue;
        }
        ++i;
        VModule mod;
        mod.name = toks[i++];
        // Optional parameter list #(...)
        if (i < n && toks[i] == "#") {
            ++i;
            skip_balanced_parens(toks, i);
        }
        // Port list (...)
        if (i < n && toks[i] == "(") {
            ++i;
            PinDir ansi_dir = PinDir::Input;
            bool ansi_mode = false;
            int cur_msb = 0, cur_lsb = 0;
            bool cur_vec = false;
            while (i < n && toks[i] != ")") {
                if (toks[i] == ",") { ++i; continue; }
                if (is_dir_kw(toks[i])) {
                    ansi_mode = true;
                    ansi_dir = kw_to_dir(toks[i++]);
                    cur_vec = false; cur_msb = cur_lsb = 0;
                    while (i < n && is_net_decl_kw(toks[i])) ++i;
                    if (i < n && toks[i] == "[") cur_vec = parse_range(toks, i, cur_msb, cur_lsb);
                    continue;
                }
                if (is_net_decl_kw(toks[i])) {
                    ++i;
                    if (i < n && toks[i] == "[") cur_vec = parse_range(toks, i, cur_msb, cur_lsb);
                    continue;
                }
                if (toks[i] == "[") {
                    cur_vec = parse_range(toks, i, cur_msb, cur_lsb);
                    continue;
                }
                const std::string pname = toks[i++];
                if (mod.ports.find(pname) == mod.ports.end()) {
                    mod.port_order.push_back(pname);
                }
                VPortDecl pd;
                pd.name = pname;
                pd.dir = ansi_mode ? ansi_dir : PinDir::Input;
                pd.is_vec = cur_vec;
                pd.msb = cur_msb;
                pd.lsb = cur_lsb;
                mod.ports[pname] = std::move(pd);
            }
            if (i < n && toks[i] == ")") ++i;
        }
        if (i < n && toks[i] == ";") ++i;

        // Module body
        while (i < n && toks[i] != "endmodule") {
            const std::string& t = toks[i];
            if (t == ";") { ++i; continue; }
            if (is_dir_kw(t)) {
                const PinDir d = kw_to_dir(t);
                ++i;
                while (i < n && is_net_decl_kw(toks[i])) ++i;
                int msb = 0, lsb = 0;
                const bool is_vec = (i < n && toks[i] == "[") && parse_range(toks, i, msb, lsb);
                while (i < n && toks[i] != ";") {
                    if (toks[i] == ",") { ++i; continue; }
                    const std::string pname = toks[i++];
                    auto& pd = mod.ports[pname];
                    if (pd.name.empty()) mod.port_order.push_back(pname);
                    pd.name = pname;
                    pd.dir = d;
                    pd.is_vec = is_vec;
                    pd.msb = msb;
                    pd.lsb = lsb;
                }
                if (i < n && toks[i] == ";") ++i;
            } else if (is_net_decl_kw(t)) {
                ++i;
                while (i < n && is_net_decl_kw(toks[i])) ++i;
                int msb = 0, lsb = 0;
                const bool is_vec = (i < n && toks[i] == "[") && parse_range(toks, i, msb, lsb);
                while (i < n && toks[i] != ";") {
                    if (toks[i] == ",") { ++i; continue; }
                    const std::string wname = toks[i++];
                    // Handle initialized wire `wire x = expr;`
                    if (i < n && toks[i] == "=") {
                        ++i;
                        auto rhs = parse_v_expr(toks, i, mod);
                        VAssign asg;
                        if (is_vec) {
                            const int step = (msb >= lsb) ? -1 : 1;
                            for (int b = msb; ; b += step) {
                                asg.lhs.push_back(wname + "[" + std::to_string(b) + "]");
                                if (b == lsb) break;
                            }
                        } else {
                            asg.lhs.push_back(wname);
                        }
                        asg.rhs = std::move(rhs);
                        mod.assigns.push_back(std::move(asg));
                    }
                    mod.wires[wname] = VWireRange{msb, lsb, is_vec};
                }
                if (i < n && toks[i] == ";") ++i;
            } else if (t == "parameter" || t == "localparam") {
                while (i < n && toks[i] != ";") ++i;
                if (i < n) ++i;
            } else if (t == "assign") {
                ++i;
                auto lhs = parse_v_expr(toks, i, mod);
                if (i < n && toks[i] == "=") ++i;
                auto rhs = parse_v_expr(toks, i, mod);
                if (!lhs.empty() && !rhs.empty()) {
                    mod.assigns.push_back(VAssign{std::move(lhs), std::move(rhs)});
                }
                while (i < n && toks[i] != ";") ++i;
                if (i < n) ++i;
            } else if (i + 1 < n) {
                // Instantiation: <cell_type> [#(...)] <inst_name> ( ... );
                const std::string cell_type = toks[i++];
                if (i < n && toks[i] == "#") {
                    ++i;
                    skip_balanced_parens(toks, i);
                }
                if (i >= n) break;
                const std::string inst_name = toks[i++];
                if (i < n && toks[i] == "(") {
                    ++i;
                    VInst vi;
                    vi.cell_type = cell_type;
                    vi.name = inst_name;
                    vi.named = true;
                    bool decided = false;
                    while (i < n && toks[i] != ")") {
                        if (toks[i] == ",") { ++i; continue; }
                        if (toks[i] == "." && i + 1 < n) {
                            decided = true;
                            vi.named = true;
                            ++i;
                            const std::string pname = toks[i++];
                            std::vector<std::string> expr;
                            if (i < n && toks[i] == "(") {
                                ++i;
                                if (i < n && toks[i] != ")") {
                                    expr = parse_v_expr(toks, i, mod);
                                }
                                while (i < n && toks[i] != ")") ++i;
                                if (i < n && toks[i] == ")") ++i;
                            }
                            vi.named_conns.emplace_back(pname, std::move(expr));
                        } else {
                            if (!decided) {
                                decided = true;
                                vi.named = false;
                            }
                            auto expr = parse_v_expr(toks, i, mod);
                            vi.pos_conns.push_back(std::move(expr));
                            while (i < n && toks[i] != "," && toks[i] != ")") ++i;
                        }
                    }
                    if (i < n && toks[i] == ")") ++i;
                    while (i < n && toks[i] != ";") ++i;
                    if (i < n) ++i;
                    instantiated_types.insert(vi.cell_type);
                    mod.insts.push_back(std::move(vi));
                } else {
                    while (i < n && toks[i] != ";") ++i;
                    if (i < n) ++i;
                }
            } else {
                ++i;
            }
        }
        if (i < n && toks[i] == "endmodule") ++i;

        module_order.push_back(mod.name);
        modules[mod.name] = std::move(mod);
    }

    if (modules.empty()) {
        res.ok = false;
        res.errors = 1;
        res.messages.push_back("No Verilog module definitions found.");
        return res;
    }

    std::string top_name = top_override;
    if (top_name.empty() || modules.find(top_name) == modules.end()) {
        top_name.clear();
        for (const auto& mname : module_order) {
            if (instantiated_types.find(mname) == instantiated_types.end()) {
                top_name = mname;
                break;
            }
        }
        if (top_name.empty()) top_name = module_order.back();
    }

    const VModule& top_mod = modules[top_name];
    design.top_module = top_name;
    design.name = top_name;
    design.hierarchy.clear();

    UnionFindStr net_uf;
    std::unordered_map<std::string, ObjId> leaf_net_cache;
    std::vector<std::tuple<ObjId, std::string, PinDir, std::string, bool>> pending_conns;
    std::unordered_map<std::string, std::string> empty_bindings;

    flatten_verilog_module(top_mod, top_name, "", modules, empty_bindings,
                           design, net_uf, leaf_net_cache, pending_conns, 0);

    auto get_or_create_net = [&](const std::string& raw_name, bool is_clk_pin) -> ObjId {
        const std::string canon = net_uf.find(raw_name);
        ObjId nid = design.find_net(canon);
        if (nid == INVALID_ID) {
            nid = design.add_net(canon, infer_net_use(canon, is_clk_pin));
        } else if (is_clk_pin) {
            design.nets[nid].use = NetUse::Clock;
        }
        return nid;
    };

    // Create top-level primary ports & connect their nets
    for (const auto& pname : top_mod.port_order) {
        auto pit = top_mod.ports.find(pname);
        if (pit == top_mod.ports.end()) continue;
        const VPortDecl& pd = pit->second;
        for (const auto& bit_name : pd.bit_names()) {
            const ObjId port_id = design.add_port(bit_name, pd.dir);
            const ObjId nid = get_or_create_net(bit_name, false);
            design.add_pin_to_port(port_id, nid);
        }
    }

    // Create leaf instance pins attached to resolved canonical nets
    for (const auto& [iid, pin_name, pdir, raw_net, is_clk] : pending_conns) {
        if (raw_net.empty() || raw_net == "1'bx") continue;
        const ObjId nid = get_or_create_net(raw_net, is_clk);
        PointI off{design.instances[iid].width / 2, design.instances[iid].height / 2};
        double cap = 0.002;
        if (design.instances[iid].cell_id < design.lib.cells.size()) {
            const Cell& c = design.lib.cells[design.instances[iid].cell_id];
            const int cpi = c.find_pin(pin_name);
            if (cpi >= 0) {
                off = c.pins[static_cast<size_t>(cpi)].offset;
                cap = c.pins[static_cast<size_t>(cpi)].cap_pf;
            }
        }
        design.add_pin_to_inst(iid, pin_name, pdir, nid, off, cap, is_clk);
    }

    design.tech.ensure_default_layers();
    design.sync_instance_sizes_from_lib();
    design.rebuild_maps();
    res.messages.push_back("Parsed structural Verilog top='" + top_name + "': " +
                           std::to_string(design.instances.size()) + " instances, " +
                           std::to_string(design.ports.size()) + " ports, " +
                           std::to_string(design.nets.size()) + " nets, " +
                           std::to_string(design.hierarchy.size()) + " hier modules.");
    return res;
}

// =====================================================================
// Structural Verilog Writer
// =====================================================================

namespace {

std::string verilog_escape(const std::string& name) {
    if (name.empty()) return "_unnamed";
    bool needs_esc = std::isdigit(static_cast<unsigned char>(name[0])) != 0;
    for (char c : name) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$')) {
            needs_esc = true;
            break;
        }
    }
    return needs_esc ? ("\\" + name + " ") : name;
}

} // namespace

bool write_structural_verilog(const std::string& path, const Design& design) {
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;

    const std::string mod_name = design.top_module.empty() ?
        (design.name.empty() ? "top" : design.name) : design.top_module;
    ofs << "// Exported by EDA STUDIO\n";
    ofs << "module " << verilog_escape(mod_name) << " (\n";
    for (size_t i = 0; i < design.ports.size(); ++i) {
        ofs << "  " << verilog_escape(design.ports[i].name)
            << (i + 1 < design.ports.size() ? "," : "") << "\n";
    }
    ofs << ");\n\n";

    std::unordered_set<std::string> port_names;
    for (const auto& port : design.ports) {
        port_names.insert(port.name);
        const char* dir_s = (port.dir == PinDir::Output) ? "output" :
                            (port.dir == PinDir::InOut ? "inout" : "input");
        ofs << "  " << dir_s << " " << verilog_escape(port.name) << ";\n";
    }
    ofs << "\n";

    for (const auto& net : design.nets) {
        if (port_names.count(net.name)) continue;
        ofs << "  wire " << verilog_escape(net.name) << ";\n";
    }
    ofs << "\n";

    for (const auto& inst : design.instances) {
        ofs << "  " << verilog_escape(inst.cell_name) << " " << verilog_escape(inst.name) << " (";
        bool first = true;
        for (ObjId pid : inst.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& pin = design.pins[pid];
            if (pin.net_id >= design.nets.size()) continue;
            if (!first) ofs << ", ";
            ofs << "." << verilog_escape(pin.name) << "("
                << verilog_escape(design.nets[pin.net_id].name) << ")";
            first = false;
        }
        ofs << ");\n";
    }
    ofs << "\nendmodule\n";
    return ofs.good();
}

// =====================================================================
// Yosys JSON Parser (with Multi-Module Hierarchy Flattening)
// =====================================================================

namespace {

bool yosys_attr_is_true(const json& attrs, const char* key) {
    if (!attrs.is_object() || !attrs.contains(key)) return false;
    const auto& v = attrs[key];
    if (v.is_boolean()) return v.get<bool>();
    if (v.is_number_integer()) return v.get<int64_t>() != 0;
    if (v.is_string()) {
        const std::string s = v.get<std::string>();
        return s.find('1') != std::string::npos;
    }
    return false;
}

ObjId yosys_bit_to_net(
    const json& bit_val,
    const std::string& hier_prefix,
    const std::unordered_map<int64_t, std::string>& bit_name_map,
    const std::unordered_map<int64_t, ObjId>& parent_bit_to_net,
    Design& design,
    std::unordered_map<int64_t, ObjId>& local_bit_to_net,
    bool is_clk_pin = false)
{
    if (bit_val.is_string()) {
        const std::string c = bit_val.get<std::string>();
        if (c == "0") {
            ObjId nid = design.find_net("__const_0__");
            if (nid == INVALID_ID) nid = design.add_net("__const_0__", NetUse::Ground);
            return nid;
        }
        if (c == "1") {
            ObjId nid = design.find_net("__const_1__");
            if (nid == INVALID_ID) nid = design.add_net("__const_1__", NetUse::Power);
            return nid;
        }
        return INVALID_ID; // "x" or "z"
    }
    if (!bit_val.is_number_integer()) return INVALID_ID;
    const int64_t b = bit_val.get<int64_t>();

    auto lit = local_bit_to_net.find(b);
    if (lit != local_bit_to_net.end()) {
        if (is_clk_pin && lit->second < design.nets.size()) {
            design.nets[lit->second].use = NetUse::Clock;
        }
        return lit->second;
    }

    auto pit = parent_bit_to_net.find(b);
    if (pit != parent_bit_to_net.end()) {
        local_bit_to_net[b] = pit->second;
        if (is_clk_pin && pit->second < design.nets.size()) {
            design.nets[pit->second].use = NetUse::Clock;
        }
        return pit->second;
    }

    std::string nname;
    auto nit = bit_name_map.find(b);
    if (nit != bit_name_map.end() && !nit->second.empty()) {
        nname = hier_prefix.empty() ? nit->second : (hier_prefix + "/" + nit->second);
    } else {
        nname = (hier_prefix.empty() ? "net_" : (hier_prefix + "/net_")) + std::to_string(b);
    }
    // Avoid accidental collisions
    ObjId nid = design.find_net(nname);
    if (nid == INVALID_ID) {
        nid = design.add_net(nname, infer_net_use(nname, is_clk_pin));
    } else if (is_clk_pin) {
        design.nets[nid].use = NetUse::Clock;
    }
    local_bit_to_net[b] = nid;
    return nid;
}

void build_yosys_bit_names(const json& mod_j, std::unordered_map<int64_t, std::string>& bit_name_map) {
    bit_name_map.clear();
    std::unordered_map<int64_t, bool> is_hidden;

    auto record = [&](const std::string& base_name, const json& bits, bool hidden) {
        if (!bits.is_array()) return;
        const bool vec = bits.size() > 1;
        for (size_t k = 0; k < bits.size(); ++k) {
            if (!bits[k].is_number_integer()) continue;
            const int64_t b = bits[k].get<int64_t>();
            std::string nm = vec ? (base_name + "[" + std::to_string(k) + "]") : base_name;
            auto it = bit_name_map.find(b);
            if (it == bit_name_map.end() || (is_hidden[b] && !hidden)) {
                bit_name_map[b] = std::move(nm);
                is_hidden[b] = hidden;
            }
        }
    };

    if (mod_j.contains("ports") && mod_j["ports"].is_object()) {
        for (auto it = mod_j["ports"].begin(); it != mod_j["ports"].end(); ++it) {
            if (it.value().contains("bits")) record(it.key(), it.value()["bits"], false);
        }
    }
    if (mod_j.contains("netnames") && mod_j["netnames"].is_object()) {
        for (auto it = mod_j["netnames"].begin(); it != mod_j["netnames"].end(); ++it) {
            const bool hidden = it.value().value("hide_name", 0) != 0;
            if (it.value().contains("bits")) record(it.key(), it.value()["bits"], hidden);
        }
    }
}

void flatten_yosys_module(
    const json& all_modules,
    const std::string& mod_name,
    const std::string& hier_path,
    const std::string& parent_path,
    const std::unordered_map<int64_t, ObjId>& parent_bit_to_net,
    Design& design,
    int depth)
{
    if (depth > 64 || !all_modules.contains(mod_name)) return;
    const json& mod_j = all_modules[mod_name];
    std::unordered_map<int64_t, std::string> bit_name_map;
    build_yosys_bit_names(mod_j, bit_name_map);

    const std::string net_prefix = parent_path.empty() ? "" : hier_path;
    std::unordered_map<int64_t, ObjId> local_bit_to_net;

    // Top-level ports
    if (parent_path.empty() && mod_j.contains("ports") && mod_j["ports"].is_object()) {
        for (auto it = mod_j["ports"].begin(); it != mod_j["ports"].end(); ++it) {
            const std::string pname = it.key();
            const json& pj = it.value();
            const std::string dir_s = to_lower(pj.value("direction", "input"));
            PinDir pdir = PinDir::Input;
            if (dir_s == "output") pdir = PinDir::Output;
            else if (dir_s == "inout") pdir = PinDir::InOut;
            if (!pj.contains("bits") || !pj["bits"].is_array()) continue;
            const auto& bits = pj["bits"];
            const bool vec = bits.size() > 1;
            for (size_t k = 0; k < bits.size(); ++k) {
                const std::string bpname = vec ? (pname + "[" + std::to_string(k) + "]") : pname;
                const ObjId port_id = design.add_port(bpname, pdir);
                ObjId nid = INVALID_ID;
                if (bits[k].is_number_integer()) {
                    const int64_t b = bits[k].get<int64_t>();
                    nid = design.find_net(bpname);
                    if (nid == INVALID_ID) nid = design.add_net(bpname, infer_net_use(bpname, false));
                    local_bit_to_net[b] = nid;
                } else {
                    nid = yosys_bit_to_net(bits[k], net_prefix, bit_name_map,
                                           parent_bit_to_net, design, local_bit_to_net, false);
                }
                if (nid != INVALID_ID) design.add_pin_to_port(port_id, nid);
            }
        }
    }

    HierModule hm;
    hm.name = hier_path;
    hm.parent = parent_path;

    if (mod_j.contains("cells") && mod_j["cells"].is_object()) {
        for (auto it = mod_j["cells"].begin(); it != mod_j["cells"].end(); ++it) {
            std::string cname = it.key();
            if (!cname.empty() && cname[0] == '\\') cname.erase(0, 1);
            const json& cj = it.value();
            const std::string ctype = cj.value("type", "");
            const std::string full_name = parent_path.empty() ? cname : (hier_path + "/" + cname);

            // Check if this cell is a hierarchical submodule in Yosys JSON
            bool is_submod = false;
            if (all_modules.contains(ctype) && design.lib.find_cell(ctype) == INVALID_ID) {
                const json& sub_j = all_modules[ctype];
                const bool blackbox = sub_j.contains("attributes") &&
                                      yosys_attr_is_true(sub_j["attributes"], "blackbox");
                const bool has_cells = sub_j.contains("cells") && sub_j["cells"].is_object() &&
                                       !sub_j["cells"].empty();
                is_submod = !blackbox && has_cells;
            }

            if (is_submod) {
                const json& sub_j = all_modules[ctype];
                hm.child_modules.push_back(full_name);
                std::unordered_map<int64_t, ObjId> child_bind;
                if (cj.contains("connections") && cj["connections"].is_object() &&
                    sub_j.contains("ports") && sub_j["ports"].is_object()) {
                    for (auto cit = cj["connections"].begin(); cit != cj["connections"].end(); ++cit) {
                        if (!sub_j["ports"].contains(cit.key())) continue;
                        const auto& sub_bits = sub_j["ports"][cit.key()]["bits"];
                        const auto& par_bits = cit.value();
                        if (!sub_bits.is_array() || !par_bits.is_array()) continue;
                        const size_t cnt = std::min(sub_bits.size(), par_bits.size());
                        for (size_t k = 0; k < cnt; ++k) {
                            if (!sub_bits[k].is_number_integer()) continue;
                            ObjId nid = yosys_bit_to_net(par_bits[k], net_prefix, bit_name_map,
                                                         parent_bit_to_net, design, local_bit_to_net, false);
                            if (nid != INVALID_ID) {
                                child_bind[sub_bits[k].get<int64_t>()] = nid;
                            }
                        }
                    }
                }
                flatten_yosys_module(all_modules, ctype, full_name, hier_path, child_bind, design, depth + 1);
                continue;
            }

            // Leaf cell instance
            const ObjId iid = design.add_instance(full_name, ctype, parent_path.empty() ? mod_name : hier_path);
            hm.instances.push_back(full_name);
            const Cell* cell = (design.instances[iid].cell_id < design.lib.cells.size())
                                   ? &design.lib.cells[design.instances[iid].cell_id]
                                   : nullptr;
            if (cell) {
                design.instances[iid].is_macro = cell->is_macro();
                const std::string up_name = to_lower(cell->name);
                if (cell->cell_class == CellClass::Buffer &&
                    (up_name.find("clk") != std::string::npos)) {
                    design.instances[iid].is_clock_buffer = true;
                }
            }

            const json empty_obj = json::object();
            const json& pdirs = (cj.contains("port_directions") && cj["port_directions"].is_object())
                                    ? cj["port_directions"] : empty_obj;

            if (cj.contains("connections") && cj["connections"].is_object()) {
                for (auto cit = cj["connections"].begin(); cit != cj["connections"].end(); ++cit) {
                    const std::string pin_base = cit.key();
                    const auto& bits = cit.value();
                    if (!bits.is_array() || bits.empty()) continue;
                    const std::string exp_dir = pdirs.contains(pin_base) && pdirs[pin_base].is_string()
                                                    ? pdirs[pin_base].get<std::string>() : "";

                    auto attach = [&](const std::string& pname, const json& bit_val) {
                        bool is_clk = false;
                        PointI off{design.instances[iid].width / 2, design.instances[iid].height / 2};
                        double cap = 0.002;
                        if (cell) {
                            const int cpi = cell->find_pin(pname);
                            if (cpi >= 0) {
                                const auto& cpd = cell->pins[static_cast<size_t>(cpi)];
                                is_clk = cpd.is_clock;
                                off = cpd.offset;
                                cap = cpd.cap_pf;
                            }
                        }
                        if (!is_clk) {
                            const std::string lo = to_lower(pname);
                            if (lo == "clk" || lo == "ck" || lo == "clock") is_clk = true;
                        }
                        const ObjId nid = yosys_bit_to_net(bit_val, net_prefix, bit_name_map,
                                                           parent_bit_to_net, design, local_bit_to_net, is_clk);
                        if (nid == INVALID_ID) return;
                        const PinDir pdir = infer_pin_dir(cell, pname, exp_dir);
                        design.add_pin_to_inst(iid, pname, pdir, nid, off, cap, is_clk);
                    };

                    if (bits.size() == 1 || (cell && cell->find_pin(pin_base) >= 0)) {
                        attach(pin_base, bits[0]);
                    } else {
                        for (size_t k = 0; k < bits.size(); ++k) {
                            attach(pin_base + "[" + std::to_string(k) + "]", bits[k]);
                        }
                    }
                }
            }
        }
    }

    design.hierarchy.push_back(std::move(hm));
}

} // namespace

ParseResult parse_yosys_json(const std::string& path, Design& design,
                             const std::string& top_override) {
    std::string content;
    if (!read_file_all(path, content)) {
        ParseResult res;
        res.ok = false;
        res.format = "yosys_json";
        res.errors = 1;
        res.messages.push_back("Failed to open Yosys JSON file: " + path);
        return res;
    }
    ParseResult res = parse_yosys_json_string(content, design, top_override);
    if (res.ok && design.source_info.empty()) design.source_info = path;
    return res;
}

ParseResult parse_yosys_json_string(const std::string& content, Design& design,
                                    const std::string& top_override) {
    ParseResult res;
    res.format = "yosys_json";
    json j;
    try {
        j = json::parse(content);
    } catch (const std::exception& ex) {
        res.ok = false;
        res.errors = 1;
        res.messages.push_back(std::string("JSON parse error: ") + ex.what());
        return res;
    }

    if (!j.contains("modules") || !j["modules"].is_object() || j["modules"].empty()) {
        res.ok = false;
        res.errors = 1;
        res.messages.push_back("Yosys JSON contains no 'modules' object.");
        return res;
    }
    const json& mods = j["modules"];

    std::string top_name = top_override;
    if (top_name.empty() || !mods.contains(top_name)) {
        top_name.clear();
        // 1. Check attributes.top
        for (auto it = mods.begin(); it != mods.end(); ++it) {
            if (it.value().contains("attributes") &&
                yosys_attr_is_true(it.value()["attributes"], "top")) {
                top_name = it.key();
                break;
            }
        }
    }
    if (top_name.empty()) {
        // 2. Module not referenced as a cell type in any other module
        std::unordered_set<std::string> referenced;
        for (auto it = mods.begin(); it != mods.end(); ++it) {
            if (!it.value().contains("cells") || !it.value()["cells"].is_object()) continue;
            for (auto cit = it.value()["cells"].begin(); cit != it.value()["cells"].end(); ++cit) {
                referenced.insert(cit.value().value("type", ""));
            }
        }
        for (auto it = mods.begin(); it != mods.end(); ++it) {
            if (!referenced.count(it.key())) {
                top_name = it.key();
                break;
            }
        }
    }
    if (top_name.empty()) top_name = mods.begin().key();

    design.top_module = top_name;
    design.name = top_name;
    design.hierarchy.clear();

    std::unordered_map<int64_t, ObjId> empty_parent_map;
    flatten_yosys_module(mods, top_name, top_name, "", empty_parent_map, design, 0);

    design.tech.ensure_default_layers();
    design.sync_instance_sizes_from_lib();
    design.rebuild_maps();
    res.messages.push_back("Parsed Yosys JSON top='" + top_name + "': " +
                           std::to_string(design.instances.size()) + " instances, " +
                           std::to_string(design.ports.size()) + " ports, " +
                           std::to_string(design.nets.size()) + " nets, " +
                           std::to_string(design.hierarchy.size()) + " hier modules.");
    return res;
}

} // namespace edastudio
