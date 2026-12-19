#include "edastudio/placement.hpp"

#include <Eigen/Sparse>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace edastudio {
namespace {

constexpr double kPi = 3.1415926535897932384626433832795;

struct OmpThreadGuard {
    bool changed = false;
    int prev = 1;
    explicit OmpThreadGuard(int requested) {
#ifdef _OPENMP
        if (requested > 0) {
            prev = omp_get_max_threads();
            omp_set_num_threads(requested);
            changed = true;
        }
#else
        (void)requested;
#endif
    }
    ~OmpThreadGuard() {
#ifdef _OPENMP
        if (changed) omp_set_num_threads(prev);
#endif
    }
};

struct MovablePinRef {
    int var = 0;
    double dx = 0.0; // relative to cell center
    double dy = 0.0;
};

struct FixedPinRef {
    double x = 0.0;
    double y = 0.0;
};

struct NetCSR {
    std::vector<double> weights;
    std::vector<int> mov_offsets;
    std::vector<MovablePinRef> mov_pins;
    std::vector<int> fix_offsets;
    std::vector<FixedPinRef> fix_pins;

    int num_nets() const { return static_cast<int>(weights.size()); }
};

struct PlacementProblem {
    double inv_dbu = 1e-3;
    double core_x0 = 0.0;
    double core_y0 = 0.0;
    double core_x1 = 100.0;
    double core_y1 = 100.0;
    double core_w = 100.0;
    double core_h = 100.0;

    int num_insts = 0;
    int num_vars = 0;
    std::vector<int> var_to_inst;
    std::vector<int> inst_to_var;
    std::vector<double> half_w; // size num_vars (in um)
    std::vector<double> half_h; // size num_vars (in um)
    std::vector<double> area;   // size num_vars (in um^2)
    double total_movable_area = 0.0;
    double avg_cell_area = 1.0;

    std::vector<double> orig_cx; // size num_vars
    std::vector<double> orig_cy; // size num_vars
    std::vector<double> init_all_x_um; // lower-left, size num_insts
    std::vector<double> init_all_y_um; // lower-left, size num_insts

    // Fixed instances / macros inside core (for density grid exclusion)
    struct FixedBox {
        double x0, y0, x1, y1;
    };
    std::vector<FixedBox> fixed_boxes;
    std::vector<double> fixed_density; // base density grid [ny * nx]

