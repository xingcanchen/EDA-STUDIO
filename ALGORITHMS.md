# EDA STUDIO — Algorithms Reference & Complexity Analysis

> Every algorithm documented here is **autonomously implemented** in EDA STUDIO (`cpp/src/` and `python/edastudio/gpu_placement.py`). External synthesis (`Yosys`/`ABC`) and simulation (`iverilog`/`Verilator`) are strictly separated and documented in `THIRD_PARTY_LICENSES.md`.

---

## 1. Netlist Validation & Combinational Loop Detection (`netlist_checks.cpp`)

- **Model**: Directed graph \(G = (V, E)\) where vertices are combinational instances (sequential `D→Q` arcs are intentionally cut so legitimate register feedback loops are permitted) and edges represent driver→sink net connections.
- **Algorithm**: **Tarjan's Strongly Connected Components (SCC)** in a single DFS pass. Any SCC with \(|C| > 1\) or self-loop is reported as a combinational loop.
- **Complexity**: Time \(O(|V| + |E|)\), Space \(O(|V| + |E|)\).
- **Checks**: unknown library cells, duplicate instance names, floating nets (0 pins), single-pin nets, multi-driver nets (>1 non-inout output pin), high-fanout nets.
- **Failure modes**: Tristate / inout buses are excluded from strict multi-driver errors; black-box macros without pin direction metadata default to conservative checks.

---

## 2. Floorplanning (`floorplan.cpp`)

Multi-objective normalized cost function:
$$C = w_{\text{area}}\hat{A} + w_{\text{hpwl}}\widehat{\text{HPWL}} + w_{\text{ov}}\hat{O} + w_{\text{bnd}}\hat{B} + w_{\text{spc}}\hat{S} + w_{\text{cong}}\hat{K}$$

### 2.1 B*-Tree Simulated Annealing (`MacroAlgo::BStarTreeSA`)
- **Representation**: Ordered binary tree of \(M\) movable macros. Left child \(v_L\) sits immediately right of parent \(u\) (\(x_{v_L} = x_u + w_u\)); right child \(v_R\) sits at the same \(x\) above the contour (\(x_{v_R} = x_u\)).
- **Packing**: Preorder traversal with a horizontal skyline contour list yielding minimal-y compact packing.
- **Moves**: Rotate macro (swap \(w, h\)), swap two nodes' macro labels, delete & reinsert a node.
- **Complexity**: \(O(M^2)\) worst-case / \(O(M)\) amortized per SA evaluation with contour list; Space \(O(M)\).
- **Failure modes**: If total macro area + halos exceed fixed core area, boundary violation term \(\hat{B} > 0\) is explicitly reported rather than shrinking macros.

### 2.2 Sequence Pair Simulated Annealing (`MacroAlgo::SequencePairSA`)
- **Representation**: Pair of permutations \((\Gamma_+, \Gamma_-)\) encoding pairwise relative constraints:
  - \((a, b)\) in both \(\Gamma_+, \Gamma_-\): \(a\) is left of \(b\)
  - \((a, b)\) in \(\Gamma_+\), \((b, a)\) in \(\Gamma_-\): \(a\) is above \(b\)
- **Packing**: Horizontal & vertical constraint DAG longest paths computed from \((\Gamma_+, \Gamma_-)\).
- **Moves**: Swap in \(\Gamma_+\), swap in \(\Gamma_-\), swap in both, rotate macro.
- **Complexity**: Time \(O(M^2)\) per evaluation, Space \(O(M)\).
- **Failure modes**: Redundant non-compacted orientations may leave dead space at low iteration counts compared with B*-Tree.

---

## 3. Global Placement (`placement.cpp` & `gpu_placement.py`)

### 3.1 Algorithm A: Random / Heuristic Baseline (`PlacementAlgo::Random`)
- **Method**: Deterministic seeded uniform placement inside core area (keeping fixed instances & macros locked).
- **Complexity**: Time \(O(N)\), Space \(O(N)\). Purpose: lower-bound sanity baseline for comparing optimization gains.

### 3.2 Algorithm B: Quadratic Placement (`PlacementAlgo::Quadratic`)
- **Wirelength Model**: **Bound-to-Bound (B2B)** net decomposition. For each net \(e\), extremal pins \((x_{\min}, x_{\max})\) are connected to internal pins with weight
  $$w_{ij} = \frac{1}{(p_e - 1)\max(|x_i - x_j|, \varepsilon)}$$
  separably in \(x\) and \(y\).
- **Objective**:
  $$\min_{x} \frac{1}{2} x^T Q x - c_x^T x + \frac{\alpha}{2}\|x - x_{\text{anchor}}\|^2$$
