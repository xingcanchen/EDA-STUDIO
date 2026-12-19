cmake_minimum_required(VERSION 3.20)
project(edastudio_core VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/O2 /EHsc /utf-8 /openmp /W3 /wd4244 /wd4267 /wd4996 /bigobj)
else()
    add_compile_options(-O3 -fopenmp -Wall -Wextra)
endif()

find_package(OpenMP QUIET)
find_package(Python3 COMPONENTS Interpreter Development.Module REQUIRED)
find_package(pybind11 CONFIG REQUIRED)

set(CORE_SOURCES
    cpp/src/db.cpp
    cpp/src/parsers_lef_def.cpp
    cpp/src/parsers_verilog_json.cpp
    cpp/src/parsers_liberty_sdc.cpp
    cpp/src/parsers_io_formats.cpp
    cpp/src/netlist_checks.cpp
    cpp/src/floorplan.cpp
    cpp/src/placement.cpp
    cpp/src/legalization.cpp
    cpp/src/detailed_place.cpp
    cpp/src/routing.cpp
    cpp/src/sta.cpp
    cpp/src/power_ir.cpp
    cpp/src/cts.cpp
)

add_library(edastudio_lib STATIC ${CORE_SOURCES})
target_include_directories(edastudio_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/cpp/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/eigen
)
if(OpenMP_CXX_FOUND)
    target_link_libraries(edastudio_lib PUBLIC OpenMP::OpenMP_CXX)
endif()

pybind11_add_module(_edastudio_core cpp/src/pybind_module.cpp)
target_link_libraries(_edastudio_core PRIVATE edastudio_lib)
set_target_properties(_edastudio_core PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/python/edastudio"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/python/edastudio"
)

add_executable(test_core cpp/tests/test_core.cpp)
target_link_libraries(test_core PRIVATE edastudio_lib)