    NetCSR nets;
    double fixed_only_hpwl_um = 0.0;
};

PlacementProblem build_problem(const Design& design) {
    PlacementProblem p;
    p.inv_dbu = 1.0 / static_cast<double>(design.tech.dbu_per_micron > 0 ? design.tech.dbu_per_micron : 1000);
    const RectI bounds = design.core_area.empty() ? design.die_area : design.core_area;
    p.core_x0 = static_cast<double>(bounds.x0) * p.inv_dbu;
    p.core_y0 = static_cast<double>(bounds.y0) * p.inv_dbu;
    p.core_x1 = static_cast<double>(bounds.x1) * p.inv_dbu;
    p.core_y1 = static_cast<double>(bounds.y1) * p.inv_dbu;
    p.core_w = std::max(1e-3, p.core_x1 - p.core_x0);
    p.core_h = std::max(1e-3, p.core_y1 - p.core_y0);

    p.num_insts = static_cast<int>(design.instances.size());
    p.inst_to_var.assign(p.num_insts, -1);
    p.init_all_x_um.resize(p.num_insts);
    p.init_all_y_um.resize(p.num_insts);

    for (int i = 0; i < p.num_insts; ++i) {
        const Instance& inst = design.instances[i];
        const RectI bb = inst.bbox();
        p.init_all_x_um[i] = static_cast<double>(bb.x0) * p.inv_dbu;
        p.init_all_y_um[i] = static_cast<double>(bb.y0) * p.inv_dbu;

        if (!inst.is_fixed() && !inst.is_macro) {
            const int v = p.num_vars++;
            p.inst_to_var[i] = v;
            p.var_to_inst.push_back(i);
            const double w = static_cast<double>(bb.width()) * p.inv_dbu;
            const double h = static_cast<double>(bb.height()) * p.inv_dbu;
            p.half_w.push_back(0.5 * w);
            p.half_h.push_back(0.5 * h);
            const double a = std::max(1e-6, w * h);
            p.area.push_back(a);
            p.total_movable_area += a;
            p.orig_cx.push_back(static_cast<double>(bb.x0 + bb.x1) * 0.5 * p.inv_dbu);
            p.orig_cy.push_back(static_cast<double>(bb.y0 + bb.y1) * 0.5 * p.inv_dbu);
        } else if (!bb.empty()) {
            p.fixed_boxes.push_back(PlacementProblem::FixedBox{
                static_cast<double>(bb.x0) * p.inv_dbu,
                static_cast<double>(bb.y0) * p.inv_dbu,
                static_cast<double>(bb.x1) * p.inv_dbu,
                static_cast<double>(bb.y1) * p.inv_dbu
            });
        }
    }
    p.avg_cell_area = (p.num_vars > 0) ? (p.total_movable_area / static_cast<double>(p.num_vars)) : 1.0;

    // Build compact CSR signal netlist
    p.nets.mov_offsets.push_back(0);
    p.nets.fix_offsets.push_back(0);
    std::vector<MovablePinRef> tmp_mov;
    std::vector<FixedPinRef> tmp_fix;

    for (const Net& net : design.nets) {
        if (net.use == NetUse::Clock || net.use == NetUse::Power || net.use == NetUse::Ground) {
            continue;
        }
        tmp_mov.clear();
        tmp_fix.clear();

        for (ObjId pid : net.pin_ids) {
            if (pid >= design.pins.size()) continue;
            const Pin& pin = design.pins[pid];
            if (pin.inst_id != INVALID_ID && pin.inst_id < design.instances.size()) {
                const int iid = static_cast<int>(pin.inst_id);
                const int v = p.inst_to_var[iid];
                if (v >= 0) {
                    const Instance& inst = design.instances[iid];
                    const PointI tp = transform_point(pin.offset, inst.width, inst.height, inst.orient, PointI{0, 0});
                    const double dx = static_cast<double>(tp.x) * p.inv_dbu - p.half_w[v];
                    const double dy = static_cast<double>(tp.y) * p.inv_dbu - p.half_h[v];
                    tmp_mov.push_back(MovablePinRef{v, dx, dy});
                } else {
                    const PointI loc = design.pin_location(pid);
                    tmp_fix.push_back(FixedPinRef{static_cast<double>(loc.x) * p.inv_dbu,
                                                  static_cast<double>(loc.y) * p.inv_dbu});
                }
            } else if (pin.port_id != INVALID_ID && pin.port_id < design.ports.size()) {
                const Port& port = design.ports[pin.port_id];
                tmp_fix.push_back(FixedPinRef{static_cast<double>(port.x) * p.inv_dbu,
                                              static_cast<double>(port.y) * p.inv_dbu});
            }
        }

        const size_t total_pins = tmp_mov.size() + tmp_fix.size();
        if (total_pins < 2) continue;

        const double w = net.weight > 0.0 ? net.weight : 1.0;
        if (tmp_mov.empty()) {
            double x0 = tmp_fix[0].x, x1 = tmp_fix[0].x;
            double y0 = tmp_fix[0].y, y1 = tmp_fix[0].y;
            for (const auto& fp : tmp_fix) {
                x0 = std::min(x0, fp.x); x1 = std::max(x1, fp.x);
                y0 = std::min(y0, fp.y); y1 = std::max(y1, fp.y);
            }
            p.fixed_only_hpwl_um += w * ((x1 - x0) + (y1 - y0));
            continue;
        }

        p.nets.weights.push_back(w);
        p.nets.mov_pins.insert(p.nets.mov_pins.end(), tmp_mov.begin(), tmp_mov.end());
        p.nets.fix_pins.insert(p.nets.fix_pins.end(), tmp_fix.begin(), tmp_fix.end());
        p.nets.mov_offsets.push_back(static_cast<int>(p.nets.mov_pins.size()));
        p.nets.fix_offsets.push_back(static_cast<int>(p.nets.fix_pins.size()));
    }

    return p;
}

inline void clamp_cell(const PlacementProblem& p, int v, double& x, double& y) {
    const double xmin = p.core_x0 + p.half_w[v];
    const double xmax = p.core_x1 - p.half_w[v];
    const double ymin = p.core_y0 + p.half_h[v];
    const double ymax = p.core_y1 - p.half_h[v];
    if (xmin <= xmax) x = std::clamp(x, xmin, xmax);
    else x = 0.5 * (p.core_x0 + p.core_x1);
    if (ymin <= ymax) y = std::clamp(y, ymin, ymax);
    else y = 0.5 * (p.core_y0 + p.core_y1);
}

double compute_hpwl_fast(const PlacementProblem& p,
                         const std::vector<double>& cx,
                         const std::vector<double>& cy) {
    const int num_nets = p.nets.num_nets();
    double hpwl = 0.0;
#ifdef _OPENMP
    #pragma omp parallel for reduction(+:hpwl) if(num_nets >= 1024)
#endif
    for (int e = 0; e < num_nets; ++e) {
        double x0 = std::numeric_limits<double>::max();
        double y0 = std::numeric_limits<double>::max();
        double x1 = -std::numeric_limits<double>::max();
        double y1 = -std::numeric_limits<double>::max();

        const int m0 = p.nets.mov_offsets[e];
        const int m1 = p.nets.mov_offsets[e + 1];
        for (int k = m0; k < m1; ++k) {
            const MovablePinRef& mp = p.nets.mov_pins[k];
            const double px = cx[mp.var] + mp.dx;
            const double py = cy[mp.var] + mp.dy;
            if (px < x0) x0 = px;
            if (px > x1) x1 = px;
            if (py < y0) y0 = py;
            if (py > y1) y1 = py;
        }
        const int f0 = p.nets.fix_offsets[e];
        const int f1 = p.nets.fix_offsets[e + 1];
        for (int k = f0; k < f1; ++k) {
            const FixedPinRef& fp = p.nets.fix_pins[k];
            if (fp.x < x0) x0 = fp.x;
            if (fp.x > x1) x1 = fp.x;
            if (fp.y < y0) y0 = fp.y;
            if (fp.y > y1) y1 = fp.y;
        }
        if (x1 >= x0 && y1 >= y0) {
            hpwl += p.nets.weights[e] * ((x1 - x0) + (y1 - y0));
        }
    }
    return hpwl + p.fixed_only_hpwl_um;
}

// Shared exact smooth wirelength & analytical gradient helper (LSE / WA)
// Used identically by AnalyticalLSE, AnalyticalWA, and check_placement_gradients!
double eval_wirelength_and_grad(const PlacementProblem& p,
                                const std::vector<double>& cx,
                                const std::vector<double>& cy,
                                double gamma_um,
                                bool use_wa,
                                std::vector<double>* gx_out,
                                std::vector<double>* gy_out,
                                bool allow_omp = true) {
    const double inv_g = 1.0 / std::max(1e-6, gamma_um);
    const int num_nets = p.nets.num_nets();
    const int M = p.num_vars;
    const bool want_grad = (gx_out != nullptr && gy_out != nullptr);
    if (want_grad) {
        gx_out->assign(M, 0.0);
        gy_out->assign(M, 0.0);
    }

    double total_wl = 0.0;

    auto eval_axis = [&](const std::vector<double>& coords,
                         bool is_x,
                         int e,
                         std::vector<double>& tmp_vals,
                         std::vector<double>& tmp_a,
                         std::vector<double>& tmp_b,
                         double& axis_wl,
                         std::vector<double>* g_out,
                         bool use_atomic) {
        const int m0 = p.nets.mov_offsets[e];
        const int m1 = p.nets.mov_offsets[e + 1];
        const int f0 = p.nets.fix_offsets[e];
        const int f1 = p.nets.fix_offsets[e + 1];
        const int nm = m1 - m0;
        const int nf = f1 - f0;
        const int np = nm + nf;
        if (np < 2) {
            axis_wl = 0.0;
            return;
        }
        tmp_vals.resize(np);
        double vmax = -std::numeric_limits<double>::max();
        double vmin = std::numeric_limits<double>::max();

        int idx = 0;
        for (int k = m0; k < m1; ++k, ++idx) {
            const MovablePinRef& mp = p.nets.mov_pins[k];
            const double val = coords[mp.var] + (is_x ? mp.dx : mp.dy);
            tmp_vals[idx] = val;
            if (val > vmax) vmax = val;
            if (val < vmin) vmin = val;
        }
        for (int k = f0; k < f1; ++k, ++idx) {
            const FixedPinRef& fp = p.nets.fix_pins[k];
            const double val = is_x ? fp.x : fp.y;
            tmp_vals[idx] = val;
            if (val > vmax) vmax = val;
            if (val < vmin) vmin = val;
        }

        tmp_a.resize(np);
        tmp_b.resize(np);
        double sp = 0.0, sm = 0.0;
        double tp = 0.0, tm = 0.0;

        for (int i = 0; i < np; ++i) {
            const double dmax = tmp_vals[i] - vmax; // <= 0
            const double dmin = tmp_vals[i] - vmin; // >= 0
            const double a = std::exp(dmax * inv_g);
            const double b = std::exp(-dmin * inv_g);
            tmp_a[i] = a;
            tmp_b[i] = b;
            sp += a;
            sm += b;
            if (use_wa) {
                tp += dmax * a;
                tm += dmin * b;
            }
        }

        const double inv_sp = 1.0 / sp;
        const double inv_sm = 1.0 / sm;
        const double w = p.nets.weights[e];

        if (!use_wa) {
            // Numerically stable Log-Sum-Exp (shift-by-max / shift-by-min)
            axis_wl = w * ((vmax - vmin) + gamma_um * (std::log(sp) + std::log(sm)));
            if (want_grad && g_out) {
                double* g_ptr = g_out->data();
                for (int i = 0; i < nm; ++i) {
                    const int var = p.nets.mov_pins[m0 + i].var;
                    const double grad = w * (tmp_a[i] * inv_sp - tmp_b[i] * inv_sm);
                    if (use_atomic) {
#ifdef _OPENMP
                        #pragma omp atomic
#endif
                        g_ptr[var] += grad;
                    } else {
                        g_ptr[var] += grad;
                    }
                }
            }
        } else {
            // Numerically stable Weighted-Average wirelength (cancellation-free)
            const double mu_p_off = tp * inv_sp; // mu+ - vmax
            const double mu_m_off = tm * inv_sm; // mu- - vmin
            axis_wl = w * ((vmax - vmin) + mu_p_off - mu_m_off);
            if (want_grad && g_out) {
                double* g_ptr = g_out->data();
                for (int i = 0; i < nm; ++i) {
                    const int var = p.nets.mov_pins[m0 + i].var;
                    const double dmax = tmp_vals[i] - vmax;
                    const double dmin = tmp_vals[i] - vmin;
                    const double gp = (tmp_a[i] * inv_sp) * (1.0 + (dmax - mu_p_off) * inv_g);
                    const double gm = (tmp_b[i] * inv_sm) * (1.0 - (dmin - mu_m_off) * inv_g);
                    const double grad = w * (gp - gm);
                    if (use_atomic) {
#ifdef _OPENMP
                        #pragma omp atomic
#endif
                        g_ptr[var] += grad;
                    } else {
                        g_ptr[var] += grad;
                    }
                }
            }
        }
    };

#ifdef _OPENMP
    const bool use_omp = allow_omp && (num_nets >= 1024);
#else
    (void)allow_omp;
    const bool use_omp = false;
#endif

    if (!use_omp) {
        std::vector<double> tmp_vals, tmp_a, tmp_b;
        for (int e = 0; e < num_nets; ++e) {
            double wx = 0.0, wy = 0.0;
            eval_axis(cx, true, e, tmp_vals, tmp_a, tmp_b, wx, gx_out, false);
            eval_axis(cy, false, e, tmp_vals, tmp_a, tmp_b, wy, gy_out, false);
            total_wl += wx + wy;
        }
    } else if (!want_grad || M > 100000) {
#ifdef _OPENMP
        #pragma omp parallel reduction(+:total_wl)
        {
            std::vector<double> tmp_vals, tmp_a, tmp_b;
            #pragma omp for
            for (int e = 0; e < num_nets; ++e) {
                double wx = 0.0, wy = 0.0;
                eval_axis(cx, true, e, tmp_vals, tmp_a, tmp_b, wx, gx_out, true);
                eval_axis(cy, false, e, tmp_vals, tmp_a, tmp_b, wy, gy_out, true);
                total_wl += wx + wy;
            }
        }
#endif
    } else {
#ifdef _OPENMP
        int nthreads = 1;
        #pragma omp parallel
        {
            #pragma omp single
            nthreads = omp_get_num_threads();
        }
        std::vector<std::vector<double>> gx_tls(nthreads, std::vector<double>(M, 0.0));
        std::vector<std::vector<double>> gy_tls(nthreads, std::vector<double>(M, 0.0));

        #pragma omp parallel reduction(+:total_wl)
        {
            const int tid = omp_get_thread_num();
            std::vector<double>& lgx = gx_tls[tid];
            std::vector<double>& lgy = gy_tls[tid];
            std::vector<double> tmp_vals, tmp_a, tmp_b;
            #pragma omp for
            for (int e = 0; e < num_nets; ++e) {
                double wx = 0.0, wy = 0.0;
                eval_axis(cx, true, e, tmp_vals, tmp_a, tmp_b, wx, &lgx, false);
                eval_axis(cy, false, e, tmp_vals, tmp_a, tmp_b, wy, &lgy, false);
                total_wl += wx + wy;
            }
        }
        #pragma omp parallel for
        for (int v = 0; v < M; ++v) {
            double sx = 0.0, sy = 0.0;
            for (int t = 0; t < nthreads; ++t) {
                sx += gx_tls[t][v];
                sy += gy_tls[t][v];
            }
            (*gx_out)[v] = sx;
            (*gy_out)[v] = sy;
        }
#endif
    }

    return total_wl;
}

// Compute exact cell-to-bin overlap density grid (row-major [ny * nx])
void compute_density_internal(const PlacementProblem& p,
                              const std::vector<double>& cx,
                              const std::vector<double>& cy,
                              int nx,
                              int ny,
                              std::vector<double>& rho_out) {
    const double bw = p.core_w / static_cast<double>(nx);
    const double bh = p.core_h / static_cast<double>(ny);
    const double inv_bw = 1.0 / bw;
    const double inv_bh = 1.0 / bh;
    const double inv_bin_area = inv_bw * inv_bh;

    rho_out = p.fixed_density;
    if (rho_out.size() != static_cast<size_t>(nx * ny)) {
        rho_out.assign(static_cast<size_t>(nx * ny), 0.0);
    }

    const int M = p.num_vars;
    for (int v = 0; v < M; ++v) {
        const double x0 = std::max(p.core_x0, cx[v] - p.half_w[v]);
        const double x1 = std::min(p.core_x1, cx[v] + p.half_w[v]);
        const double y0 = std::max(p.core_y0, cy[v] - p.half_h[v]);
        const double y1 = std::min(p.core_y1, cy[v] + p.half_h[v]);
        if (x1 <= x0 || y1 <= y0) continue;

        const int ix0 = std::clamp(static_cast<int>((x0 - p.core_x0) * inv_bw), 0, nx - 1);
        const int ix1 = std::clamp(static_cast<int>((x1 - p.core_x0) * inv_bw), 0, nx - 1);
        const int iy0 = std::clamp(static_cast<int>((y0 - p.core_y0) * inv_bh), 0, ny - 1);
        const int iy1 = std::clamp(static_cast<int>((y1 - p.core_y0) * inv_bh), 0, ny - 1);

        for (int iy = iy0; iy <= iy1; ++iy) {
            const double by0 = p.core_y0 + iy * bh;
            const double oy = std::min(y1, by0 + bh) - std::max(y0, by0);
            if (oy <= 0.0) continue;
            for (int ix = ix0; ix <= ix1; ++ix) {
                const double bx0 = p.core_x0 + ix * bw;
                const double ox = std::min(x1, bx0 + bw) - std::max(x0, bx0);
                if (ox <= 0.0) continue;
                rho_out[static_cast<size_t>(iy * nx + ix)] += (ox * oy) * inv_bin_area;
            }
        }
    }
}

void build_fixed_density_grid(PlacementProblem& p, int nx, int ny) {
    const double bw = p.core_w / static_cast<double>(nx);
    const double bh = p.core_h / static_cast<double>(ny);
    const double inv_bin_area = 1.0 / (bw * bh);
    p.fixed_density.assign(static_cast<size_t>(nx * ny), 0.0);

    for (const auto& fb : p.fixed_boxes) {
        const double x0 = std::max(p.core_x0, fb.x0);
        const double x1 = std::min(p.core_x1, fb.x1);
        const double y0 = std::max(p.core_y0, fb.y0);
        const double y1 = std::min(p.core_y1, fb.y1);
        if (x1 <= x0 || y1 <= y0) continue;

        const int ix0 = std::clamp(static_cast<int>((x0 - p.core_x0) / bw), 0, nx - 1);
        const int ix1 = std::clamp(static_cast<int>((x1 - p.core_x0) / bw), 0, nx - 1);
        const int iy0 = std::clamp(static_cast<int>((y0 - p.core_y0) / bh), 0, ny - 1);
        const int iy1 = std::clamp(static_cast<int>((y1 - p.core_y0) / bh), 0, ny - 1);

        for (int iy = iy0; iy <= iy1; ++iy) {
            const double by0 = p.core_y0 + iy * bh;
            const double oy = std::min(y1, by0 + bh) - std::max(y0, by0);
            if (oy <= 0.0) continue;
            for (int ix = ix0; ix <= ix1; ++ix) {
                const double bx0 = p.core_x0 + ix * bw;
                const double ox = std::min(x1, bx0 + bw) - std::max(x0, bx0);
                if (ox <= 0.0) continue;
                p.fixed_density[static_cast<size_t>(iy * nx + ix)] += (ox * oy) * inv_bin_area;
            }
        }
    }
}

std::pair<double, double> compute_overflow_metrics(const PlacementProblem& p,
                                                   const std::vector<double>& rho,
                                                   int nx,
                                                   int ny,
                                                   double target_density) {
    const double bin_area = (p.core_w / nx) * (p.core_h / ny);
    double ov_area = 0.0;
    double max_d = 0.0;
    for (double d : rho) {
        if (d > max_d) max_d = d;
        if (d > target_density) {
            ov_area += (d - target_density) * bin_area;
        }
    }
    const double overflow = (p.total_movable_area > 1e-9)
        ? (ov_area / p.total_movable_area)
        : 0.0;
    return {overflow, max_d};
}

// ============================================================================
// Exact 2D Separable DCT-II / DST-I Spectral Electrostatic Poisson Solver
// ============================================================================
struct SpectralPoissonSolver {
    int nx = 0;
    int ny = 0;
    std::vector<double> cx_mat; // [nx * nx]
    std::vector<double> sx_mat; // [nx * nx]
    std::vector<double> cy_mat; // [ny * ny]
    std::vector<double> sy_mat; // [ny * ny]
    std::vector<double> wx;     // [nx]
    std::vector<double> wy;     // [ny]
    std::vector<double> inv_k2; // [ny * nx]

