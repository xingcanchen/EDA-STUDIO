# EDA STUDIO — Verified Benchmark Report

> Hardware: Intel Core i9-14900KF (24C/24T) · 63.7 GB RAM · NVIDIA GeForce RTX 4090 (24 GB, driver 621.40) · Windows 11 Build 26300  
> Build: MSVC 14.44.35207 C++20 `/O2 /openmp` · Eigen 3.4.0 · Python 3.13.17 · PyTorch `2.15.0+cu132`  
> Raw data: [master_benchmark_results.json](outputs/benchmarks/master_benchmark_results.json) · [gpu_warm_benchmark.json](outputs/benchmarks/gpu_warm_benchmark.json)

---

## 1. End-to-End RTL Synthesis & Physical Flow (`[EXTERNAL: Yosys 0.72+34]` + `[AUTONOMOUS]`)

Standard Cell Library: `Nangate45` (`PDKv1.3`, Apache-2.0, **research-only, non-manufacturable**).

| Design | Source | iverilog | Verilator | Instances | Nets | Seq | HPWL (µm) | Edu DRC Total* | Open Nets | Off-Grid | GDSII RT | Total Time |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `adder8` | MIT (project) | OK | OK | 40 | 57 | 0 | 353.65 | 455 (M1 sp/sh) | **0** | **0** | **OK** | **0.85 s** |
| `counter` | MIT (project) | OK | OK | 170 | 200 | 16 | 1,735.65 | 1,675 (M1 sp/sh) | 16 | **0** | **OK** | **4.35 s** |
| `uart` | MIT (project) | OK | OK | 452 | 521 | 62 | 2,977.13 | 3,543 (M1 sp/sh) | 36 | **0** | **OK** | **6.35 s** |
| `fifo` | MIT (project) | OK | OK | 544 | 642 | 138 | 4,899.81 | 2,508 (M1 sp/sh) | 48 | **0** | **OK** | **19.35 s** |
| `small_cpu` | MIT (project) | OK | OK | 369 | 421 | 48 | 3,929.14 | 2,505 (M1 sp/sh) | 48 | **0** | **OK** | **26.90 s** |
| `alu32` | MIT (project) | OK | OK | 1,059 | 1,148 | 35 | 10,644.27 | 5,762 (M1 sp/sh) | 195 | **0** | **OK** | **136.20 s** |
| **`picorv32`** | ISC (YosysHQ) | OK | FAIL† | **10,098** | **11,802** | — | 76,078.48 (GP) / 205,444.96 (Leg) | N/A (GP+Leg+STA+IR) | — | — | — | Yosys 4.06 s / GP 132.5 ms / Abacus **61.0 ms** (0 ovlp) |

> \* Educational DRC (`is_signoff=false`) honestly reports all `M1` intra-cell pin-access spacing/short conflicts on dense Nangate45 cells; `min_width = 0`, `off_grid = 0`, and `via_enclosure = 0` on all 6 designs.  
> † `picorv32.v` is clean under `iverilog` and `Yosys 0.72+34`; `verilator_bin` flagged strict lint warnings/errors (zero suppression applied).  
> On `picorv32`, 60 iterations of GP stopped at `OVF=0.7379`; STA took `117.5 ms`, Power = `5.481 mW`, Static IR Drop = `1.6756 mV`.

---

## 2. Algorithm Comparisons (Same Inputs, Seeds & Hardware)

### 2.1 Macro Floorplanning (`macro_soc_8m_400c`, 800 SA iters, 3 seeds)
| Algorithm | Seed 42 HPWL (µm) | Seed 7 HPWL (µm) | Seed 123 HPWL (µm) | Overlap | Boundary Viol | Avg Time |
|---|---:|---:|---:|---:|---:|---:|
| `BStarTreeSA` | 24,432.51 | 24,789.44 | **24,028.66** | **0.0** | **0.0** | **3.12 ms** |
| `SequencePairSA` | 24,530.04 | 24,619.41 | 24,106.74 | **0.0** | **0.0** | 3.22 ms |

### 2.2 Global Placement (`grid_500` & `grid_2000`, 120 max iters, seed 42)
| Design | Algorithm | HPWL GP (µm) | HPWL Legal (µm) | Overflow | Runtime |
|---|---|---:|---:|---:|---:|
| `grid_500` | `Random` | 12,049.6 | 12,112.5 | 0.184 | 0.2 ms |
| `grid_500` | `Quadratic` (Eigen B2B) | **673.4** | **957.0** | 0.163 | 5.4 ms |
| `grid_500` | `AnalyticalLSE` | 898.0 | 1,069.0 | **0.113** | 10.8 ms |
| `grid_500` | `AnalyticalWA` | 918.3 | 1,106.2 | 0.119 | 8.4 ms |
| `grid_2000` | `Random` | 99,959.2 | 100,095.0 | 0.061 | 1.1 ms |
| `grid_2000` | `Quadratic` (Eigen B2B) | **4,273.4** | **5,449.0** | 0.113 | 19.9 ms |
| `grid_2000` | `AnalyticalLSE` | 5,895.1 | 6,578.1 | **0.109** | 28.4 ms |
| `grid_2000` | `AnalyticalWA` | 6,182.8 | 6,898.5 | 0.117 | 31.8 ms |

