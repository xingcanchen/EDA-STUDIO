#include "edastudio/power_ir.hpp"

#include <Eigen/IterativeLinearSolvers>
#include <Eigen/Sparse>
#include <Eigen/SparseCholesky>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace edastudio {

namespace {

const Cell* lookup_cell(const Design& design, const Instance& inst) {
    if (inst.cell_id != INVALID_ID && inst.cell_id < design.lib.cells.size()) {
        return &design.lib.cells[inst.cell_id];
    }
    if (!inst.cell_name.empty()) {
        ObjId cid = design.lib.find_cell(inst.cell_name);
        if (cid != INVALID_ID && cid < design.lib.cells.size()) {
            return &design.lib.cells[cid];
        }
    }
    return nullptr;
}

double average_wire_cap_pf_per_um(const Design& design) {
    double sum = 0.0;
    size_t count = 0;
    for (const auto& layer : design.tech.layers) {
        if (layer.type == LayerType::Routing && layer.cap_pf_per_um > 0.0) {
            sum += layer.cap_pf_per_um;
            count++;
        }
    }
    if (count > 0) {
        return sum / static_cast<double>(count);
    }
    return 0.00018;
}

bool is_pad_node(int ix, int iy, int nx, int ny, const std::string& pad_mode) {
    if (pad_mode == "corners") {
        return (ix == 0 || ix == nx - 1) && (iy == 0 || iy == ny - 1);
    }
    if (pad_mode == "top_bottom") {
        return (iy == 0 || iy == ny - 1);
    }
    // Default: "perimeter"
    return (ix == 0 || ix == nx - 1 || iy == 0 || iy == ny - 1);
}

RectI pick_power_bounds(const Design& design) {
    if (design.die_area.valid() && !design.die_area.empty()) {
        return design.die_area;
    }
    if (design.core_area.valid() && !design.core_area.empty()) {
        return design.core_area;
    }
    return RectI{0, 0, 100000, 100000};
}

} // namespace