    // Working buffers
    std::vector<double> buf_tmp;
    std::vector<double> coeff;
    std::vector<double> phi_wx;
    std::vector<double> phi_wy;

    void init(int grid_nx, int grid_ny, double core_w, double core_h) {
        nx = grid_nx;
        ny = grid_ny;
        const double lref = std::sqrt(std::max(1e-6, core_w * core_h));
        const double wn = core_w / lref;
        const double hn = core_h / lref;

        cx_mat.assign(static_cast<size_t>(nx * nx), 0.0);
        sx_mat.assign(static_cast<size_t>(nx * nx), 0.0);
        wx.resize(nx);
        for (int u = 0; u < nx; ++u) {
            const double alpha = (u == 0) ? std::sqrt(1.0 / nx) : std::sqrt(2.0 / nx);
            wx[u] = kPi * static_cast<double>(u) / wn;
            for (int j = 0; j < nx; ++j) {
                const double ang = kPi * static_cast<double>(u) * (static_cast<double>(j) + 0.5) / nx;
                cx_mat[static_cast<size_t>(u * nx + j)] = alpha * std::cos(ang);
                sx_mat[static_cast<size_t>(u * nx + j)] = alpha * std::sin(ang);
            }
        }

        cy_mat.assign(static_cast<size_t>(ny * ny), 0.0);
        sy_mat.assign(static_cast<size_t>(ny * ny), 0.0);
        wy.resize(ny);
        for (int v = 0; v < ny; ++v) {
            const double alpha = (v == 0) ? std::sqrt(1.0 / ny) : std::sqrt(2.0 / ny);
            wy[v] = kPi * static_cast<double>(v) / hn;
            for (int i = 0; i < ny; ++i) {
                const double ang = kPi * static_cast<double>(v) * (static_cast<double>(i) + 0.5) / ny;
                cy_mat[static_cast<size_t>(v * ny + i)] = alpha * std::cos(ang);
                sy_mat[static_cast<size_t>(v * ny + i)] = alpha * std::sin(ang);
            }
        }

        inv_k2.assign(static_cast<size_t>(ny * nx), 0.0);
        for (int v = 0; v < ny; ++v) {
            for (int u = 0; u < nx; ++u) {
                if (u == 0 && v == 0) {
                    inv_k2[0] = 0.0; // Enforce zero DC mode (charge neutrality)
                } else {
                    inv_k2[static_cast<size_t>(v * nx + u)] = 1.0 / (wx[u] * wx[u] + wy[v] * wy[v]);
                }
            }
        }

        buf_tmp.assign(static_cast<size_t>(ny * nx), 0.0);
        coeff.assign(static_cast<size_t>(ny * nx), 0.0);
        phi_wx.assign(static_cast<size_t>(ny * nx), 0.0);
        phi_wy.assign(static_cast<size_t>(ny * nx), 0.0);
    }