- **Solver**: Sparse SPD matrix via **Eigen 3.4** (`SimplicialLDLT` for small systems, `ConjugateGradient` with `DiagonalPreconditioner` for large systems).
- **Spreading**: `quad_outer_iters` outer iterations update anchor targets toward grid-equalized coordinates to prevent collapse onto fixed pins/center.
- **Complexity**: Time \(O(k_{\text{outer}} \cdot k_{\text{cg}} \cdot \text{nnz}(Q))$, Space \(O(N + \sum p_e)\).
- **Failure modes**: Without fixed IO anchors or sufficient anchor weight \(\alpha\), an unconstrained netlist is singular (regularized via \(\alpha I\)); pure quadratic placement can still leave local overlap prior to legalization.

### 3.3 Algorithm C1: Analytical LSE (`PlacementAlgo::AnalyticalLSE`)
- **Log-Sum-Exp Smooth Wirelength**:
  $$\text{WL}_{\text{LSE}}(x) = \gamma \sum_{e \in E} \left[ \ln\sum_{i \in e} e^{x_i/\gamma} + \ln\sum_{i \in e} e^{-x_i/\gamma} \right]$$
- **Stability**: Computed with shift-by-max / shift-by-min trick to eliminate floating-point overflow/underflow.
- **Exact Gradient**:
  $$\frac{\partial \text{WL}_{\text{LSE}}}{\partial x_i} = \sum_{e \ni i} \left( \frac{e^{x_i/\gamma}}{\sum_{j \in e} e^{x_j/\gamma}} - \frac{e^{-x_i/\gamma}}{\sum_{j \in e} e^{-x_j/\gamma}} \right)$$

### 3.4 Algorithm C2: Analytical WA (`PlacementAlgo::AnalyticalWA`)
- **Weighted-Average Smooth Wirelength** (Hsu et al., ICCAD 2011):
  $$\text{WL}_{\text{WA}}(x) = \sum_{e \in E} \left( \frac{\sum_{i\in e} x_i e^{x_i/\gamma}}{\sum_{i\in e} e^{x_i/\gamma}} - \frac{\sum_{i\in e} x_i e^{-x_i/\gamma}}{\sum_{i\in e} e^{-x_i/\gamma}} \right)$$
- **Exact Gradient**: Derived analytically via quotient rule using stable shifted exponentials and **verified numerically against central finite differences** (`check_placement_gradients`, tolerance `< 1e-3`).

### 3.5 Density Model, Electrostatic Potential & Nesterov Acceleration
- **Bin Density**: Smooth cell-to-bin overlap area on an \(n_x \times n_y\) grid; Overflow:
  $$\text{OVF} = \frac{\sum_b \max(0, \rho_b - \rho_{\text{target}}) A_b}{\sum_{i \in V_{\text{mov}}} A_i}$$
- **Electrostatic Density (ePlace-style)**: Solves 2D Neumann Poisson equation \(\nabla^2 \psi = -(\rho - \bar{\rho})\) spectrally via separable **2D DCT-II** (C++ CPU) or **2D FFT** (PyTorch CUDA GPU in `gpu_placement.py`), yielding electric field \(\mathbf{E} = -\nabla \psi\).
- **Optimization**: **Nesterov accelerated gradient descent** with adaptive penalty growth \(\lambda_{k+1} = \gamma_\lambda \lambda_k\) and step clipping inside core bounds.
- **Complexity**: CPU per iteration \(O(P + N + n_x n_y (n_x + n_y))\) (DCT matrix multiply for small grids) or \(O(P + N + n_x n_y \log(n_x n_y))\) (GPU FFT); Space \(O(N + P + n_x n_y)\).
- **Failure modes**: Overly small \(\gamma\) causes sharp oscillations; overly large initial \(\lambda\) pushes cells to die perimeter before wirelength settles.

---

## 4. Legalization (`legalization.cpp`)

### 4.1 Greedy Row-Based Legalization (`LegalizeAlgo::GreedyRow`)
- **Method**: Splits rows into free subrow intervals excluding fixed cells, macros (+ halos), and placement blockages. Sorts movable cells by \(x\) (width tie-break), places each into the nearest fitting subrow snapped to site width.
- **Complexity**: Time \(O(N \log N + N \cdot W_{\text{rows}})\), Space \(O(N + R)\).

### 4.2 Abacus Legalization (`LegalizeAlgo::Abacus`)
- **Reference**: Spindler, Schlichtmann, Johannes (ISPD 2008).
- **Method**: Maintains dynamic clusters \(c = (e_c, q_c, w_c, x_c)\) per subrow. Adding cell \(i\) with target \(x_i'\) updates \(e_c \mathrel{+}= w_{\text{cell}}, q_c \mathrel{+}= e_i (x_i' - w_c), w_c \mathrel{+}= w_{\text{cell}}\) and places cluster at \(x_c = \text{clamp}(q_c / e_c, x_{\text{sub},0}, x_{\text{sub},1} - w_c)\). Overlapping adjacent clusters recursively collapse. Each cell commits to the row/subrow minimizing quadratic displacement.
- **Complexity**: Time \(O(N \log N + N \cdot W_{\text{rows}})\) typical, Space \(O(N + R)\).
- **Strict Honesty Guarantee**: Never drops, shrinks, or hides cells. If any cell cannot fit any subrow, `ok = false` and `unplaced_cells` / `unplaced_names` are returned verbatim.

