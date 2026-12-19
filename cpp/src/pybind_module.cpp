#include <pybind11/numpy.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include "edastudio/cts.hpp"
#include "edastudio/db.hpp"
#include "edastudio/detailed_place.hpp"
#include "edastudio/floorplan.hpp"
#include "edastudio/legalization.hpp"
#include "edastudio/netlist_checks.hpp"
#include "edastudio/parsers.hpp"
#include "edastudio/placement.hpp"
#include "edastudio/power_ir.hpp"
#include "edastudio/routing.hpp"
#include "edastudio/sta.hpp"

#ifdef _OPENMP
#include <omp.h>
#endif

namespace py = pybind11;
using namespace edastudio;

PYBIND11_MODULE(_edastudio_core, m) {
    m.doc() = "EDA STUDIO C++20 High-Performance Physical Design Engine";
    m.attr("__version__") = "1.0.0";
#ifdef _OPENMP
    m.def("omp_max_threads", []() { return omp_get_max_threads(); });
#else
    m.def("omp_max_threads", []() { return 1; });
#endif
    m.attr("INVALID_ID") = INVALID_ID;

    py::enum_<Orient>(m, "Orient")
        .value("N", Orient::N).value("S", Orient::S).value("E", Orient::E).value("W", Orient::W)
        .value("FN", Orient::FN).value("FS", Orient::FS).value("FE", Orient::FE).value("FW", Orient::FW);
    py::enum_<PinDir>(m, "PinDir")
        .value("Input", PinDir::Input).value("Output", PinDir::Output)
        .value("InOut", PinDir::InOut).value("Internal", PinDir::Internal);
    py::enum_<NetUse>(m, "NetUse")
        .value("Signal", NetUse::Signal).value("Clock", NetUse::Clock)
        .value("Power", NetUse::Power).value("Ground", NetUse::Ground).value("Reset", NetUse::Reset);
    py::enum_<CellClass>(m, "CellClass")
        .value("StdCell", CellClass::StdCell).value("Sequential", CellClass::Sequential)
        .value("Buffer", CellClass::Buffer).value("Inverter", CellClass::Inverter)
        .value("Macro", CellClass::Macro).value("IO", CellClass::IO)
        .value("Filler", CellClass::Filler).value("Tap", CellClass::Tap).value("Tie", CellClass::Tie);
    py::enum_<LayerType>(m, "LayerType")
        .value("Routing", LayerType::Routing).value("Cut", LayerType::Cut)
        .value("Implant", LayerType::Implant).value("Overlap", LayerType::Overlap);
    py::enum_<LayerDir>(m, "LayerDir")
        .value("Horizontal", LayerDir::Horizontal).value("Vertical", LayerDir::Vertical)
        .value("Both", LayerDir::Both).value("None", LayerDir::None);
    py::enum_<PlaceStatus>(m, "PlaceStatus")
        .value("Unplaced", PlaceStatus::Unplaced).value("Placed", PlaceStatus::Placed)
        .value("Fixed", PlaceStatus::Fixed).value("Locked", PlaceStatus::Locked);
    py::enum_<BlockageType>(m, "BlockageType")
        .value("Placement", BlockageType::Placement).value("Routing", BlockageType::Routing)
        .value("Halo", BlockageType::Halo);

    py::enum_<MacroAlgo>(m, "MacroAlgo")
        .value("BStarTreeSA", MacroAlgo::BStarTreeSA)
        .value("SequencePairSA", MacroAlgo::SequencePairSA);
    py::enum_<PlacementAlgo>(m, "PlacementAlgo")
        .value("Random", PlacementAlgo::Random)
        .value("Quadratic", PlacementAlgo::Quadratic)
        .value("AnalyticalLSE", PlacementAlgo::AnalyticalLSE)
        .value("AnalyticalWA", PlacementAlgo::AnalyticalWA);
    py::enum_<LegalizeAlgo>(m, "LegalizeAlgo")
        .value("GreedyRow", LegalizeAlgo::GreedyRow)
        .value("Abacus", LegalizeAlgo::Abacus);
    py::enum_<RouteAlgo>(m, "RouteAlgo")
        .value("Manhattan", RouteAlgo::Manhattan)
        .value("Lee", RouteAlgo::Lee)
        .value("AStar", RouteAlgo::AStar)
        .value("MazeRR", RouteAlgo::MazeRR);
    py::enum_<NetDecompAlgo>(m, "NetDecompAlgo")
        .value("MST", NetDecompAlgo::MST)
        .value("SteinerApprox", NetDecompAlgo::SteinerApprox);
    py::enum_<CTSAlgo>(m, "CTSAlgo")
        .value("HTree", CTSAlgo::HTree)
        .value("RecursiveClustering", CTSAlgo::RecursiveClustering);

    py::class_<PointI>(m, "PointI")
        .def(py::init<DBU, DBU>(), py::arg("x") = 0, py::arg("y") = 0)
        .def_readwrite("x", &PointI::x).def_readwrite("y", &PointI::y);

    py::class_<RectI>(m, "RectI")
        .def(py::init<DBU, DBU, DBU, DBU>(), py::arg("x0") = 0, py::arg("y0") = 0, py::arg("x1") = 0, py::arg("y1") = 0)
        .def_readwrite("x0", &RectI::x0).def_readwrite("y0", &RectI::y0)
        .def_readwrite("x1", &RectI::x1).def_readwrite("y1", &RectI::y1)
        .def("width", &RectI::width).def("height", &RectI::height).def("area", &RectI::area)
        .def("cx", &RectI::cx).def("cy", &RectI::cy);

    py::class_<Diagnostic>(m, "Diagnostic")
        .def_readwrite("severity", &Diagnostic::severity).def_readwrite("code", &Diagnostic::code)
        .def_readwrite("message", &Diagnostic::message).def_readwrite("object_name", &Diagnostic::object_name);

    py::class_<IntegrityReport>(m, "IntegrityReport")
        .def_readwrite("ok", &IntegrityReport::ok)
        .def_readwrite("diagnostics", &IntegrityReport::diagnostics)
        .def_readwrite("unknown_cells", &IntegrityReport::unknown_cells)
        .def_readwrite("duplicate_instances", &IntegrityReport::duplicate_instances)
        .def_readwrite("floating_nets", &IntegrityReport::floating_nets)
        .def_readwrite("multi_driver_nets", &IntegrityReport::multi_driver_nets)
        .def_readwrite("combinational_loops", &IntegrityReport::combinational_loops)
        .def_readwrite("loop_paths", &IntegrityReport::loop_paths)
        .def_readwrite("overlapping_pairs", &IntegrityReport::overlapping_pairs)
        .def_readwrite("out_of_bounds_instances", &IntegrityReport::out_of_bounds_instances);

    py::class_<LUT2D>(m, "LUT2D")
        .def(py::init<>())
        .def_readwrite("index_1", &LUT2D::index_1).def_readwrite("index_2", &LUT2D::index_2)
        .def_readwrite("values", &LUT2D::values).def("eval", &LUT2D::eval);

    py::class_<TimingArc>(m, "TimingArc")
        .def(py::init<>())
        .def_readwrite("from_pin", &TimingArc::from_pin).def_readwrite("to_pin", &TimingArc::to_pin)
        .def_readwrite("timing_type", &TimingArc::timing_type).def_readwrite("timing_sense", &TimingArc::timing_sense)
        .def_readwrite("base_delay_ns", &TimingArc::base_delay_ns)
        .def_readwrite("setup_ns", &TimingArc::setup_ns).def_readwrite("hold_ns", &TimingArc::hold_ns)
        .def_readwrite("cell_rise", &TimingArc::cell_rise).def_readwrite("cell_fall", &TimingArc::cell_fall);

    py::class_<CellPinDef>(m, "CellPinDef")
        .def(py::init<>())
        .def_readwrite("name", &CellPinDef::name).def_readwrite("dir", &CellPinDef::dir)
        .def_readwrite("cap_pf", &CellPinDef::cap_pf).def_readwrite("is_clock", &CellPinDef::is_clock)
        .def_readwrite("offset", &CellPinDef::offset).def_readwrite("rect", &CellPinDef::rect)
        .def_readwrite("layer_idx", &CellPinDef::layer_idx).def_readwrite("function", &CellPinDef::function);

    py::class_<Cell>(m, "Cell")
        .def(py::init<>())
        .def_readwrite("id", &Cell::id).def_readwrite("name", &Cell::name)
        .def_readwrite("cell_class", &Cell::cell_class)
        .def_readwrite("width", &Cell::width).def_readwrite("height", &Cell::height)
        .def_readwrite("area_um2", &Cell::area_um2).def_readwrite("leakage_nw", &Cell::leakage_nw)
        .def_readwrite("internal_energy_pj", &Cell::internal_energy_pj)
        .def_readwrite("pins", &Cell::pins).def_readwrite("timing_arcs", &Cell::timing_arcs)
        .def("is_macro", &Cell::is_macro).def("is_sequential", &Cell::is_sequential);

    py::class_<Site>(m, "Site")
        .def(py::init<>())
        .def_readwrite("id", &Site::id).def_readwrite("name", &Site::name)
        .def_readwrite("width", &Site::width).def_readwrite("height", &Site::height);

    py::class_<Layer>(m, "Layer")
        .def(py::init<>())
        .def_readwrite("id", &Layer::id).def_readwrite("name", &Layer::name)
        .def_readwrite("type", &Layer::type).def_readwrite("dir", &Layer::dir)
        .def_readwrite("metal_index", &Layer::metal_index)
        .def_readwrite("pitch", &Layer::pitch).def_readwrite("width", &Layer::width)
        .def_readwrite("spacing", &Layer::spacing).def_readwrite("via_enclosure", &Layer::via_enclosure)
        .def_readwrite("resistance_ohm_per_um", &Layer::resistance_ohm_per_um)
        .def_readwrite("cap_pf_per_um", &Layer::cap_pf_per_um);

    py::class_<Technology>(m, "Technology")
        .def(py::init<>())
        .def_readwrite("name", &Technology::name)
        .def_readwrite("dbu_per_micron", &Technology::dbu_per_micron)
        .def_readwrite("manufacturing_grid", &Technology::manufacturing_grid)
        .def_readwrite("nominal_voltage", &Technology::nominal_voltage)
        .def_readwrite("sites", &Technology::sites).def_readwrite("layers", &Technology::layers)
        .def("dbu_to_um", &Technology::dbu_to_um).def("um_to_dbu", &Technology::um_to_dbu)
        .def("ensure_default_layers", &Technology::ensure_default_layers);

    py::class_<Library>(m, "Library")
        .def(py::init<>())
        .def_readwrite("name", &Library::name).def_readwrite("source_path", &Library::source_path)
        .def_readwrite("voltage_v", &Library::voltage_v).def_readwrite("cells", &Library::cells)
        .def("add_cell", &Library::add_cell)
        .def("find_cell", &Library::find_cell);

    py::class_<Instance>(m, "Instance")
        .def_readwrite("id", &Instance::id).def_readwrite("name", &Instance::name)
        .def_readwrite("module_path", &Instance::module_path)
        .def_readwrite("cell_id", &Instance::cell_id).def_readwrite("cell_name", &Instance::cell_name)
        .def_readwrite("x", &Instance::x).def_readwrite("y", &Instance::y)
        .def_readwrite("width", &Instance::width).def_readwrite("height", &Instance::height)
        .def_readwrite("orient", &Instance::orient).def_readwrite("status", &Instance::status)
        .def_readwrite("is_macro", &Instance::is_macro).def_readwrite("is_clock_buffer", &Instance::is_clock_buffer)
        .def_readwrite("halo_x", &Instance::halo_x).def_readwrite("halo_y", &Instance::halo_y)
        .def_readwrite("region_id", &Instance::region_id).def_readwrite("pin_ids", &Instance::pin_ids)
        .def_readwrite("attrs", &Instance::attrs)
        .def("bbox", &Instance::bbox).def("bbox_with_halo", &Instance::bbox_with_halo)
        .def("center", &Instance::center).def("is_fixed", &Instance::is_fixed);

    py::class_<Port>(m, "Port")
        .def_readwrite("id", &Port::id).def_readwrite("name", &Port::name).def_readwrite("dir", &Port::dir)
        .def_readwrite("net_id", &Port::net_id).def_readwrite("x", &Port::x).def_readwrite("y", &Port::y)
        .def_readwrite("width", &Port::width).def_readwrite("height", &Port::height)
        .def_readwrite("layer_idx", &Port::layer_idx).def_readwrite("placed", &Port::placed).def_readwrite("fixed", &Port::fixed);

    py::class_<Pin>(m, "Pin")
        .def_readwrite("id", &Pin::id).def_readwrite("name", &Pin::name)
        .def_readwrite("inst_id", &Pin::inst_id).def_readwrite("port_id", &Pin::port_id)
        .def_readwrite("net_id", &Pin::net_id).def_readwrite("dir", &Pin::dir)
        .def_readwrite("offset", &Pin::offset).def_readwrite("cap_pf", &Pin::cap_pf).def_readwrite("is_clock", &Pin::is_clock);

    py::class_<Net>(m, "Net")
        .def_readwrite("id", &Net::id).def_readwrite("name", &Net::name).def_readwrite("use", &Net::use)
        .def_readwrite("weight", &Net::weight).def_readwrite("pin_ids", &Net::pin_ids)
        .def_readwrite("is_routed", &Net::is_routed).def_readwrite("routed_wl", &Net::routed_wl)
        .def_readwrite("num_vias", &Net::num_vias);

    py::class_<Row>(m, "Row")
        .def_readwrite("id", &Row::id).def_readwrite("name", &Row::name)
        .def_readwrite("x0", &Row::x0).def_readwrite("y0", &Row::y0)
        .def_readwrite("site_width", &Row::site_width).def_readwrite("site_height", &Row::site_height)
        .def_readwrite("num_sites", &Row::num_sites).def_readwrite("orient", &Row::orient)
        .def("bbox", &Row::bbox);

    py::class_<Track>(m, "Track")
        .def_readwrite("layer_idx", &Track::layer_idx).def_readwrite("dir", &Track::dir)
        .def_readwrite("start", &Track::start).def_readwrite("count", &Track::count).def_readwrite("step", &Track::step);

    py::class_<WireSegment>(m, "WireSegment")
        .def_readwrite("id", &WireSegment::id).def_readwrite("net_id", &WireSegment::net_id)
        .def_readwrite("layer_idx", &WireSegment::layer_idx).def_readwrite("p0", &WireSegment::p0)
        .def_readwrite("p1", &WireSegment::p1).def_readwrite("width", &WireSegment::width)
        .def_readwrite("is_special", &WireSegment::is_special)
        .def("bbox", &WireSegment::bbox).def("length", &WireSegment::length);

    py::class_<ViaInst>(m, "ViaInst")
        .def_readwrite("id", &ViaInst::id).def_readwrite("net_id", &ViaInst::net_id)
        .def_readwrite("lower_layer_idx", &ViaInst::lower_layer_idx)
        .def_readwrite("upper_layer_idx", &ViaInst::upper_layer_idx)
        .def_readwrite("pos", &ViaInst::pos).def_readwrite("cut_size", &ViaInst::cut_size)
        .def_readwrite("enclosure", &ViaInst::enclosure);

    py::class_<Blockage>(m, "Blockage")
        .def_readwrite("id", &Blockage::id).def_readwrite("name", &Blockage::name)
        .def_readwrite("type", &Blockage::type).def_readwrite("rect", &Blockage::rect)
        .def_readwrite("layer_idx", &Blockage::layer_idx);

    py::class_<Region>(m, "Region")
        .def_readwrite("id", &Region::id).def_readwrite("name", &Region::name)
        .def_readwrite("boxes", &Region::boxes).def_readwrite("is_fence", &Region::is_fence)
        .def_readwrite("member_insts", &Region::member_insts);

    py::class_<ClockDef>(m, "ClockDef")
        .def_readwrite("name", &ClockDef::name).def_readwrite("port_or_pin", &ClockDef::port_or_pin)
        .def_readwrite("period_ns", &ClockDef::period_ns).def_readwrite("uncertainty_ns", &ClockDef::uncertainty_ns);

    py::class_<HierModule>(m, "HierModule")
        .def_readwrite("name", &HierModule::name).def_readwrite("parent", &HierModule::parent)
        .def_readwrite("child_modules", &HierModule::child_modules)
        .def_readwrite("instances", &HierModule::instances);

    py::class_<Design>(m, "Design")
        .def(py::init<>())
        .def_readwrite("name", &Design::name).def_readwrite("top_module", &Design::top_module)
        .def_readwrite("source_info", &Design::source_info).def_readwrite("license_info", &Design::license_info)
        .def_readwrite("flow_provenance", &Design::flow_provenance)
        .def_readwrite("tech", &Design::tech).def_readwrite("lib", &Design::lib)
        .def_readwrite("die_area", &Design::die_area).def_readwrite("core_area", &Design::core_area)
        .def_readwrite("instances", &Design::instances).def_readwrite("ports", &Design::ports)
        .def_readwrite("pins", &Design::pins).def_readwrite("nets", &Design::nets)
        .def_readwrite("rows", &Design::rows).def_readwrite("tracks", &Design::tracks)
        .def_readwrite("wires", &Design::wires).def_readwrite("vias", &Design::vias)
        .def_readwrite("blockages", &Design::blockages).def_readwrite("regions", &Design::regions)
        .def_readwrite("clocks", &Design::clocks).def_readwrite("hierarchy", &Design::hierarchy)
        .def("add_instance", &Design::add_instance, py::arg("name"), py::arg("cell_name"), py::arg("module_path") = "")
        .def("add_port", &Design::add_port)
        .def("add_net", &Design::add_net, py::arg("name"), py::arg("use") = NetUse::Signal)
        .def("add_pin_to_inst", &Design::add_pin_to_inst,
             py::arg("inst_id"), py::arg("pin_name"), py::arg("dir"), py::arg("net_id") = INVALID_ID,
             py::arg("offset") = PointI{0, 0}, py::arg("cap_pf") = 0.002, py::arg("is_clock") = false)
        .def("add_pin_to_port", &Design::add_pin_to_port)
        .def("add_row", &Design::add_row)
        .def("add_blockage", &Design::add_blockage, py::arg("name"), py::arg("type"), py::arg("rect"), py::arg("layer_idx") = -1)
        .def("add_region", &Design::add_region, py::arg("name"), py::arg("boxes"), py::arg("is_fence") = false)
        .def("add_clock", &Design::add_clock, py::arg("name"), py::arg("target"), py::arg("period_ns"), py::arg("uncertainty_ns") = 0.2)
        .def("find_inst", &Design::find_inst).def("find_net", &Design::find_net).def("find_port", &Design::find_port)
        .def("pin_location", &Design::pin_location)
        .def("rebuild_maps", &Design::rebuild_maps)
        .def("sync_instance_sizes_from_lib", &Design::sync_instance_sizes_from_lib)
        .def("clear_routing", &Design::clear_routing)
        .def("compute_hpwl", &Design::compute_hpwl, py::arg("include_clock") = false)
        .def("compute_net_hpwl", &Design::compute_net_hpwl)
        .def("total_cell_area_um2", &Design::total_cell_area_um2)
        .def("total_macro_area_um2", &Design::total_macro_area_um2)
        .def("core_area_um2", &Design::core_area_um2)
        .def("utilization", &Design::utilization)
        .def("total_routed_wl_um", &Design::total_routed_wl_um)
        .def("movable_instance_count", &Design::movable_instance_count)
        .def("sequential_instance_count", &Design::sequential_instance_count)
        .def("macro_count", &Design::macro_count)
        .def("validate", &Design::validate, py::arg("check_overlap") = true, py::arg("check_loops") = true)
        .def("to_json_string", &Design::to_json_string)
        .def("save_json", &Design::save_json)
        .def_static("load_json", &Design::load_json)
        .def_static("from_json_string", &Design::from_json_string)
        .def("clone_placement_from", &Design::clone_placement_from)
        // Fast NumPy exports for GUI 1M geometry rendering & GPU placement
        .def("export_instance_rects_um", [](const Design& d) {
            const size_t n = d.instances.size();
            const double inv = 1.0 / static_cast<double>(d.tech.dbu_per_micron);
            py::array_t<float> arr({n, size_t(4)});
            auto r = arr.mutable_unchecked<2>();
            for (size_t i = 0; i < n; ++i) {
                RectI b = d.instances[i].bbox();
                r(i, 0) = static_cast<float>(b.x0 * inv);
                r(i, 1) = static_cast<float>(b.y0 * inv);
                r(i, 2) = static_cast<float>((b.x1 - b.x0) * inv);
                r(i, 3) = static_cast<float>((b.y1 - b.y0) * inv);
            }
            return arr;
        })
        .def("export_instance_flags", [](const Design& d) {
            const size_t n = d.instances.size();
            py::array_t<uint8_t> arr(n);
            auto r = arr.mutable_unchecked<1>();
            for (size_t i = 0; i < n; ++i) {
                const auto& inst = d.instances[i];
                uint8_t f = 0;
                if (inst.is_macro) f |= 1;
                if (inst.is_fixed()) f |= 2;
                if (inst.is_clock_buffer) f |= 4;
                const Cell* c = d.lib.get_cell(inst.cell_id);
                if (c && c->is_sequential()) f |= 8;
                r(i) = f;
            }
            return arr;
        })
        .def("set_instance_positions_um", [](Design& d, py::array_t<double> xs, py::array_t<double> ys) {
            auto rx = xs.unchecked<1>();
            auto ry = ys.unchecked<1>();
            const size_t n = std::min(d.instances.size(), static_cast<size_t>(rx.shape(0)));
            for (size_t i = 0; i < n; ++i) {
                if (!d.instances[i].is_fixed()) {
                    d.instances[i].x = d.tech.um_to_dbu(rx(i));
                    d.instances[i].y = d.tech.um_to_dbu(ry(i));
                    d.instances[i].status = PlaceStatus::Placed;
                }
            }
        });

    py::class_<ParseResult>(m, "ParseResult")
        .def_readwrite("ok", &ParseResult::ok).def_readwrite("format", &ParseResult::format)
        .def_readwrite("warnings", &ParseResult::warnings).def_readwrite("errors", &ParseResult::errors)
        .def_readwrite("messages", &ParseResult::messages);

    py::class_<GDSStats>(m, "GDSStats")
        .def_readwrite("ok", &GDSStats::ok).def_readwrite("lib_name", &GDSStats::lib_name)
        .def_readwrite("structures", &GDSStats::structures).def_readwrite("boundaries", &GDSStats::boundaries)
        .def_readwrite("paths", &GDSStats::paths).def_readwrite("texts", &GDSStats::texts)
        .def_readwrite("srefs", &GDSStats::srefs).def_readwrite("user_unit", &GDSStats::user_unit)
        .def_readwrite("db_unit_m", &GDSStats::db_unit_m).def_readwrite("layers_seen", &GDSStats::layers_seen)
        .def_readwrite("error", &GDSStats::error);

    py::class_<NetlistCheckReport>(m, "NetlistCheckReport")
        .def_readwrite("ok", &NetlistCheckReport::ok)
        .def_readwrite("total_instances", &NetlistCheckReport::total_instances)
        .def_readwrite("total_nets", &NetlistCheckReport::total_nets)
        .def_readwrite("total_ports", &NetlistCheckReport::total_ports)
        .def_readwrite("total_pins", &NetlistCheckReport::total_pins)
        .def_readwrite("unknown_cells", &NetlistCheckReport::unknown_cells)
        .def_readwrite("duplicate_instances", &NetlistCheckReport::duplicate_instances)
        .def_readwrite("floating_nets", &NetlistCheckReport::floating_nets)
        .def_readwrite("single_pin_nets", &NetlistCheckReport::single_pin_nets)
        .def_readwrite("multi_driver_nets", &NetlistCheckReport::multi_driver_nets)
        .def_readwrite("combinational_loops", &NetlistCheckReport::combinational_loops)
        .def_readwrite("high_fanout_count", &NetlistCheckReport::high_fanout_count)
        .def_readwrite("top_fanout_nets", &NetlistCheckReport::top_fanout_nets);

    m.def("parse_lef", &parse_lef);
    m.def("parse_def", &parse_def);
    m.def("write_def", &write_def);
    m.def("parse_liberty", &parse_liberty);
    m.def("parse_structural_verilog", &parse_structural_verilog, py::arg("path"), py::arg("design"), py::arg("top_override") = "");
    m.def("parse_structural_verilog_string", &parse_structural_verilog_string, py::arg("content"), py::arg("design"), py::arg("top_override") = "");
    m.def("write_structural_verilog", &write_structural_verilog);
    m.def("parse_yosys_json", &parse_yosys_json, py::arg("path"), py::arg("design"), py::arg("top_override") = "");
    m.def("parse_sdc", &parse_sdc);
    m.def("write_sdc", &write_sdc);
    m.def("parse_bookshelf", &parse_bookshelf);
    m.def("write_bookshelf", &write_bookshelf);
    m.def("write_instances_csv", &write_instances_csv);
    m.def("write_nets_csv", &write_nets_csv);
    m.def("write_svg", &write_svg, py::arg("path"), py::arg("design"),
          py::arg("width_px") = 1600, py::arg("height_px") = 1200,
          py::arg("draw_nets") = false, py::arg("draw_wires") = true, py::arg("draw_labels") = true);
    m.def("write_gdsii", &write_gdsii);
    m.def("inspect_gdsii", &inspect_gdsii);
    m.def("run_netlist_checks", &run_netlist_checks, py::arg("design"), py::arg("high_fanout_threshold") = 16);
    m.def("ensure_generic_stdcell_lib", &ensure_generic_stdcell_lib, py::arg("lib"), py::arg("row_height") = 1400, py::arg("site_width") = 190);

    // Floorplanning
    py::class_<FloorplanParams>(m, "FloorplanParams")
        .def(py::init<>())
        .def_readwrite("aspect_ratio", &FloorplanParams::aspect_ratio)
        .def_readwrite("core_utilization", &FloorplanParams::core_utilization)
        .def_readwrite("core_margin_um", &FloorplanParams::core_margin_um)
        .def_readwrite("row_height_um", &FloorplanParams::row_height_um)
        .def_readwrite("site_width_um", &FloorplanParams::site_width_um)
        .def_readwrite("macro_halo_um", &FloorplanParams::macro_halo_um)
        .def_readwrite("auto_die_from_util", &FloorplanParams::auto_die_from_util)
        .def_readwrite("fixed_die_w_um", &FloorplanParams::fixed_die_w_um)
        .def_readwrite("fixed_die_h_um", &FloorplanParams::fixed_die_h_um)
        .def_readwrite("macro_algo", &FloorplanParams::macro_algo)
        .def_readwrite("sa_iterations", &FloorplanParams::sa_iterations)
        .def_readwrite("sa_t0", &FloorplanParams::sa_t0)
        .def_readwrite("sa_cooling", &FloorplanParams::sa_cooling)
        .def_readwrite("seed", &FloorplanParams::seed)
        .def_readwrite("w_area", &FloorplanParams::w_area)
        .def_readwrite("w_hpwl", &FloorplanParams::w_hpwl)
        .def_readwrite("w_overlap", &FloorplanParams::w_overlap)
        .def_readwrite("w_boundary", &FloorplanParams::w_boundary)
        .def_readwrite("w_spacing", &FloorplanParams::w_spacing)
        .def_readwrite("w_congestion", &FloorplanParams::w_congestion)
        .def_readwrite("generate_tracks", &FloorplanParams::generate_tracks)
        .def_readwrite("place_io_pins", &FloorplanParams::place_io_pins);

    py::class_<FloorplanIterRecord>(m, "FloorplanIterRecord")
        .def_readwrite("iter", &FloorplanIterRecord::iter).def_readwrite("temp", &FloorplanIterRecord::temp)
        .def_readwrite("cost", &FloorplanIterRecord::cost).def_readwrite("best_cost", &FloorplanIterRecord::best_cost)
        .def_readwrite("area_um2", &FloorplanIterRecord::area_um2).def_readwrite("hpwl_um", &FloorplanIterRecord::hpwl_um)
        .def_readwrite("overlap_um2", &FloorplanIterRecord::overlap_um2)
        .def_readwrite("boundary_viol_um2", &FloorplanIterRecord::boundary_viol_um2);

    py::class_<MacroFrame>(m, "MacroFrame")
        .def_readwrite("iter", &MacroFrame::iter).def_readwrite("inst_ids", &MacroFrame::inst_ids)
        .def_readwrite("xs", &MacroFrame::xs).def_readwrite("ys", &MacroFrame::ys)
        .def_readwrite("orients", &MacroFrame::orients);

    py::class_<FloorplanResult>(m, "FloorplanResult")
        .def_readwrite("ok", &FloorplanResult::ok).def_readwrite("algo_name", &FloorplanResult::algo_name)
        .def_readwrite("die_w_um", &FloorplanResult::die_w_um).def_readwrite("die_h_um", &FloorplanResult::die_h_um)
        .def_readwrite("core_w_um", &FloorplanResult::core_w_um).def_readwrite("core_h_um", &FloorplanResult::core_h_um)
        .def_readwrite("actual_util", &FloorplanResult::actual_util)
        .def_readwrite("usable_area_um2", &FloorplanResult::usable_area_um2)
        .def_readwrite("total_cell_area_um2", &FloorplanResult::total_cell_area_um2)
        .def_readwrite("total_macro_area_um2", &FloorplanResult::total_macro_area_um2)
        .def_readwrite("hpwl_um", &FloorplanResult::hpwl_um).def_readwrite("overlap_um2", &FloorplanResult::overlap_um2)
        .def_readwrite("boundary_viol_um2", &FloorplanResult::boundary_viol_um2)
        .def_readwrite("congestion_est", &FloorplanResult::congestion_est)
        .def_readwrite("num_rows", &FloorplanResult::num_rows).def_readwrite("num_io_placed", &FloorplanResult::num_io_placed)
        .def_readwrite("runtime_ms", &FloorplanResult::runtime_ms)
        .def_readwrite("history", &FloorplanResult::history).def_readwrite("frames", &FloorplanResult::frames)
        .def_readwrite("message", &FloorplanResult::message);

    m.def("run_floorplan", &run_floorplan, py::arg("design"), py::arg("params") = FloorplanParams{}, py::arg("record_frames") = true);

    // Placement
    py::class_<PlacementParams>(m, "PlacementParams")
        .def(py::init<>())
        .def_readwrite("algo", &PlacementParams::algo).def_readwrite("max_iters", &PlacementParams::max_iters)
        .def_readwrite("target_density", &PlacementParams::target_density)
        .def_readwrite("grid_nx", &PlacementParams::grid_nx).def_readwrite("grid_ny", &PlacementParams::grid_ny)
        .def_readwrite("gamma_ratio", &PlacementParams::gamma_ratio)
        .def_readwrite("initial_lambda", &PlacementParams::initial_lambda)
        .def_readwrite("lambda_growth", &PlacementParams::lambda_growth)
        .def_readwrite("learning_rate", &PlacementParams::learning_rate)
        .def_readwrite("use_nesterov", &PlacementParams::use_nesterov)
        .def_readwrite("use_electrostatic", &PlacementParams::use_electrostatic)
        .def_readwrite("quad_outer_iters", &PlacementParams::quad_outer_iters)
        .def_readwrite("quad_anchor_weight", &PlacementParams::quad_anchor_weight)
        .def_readwrite("convergence_overflow", &PlacementParams::convergence_overflow)
        .def_readwrite("seed", &PlacementParams::seed).def_readwrite("num_threads", &PlacementParams::num_threads)
        .def_readwrite("record_every", &PlacementParams::record_every)
        .def_readwrite("record_frames", &PlacementParams::record_frames);

    py::class_<PlacementIterRecord>(m, "PlacementIterRecord")
        .def_readwrite("iter", &PlacementIterRecord::iter).def_readwrite("hpwl_um", &PlacementIterRecord::hpwl_um)
        .def_readwrite("smooth_wl_um", &PlacementIterRecord::smooth_wl_um)
        .def_readwrite("overflow", &PlacementIterRecord::overflow)
        .def_readwrite("max_density", &PlacementIterRecord::max_density)
        .def_readwrite("lambda", &PlacementIterRecord::lambda)
        .def_readwrite("grad_norm", &PlacementIterRecord::grad_norm)
        .def_readwrite("avg_disp_um", &PlacementIterRecord::avg_disp_um);

    py::class_<PlacementFrame>(m, "PlacementFrame")
        .def_readwrite("iter", &PlacementFrame::iter).def_readwrite("hpwl_um", &PlacementFrame::hpwl_um)
        .def_readwrite("overflow", &PlacementFrame::overflow)
        .def_readwrite("xs_um", &PlacementFrame::xs_um).def_readwrite("ys_um", &PlacementFrame::ys_um)
        .def_readwrite("density_grid", &PlacementFrame::density_grid)
        .def_readwrite("grid_nx", &PlacementFrame::grid_nx).def_readwrite("grid_ny", &PlacementFrame::grid_ny);

    py::class_<PlacementResult>(m, "PlacementResult")
        .def_readwrite("ok", &PlacementResult::ok).def_readwrite("algo_name", &PlacementResult::algo_name)
        .def_readwrite("backend", &PlacementResult::backend)
        .def_readwrite("hpwl_before_um", &PlacementResult::hpwl_before_um)
        .def_readwrite("hpwl_after_um", &PlacementResult::hpwl_after_um)
        .def_readwrite("overflow_final", &PlacementResult::overflow_final)
        .def_readwrite("max_density_final", &PlacementResult::max_density_final)
        .def_readwrite("total_disp_um", &PlacementResult::total_disp_um)
        .def_readwrite("avg_disp_um", &PlacementResult::avg_disp_um)
        .def_readwrite("max_disp_um", &PlacementResult::max_disp_um)
        .def_readwrite("iters_run", &PlacementResult::iters_run).def_readwrite("converged", &PlacementResult::converged)
        .def_readwrite("runtime_ms", &PlacementResult::runtime_ms)
        .def_readwrite("grid_nx", &PlacementResult::grid_nx).def_readwrite("grid_ny", &PlacementResult::grid_ny)
        .def_readwrite("final_density_grid", &PlacementResult::final_density_grid)
        .def_readwrite("history", &PlacementResult::history).def_readwrite("frames", &PlacementResult::frames)
        .def_readwrite("message", &PlacementResult::message);

    py::class_<GradCheckResult>(m, "GradCheckResult")
        .def_readwrite("ok", &GradCheckResult::ok)
        .def_readwrite("max_rel_error", &GradCheckResult::max_rel_error)
        .def_readwrite("max_abs_error", &GradCheckResult::max_abs_error)
        .def_readwrite("analytic_norm", &GradCheckResult::analytic_norm)
        .def_readwrite("fd_norm", &GradCheckResult::fd_norm)
        .def_readwrite("num_checked", &GradCheckResult::num_checked)
        .def_readwrite("wirelength_model", &GradCheckResult::wirelength_model);

    m.def("run_global_placement", &run_global_placement);
    m.def("check_placement_gradients", &check_placement_gradients,
          py::arg("design"), py::arg("algo"), py::arg("gamma_um") = 5.0, py::arg("eps_um") = 1e-3, py::arg("max_vars") = 40);
    m.def("compute_density_grid", &compute_density_grid);

    // Legalization
    py::class_<LegalizeParams>(m, "LegalizeParams")
        .def(py::init<>())
        .def_readwrite("algo", &LegalizeParams::algo)
        .def_readwrite("search_row_window", &LegalizeParams::search_row_window)
        .def_readwrite("respect_blockages", &LegalizeParams::respect_blockages)
        .def_readwrite("respect_macros", &LegalizeParams::respect_macros)
        .def_readwrite("respect_regions", &LegalizeParams::respect_regions);

    py::class_<LegalizeResult>(m, "LegalizeResult")
        .def_readwrite("ok", &LegalizeResult::ok).def_readwrite("algo_name", &LegalizeResult::algo_name)
        .def_readwrite("hpwl_before_um", &LegalizeResult::hpwl_before_um)
        .def_readwrite("hpwl_after_um", &LegalizeResult::hpwl_after_um)
        .def_readwrite("total_disp_um", &LegalizeResult::total_disp_um)
        .def_readwrite("avg_disp_um", &LegalizeResult::avg_disp_um)
        .def_readwrite("max_disp_um", &LegalizeResult::max_disp_um)
        .def_readwrite("overlap_count", &LegalizeResult::overlap_count)
        .def_readwrite("unplaced_cells", &LegalizeResult::unplaced_cells)
        .def_readwrite("row_misaligned", &LegalizeResult::row_misaligned)
        .def_readwrite("site_misaligned", &LegalizeResult::site_misaligned)
        .def_readwrite("out_of_bounds", &LegalizeResult::out_of_bounds)
        .def_readwrite("blockage_violations", &LegalizeResult::blockage_violations)
        .def_readwrite("orient_violations", &LegalizeResult::orient_violations)
        .def_readwrite("runtime_ms", &LegalizeResult::runtime_ms)
        .def_readwrite("unplaced_names", &LegalizeResult::unplaced_names)
        .def_readwrite("message", &LegalizeResult::message);

    m.def("run_legalization", &run_legalization, py::arg("design"), py::arg("params") = LegalizeParams{});
    m.def("audit_legality", &audit_legality, py::arg("design"), py::arg("check_blockages") = true, py::arg("check_macros") = true);

    // Detailed Placement
    py::class_<DetailedPlaceParams>(m, "DetailedPlaceParams")
        .def(py::init<>())
        .def_readwrite("max_passes", &DetailedPlaceParams::max_passes)
        .def_readwrite("enable_global_swap", &DetailedPlaceParams::enable_global_swap)
        .def_readwrite("enable_window_reorder", &DetailedPlaceParams::enable_window_reorder)
        .def_readwrite("window_size", &DetailedPlaceParams::window_size)
        .def_readwrite("enable_adjacent_row", &DetailedPlaceParams::enable_adjacent_row)
        .def_readwrite("enable_whitespace_opt", &DetailedPlaceParams::enable_whitespace_opt)
        .def_readwrite("max_candidates", &DetailedPlaceParams::max_candidates)
        .def_readwrite("seed", &DetailedPlaceParams::seed);

    py::class_<MoveTrace>(m, "MoveTrace")
        .def_readwrite("inst_id", &MoveTrace::inst_id).def_readwrite("from_pt", &MoveTrace::from)
        .def_readwrite("to_pt", &MoveTrace::to).def_readwrite("hpwl_gain", &MoveTrace::hpwl_gain)
        .def_readwrite("op", &MoveTrace::op);

    py::class_<DetailedPlaceResult>(m, "DetailedPlaceResult")
        .def_readwrite("ok", &DetailedPlaceResult::ok)
        .def_readwrite("hpwl_before_um", &DetailedPlaceResult::hpwl_before_um)
        .def_readwrite("hpwl_after_um", &DetailedPlaceResult::hpwl_after_um)
        .def_readwrite("improvement_pct", &DetailedPlaceResult::improvement_pct)
        .def_readwrite("swaps_accepted", &DetailedPlaceResult::swaps_accepted)
        .def_readwrite("reorders_accepted", &DetailedPlaceResult::reorders_accepted)
        .def_readwrite("row_moves_accepted", &DetailedPlaceResult::row_moves_accepted)
        .def_readwrite("whitespace_moves_accepted", &DetailedPlaceResult::whitespace_moves_accepted)
        .def_readwrite("total_moves_rejected_illegal", &DetailedPlaceResult::total_moves_rejected_illegal)
        .def_readwrite("final_legal", &DetailedPlaceResult::final_legal)
        .def_readwrite("runtime_ms", &DetailedPlaceResult::runtime_ms)
        .def_readwrite("sample_traces", &DetailedPlaceResult::sample_traces)
        .def_readwrite("message", &DetailedPlaceResult::message);

    m.def("run_detailed_placement", &run_detailed_placement, py::arg("design"), py::arg("params") = DetailedPlaceParams{});

    // Routing & DRC
    py::class_<GlobalRouteParams>(m, "GlobalRouteParams")
        .def(py::init<>())
        .def_readwrite("algo", &GlobalRouteParams::algo).def_readwrite("decomp", &GlobalRouteParams::decomp)
        .def_readwrite("gcell_nx", &GlobalRouteParams::gcell_nx).def_readwrite("gcell_ny", &GlobalRouteParams::gcell_ny)
        .def_readwrite("num_layers", &GlobalRouteParams::num_layers)
        .def_readwrite("h_capacity", &GlobalRouteParams::h_capacity).def_readwrite("v_capacity", &GlobalRouteParams::v_capacity)
        .def_readwrite("via_cost", &GlobalRouteParams::via_cost)
        .def_readwrite("congestion_weight", &GlobalRouteParams::congestion_weight)
        .def_readwrite("history_cost_inc", &GlobalRouteParams::history_cost_inc)
        .def_readwrite("wrong_way_penalty", &GlobalRouteParams::wrong_way_penalty)
        .def_readwrite("max_rr_iters", &GlobalRouteParams::max_rr_iters)
        .def_readwrite("route_clock_nets", &GlobalRouteParams::route_clock_nets)
        .def_readwrite("net_order", &GlobalRouteParams::net_order)
        .def_readwrite("record_frames", &GlobalRouteParams::record_frames);

    py::class_<GRouteIterRecord>(m, "GRouteIterRecord")
        .def_readwrite("iter", &GRouteIterRecord::iter).def_readwrite("total_wl_um", &GRouteIterRecord::total_wl_um)
        .def_readwrite("total_overflow", &GRouteIterRecord::total_overflow)
        .def_readwrite("max_overflow", &GRouteIterRecord::max_overflow)
        .def_readwrite("via_count", &GRouteIterRecord::via_count)
        .def_readwrite("routed_nets", &GRouteIterRecord::routed_nets)
        .def_readwrite("unrouted_nets", &GRouteIterRecord::unrouted_nets);

    py::class_<GRouteResult>(m, "GRouteResult")
        .def_readwrite("ok", &GRouteResult::ok).def_readwrite("algo_name", &GRouteResult::algo_name)
        .def_readwrite("total_wl_um", &GRouteResult::total_wl_um)
        .def_readwrite("total_overflow", &GRouteResult::total_overflow)
        .def_readwrite("max_overflow", &GRouteResult::max_overflow)
        .def_readwrite("routed_nets", &GRouteResult::routed_nets)
        .def_readwrite("unrouted_nets", &GRouteResult::unrouted_nets)
        .def_readwrite("via_count", &GRouteResult::via_count)
        .def_readwrite("gcell_nx", &GRouteResult::gcell_nx).def_readwrite("gcell_ny", &GRouteResult::gcell_ny)
        .def_readwrite("num_layers", &GRouteResult::num_layers).def_readwrite("runtime_ms", &GRouteResult::runtime_ms)
        .def_readwrite("congestion_map", &GRouteResult::congestion_map)
        .def_readwrite("failed_nets", &GRouteResult::failed_nets)
        .def_readwrite("history", &GRouteResult::history).def_readwrite("message", &GRouteResult::message);

    py::class_<DetailedRouteParams>(m, "DetailedRouteParams")
        .def(py::init<>())
        .def_readwrite("num_layers", &DetailedRouteParams::num_layers)
        .def_readwrite("track_pitch_dbu", &DetailedRouteParams::track_pitch_dbu)
        .def_readwrite("wire_width_dbu", &DetailedRouteParams::wire_width_dbu)
        .def_readwrite("min_spacing_dbu", &DetailedRouteParams::min_spacing_dbu)
        .def_readwrite("max_search_expansions", &DetailedRouteParams::max_search_expansions)
        .def_readwrite("max_reroute_passes", &DetailedRouteParams::max_reroute_passes)
        .def_readwrite("route_clock_nets", &DetailedRouteParams::route_clock_nets);

    py::class_<DetailedRouteResult>(m, "DetailedRouteResult")
        .def_readwrite("ok", &DetailedRouteResult::ok)
        .def_readwrite("routed_nets", &DetailedRouteResult::routed_nets)
        .def_readwrite("unrouted_nets", &DetailedRouteResult::unrouted_nets)
        .def_readwrite("wire_segments", &DetailedRouteResult::wire_segments)
        .def_readwrite("via_count", &DetailedRouteResult::via_count)
        .def_readwrite("total_wl_um", &DetailedRouteResult::total_wl_um)
        .def_readwrite("runtime_ms", &DetailedRouteResult::runtime_ms)
        .def_readwrite("failed_nets", &DetailedRouteResult::failed_nets)
        .def_readwrite("message", &DetailedRouteResult::message);

    py::class_<DRCViolation>(m, "DRCViolation")
        .def_readwrite("rule", &DRCViolation::rule).def_readwrite("severity", &DRCViolation::severity)
        .def_readwrite("layer_idx", &DRCViolation::layer_idx)
        .def_readwrite("net_a", &DRCViolation::net_a).def_readwrite("net_b", &DRCViolation::net_b)
        .def_readwrite("bbox", &DRCViolation::bbox).def_readwrite("message", &DRCViolation::message);

    py::class_<DRCReport>(m, "DRCReport")
        .def_readwrite("ok", &DRCReport::ok).def_readwrite("is_signoff", &DRCReport::is_signoff)
        .def_readwrite("min_width_count", &DRCReport::min_width_count)
        .def_readwrite("min_spacing_count", &DRCReport::min_spacing_count)
        .def_readwrite("short_count", &DRCReport::short_count)
        .def_readwrite("open_net_count", &DRCReport::open_net_count)
        .def_readwrite("off_grid_count", &DRCReport::off_grid_count)
        .def_readwrite("via_enclosure_count", &DRCReport::via_enclosure_count)
        .def_readwrite("violations", &DRCReport::violations)
        .def_readwrite("runtime_ms", &DRCReport::runtime_ms)
        .def_readwrite("disclaimer", &DRCReport::disclaimer);

    m.def("run_global_routing", &run_global_routing, py::arg("design"), py::arg("params") = GlobalRouteParams{});
    m.def("route_single_net_global", &route_single_net_global, py::arg("design"), py::arg("net_id"), py::arg("params") = GlobalRouteParams{});
    m.def("run_detailed_routing", &run_detailed_routing, py::arg("design"), py::arg("params") = DetailedRouteParams{});
    m.def("run_educational_drc", &run_educational_drc, py::arg("design"), py::arg("check_connectivity") = true);

    // STA
    py::class_<STAParams>(m, "STAParams")
        .def(py::init<>())
        .def_readwrite("default_clock_period_ns", &STAParams::default_clock_period_ns)
        .def_readwrite("default_clock_uncertainty_ns", &STAParams::default_clock_uncertainty_ns)
        .def_readwrite("default_input_delay_ns", &STAParams::default_input_delay_ns)
        .def_readwrite("default_output_delay_ns", &STAParams::default_output_delay_ns)
        .def_readwrite("default_input_slew_ns", &STAParams::default_input_slew_ns)
        .def_readwrite("default_output_load_pf", &STAParams::default_output_load_pf)
        .def_readwrite("use_nldm_lut", &STAParams::use_nldm_lut)
        .def_readwrite("use_elmore_rc", &STAParams::use_elmore_rc)
        .def_readwrite("wire_r_ohm_per_um", &STAParams::wire_r_ohm_per_um)
        .def_readwrite("wire_c_pf_per_um", &STAParams::wire_c_pf_per_um)
        .def_readwrite("top_k_paths", &STAParams::top_k_paths);

    py::class_<TimingPathPoint>(m, "TimingPathPoint")
        .def_readwrite("node_name", &TimingPathPoint::node_name).def_readwrite("inst_name", &TimingPathPoint::inst_name)
        .def_readwrite("pin_name", &TimingPathPoint::pin_name).def_readwrite("cell_name", &TimingPathPoint::cell_name)
        .def_readwrite("net_name", &TimingPathPoint::net_name).def_readwrite("arrival_ns", &TimingPathPoint::arrival_ns)
        .def_readwrite("required_ns", &TimingPathPoint::required_ns).def_readwrite("slew_ns", &TimingPathPoint::slew_ns)
        .def_readwrite("load_pf", &TimingPathPoint::load_pf).def_readwrite("incr_delay_ns", &TimingPathPoint::incr_delay_ns)
        .def_readwrite("is_net_arc", &TimingPathPoint::is_net_arc).def_readwrite("loc", &TimingPathPoint::loc);

    py::class_<TimingPath>(m, "TimingPath")
        .def_readwrite("startpoint", &TimingPath::startpoint).def_readwrite("endpoint", &TimingPath::endpoint)
        .def_readwrite("path_type", &TimingPath::path_type)
        .def_readwrite("arrival_ns", &TimingPath::arrival_ns).def_readwrite("required_ns", &TimingPath::required_ns)
        .def_readwrite("slack_ns", &TimingPath::slack_ns).def_readwrite("points", &TimingPath::points);

    py::class_<STAResult>(m, "STAResult")
        .def_readwrite("ok", &STAResult::ok).def_readwrite("clock_period_ns", &STAResult::clock_period_ns)
        .def_readwrite("setup_wns_ns", &STAResult::setup_wns_ns).def_readwrite("setup_tns_ns", &STAResult::setup_tns_ns)
        .def_readwrite("setup_violations", &STAResult::setup_violations)
        .def_readwrite("hold_wns_ns", &STAResult::hold_wns_ns).def_readwrite("hold_tns_ns", &STAResult::hold_tns_ns)
        .def_readwrite("hold_violations", &STAResult::hold_violations)
        .def_readwrite("num_nodes", &STAResult::num_nodes).def_readwrite("num_edges", &STAResult::num_edges)
        .def_readwrite("num_endpoints", &STAResult::num_endpoints).def_readwrite("has_cycle", &STAResult::has_cycle)
        .def_readwrite("used_liberty_lut", &STAResult::used_liberty_lut)
        .def_readwrite("top_setup_paths", &STAResult::top_setup_paths)
        .def_readwrite("top_hold_paths", &STAResult::top_hold_paths)
        .def_readwrite("endpoint_slacks_ns", &STAResult::endpoint_slacks_ns)
        .def_readwrite("inst_worst_slack_ns", &STAResult::inst_worst_slack_ns)
        .def_readwrite("runtime_ms", &STAResult::runtime_ms)
        .def_readwrite("supported_scope", &STAResult::supported_scope)
        .def_readwrite("unsupported_constraints", &STAResult::unsupported_constraints)
        .def_readwrite("message", &STAResult::message);

    m.def("run_sta", &run_sta, py::arg("design"), py::arg("params") = STAParams{});

    // Power & IR Drop
    py::class_<PowerParams>(m, "PowerParams")
        .def(py::init<>())
        .def_readwrite("voltage_v", &PowerParams::voltage_v)
        .def_readwrite("frequency_ghz", &PowerParams::frequency_ghz)
        .def_readwrite("switching_activity", &PowerParams::switching_activity)
        .def_readwrite("clock_activity", &PowerParams::clock_activity)
        .def_readwrite("default_load_pf", &PowerParams::default_load_pf)
        .def_readwrite("leakage_scale", &PowerParams::leakage_scale)
        .def_readwrite("heatmap_nx", &PowerParams::heatmap_nx).def_readwrite("heatmap_ny", &PowerParams::heatmap_ny)
        .def_readwrite("solve_ir_drop", &PowerParams::solve_ir_drop)
        .def_readwrite("grid_nx", &PowerParams::grid_nx).def_readwrite("grid_ny", &PowerParams::grid_ny)
        .def_readwrite("sheet_resistance_ohm_per_sq", &PowerParams::sheet_resistance_ohm_per_sq)
        .def_readwrite("stripe_width_um", &PowerParams::stripe_width_um)
        .def_readwrite("pad_mode", &PowerParams::pad_mode);

    py::class_<ModulePower>(m, "ModulePower")
        .def_readwrite("module_path", &ModulePower::module_path).def_readwrite("inst_count", &ModulePower::inst_count)
        .def_readwrite("dynamic_mw", &ModulePower::dynamic_mw).def_readwrite("leakage_mw", &ModulePower::leakage_mw)
        .def_readwrite("clock_mw", &ModulePower::clock_mw).def_readwrite("total_mw", &ModulePower::total_mw);

    py::class_<InstPower>(m, "InstPower")
        .def_readwrite("inst_id", &InstPower::inst_id).def_readwrite("name", &InstPower::name)
        .def_readwrite("dynamic_uw", &InstPower::dynamic_uw).def_readwrite("leakage_uw", &InstPower::leakage_uw)
        .def_readwrite("clock_uw", &InstPower::clock_uw).def_readwrite("total_uw", &InstPower::total_uw);

    py::class_<PowerIRResult>(m, "PowerIRResult")
        .def_readwrite("ok", &PowerIRResult::ok).def_readwrite("voltage_v", &PowerIRResult::voltage_v)
        .def_readwrite("frequency_ghz", &PowerIRResult::frequency_ghz)
        .def_readwrite("total_power_mw", &PowerIRResult::total_power_mw)
        .def_readwrite("dynamic_power_mw", &PowerIRResult::dynamic_power_mw)
        .def_readwrite("internal_power_mw", &PowerIRResult::internal_power_mw)
        .def_readwrite("switching_power_mw", &PowerIRResult::switching_power_mw)
        .def_readwrite("leakage_power_mw", &PowerIRResult::leakage_power_mw)
        .def_readwrite("clock_power_mw", &PowerIRResult::clock_power_mw)
        .def_readwrite("used_liberty_data", &PowerIRResult::used_liberty_data)
        .def_readwrite("module_breakdown", &PowerIRResult::module_breakdown)
        .def_readwrite("top_instances", &PowerIRResult::top_instances)
        .def_readwrite("heatmap_nx", &PowerIRResult::heatmap_nx).def_readwrite("heatmap_ny", &PowerIRResult::heatmap_ny)
        .def_readwrite("power_heatmap_mw", &PowerIRResult::power_heatmap_mw)
        .def_readwrite("ir_solved", &PowerIRResult::ir_solved)
        .def_readwrite("grid_nx", &PowerIRResult::grid_nx).def_readwrite("grid_ny", &PowerIRResult::grid_ny)
        .def_readwrite("vdd_min_v", &PowerIRResult::vdd_min_v)
        .def_readwrite("max_ir_drop_mv", &PowerIRResult::max_ir_drop_mv)
        .def_readwrite("avg_ir_drop_mv", &PowerIRResult::avg_ir_drop_mv)
        .def_readwrite("peak_current_ma", &PowerIRResult::peak_current_ma)
        .def_readwrite("voltage_map_v", &PowerIRResult::voltage_map_v)
        .def_readwrite("ir_drop_map_mv", &PowerIRResult::ir_drop_map_mv)
        .def_readwrite("current_map_ma", &PowerIRResult::current_map_ma)
        .def_readwrite("runtime_ms", &PowerIRResult::runtime_ms)
        .def_readwrite("model_note", &PowerIRResult::model_note);

    m.def("run_power_ir", &run_power_ir, py::arg("design"), py::arg("params") = PowerParams{});

    // CTS
    py::class_<CTSParams>(m, "CTSParams")
        .def(py::init<>())
        .def_readwrite("algo", &CTSParams::algo).def_readwrite("max_fanout", &CTSParams::max_fanout)
        .def_readwrite("max_cluster_size", &CTSParams::max_cluster_size)
        .def_readwrite("buffer_delay_ns", &CTSParams::buffer_delay_ns)
        .def_readwrite("wire_delay_ns_per_um", &CTSParams::wire_delay_ns_per_um)
        .def_readwrite("buffer_cap_pf", &CTSParams::buffer_cap_pf)
        .def_readwrite("buffer_internal_pj", &CTSParams::buffer_internal_pj)
        .def_readwrite("voltage_v", &CTSParams::voltage_v).def_readwrite("frequency_ghz", &CTSParams::frequency_ghz)
        .def_readwrite("insert_buffers", &CTSParams::insert_buffers)
        .def_readwrite("write_wires_to_design", &CTSParams::write_wires_to_design);

    py::class_<CTSNode>(m, "CTSNode")
        .def_readwrite("id", &CTSNode::id).def_readwrite("parent_id", &CTSNode::parent_id)
        .def_readwrite("pos", &CTSNode::pos).def_readwrite("is_source", &CTSNode::is_source)
        .def_readwrite("is_buffer", &CTSNode::is_buffer).def_readwrite("is_sink", &CTSNode::is_sink)
        .def_readwrite("label", &CTSNode::label).def_readwrite("latency_ns", &CTSNode::latency_ns)
        .def_readwrite("depth", &CTSNode::depth).def_readwrite("children", &CTSNode::children);

    py::class_<CTSResult>(m, "CTSResult")
        .def_readwrite("ok", &CTSResult::ok).def_readwrite("algo_name", &CTSResult::algo_name)
        .def_readwrite("clock_wl_um", &CTSResult::clock_wl_um)
        .def_readwrite("max_latency_ns", &CTSResult::max_latency_ns)
        .def_readwrite("min_latency_ns", &CTSResult::min_latency_ns)
        .def_readwrite("clock_skew_ns", &CTSResult::clock_skew_ns)
        .def_readwrite("buffer_count", &CTSResult::buffer_count).def_readwrite("sink_count", &CTSResult::sink_count)
        .def_readwrite("max_fanout_observed", &CTSResult::max_fanout_observed)
        .def_readwrite("estimated_clock_power_mw", &CTSResult::estimated_clock_power_mw)
        .def_readwrite("runtime_ms", &CTSResult::runtime_ms)
        .def_readwrite("tree_nodes", &CTSResult::tree_nodes).def_readwrite("message", &CTSResult::message);

    m.def("run_cts", &run_cts, py::arg("design"), py::arg("params") = CTSParams{});
}