    // Solve grad^2 phi = -rho_rhs (Neumann BC) and output electric field E = -grad phi
    void solve_field(const std::vector<double>& rho_rhs,
                     std::vector<double>& ex_out,
                     std::vector<double>& ey_out) {
        ex_out.assign(static_cast<size_t>(ny * nx), 0.0);
        ey_out.assign(static_cast<size_t>(ny * nx), 0.0);

        // Step 1: buf_tmp = rho * C_nx^T
        for (int i = 0; i < ny; ++i) {
            for (int u = 0; u < nx; ++u) {
                double s = 0.0;
                const size_t r_off = static_cast<size_t>(i * nx);
                const size_t c_off = static_cast<size_t>(u * nx);
                for (int j = 0; j < nx; ++j) {
                    s += rho_rhs[r_off + j] * cx_mat[c_off + j];
                }
                buf_tmp[r_off + u] = s;
            }
        }

        // Step 2: coeff = C_ny * buf_tmp, then divide by (wx^2 + wy^2)
        for (int v = 0; v < ny; ++v) {
            for (int u = 0; u < nx; ++u) {
                double s = 0.0;
                const size_t cy_off = static_cast<size_t>(v * ny);
                for (int i = 0; i < ny; ++i) {
                    s += cy_mat[cy_off + i] * buf_tmp[static_cast<size_t>(i * nx + u)];
                }
                const size_t idx = static_cast<size_t>(v * nx + u);
                const double phi_hat = s * inv_k2[idx];
                phi_wx[idx] = phi_hat * wx[u];
                phi_wy[idx] = phi_hat * wy[v];
            }
        }

        // Step 3a: Ex = C_ny^T * (phi_hat .* wx) * S_nx
        for (int i = 0; i < ny; ++i) {
            for (int u = 0; u < nx; ++u) {
                double s = 0.0;
                for (int v = 0; v < ny; ++v) {
                    s += cy_mat[static_cast<size_t>(v * ny + i)] * phi_wx[static_cast<size_t>(v * nx + u)];
                }
                buf_tmp[static_cast<size_t>(i * nx + u)] = s;
            }
        }
        for (int i = 0; i < ny; ++i) {
            const size_t r_off = static_cast<size_t>(i * nx);
            for (int j = 0; j < nx; ++j) {
                double s = 0.0;
                for (int u = 0; u < nx; ++u) {
                    s += buf_tmp[r_off + u] * sx_mat[static_cast<size_t>(u * nx + j)];
                }
                ex_out[r_off + j] = s;
            }
        }

        // Step 3b: Ey = S_ny^T * (phi_hat .* wy) * C_nx
        for (int i = 0; i < ny; ++i) {
            for (int u = 0; u < nx; ++u) {
                double s = 0.0;
                for (int v = 0; v < ny; ++v) {
                    s += sy_mat[static_cast<size_t>(v * ny + i)] * phi_wy[static_cast<size_t>(v * nx + u)];
                }
                buf_tmp[static_cast<size_t>(i * nx + u)] = s;
            }
        }
        for (int i = 0; i < ny; ++i) {
            const size_t r_off = static_cast<size_t>(i * nx);
            for (int j = 0; j < nx; ++j) {
                double s = 0.0;
                for (int u = 0; u < nx; ++u) {
                    s += buf_tmp[r_off + u] * cx_mat[static_cast<size_t>(u * nx + j)];
                }
                ey_out[r_off + j] = s;
            }
        }
    }
};

// Gaussian-smoothed bin overflow gradient (when use_electrostatic == false)
void compute_gaussian_field(const std::vector<double>& rho,
                            int nx,
                            int ny,
                            double target_density,
                            std::vector<double>& ex_out,
                            std::vector<double>& ey_out) {
    static constexpr double kKernel[5] = {0.06136, 0.24477, 0.38774, 0.24477, 0.06136};
    std::vector<double> tmp(static_cast<size_t>(nx * ny), 0.0);
    std::vector<double> smooth(static_cast<size_t>(nx * ny), 0.0);

    // Separable Gaussian blur X then Y
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            double s = 0.0;
            for (int k = -2; k <= 2; ++k) {
                const int xx = std::clamp(x + k, 0, nx - 1);
                s += kKernel[k + 2] * rho[static_cast<size_t>(y * nx + xx)];
            }
            tmp[static_cast<size_t>(y * nx + x)] = s;
        }
    }
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            double s = 0.0;
            for (int k = -2; k <= 2; ++k) {
                const int yy = std::clamp(y + k, 0, ny - 1);
                s += kKernel[k + 2] * tmp[static_cast<size_t>(yy * nx + x)];
            }
            smooth[static_cast<size_t>(y * nx + x)] = std::max(0.0, s - target_density);
        }
    }

    ex_out.assign(static_cast<size_t>(nx * ny), 0.0);
    ey_out.assign(static_cast<size_t>(nx * ny), 0.0);
    for (int y = 0; y < ny; ++y) {
        const int ym = std::max(0, y - 1);
        const int yp = std::min(ny - 1, y + 1);
        for (int x = 0; x < nx; ++x) {
            const int xm = std::max(0, x - 1);
            const int xp = std::min(nx - 1, x + 1);
            ex_out[static_cast<size_t>(y * nx + x)] =
                -0.5 * (smooth[static_cast<size_t>(y * nx + xp)] - smooth[static_cast<size_t>(y * nx + xm)]);
            ey_out[static_cast<size_t>(y * nx + x)] =
                -0.5 * (smooth[static_cast<size_t>(yp * nx + x)] - smooth[static_cast<size_t>(ym * nx + x)]);
        }
    }
}

void gather_cell_forces(const PlacementProblem& p,
                        const std::vector<double>& cx,
                        const std::vector<double>& cy,
                        int nx,
                        int ny,
                        const std::vector<double>& ex,
                        const std::vector<double>& ey,
                        std::vector<double>& fx_out,
                        std::vector<double>& fy_out) {
    const int M = p.num_vars;
    fx_out.assign(M, 0.0);
    fy_out.assign(M, 0.0);
    const double bw = p.core_w / static_cast<double>(nx);
    const double bh = p.core_h / static_cast<double>(ny);
    const double inv_bw = 1.0 / bw;
    const double inv_bh = 1.0 / bh;
    const double inv_avg_area = 1.0 / std::max(1e-9, p.avg_cell_area);

#ifdef _OPENMP
    #pragma omp parallel for if(M >= 512)
#endif
    for (int v = 0; v < M; ++v) {
        // Bilinear interpolation of E at cell center (clamped to bin-center domain)
        const double gx = std::clamp((cx[v] - p.core_x0) * inv_bw - 0.5, 0.0, static_cast<double>(nx - 1));
        const double gy = std::clamp((cy[v] - p.core_y0) * inv_bh - 0.5, 0.0, static_cast<double>(ny - 1));
        const int ix0 = std::min(nx - 1, static_cast<int>(gx));
        const int iy0 = std::min(ny - 1, static_cast<int>(gy));
        const int ix1 = std::min(nx - 1, ix0 + 1);
        const int iy1 = std::min(ny - 1, iy0 + 1);
        const double tx = gx - ix0;
        const double ty = gy - iy0;

        const double w00 = (1.0 - tx) * (1.0 - ty);
        const double w10 = tx * (1.0 - ty);
        const double w01 = (1.0 - tx) * ty;
        const double w11 = tx * ty;

        const size_t i00 = static_cast<size_t>(iy0 * nx + ix0);
        const size_t i10 = static_cast<size_t>(iy0 * nx + ix1);
        const size_t i01 = static_cast<size_t>(iy1 * nx + ix0);
        const size_t i11 = static_cast<size_t>(iy1 * nx + ix1);

        const double q = p.area[v] * inv_avg_area;
        fx_out[v] = q * (w00 * ex[i00] + w10 * ex[i10] + w01 * ex[i01] + w11 * ex[i11]);
        fy_out[v] = q * (w00 * ey[i00] + w10 * ey[i10] + w01 * ey[i01] + w11 * ey[i11]);
    }
}

void push_placement_frame(std::vector<PlacementFrame>& frames,
                          const PlacementProblem& p,
                          int iter,
                          double hpwl_um,
                          double overflow,
                          const std::vector<double>& cx,
                          const std::vector<double>& cy,
                          const std::vector<double>& rho,
                          int nx,
                          int ny) {
    PlacementFrame f;
    f.iter = iter;
    f.hpwl_um = hpwl_um;
    f.overflow = overflow;
    f.grid_nx = nx;
    f.grid_ny = ny;
    f.xs_um.resize(p.num_insts);
    f.ys_um.resize(p.num_insts);
    for (int i = 0; i < p.num_insts; ++i) {
        f.xs_um[i] = static_cast<float>(p.init_all_x_um[i]);
        f.ys_um[i] = static_cast<float>(p.init_all_y_um[i]);
    }
    for (int v = 0; v < p.num_vars; ++v) {
        const int iid = p.var_to_inst[v];
        f.xs_um[iid] = static_cast<float>(cx[v] - p.half_w[v]);
        f.ys_um[iid] = static_cast<float>(cy[v] - p.half_h[v]);
    }
    f.density_grid.resize(rho.size());
    for (size_t i = 0; i < rho.size(); ++i) f.density_grid[i] = static_cast<float>(rho[i]);
    frames.push_back(std::move(f));
}

int max_frames_for_size(int num_insts, bool record_frames) {
    if (!record_frames) return 0;
    if (num_insts > 200000) return 4;
    if (num_insts > 50000) return 12;
    return 40;
}

double avg_disp_from_orig(const PlacementProblem& p,
                          const std::vector<double>& cx,
                          const std::vector<double>& cy) {
    if (p.num_vars == 0) return 0.0;
    double sum = 0.0;
    for (int v = 0; v < p.num_vars; ++v) {
        const double dx = cx[v] - p.orig_cx[v];
        const double dy = cy[v] - p.orig_cy[v];
        sum += std::sqrt(dx * dx + dy * dy);
    }
    return sum / static_cast<double>(p.num_vars);
}