### 2.3 Legalization (`GreedyRow` vs `Abacus`)
| Design | Algorithm | Total Disp (µm) | Avg Disp (µm) | HPWL After (µm) | Overlaps | Runtime |
|---|---|---:|---:|---:|---:|---:|
| `grid_500` | `GreedyRow` | 365.88 | 0.732 | 899.64 | **0** | 1.28 ms |
| `grid_500` | **`Abacus`** | **329.78** (-9.9%) | **0.660** | **882.85** | **0** | 1.30 ms |
| `grid_2000` | `GreedyRow` | 1,932.54 | 0.966 | 7,170.32 | **0** | 9.09 ms |
| `grid_2000` | **`Abacus`** | **1,729.34** (-10.5%) | **0.865** | **7,049.57** | **0** | **6.75 ms** |

### 2.4 Global Routing (`congested_180`, 16×16 GCell, cap H=8 / V=8)
| Algorithm | Decomposition | WL (µm) | Total Overflow | Max Overflow | Vias | Runtime |
|---|---|---:|---:|---:|---:|---:|
| `Manhattan` | `MST` | 2,860.0 | 406 | 9 | 727 | 2.7 ms |
| `Manhattan` | `SteinerApprox` | 2,762.0 | 417 | 13 | 689 | 4.6 ms |
| `Lee` | `MST` | 3,083.7 | **0** | **0** | 750 | 7.8 ms |
| `Lee` | `SteinerApprox` | 2,940.4 | **0** | **0** | 831 | 9.2 ms |
| `AStar` | `MST` | 2,937.5 | **0** | **0** | 819 | 5.2 ms |
| **`AStar`** | **`SteinerApprox`** | **2,854.1** | **0** | **0** | 878 | 8.2 ms |
| **`MazeRR`** | **`SteinerApprox`** | **2,854.1** | **0** | **0** | 878 | **7.8 ms** |

### 2.5 Clock Tree Synthesis (`grid_500`, 125 sequential sinks)
| Topology | Buffers | Clock WL (µm) | Max Latency (ns) | Skew (ns) | Est. Clock Power (mW) | Runtime |
|---|---:|---:|---:|---:|---:|---:|
| `HTree` | 63 | **660.21** | 0.2829 | **0.0021** | 0.3942 | 0.19 ms |
| `RecursiveClustering` | **26** (-58.7%) | 787.42 | **0.1472** | 0.0036 | **0.2155** (-45.3%) | 0.27 ms |

---

## 3. RTX 4090 GPU vs 24-Thread C++20 OpenMP (Warmed-Up, `cuda:0`)

> Free VRAM during test: `18,219.8 MiB / 24,563.5 MiB` (`PyTorch 2.15.0+cu132`, `float32` mirrored `rfft2` Poisson vs C++ `float64` DCT-II Poisson, 60 max iters).

| Cells | CPU Time (ms) | GPU Time (ms) | CPU HPWL (µm) | GPU HPWL (µm) | HPWL Diff | Observation |
|---:|---:|---:|---:|---:|---:|---|
| 1,000 | **17.7** | 8,634.1 | 35,252 | **31,983** | -9.3% | Python marshaling dominates |
| 10,000 | **104.3** | 8,435.0 | **71,029** | 86,452 | +21.7% | Python marshaling dominates |
| 50,000 | **188.4** | 6,261.8 | **1,761,865** | 2,278,308 | +29.3% | GPU approaches parity on quality |
| 100,000 | **516.9** | 7,196.1 | 4,515,678 | **2,012,943** | **-55.4% (2.24× better)** | `rfft2` spreads smoothly; Python net/pin copy stays ~6–7s bottleneck |

**Key Engineering Takeaway:** On this workstation, our native 24-thread C++20 OpenMP engine is faster than PyTorch CUDA up to 100K cells because Python-side net/pin marshaling into tensors accounts for ~6–7s of flat wall time. A future C++/LibTorch zero-copy CSR CUDA kernel would unlock the raw RTX 4090 throughput.

---

## 4. Scale Benchmarks (`100` → `1,000,000` Cells)

| Cells | Nets | DB Build (ms) | Exact HPWL (ms) | Analytical WA (ms) | Abacus Legal (ms) | Overlaps | Peak RSS (MB) |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 100 | 102 | 1.2 | 0.01 | 1.2 | 0.1 | **0** | — |
| 1,000 | 1,002 | 5.8 | 0.03 | 13.8 | 2.7 | **0** | — |
| 10,000 | 10,002 | 97.5 | 0.68 | 53.8 | 38.6 | **0** | — |
| 100,000 | 100,002 | 575.2 | 4.26 | 225.6 | 293.4 | **0** | 1,988.0 |
| **1,000,000** | **1,000,002** | **5,629.7** | **44.65** | — | — | `SpatialGrid` validate: **882.8 ms** | **2,836.2** |

- **1,000,000-Geometry 2D NumPy LOD Render**: **`119.5 ms`** (`8.37 FPS` equiv, 1280×800 canvas, verified in GUI smoke test).