---

## 5. Detailed Placement (`detailed_place.cpp`)

All accepted moves strictly preserve legality (non-overlap, site/row alignment, bounds, fixed/macro/blockage clearance) and strictly decrease connected-net HPWL:
1. **Cell Swapping** (same-width or slack-compatible swap)
2. **Local Window Reordering** (exact permutation search over \(k \le 5\) consecutive cells in a row)
3. **Adjacent Row Movement** (moves cell into open whitespace in \(r \pm 1\))
4. **Whitespace Optimization** (slides cell within local slack \([L, R]\) toward optimal net median)

---

## 6. Global Routing, Detailed Routing & Educational DRC (`routing.cpp`)

### 6.1 Net Decomposition
- **MST**: Prim's Manhattan minimum spanning tree over net pins.
- **SteinerApprox**: Hanan-grid Iterated 1-Steiner heuristic inserting candidate grid intersections that reduce Manhattan tree length.

### 6.2 3D GCell Global Routers
- **Manhattan**: L-/Z-shape pattern routing selecting minimum congestion + via cost path.
- **Lee**: 3D BFS maze routing guaranteeing shortest hop path on unit/cost grid.
- **A***: 3D priority-queue search using Manhattan + via heuristic, alternating preferred direction wrong-way penalty, congestion penalty, and history cost.
- **MazeRR (Rip-up & Reroute)**: Iteratively rips up nets traversing overflowing edges, accumulates history cost \(h_e \mathrel{+}= \Delta_h \cdot \max(0, d_e - c_e)\), and reroutes.

### 6.3 Detailed Routing & 6-Rule Educational DRC
- Multi-layer track 3D A* router with pin access stubs, via insertion, and local rip-up & reroute.
- **Educational DRC** (`is_signoff = false`): `MIN_WIDTH`, `MIN_SPACING`, `SHORT`, `OPEN_NET` (Union-Find electrical connectivity across segments, vias, and pins), `OFF_GRID`, `VIA_ENCLOSURE`. **NOT foundry sign-off DRC.**

---

## 7. Static Timing Analysis (`sta.cpp`)

- **Graph**: Directed DAG over primary ports and instance pins; net arcs (driver → sink) and cell timing arcs (`from_pin` → `to_pin`), cutting sequential `D→Q` edges.
- **Delay Models**:
  - Cell delay & slew: Liberty **NLDM 2D bilinear LUT** (`cell_rise`, `cell_fall`, `rise_transition`, `fall_transition`) when available, else linear fallback.
  - Net delay: **Elmore RC** \(\pi\)-model approximation \(0.5 R_w C_w + R_w C_{\text{sink}}\).
- **Propagation**: Kahn topological sort → forward max/min arrival & slew → backward min/max required → Setup/Hold slack, WNS, TNS, violation count, Top-K critical path reconstruction.
- **Unsupported Constraints**: Multi-cycle paths, false paths, OCV/AOCV/POCV, crosstalk/SI, CRPR, generated clocks, MMMC.

---

## 8. Power Estimation & Static IR Drop (`power_ir.cpp`)

- **Dynamic Switching Power**: \(P_{\text{sw}} = \frac{1}{2} \alpha C_{\text{load}} V^2 f\) (unit check: \(1\text{ pF} \cdot 1\text{ V}^2 \cdot 1\text{ GHz} = 1\text{ mW}\)).
- **Internal Power**: \(P_{\text{int}} = E_{\text{int}} \cdot \alpha \cdot f \cdot (V / V_{\text{nom}})^2\) (\(1\text{ pJ} \cdot 1\text{ GHz} = 1\text{ mW}\)).
- **Leakage Power**: \(P_{\text{leak}} = P_{\text{leak,lib}} \cdot s_{\text{leak}} \cdot (V / V_{\text{nom}})\).
- **Static IR Drop**: Discretized VDD resistive grid \((n_x \times n_y)\) with Dirichlet pad constraints (\(V = V_{DD}\)) solved via **Eigen 3.4** sparse SPD solver: \(G \cdot \Delta V = I\).

---

## 9. Clock Tree Synthesis (`cts.cpp`)

- **H-Tree**: Recursive spatial bipartition inserting balanced intermediate clock buffers.
- **Recursive Clustering**: Bottom-up greedy geometric clustering bounded by `max_cluster_size`, inserting centroid buffers up to the clock root.
- **Metrics**: Total clock wirelength, min/max sink latency, clock skew (\(\max - \min\)), buffer count, max fanout, estimated clock power.