PowerIRResult run_power_ir(const Design& design, const PowerParams& params) {
    const auto t0 = std::chrono::steady_clock::now();

    PowerIRResult res;
    res.voltage_v = params.voltage_v > 0.0 ? params.voltage_v : 1.1;
    res.frequency_ghz = std::max(0.0, params.frequency_ghz);
    res.model_note = "Engineering approximation (not foundry sign-off IR/EM).";

    const double v = res.voltage_v;
    const double f_ghz = res.frequency_ghz;
    const double alpha_sig = std::max(0.0, params.switching_activity);
    const double alpha_clk = std::max(0.0, params.clock_activity);
    const double leak_scale = std::max(0.0, params.leakage_scale);

    double v_nom = design.lib.voltage_v > 0.0 ? design.lib.voltage_v
                   : (design.tech.nominal_voltage > 0.0 ? design.tech.nominal_voltage : v);
    const double v_scale = v / v_nom;
    const double v_scale_sq = v_scale * v_scale;

    // Detect whether Liberty-originated leakage/energy data is present
    if (!design.lib.source_path.empty()) {
        res.used_liberty_data = true;
    }
    for (const auto& cell : design.lib.cells) {
        if (std::abs(cell.leakage_nw - 1.0) > 1e-12 ||
            std::abs(cell.internal_energy_pj - 0.005) > 1e-12) {
            res.used_liberty_data = true;
            break;
        }
    }

    const size_t n_inst = design.instances.size();
    std::vector<double> inst_sw_mw(n_inst, 0.0);
    std::vector<double> inst_int_mw(n_inst, 0.0);
    std::vector<double> inst_clk_mw(n_inst, 0.0);
    std::vector<double> inst_leak_mw(n_inst, 0.0);
    std::vector<double> inst_total_mw(n_inst, 0.0);

    // 1. Per-net switching power: 0.5 * alpha * C_load[pF] * V^2 * f[GHz] -> mW
    //    Check units: 1 pF * 1 V^2 * 1 GHz = 1e-12 F * 1 V^2 * 1e9 Hz = 1e-3 W = 1 mW.
    const double wire_c_pf_per_um = average_wire_cap_pf_per_um(design);
    double extra_port_clock_mw = 0.0;
    double extra_port_sw_mw = 0.0;

    for (size_t net_id = 0; net_id < design.nets.size(); ++net_id) {
        const Net& net = design.nets[net_id];
        if (net.use == NetUse::Power || net.use == NetUse::Ground) continue;

        double sink_cap_pf = 0.0;
        std::vector<ObjId> driver_insts;
        bool has_port_driver = false;
        size_t sink_count = 0;

        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& pin = design.pins[pid];
            if (pin.inst_id == INVALID_ID) {
                if (pin.port_id < design.ports.size()) {
                    const Port& port = design.ports[pin.port_id];
                    if (port.dir == PinDir::Input) {
                        has_port_driver = true;
                    } else if (port.dir == PinDir::Output) {
                        sink_count++;
                        sink_cap_pf += std::max(0.0, pin.cap_pf);
                    }
                }
            } else if (pin.inst_id < n_inst) {
                if (pin.dir == PinDir::Output) {
                    driver_insts.push_back(pin.inst_id);
                } else if (pin.dir == PinDir::Input) {
                    sink_count++;
                    sink_cap_pf += std::max(0.0, pin.cap_pf);
                }
            }
        }

        if (driver_insts.empty() && !has_port_driver) continue;

        double wl_um = 0.0;
        if (net.is_routed && net.routed_wl > 0) {
            wl_um = design.tech.dbu_to_um(net.routed_wl);
        } else {
            wl_um = design.tech.dbu_to_um(design.compute_net_hpwl(static_cast<ObjId>(net_id)));
        }
        wl_um = std::max(0.0, wl_um);

        double c_load_pf = sink_cap_pf + wl_um * wire_c_pf_per_um;
        if (c_load_pf <= 0.0 && sink_count == 0) {
            c_load_pf = std::max(0.0, params.default_load_pf);
        }

        const bool is_clk_net = (net.use == NetUse::Clock);
        const double alpha = is_clk_net ? alpha_clk : alpha_sig;
        const double p_sw_mw = 0.5 * alpha * c_load_pf * (v * v) * f_ghz;

        if (!driver_insts.empty()) {
            const double share = p_sw_mw / static_cast<double>(driver_insts.size());
            for (ObjId iid : driver_insts) {
                if (is_clk_net) {
                    inst_clk_mw[iid] += share;
                } else {
                    inst_sw_mw[iid] += share;
                }
            }
        } else if (has_port_driver) {
            if (is_clk_net) {
                extra_port_clock_mw += p_sw_mw;
            } else {
                extra_port_sw_mw += p_sw_mw;
            }
        }
    }

    // 2. Per-instance internal and leakage power
    //    Internal: E_int[pJ] * alpha * f[GHz] * (V / V_nom)^2 -> mW (1 pJ * 1 GHz = 1 mW)
    //    Leakage:  P_leak[nW] * leakage_scale * (V / V_nom) * 1e-6 -> mW
    std::unordered_map<std::string, ModulePower> mod_map;

    const RectI bounds = pick_power_bounds(design);
    const double bw = std::max(1.0, static_cast<double>(bounds.width()));
    const double bh = std::max(1.0, static_cast<double>(bounds.height()));

    res.heatmap_nx = std::max(1, params.heatmap_nx);
    res.heatmap_ny = std::max(1, params.heatmap_ny);
    res.power_heatmap_mw.assign(static_cast<size_t>(res.heatmap_nx) * static_cast<size_t>(res.heatmap_ny), 0.0f);

    double total_inst_mw = 0.0;

    for (size_t i = 0; i < n_inst; ++i) {
        const Instance& inst = design.instances[i];
        const Cell* cell = lookup_cell(design, inst);

        const double e_int_pj = cell ? std::max(0.0, cell->internal_energy_pj) : 0.005;
        const double p_leak_nw = cell ? std::max(0.0, cell->leakage_nw) : 1.0;
        const bool is_seq = cell && cell->is_sequential();
        const bool is_clk_cell = inst.is_clock_buffer || is_seq;

        if (is_clk_cell) {
            inst_clk_mw[i] += e_int_pj * alpha_clk * f_ghz * v_scale_sq;
        } else {
            inst_int_mw[i] += e_int_pj * alpha_sig * f_ghz * v_scale_sq;
        }
        inst_leak_mw[i] = p_leak_nw * leak_scale * v_scale * 1e-6;

        const double dyn_nonclk_mw = inst_sw_mw[i] + inst_int_mw[i];
        inst_total_mw[i] = dyn_nonclk_mw + inst_clk_mw[i] + inst_leak_mw[i];

        res.switching_power_mw += inst_sw_mw[i];
        res.internal_power_mw += inst_int_mw[i];
        res.clock_power_mw += inst_clk_mw[i];
        res.leakage_power_mw += inst_leak_mw[i];
        total_inst_mw += inst_total_mw[i];

        // Module breakdown
        const std::string mpath = inst.module_path.empty() ? "(top)" : inst.module_path;
        ModulePower& mp = mod_map[mpath];
        mp.module_path = mpath;
        mp.inst_count++;
        mp.dynamic_mw += dyn_nonclk_mw;
        mp.clock_mw += inst_clk_mw[i];
        mp.leakage_mw += inst_leak_mw[i];
        mp.total_mw += inst_total_mw[i];

        // 2D Power heatmap
        const PointI c = inst.center();
        const double ux = std::clamp((static_cast<double>(c.x - bounds.x0)) / bw, 0.0, 0.9999999);
        const double uy = std::clamp((static_cast<double>(c.y - bounds.y0)) / bh, 0.0, 0.9999999);
        const int hx = std::min(res.heatmap_nx - 1, std::max(0, static_cast<int>(ux * res.heatmap_nx)));
        const int hy = std::min(res.heatmap_ny - 1, std::max(0, static_cast<int>(uy * res.heatmap_ny)));
        res.power_heatmap_mw[static_cast<size_t>(hy) * static_cast<size_t>(res.heatmap_nx) +
                             static_cast<size_t>(hx)] += static_cast<float>(inst_total_mw[i]);
    }

    res.switching_power_mw += extra_port_sw_mw;
    res.clock_power_mw += extra_port_clock_mw;
    res.dynamic_power_mw = res.switching_power_mw + res.internal_power_mw;
    res.total_power_mw = res.dynamic_power_mw + res.clock_power_mw + res.leakage_power_mw;

    res.module_breakdown.reserve(mod_map.size());
    for (auto& kv : mod_map) {
        res.module_breakdown.push_back(std::move(kv.second));
    }
    std::sort(res.module_breakdown.begin(), res.module_breakdown.end(),
              [](const ModulePower& a, const ModulePower& b) { return a.total_mw > b.total_mw; });

    // Top-N instances (in uW)
    std::vector<size_t> order(n_inst);
    for (size_t i = 0; i < n_inst; ++i) order[i] = i;
    const size_t top_n = std::min<size_t>(20, n_inst);
    std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(top_n), order.end(),
                      [&](size_t a, size_t b) { return inst_total_mw[a] > inst_total_mw[b]; });
    res.top_instances.reserve(top_n);
    for (size_t k = 0; k < top_n; ++k) {
        const size_t i = order[k];
        InstPower ip;
        ip.inst_id = design.instances[i].id;
        ip.name = design.instances[i].name;
        ip.dynamic_uw = (inst_sw_mw[i] + inst_int_mw[i]) * 1000.0;
        ip.clock_uw = inst_clk_mw[i] * 1000.0;
        ip.leakage_uw = inst_leak_mw[i] * 1000.0;
        ip.total_uw = inst_total_mw[i] * 1000.0;
        res.top_instances.push_back(std::move(ip));
    }

    // 3. Static IR Drop resistive mesh solver: G * V_drop = I
    //    Units: I in mA (= P_mw / V_v), G in S (= 1 / Ohm) -> V_drop in mV.
    if (params.solve_ir_drop && params.grid_nx >= 2 && params.grid_ny >= 2) {
        const int nx = params.grid_nx;
        const int ny = params.grid_ny;
        const int n_nodes = nx * ny;

        res.grid_nx = nx;
        res.grid_ny = ny;
        res.current_map_ma.assign(static_cast<size_t>(n_nodes), 0.0f);
        res.voltage_map_v.assign(static_cast<size_t>(n_nodes), static_cast<float>(v));
        res.ir_drop_map_mv.assign(static_cast<size_t>(n_nodes), 0.0f);

        const double dx_um = std::max(1e-3, design.tech.dbu_to_um(bounds.width()) / static_cast<double>(nx - 1));
        const double dy_um = std::max(1e-3, design.tech.dbu_to_um(bounds.height()) / static_cast<double>(ny - 1));
        const double stripe_w_um = std::max(0.05, params.stripe_width_um);
        const double r_sq = std::max(1e-6, params.sheet_resistance_ohm_per_sq);

        const double rx = std::clamp(r_sq * (dx_um / stripe_w_um), 1e-4, 1e6);
        const double ry = std::clamp(r_sq * (dy_um / stripe_w_um), 1e-4, 1e6);
        const double gx = 1.0 / rx;
        const double gy = 1.0 / ry;

        // Distribute instance current bilinearly into the 4 surrounding mesh nodes
        std::vector<double> current_ma(static_cast<size_t>(n_nodes), 0.0);
        for (size_t i = 0; i < n_inst; ++i) {
            const double i_ma = inst_total_mw[i] / v;
            if (i_ma <= 0.0) continue;

            const PointI c = design.instances[i].center();
            const double u = std::clamp((static_cast<double>(c.x - bounds.x0) / bw) * static_cast<double>(nx - 1),
                                        0.0, static_cast<double>(nx - 1));
            const double w = std::clamp((static_cast<double>(c.y - bounds.y0) / bh) * static_cast<double>(ny - 1),
                                        0.0, static_cast<double>(ny - 1));

            const int ix0 = std::min(static_cast<int>(std::floor(u)), nx - 2);
            const int iy0 = std::min(static_cast<int>(std::floor(w)), ny - 2);
            const double fx = u - static_cast<double>(ix0);
            const double fy = w - static_cast<double>(iy0);

            current_ma[static_cast<size_t>(iy0 * nx + ix0)] += (1.0 - fx) * (1.0 - fy) * i_ma;
            current_ma[static_cast<size_t>(iy0 * nx + (ix0 + 1))] += fx * (1.0 - fy) * i_ma;
            current_ma[static_cast<size_t>((iy0 + 1) * nx + ix0)] += (1.0 - fx) * fy * i_ma;
            current_ma[static_cast<size_t>((iy0 + 1) * nx + (ix0 + 1))] += fx * fy * i_ma;
        }

        double peak_i = 0.0;
        for (int k = 0; k < n_nodes; ++k) {
            res.current_map_ma[static_cast<size_t>(k)] = static_cast<float>(current_ma[static_cast<size_t>(k)]);
            peak_i = std::max(peak_i, current_ma[static_cast<size_t>(k)]);
        }
        res.peak_current_ma = peak_i;

        // Dirichlet boundary elimination: map non-pad nodes to compact SPD system G_ff * v_f = I_f
        std::vector<int> free_idx(static_cast<size_t>(n_nodes), -1);
        int num_free = 0;
        for (int iy = 0; iy < ny; ++iy) {
            for (int ix = 0; ix < nx; ++ix) {
                if (!is_pad_node(ix, iy, nx, ny, params.pad_mode)) {
                    free_idx[static_cast<size_t>(iy * nx + ix)] = num_free++;
                }
            }
        }

        std::vector<double> v_drop_mv(static_cast<size_t>(n_nodes), 0.0);
        bool solved = true;

        if (num_free > 0 && total_inst_mw > 0.0) {
            using SpMat = Eigen::SparseMatrix<double>;
            using Triplet = Eigen::Triplet<double>;

            std::vector<Triplet> triplets;
            triplets.reserve(static_cast<size_t>(num_free) * 5);
            Eigen::VectorXd rhs(num_free);

            auto node_id = [nx](int ix, int iy) { return iy * nx + ix; };

            for (int iy = 0; iy < ny; ++iy) {
                for (int ix = 0; ix < nx; ++ix) {
                    const int id = node_id(ix, iy);
                    const int fu = free_idx[static_cast<size_t>(id)];
                    if (fu < 0) continue;

                    double diag = 0.0;
                    if (ix > 0) {
                        diag += gx;
                        const int fv = free_idx[static_cast<size_t>(node_id(ix - 1, iy))];
                        if (fv >= 0) triplets.emplace_back(fu, fv, -gx);
                    }
                    if (ix + 1 < nx) {
                        diag += gx;
                        const int fv = free_idx[static_cast<size_t>(node_id(ix + 1, iy))];
                        if (fv >= 0) triplets.emplace_back(fu, fv, -gx);
                    }
                    if (iy > 0) {
                        diag += gy;
                        const int fv = free_idx[static_cast<size_t>(node_id(ix, iy - 1))];
                        if (fv >= 0) triplets.emplace_back(fu, fv, -gy);
                    }
                    if (iy + 1 < ny) {
                        diag += gy;
                        const int fv = free_idx[static_cast<size_t>(node_id(ix, iy + 1))];
                        if (fv >= 0) triplets.emplace_back(fu, fv, -gy);
                    }

                    triplets.emplace_back(fu, fu, diag);
                    rhs[fu] = current_ma[static_cast<size_t>(id)];
                }
            }

            SpMat G(num_free, num_free);
            G.setFromTriplets(triplets.begin(), triplets.end());

            Eigen::VectorXd sol;
            bool ok_direct = false;
            if (num_free <= 25000) {
                Eigen::SimplicialLDLT<SpMat> ldlt;
                ldlt.compute(G);
                if (ldlt.info() == Eigen::Success) {
                    sol = ldlt.solve(rhs);
                    if (ldlt.info() == Eigen::Success) {
                        ok_direct = true;
                    }
                }
            }
            if (!ok_direct) {
                Eigen::ConjugateGradient<SpMat, Eigen::Lower | Eigen::Upper> cg;
                cg.setTolerance(1e-10);
                cg.setMaxIterations(std::max(500, num_free * 2));
                cg.compute(G);
                if (cg.info() == Eigen::Success) {
                    sol = cg.solve(rhs);
                    solved = (cg.info() == Eigen::Success);
                } else {
                    solved = false;
                }
            }

            if (solved && sol.size() == num_free) {
                for (int k = 0; k < n_nodes; ++k) {
                    const int fu = free_idx[static_cast<size_t>(k)];
                    if (fu >= 0) {
                        double drop = sol[fu];
                        if (!std::isfinite(drop)) drop = 0.0;
                        v_drop_mv[static_cast<size_t>(k)] = std::max(0.0, drop);
                    }
                }
            }
        }

        res.ir_solved = solved;
        double sum_drop = 0.0;
        double max_drop = 0.0;
        double min_vdd = v;

        for (int k = 0; k < n_nodes; ++k) {
            const double drop_mv = v_drop_mv[static_cast<size_t>(k)];
            const double v_node = v - drop_mv * 1e-3;
            res.ir_drop_map_mv[static_cast<size_t>(k)] = static_cast<float>(drop_mv);
            res.voltage_map_v[static_cast<size_t>(k)] = static_cast<float>(v_node);
            sum_drop += drop_mv;
            max_drop = std::max(max_drop, drop_mv);
            min_vdd = std::min(min_vdd, v_node);
        }

        res.max_ir_drop_mv = max_drop;
        res.avg_ir_drop_mv = sum_drop / static_cast<double>(n_nodes);
        res.vdd_min_v = min_vdd;
    } else {
        res.vdd_min_v = v;
    }

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace edastudio