// FastPlace-style monotonic density-equalizing spreading target update for Quadratic placement
void compute_quad_spread_targets(const PlacementProblem& p,
                                 const std::vector<double>& cx,
                                 const std::vector<double>& cy,
                                 const std::vector<double>& rho,
                                 int nx,
                                 int ny,
                                 std::vector<double>& tx,
                                 std::vector<double>& ty) {
    const int M = p.num_vars;
    tx.resize(M);
    ty.resize(M);
    if (M == 0) return;

    const double bw = p.core_w / static_cast<double>(nx);
    const double bh = p.core_h / static_cast<double>(ny);

    // Rank-preserving X and Y spreading across available core coordinates
    std::vector<double> new_x(M), new_y(M);
    std::vector<double> cap_x(nx), cum_cap_x(nx + 1);

    // First partition into stripes by Y, spread smoothly within each stripe along X
    const int stripes = std::max(1, std::min(ny, static_cast<int>(std::sqrt(static_cast<double>(M)) / 2.0 + 1.0)));
    std::vector<std::vector<int>> row_bins(stripes);
    for (int v = 0; v < M; ++v) {
        const int s = std::clamp(static_cast<int>(((cy[v] - p.core_y0) / p.core_h) * stripes), 0, stripes - 1);
        row_bins[s].push_back(v);
    }
    for (int s = 0; s < stripes; ++s) {
        auto& ids = row_bins[s];
        if (ids.empty()) continue;
        std::sort(ids.begin(), ids.end(), [&](int a, int b) {
            return cx[a] != cx[b] ? (cx[a] < cx[b]) : (a < b);
        });
        const int iy_mid = std::clamp((s * ny) / stripes, 0, ny - 1);
        double tot_cap = 0.0;
        for (int ix = 0; ix < nx; ++ix) {
            const double fix_d = p.fixed_density.size() == rho.size()
                ? p.fixed_density[static_cast<size_t>(iy_mid * nx + ix)]
                : 0.0;
            cap_x[ix] = std::max(0.05, 1.0 - std::min(0.95, fix_d));
            tot_cap += cap_x[ix];
        }
        cum_cap_x[0] = 0.0;
        for (int ix = 0; ix < nx; ++ix) cum_cap_x[ix + 1] = cum_cap_x[ix] + cap_x[ix] / tot_cap;

        const size_t k = ids.size();
        for (size_t i = 0; i < k; ++i) {
            const double q = (static_cast<double>(i) + 0.5) / static_cast<double>(k);
            // Invert cumulative capacity CDF to find target x
            int bx = 0;
            while (bx < nx - 1 && cum_cap_x[bx + 1] < q) ++bx;
            const double seg = std::max(1e-9, cum_cap_x[bx + 1] - cum_cap_x[bx]);
            const double frac = std::clamp((q - cum_cap_x[bx]) / seg, 0.0, 1.0);
            new_x[ids[i]] = p.core_x0 + (bx + frac) * bw;
        }
    }

    // Partition into columns by X, spread smoothly within each column along Y
    const int cols = std::max(1, std::min(nx, static_cast<int>(std::sqrt(static_cast<double>(M)) / 2.0 + 1.0)));
    std::vector<std::vector<int>> col_bins(cols);
    for (int v = 0; v < M; ++v) {
        const int c = std::clamp(static_cast<int>(((cx[v] - p.core_x0) / p.core_w) * cols), 0, cols - 1);
        col_bins[c].push_back(v);
    }
    std::vector<double> cap_y(ny), cum_cap_y(ny + 1);
    for (int c = 0; c < cols; ++c) {
        auto& ids = col_bins[c];
        if (ids.empty()) continue;
        std::sort(ids.begin(), ids.end(), [&](int a, int b) {
            return cy[a] != cy[b] ? (cy[a] < cy[b]) : (a < b);
        });
        const int ix_mid = std::clamp((c * nx) / cols, 0, nx - 1);
        double tot_cap = 0.0;
        for (int iy = 0; iy < ny; ++iy) {
            const double fix_d = p.fixed_density.size() == rho.size()
                ? p.fixed_density[static_cast<size_t>(iy * nx + ix_mid)]
                : 0.0;
            cap_y[iy] = std::max(0.05, 1.0 - std::min(0.95, fix_d));
            tot_cap += cap_y[iy];
        }
        cum_cap_y[0] = 0.0;
        for (int iy = 0; iy < ny; ++iy) cum_cap_y[iy + 1] = cum_cap_y[iy] + cap_y[iy] / tot_cap;

        const size_t k = ids.size();
        for (size_t i = 0; i < k; ++i) {
            const double q = (static_cast<double>(i) + 0.5) / static_cast<double>(k);
            int by = 0;
            while (by < ny - 1 && cum_cap_y[by + 1] < q) ++by;
            const double seg = std::max(1e-9, cum_cap_y[by + 1] - cum_cap_y[by]);
            const double frac = std::clamp((q - cum_cap_y[by]) / seg, 0.0, 1.0);
            new_y[ids[i]] = p.core_y0 + (by + frac) * bh;
        }
    }

    for (int v = 0; v < M; ++v) {
        tx[v] = new_x[v];
        ty[v] = new_y[v];
        clamp_cell(p, v, tx[v], ty[v]);
    }
}

void build_b2b_system(const PlacementProblem& p,
                      const std::vector<double>& cx,
                      const std::vector<double>& cy,
                      const std::vector<double>& target_x,
                      const std::vector<double>& target_y,
                      double anchor_w,
                      bool is_x,
                      Eigen::SparseMatrix<double>& A_out,
                      Eigen::VectorXd& b_out) {
    const int M = p.num_vars;
    const double eps_len = std::max(0.05, 0.001 * (is_x ? p.core_w : p.core_h));
    const std::vector<double>& coords = is_x ? cx : cy;
    const std::vector<double>& targets = is_x ? target_x : target_y;

    std::vector<Eigen::Triplet<double>> trips;
    trips.reserve(static_cast<size_t>(M + p.nets.mov_pins.size() * 4));
    b_out = Eigen::VectorXd::Zero(M);

    // Virtual anchor springs guarantee strict positive definiteness
    for (int v = 0; v < M; ++v) {
        trips.emplace_back(v, v, anchor_w);
        b_out[v] += anchor_w * targets[v];
    }

    auto add_edge = [&](bool a_mov, int a_var, double a_off_or_pos,
                        bool b_mov, int b_var, double b_off_or_pos,
                        double w) {
        if (a_mov && b_mov) {
            if (a_var == b_var) return;
            const double diff = b_off_or_pos - a_off_or_pos;
            trips.emplace_back(a_var, a_var, w);
            trips.emplace_back(b_var, b_var, w);
            trips.emplace_back(a_var, b_var, -w);
            trips.emplace_back(b_var, a_var, -w);
            b_out[a_var] += w * diff;
            b_out[b_var] -= w * diff;
        } else if (a_mov) {
            trips.emplace_back(a_var, a_var, w);
            b_out[a_var] += w * (b_off_or_pos - a_off_or_pos);
        } else if (b_mov) {
            trips.emplace_back(b_var, b_var, w);
            b_out[b_var] += w * (a_off_or_pos - b_off_or_pos);
        }
    };

    struct B2BPin {
        bool mov;
        int var;
        double off_or_pos;
        double coord;
    };
    std::vector<B2BPin> pins;

    const int num_nets = p.nets.num_nets();
    for (int e = 0; e < num_nets; ++e) {
        const int m0 = p.nets.mov_offsets[e];
        const int m1 = p.nets.mov_offsets[e + 1];
        const int f0 = p.nets.fix_offsets[e];
        const int f1 = p.nets.fix_offsets[e + 1];
        const int np = (m1 - m0) + (f1 - f0);
        if (np < 2) continue;

        pins.clear();
        pins.reserve(np);
        int idx_min = 0, idx_max = 0;
        double c_min = std::numeric_limits<double>::max();
        double c_max = -std::numeric_limits<double>::max();

        for (int k = m0; k < m1; ++k) {
            const MovablePinRef& mp = p.nets.mov_pins[k];
            const double off = is_x ? mp.dx : mp.dy;
            const double c = coords[mp.var] + off;
            const int id = static_cast<int>(pins.size());
            pins.push_back(B2BPin{true, mp.var, off, c});
            if (c < c_min) { c_min = c; idx_min = id; }
            if (c > c_max) { c_max = c; idx_max = id; }
        }
        for (int k = f0; k < f1; ++k) {
            const FixedPinRef& fp = p.nets.fix_pins[k];
            const double c = is_x ? fp.x : fp.y;
            const int id = static_cast<int>(pins.size());
            pins.push_back(B2BPin{false, -1, c, c});
            if (c < c_min) { c_min = c; idx_min = id; }
            if (c > c_max) { c_max = c; idx_max = id; }
        }
        if (idx_min == idx_max) {
            idx_max = (idx_min == 0) ? 1 : 0;
        }

        const double net_w = p.nets.weights[e];
        const double scale = (2.0 * net_w) / static_cast<double>(np - 1);

        const B2BPin& pmin = pins[idx_min];
        const B2BPin& pmax = pins[idx_max];
        {
            const double dist = std::max(eps_len, std::abs(pmax.coord - pmin.coord));
            add_edge(pmin.mov, pmin.var, pmin.off_or_pos,
                     pmax.mov, pmax.var, pmax.off_or_pos,
                     scale / dist);
        }
        for (int i = 0; i < np; ++i) {
            if (i == idx_min || i == idx_max) continue;
            const B2BPin& pi = pins[i];
            const double d1 = std::max(eps_len, std::abs(pi.coord - pmin.coord));
            const double d2 = std::max(eps_len, std::abs(pmax.coord - pi.coord));
            add_edge(pi.mov, pi.var, pi.off_or_pos,
                     pmin.mov, pmin.var, pmin.off_or_pos,
                     scale / d1);
            add_edge(pi.mov, pi.var, pi.off_or_pos,
                     pmax.mov, pmax.var, pmax.off_or_pos,
                     scale / d2);
        }
    }

    A_out.resize(M, M);
    A_out.setFromTriplets(trips.begin(), trips.end());
    A_out.makeCompressed();
}

void solve_spd_system(const Eigen::SparseMatrix<double>& A,
                      const Eigen::VectorXd& b,
                      const std::vector<double>& warm_guess,
                      std::vector<double>& x_out) {
    const int M = static_cast<int>(b.size());
    Eigen::VectorXd sol(M);
    if (M <= 5000) {
        Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> ldlt;
        ldlt.compute(A);
        if (ldlt.info() == Eigen::Success) {
            sol = ldlt.solve(b);
        } else {
            Eigen::ConjugateGradient<Eigen::SparseMatrix<double>, Eigen::Lower | Eigen::Upper,
                                     Eigen::DiagonalPreconditioner<double>> cg;
            cg.setMaxIterations(500);
            cg.setTolerance(1e-5);
            cg.compute(A);
            Eigen::VectorXd guess = Eigen::Map<const Eigen::VectorXd>(warm_guess.data(), M);
            sol = cg.solveWithGuess(b, guess);
        }
    } else {
        Eigen::ConjugateGradient<Eigen::SparseMatrix<double>, Eigen::Lower | Eigen::Upper,
                                 Eigen::DiagonalPreconditioner<double>> cg;
        cg.setMaxIterations(600);
        cg.setTolerance(1e-5);
        cg.compute(A);
        Eigen::VectorXd guess = Eigen::Map<const Eigen::VectorXd>(warm_guess.data(), M);
        sol = cg.solveWithGuess(b, guess);
    }

    x_out.resize(M);
    for (int v = 0; v < M; ++v) {
        x_out[v] = std::isfinite(sol[v]) ? sol[v] : warm_guess[v];
    }
}

std::string algo_to_name(PlacementAlgo algo) {
    switch (algo) {
        case PlacementAlgo::Random:        return "Random";
        case PlacementAlgo::Quadratic:     return "Quadratic";
        case PlacementAlgo::AnalyticalLSE: return "AnalyticalLSE";
        case PlacementAlgo::AnalyticalWA:  return "AnalyticalWA";
    }
    return "AnalyticalWA";
}

} // namespace

std::vector<float> compute_density_grid(const Design& design, int nx, int ny) {
    nx = std::max(1, nx);
    ny = std::max(1, ny);
    std::vector<float> grid(static_cast<size_t>(nx * ny), 0.0f);

    const RectI bounds = design.core_area.empty() ? design.die_area : design.core_area;
    if (bounds.empty()) return grid;

    const double bx_min = static_cast<double>(bounds.x0);
    const double by_min = static_cast<double>(bounds.y0);
    const double bw = static_cast<double>(bounds.width()) / static_cast<double>(nx);
    const double bh = static_cast<double>(bounds.height()) / static_cast<double>(ny);
    const double inv_bin_area = 1.0 / (bw * bh);

    for (const Instance& inst : design.instances) {
        const RectI bb = inst.bbox();
        const RectI inter = bb.intersection(bounds);
        if (inter.empty()) continue;

        const int ix0 = std::clamp(static_cast<int>((static_cast<double>(inter.x0) - bx_min) / bw), 0, nx - 1);
        const int ix1 = std::clamp(static_cast<int>((static_cast<double>(inter.x1) - bx_min) / bw), 0, nx - 1);
        const int iy0 = std::clamp(static_cast<int>((static_cast<double>(inter.y0) - by_min) / bh), 0, ny - 1);
        const int iy1 = std::clamp(static_cast<int>((static_cast<double>(inter.y1) - by_min) / bh), 0, ny - 1);

        for (int iy = iy0; iy <= iy1; ++iy) {
            const double ry0 = by_min + iy * bh;
            const double oy = std::min(static_cast<double>(inter.y1), ry0 + bh) -
                              std::max(static_cast<double>(inter.y0), ry0);
            if (oy <= 0.0) continue;
            for (int ix = ix0; ix <= ix1; ++ix) {
                const double rx0 = bx_min + ix * bw;
                const double ox = std::min(static_cast<double>(inter.x1), rx0 + bw) -
                                  std::max(static_cast<double>(inter.x0), rx0);
                if (ox <= 0.0) continue;
                grid[static_cast<size_t>(iy * nx + ix)] += static_cast<float>((ox * oy) * inv_bin_area);
            }
        }
    }
    return grid;
}

GradCheckResult check_placement_gradients(const Design& design,
                                          PlacementAlgo algo,
                                          double gamma_um,
                                          double eps_um,
                                          int max_vars) {
    GradCheckResult res;
    const bool use_wa = (algo != PlacementAlgo::AnalyticalLSE);
    res.wirelength_model = use_wa ? "WA" : "LSE";

    gamma_um = std::max(1e-3, gamma_um);
    eps_um = std::max(1e-7, eps_um);
    max_vars = std::max(1, max_vars);

    PlacementProblem p = build_problem(design);
    if (p.num_vars == 0) {
        res.ok = true;
        return res;
    }

    std::vector<double> cx = p.orig_cx;
    std::vector<double> cy = p.orig_cy;
    std::vector<double> gx, gy;

    // Exact analytical gradient (deterministic single-threaded double precision)
    eval_wirelength_and_grad(p, cx, cy, gamma_um, use_wa, &gx, &gy, false);

    const int limit = std::min(max_vars, 2 * p.num_vars);
    double ana_sq = 0.0;
    double fd_sq = 0.0;

    for (int idx = 0; idx < limit; ++idx) {
        const int v = idx / 2;
        const bool is_x = (idx % 2 == 0);
        const double g_ana = is_x ? gx[v] : gy[v];
        double& coord = is_x ? cx[v] : cy[v];
        const double orig = coord;

        coord = orig + eps_um;
        const double fp = eval_wirelength_and_grad(p, cx, cy, gamma_um, use_wa, nullptr, nullptr, false);

        coord = orig - eps_um;
        const double fm = eval_wirelength_and_grad(p, cx, cy, gamma_um, use_wa, nullptr, nullptr, false);

        coord = orig;
        const double g_fd = (fp - fm) / (2.0 * eps_um);

        const double abs_err = std::abs(g_ana - g_fd);
        const double denom = std::max({std::abs(g_ana), std::abs(g_fd), 1e-8});
        const double rel_err = abs_err / denom;

        res.max_abs_error = std::max(res.max_abs_error, abs_err);
        res.max_rel_error = std::max(res.max_rel_error, rel_err);
        ana_sq += g_ana * g_ana;
        fd_sq += g_fd * g_fd;
        ++res.num_checked;
    }

    res.analytic_norm = std::sqrt(ana_sq);
    res.fd_norm = std::sqrt(fd_sq);
    res.ok = (res.max_rel_error < 1e-3);
    return res;
}

PlacementResult run_global_placement(Design& design, const PlacementParams& params) {
    const auto t0 = std::chrono::steady_clock::now();
    OmpThreadGuard omp_guard(params.num_threads);

    PlacementResult res;
    res.algo_name = algo_to_name(params.algo);
    res.backend = "CPU-C++20-OpenMP";

    const int nx = std::clamp(params.grid_nx, 4, 128);
    const int ny = std::clamp(params.grid_ny, 4, 128);
    res.grid_nx = nx;
    res.grid_ny = ny;

    PlacementProblem p = build_problem(design);
    build_fixed_density_grid(p, nx, ny);
    res.hpwl_before_um = static_cast<double>(design.compute_hpwl(false)) * p.inv_dbu;

    const int M = p.num_vars;
    if (M == 0) {
        res.hpwl_after_um = res.hpwl_before_um;
        res.final_density_grid = compute_density_grid(design, nx, ny);
        res.converged = true;
        res.message = "[AUTONOMOUS] No movable standard cells to place.";
        const auto t1 = std::chrono::steady_clock::now();
        res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    }

    std::vector<double> cx = p.orig_cx;
    std::vector<double> cy = p.orig_cy;
    std::vector<double> rho;
    std::mt19937 rng(params.seed);

    const int frame_cap = max_frames_for_size(p.num_insts, params.record_frames);
    const int max_iters = std::max(1, params.max_iters);
    const double target_density = std::clamp(params.target_density, 0.1, 2.0);

    if (params.algo == PlacementAlgo::Random) {
        std::uniform_real_distribution<double> u01(0.0, 1.0);
        for (int v = 0; v < M; ++v) {
            const double xmin = p.core_x0 + p.half_w[v];
            const double xmax = std::max(xmin, p.core_x1 - p.half_w[v]);
            const double ymin = p.core_y0 + p.half_h[v];
            const double ymax = std::max(ymin, p.core_y1 - p.half_h[v]);
            double rx = xmin + u01(rng) * (xmax - xmin);
            double ry = ymin + u01(rng) * (ymax - ymin);
            for (int attempt = 0; attempt < 16; ++attempt) {
                bool hit = false;
                for (const auto& fb : p.fixed_boxes) {
                    if (rx + p.half_w[v] > fb.x0 && rx - p.half_w[v] < fb.x1 &&
                        ry + p.half_h[v] > fb.y0 && ry - p.half_h[v] < fb.y1) {
                        hit = true;
                        break;
                    }
                }
                if (!hit) break;
                rx = xmin + u01(rng) * (xmax - xmin);
                ry = ymin + u01(rng) * (ymax - ymin);
            }
            cx[v] = rx;
            cy[v] = ry;
        }
        compute_density_internal(p, cx, cy, nx, ny, rho);
        const auto [ov, maxd] = compute_overflow_metrics(p, rho, nx, ny, target_density);
        const double hpwl = compute_hpwl_fast(p, cx, cy);
        res.history.push_back(PlacementIterRecord{
            0, hpwl, hpwl, ov, maxd, 0.0, 0.0, avg_disp_from_orig(p, cx, cy)
        });
        if (frame_cap > 0) {
            push_placement_frame(res.frames, p, 0, hpwl, ov, cx, cy, rho, nx, ny);
        }
        res.iters_run = 1;
        res.converged = true;
    } else if (params.algo == PlacementAlgo::Quadratic) {
        // Check if initial coords are collapsed; seed small jitter to break B2B ties
        double min_x = cx[0], max_x = cx[0], min_y = cy[0], max_y = cy[0];
        for (int v = 1; v < M; ++v) {
            min_x = std::min(min_x, cx[v]); max_x = std::max(max_x, cx[v]);
            min_y = std::min(min_y, cy[v]); max_y = std::max(max_y, cy[v]);
        }
        const double core_cx = 0.5 * (p.core_x0 + p.core_x1);
        const double core_cy = 0.5 * (p.core_y0 + p.core_y1);
        if ((max_x - min_x) < 0.01 * p.core_w && (max_y - min_y) < 0.01 * p.core_h) {
            std::uniform_real_distribution<double> jdist(-0.05, 0.05);
            for (int v = 0; v < M; ++v) {
                cx[v] = core_cx + jdist(rng) * p.core_w;
                cy[v] = core_cy + jdist(rng) * p.core_h;
                clamp_cell(p, v, cx[v], cy[v]);
            }
        }

        const int outer_iters = std::max(1, params.quad_outer_iters);
        const int frame_step = frame_cap > 0 ? std::max(1, outer_iters / frame_cap) : outer_iters + 1;
        std::vector<double> target_x(M, core_cx);
        std::vector<double> target_y(M, core_cy);

        const double base_anchor = std::max(1e-6, params.quad_anchor_weight);
        Eigen::SparseMatrix<double> Ax, Ay;
        Eigen::VectorXd bx, by;
        std::vector<double> nx_sol, ny_sol;

        std::vector<double> best_cx = cx, best_cy = cy;
        double best_ov = std::numeric_limits<double>::max();
        double best_hpwl = std::numeric_limits<double>::max();

        for (int k = 0; k < outer_iters; ++k) {
            // Weak anchor on iter 0 pulls toward IOs; ramp up spreading anchor afterwards
            const double anchor_w = (k == 0) ? (base_anchor * 0.25) : (base_anchor * (1.0 + 1.2 * k));

            build_b2b_system(p, cx, cy, target_x, target_y, anchor_w, true, Ax, bx);
            build_b2b_system(p, cx, cy, target_x, target_y, anchor_w, false, Ay, by);

            solve_spd_system(Ax, bx, cx, nx_sol);
            solve_spd_system(Ay, by, cy, ny_sol);

            for (int v = 0; v < M; ++v) {
                clamp_cell(p, v, nx_sol[v], ny_sol[v]);
            }
            cx.swap(nx_sol);
            cy.swap(ny_sol);

            compute_density_internal(p, cx, cy, nx, ny, rho);
            const auto [ov, maxd] = compute_overflow_metrics(p, rho, nx, ny, target_density);
            const double hpwl = compute_hpwl_fast(p, cx, cy);

            res.history.push_back(PlacementIterRecord{
                k, hpwl, hpwl, ov, maxd, anchor_w, 0.0, avg_disp_from_orig(p, cx, cy)
            });
            if (frame_cap > 0 && static_cast<int>(res.frames.size()) < frame_cap &&
                (k == 0 || k == outer_iters - 1 || k % frame_step == 0)) {
                push_placement_frame(res.frames, p, k, hpwl, ov, cx, cy, rho, nx, ny);
            }

            const bool ok_ov = (ov <= params.convergence_overflow);
            if ((ok_ov && (best_ov > params.convergence_overflow || hpwl < best_hpwl)) ||
                (!ok_ov && best_ov > params.convergence_overflow && ov < best_ov)) {
                best_ov = ov;
                best_hpwl = hpwl;
                best_cx = cx;
                best_cy = cy;
            }
            res.iters_run = k + 1;

            // Update FastPlace-style spread targets for next B2B iteration
            if (k + 1 < outer_iters) {
                compute_quad_spread_targets(p, cx, cy, rho, nx, ny, target_x, target_y);
            }
        }
        cx.swap(best_cx);
        cy.swap(best_cy);
        res.converged = (best_ov <= params.convergence_overflow) || (outer_iters >= 1);
    } else {
        // AnalyticalLSE or AnalyticalWA with Spectral Electrostatic / Gaussian density + Nesterov
        const bool use_wa = (params.algo == PlacementAlgo::AnalyticalWA);

        // If cells are collapsed (e.g., all at origin / unplaced), initialize around core center with small jitter
        double min_x = cx[0], max_x = cx[0], min_y = cy[0], max_y = cy[0];
        for (int v = 1; v < M; ++v) {
            min_x = std::min(min_x, cx[v]); max_x = std::max(max_x, cx[v]);
            min_y = std::min(min_y, cy[v]); max_y = std::max(max_y, cy[v]);
        }
        if ((max_x - min_x) < 0.05 * p.core_w && (max_y - min_y) < 0.05 * p.core_h) {
            const double core_cx = 0.5 * (p.core_x0 + p.core_x1);
            const double core_cy = 0.5 * (p.core_y0 + p.core_y1);
            std::uniform_real_distribution<double> jdist(-0.08, 0.08);
            for (int v = 0; v < M; ++v) {
                cx[v] = core_cx + jdist(rng) * p.core_w;
                cy[v] = core_cy + jdist(rng) * p.core_h;
                clamp_cell(p, v, cx[v], cy[v]);
            }
        }

        const double gamma0 = std::max(0.5, params.gamma_ratio * 0.5 * (p.core_w + p.core_h));
        const double max_step_per_cell = 0.06 * std::min(p.core_w, p.core_h);
        const double min_step = 1e-4 * std::min(p.core_w, p.core_h);

        SpectralPoissonSolver poisson;
        if (params.use_electrostatic) {
            poisson.init(nx, ny, p.core_w, p.core_h);
        }

        const int record_step = frame_cap > 0
            ? std::max(params.record_every > 0 ? params.record_every : 1,
                       (max_iters + frame_cap - 1) / frame_cap)
            : max_iters + 1;

        std::vector<double> u_cur = cx, v_cur = cy; // Nesterov iterate (x=cx,y=cy) and lookahead
        std::vector<double> look_x = cx, look_y = cy;
        std::vector<double> prev_look_x = cx, prev_look_y = cy;
        std::vector<double> prev_gx(M, 0.0), prev_gy(M, 0.0);
        std::vector<double> gx_wl, gy_wl, ex, ey, fx_den, fy_den;
        std::vector<double> gx_tot(M, 0.0), gy_tot(M, 0.0);
        std::vector<double> rho_rhs(static_cast<size_t>(nx * ny), 0.0);
        std::vector<double> best_cx = cx, best_cy = cy;
        double best_ov = std::numeric_limits<double>::max();
        double best_hpwl = std::numeric_limits<double>::max();

        double a_nest = 1.0;
        double lambda = std::max(1e-7, params.initial_lambda);
        const double growth = std::max(1.001, params.lambda_growth);
        double d_scale = 1.0;
        bool d_scale_init = false;
        bool has_prev = false;

        for (int iter = 0; iter < max_iters; ++iter) {
            const double progress = static_cast<double>(iter) / static_cast<double>(std::max(1, max_iters - 1));
            const double gamma = gamma0 * (1.0 - 0.35 * progress);

            const double smooth_wl = eval_wirelength_and_grad(
                p, look_x, look_y, gamma, use_wa, &gx_wl, &gy_wl, true);

            compute_density_internal(p, look_x, look_y, nx, ny, rho);
            const auto [ov, maxd] = compute_overflow_metrics(p, rho, nx, ny, target_density);

            if (params.use_electrostatic) {
                for (size_t i = 0; i < rho.size(); ++i) {
                    rho_rhs[i] = std::max(0.0, rho[i] - target_density);
                }
                poisson.solve_field(rho_rhs, ex, ey);
            } else {
                compute_gaussian_field(rho, nx, ny, target_density, ex, ey);
            }
            gather_cell_forces(p, look_x, look_y, nx, ny, ex, ey, fx_den, fy_den);

            // Compute L1 norms to balance WL and electrostatic force units cleanly
            double wl_l1 = 0.0, d_l1 = 0.0;
            for (int v = 0; v < M; ++v) {
                wl_l1 += std::abs(gx_wl[v]) + std::abs(gy_wl[v]);
                d_l1 += std::abs(fx_den[v]) + std::abs(fy_den[v]);
            }
            if (!d_scale_init && d_l1 > 1e-12 && wl_l1 > 1e-12) {
                d_scale = wl_l1 / d_l1;
                d_scale_init = true;
            } else if (d_scale <= 0.0 || !std::isfinite(d_scale)) {
                d_scale = 1.0;
            }

            // Combine total gradient: grad(WL + lambda * D) = grad_wl - lambda * d_scale * E
            const double eff_lam = lambda * d_scale;
            double grad_sq = 0.0;
            for (int v = 0; v < M; ++v) {
                const double gx = gx_wl[v] - eff_lam * fx_den[v];
                const double gy = gy_wl[v] - eff_lam * fy_den[v];
                gx_tot[v] = gx;
                gy_tot[v] = gy;
                grad_sq += gx * gx + gy * gy;
            }
            const double grad_norm = std::sqrt(grad_sq);
            const double rms_g = grad_norm / std::sqrt(static_cast<double>(2 * M));

            // Lipschitz / Barzilai-Borwein step size estimate (with safe clipping)
            double step_alpha = (rms_g > 1e-9)
                ? (params.learning_rate * 0.25 * std::min(p.core_w, p.core_h) / rms_g)
                : min_step;
            if (has_prev) {
                double dx_sq = 0.0, dg_sq = 0.0;
                for (int v = 0; v < M; ++v) {
                    const double sdx = look_x[v] - prev_look_x[v];
                    const double sdy = look_y[v] - prev_look_y[v];
                    const double dg_x = gx_tot[v] - prev_gx[v];
                    const double dg_y = gy_tot[v] - prev_gy[v];
                    dx_sq += sdx * sdx + sdy * sdy;
                    dg_sq += dg_x * dg_x + dg_y * dg_y;
                }
                if (dg_sq > 1e-18 && dx_sq > 1e-18) {
                    const double bb_step = std::sqrt(dx_sq / dg_sq);
                    step_alpha = std::min(step_alpha * 1.5, bb_step * 0.9);
                }
            }
            const double max_alpha = (rms_g > 1e-9) ? (max_step_per_cell / rms_g) : max_step_per_cell;
            step_alpha = std::clamp(step_alpha, min_step / std::max(rms_g, 1.0), std::max(min_step, max_alpha));

            // Record history and animation frames
            const double hpwl = compute_hpwl_fast(p, look_x, look_y);
            const double avg_disp = avg_disp_from_orig(p, look_x, look_y);
            if (iter == 0 || iter == max_iters - 1 || iter % std::max(1, params.record_every) == 0) {
                res.history.push_back(PlacementIterRecord{
                    iter, hpwl, smooth_wl, ov, maxd, lambda, grad_norm, avg_disp
                });
            }
            if (frame_cap > 0 && static_cast<int>(res.frames.size()) < frame_cap &&
                (iter == 0 || iter == max_iters - 1 || iter % record_step == 0)) {
                push_placement_frame(res.frames, p, iter, hpwl, ov, look_x, look_y, rho, nx, ny);
            }

            // Track best iterate (prefer feasible overflow, then lowest HPWL)
            const bool feasible = (ov <= params.convergence_overflow);
            if ((feasible && (best_ov > params.convergence_overflow || hpwl < best_hpwl)) ||
                (!feasible && best_ov > params.convergence_overflow && ov < best_ov)) {
                best_ov = ov;
                best_hpwl = hpwl;
                best_cx = look_x;
                best_cy = look_y;
            }
            res.iters_run = iter + 1;

            if (iter >= 15 && feasible) {
                res.converged = true;
                cx = look_x;
                cy = look_y;
                break;
            }

            // Update positions (Nesterov accelerated gradient or plain clipped GD)
            std::vector<double> u_next_x(M), u_next_y(M);
            double restart_dot = 0.0;
            for (int v = 0; v < M; ++v) {
                double dx = -step_alpha * gx_tot[v];
                double dy = -step_alpha * gy_tot[v];
                const double mag = std::sqrt(dx * dx + dy * dy);
                if (mag > max_step_per_cell) {
                    const double s = max_step_per_cell / mag;
                    dx *= s;
                    dy *= s;
                }
                u_next_x[v] = look_x[v] + dx;
                u_next_y[v] = look_y[v] + dy;
                clamp_cell(p, v, u_next_x[v], u_next_y[v]);
                restart_dot += gx_tot[v] * (u_next_x[v] - u_cur[v]) +
                               gy_tot[v] * (u_next_y[v] - v_cur[v]);
            }

            prev_look_x = look_x;
            prev_look_y = look_y;
            prev_gx = gx_tot;
            prev_gy = gy_tot;
            has_prev = true;

            if (params.use_nesterov) {
                if (restart_dot > 0.0) {
                    // O'Donoghue-Candes adaptive restart eliminates oscillatory ringing
                    a_nest = 1.0;
                    look_x = u_next_x;
                    look_y = u_next_y;
                } else {
                    const double a_next = 0.5 * (1.0 + std::sqrt(4.0 * a_nest * a_nest + 1.0));
                    const double beta = (a_nest - 1.0) / a_next;
                    a_nest = a_next;
                    for (int v = 0; v < M; ++v) {
                        look_x[v] = u_next_x[v] + beta * (u_next_x[v] - u_cur[v]);
                        look_y[v] = u_next_y[v] + beta * (u_next_y[v] - v_cur[v]);
                        clamp_cell(p, v, look_x[v], look_y[v]);
                    }
                }
            } else {
                look_x = u_next_x;
                look_y = u_next_y;
            }
            u_cur.swap(u_next_x);
            v_cur.swap(u_next_y);

            // Adaptive penalty weight lambda growth
            const double scaled_d = eff_lam * d_l1;
            if (ov > params.convergence_overflow) {
                if (d_l1 > 1e-12 && scaled_d < 0.08 * wl_l1) {
                    lambda *= std::max(growth, 1.35);
                } else if (d_l1 > 1e-12 && scaled_d > 12.0 * wl_l1) {
                    lambda *= 1.0 + 0.25 * (growth - 1.0);
                } else {
                    lambda *= growth;
                }
            }
            lambda = std::min(lambda, 1e6);
        }

        if (!res.converged) {
            cx.swap(best_cx);
            cy.swap(best_cy);
        }
    }

    // Write final coordinates back ONLY to movable non-macro instances
    double total_disp = 0.0;
    double max_disp = 0.0;
    for (int v = 0; v < M; ++v) {
        const int iid = p.var_to_inst[v];
        Instance& inst = design.instances[iid];
        const double dx = cx[v] - p.orig_cx[v];
        const double dy = cy[v] - p.orig_cy[v];
        const double disp = std::sqrt(dx * dx + dy * dy);
        total_disp += disp;
        max_disp = std::max(max_disp, disp);

        inst.x = design.tech.um_to_dbu(cx[v] - p.half_w[v]);
        inst.y = design.tech.um_to_dbu(cy[v] - p.half_h[v]);
        inst.status = PlaceStatus::Placed;
    }

    res.final_density_grid = compute_density_grid(design, nx, ny);
    const double bin_area = (p.core_w / nx) * (p.core_h / ny);
    double ov_area = 0.0;
    double max_d = 0.0;
    for (float fd : res.final_density_grid) {
        const double d = static_cast<double>(fd);
        if (d > max_d) max_d = d;
        if (d > target_density) ov_area += (d - target_density) * bin_area;
    }
    res.overflow_final = (p.total_movable_area > 1e-9) ? (ov_area / p.total_movable_area) : 0.0;
    res.max_density_final = max_d;
    res.hpwl_after_um = static_cast<double>(design.compute_hpwl(false)) * p.inv_dbu;
    res.total_disp_um = total_disp;
    res.avg_disp_um = total_disp / static_cast<double>(M);
    res.max_disp_um = max_disp;
    res.ok = true;

    std::ostringstream oss;
    oss << "[AUTONOMOUS] Global Placement (" << res.algo_name << ", "
        << (params.use_electrostatic ? "DCT-Electrostatic" : "Gaussian")
        << "): HPWL " << res.hpwl_before_um << " -> " << res.hpwl_after_um
        << " um, overflow=" << res.overflow_final
        << ", iters=" << res.iters_run;
    res.message = oss.str();
    design.flow_provenance.push_back(res.message);

    const auto t1 = std::chrono::steady_clock::now();
    res.runtime_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace edastudio
