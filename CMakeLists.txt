cmake_minimum_required(VERSION 3.20)

project(FissionReactorTool LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.9.1 EXACT REQUIRED COMPONENTS Widgets)

if (MSVC)
    add_compile_options(/utf-8)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

qt_standard_project_setup()

set(NCFR_CORE_SOURCES
    src/Data.cpp
    src/FuelPlacementPrefilter.cpp
    src/Grid.cpp
    src/NeutronLineTraversal.cpp
    src/Optimizer.cpp
    src/OptimizerCommon.cpp
    src/OptimizerConductorBridge.cpp
    src/OptimizerCooling.cpp
    src/OptimizerDirectional.cpp
    src/OptimizerDirectionalCompaction.cpp
    src/OptimizerIrradiator.cpp
    src/OptimizerMassProduction.cpp
    src/OptimizerMassProductionActivation.cpp
    src/OptimizerMerge.cpp
    src/OptimizerMixedSpecialCooling.cpp
    src/OptimizerSingle.cpp
    src/OptimizerSingleSpecialCooling.cpp
    src/OptimizerSpecialCoolingCommon.cpp
    src/Output.cpp
    src/Perf.cpp
    src/ReactorAssembly.cpp
    src/ReactorMetrics.cpp
    src/ReactorValidation.cpp
    src/Rule.cpp
    src/Simulator.cpp
)

add_library(fission_reactor_core STATIC
    ${NCFR_CORE_SOURCES}
    include/Data.h
    include/FuelPlacementPrefilter.h
    include/FuelSpecialCases.h
    include/Grid.h
    include/NeutronLineTraversal.h
    include/NeutronRules.h
    include/Optimizer.h
    include/OptimizerCommon.h
    include/OptimizerConductorBridge.h
    include/OptimizerCooling.h
    include/OptimizerDiagnostics.h
    include/OptimizerDirectional.h
    include/OptimizerIrradiator.h
    include/OptimizerMassProduction.h
    include/OptimizerMerge.h
    include/OptimizerSingle.h
    include/OptimizerSpecialCooling.h
    include/OptimizerTypes.h
    include/Output.h
    include/Perf.h
    include/ReactorAssembly.h
    include/ReactorMetrics.h
    include/ReactorValidation.h
    include/Rule.h
    include/Simulator.h
    include/StateVector.h
)

target_include_directories(fission_reactor_core PUBLIC include)

qt_add_executable(fission_reactor_tool
    WIN32
    src/main.cpp
    src/GenerationPageWidget.cpp
    src/GenerationProgressDialog.cpp
    src/HomePageWidget.cpp
    src/MainWindow.cpp
    src/ReactorJsonExport.cpp
    src/ReactorGridWidget.cpp
    src/SimulationPageWidget.cpp
    include/GenerationPageWidget.h
    include/GenerationProgressDialog.h
    include/HomePageWidget.h
    include/MainWindow.h
    include/NumericSpinBox.h
    include/ReactorJsonExport.h
    include/ReactorGridWidget.h
    include/SimulationPageWidget.h
)

target_link_libraries(fission_reactor_tool PRIVATE fission_reactor_core Qt6::Widgets)

enable_testing()

add_executable(mass_production_activation_test
    tests/MassProductionActivationTest.cpp
)

target_link_libraries(mass_production_activation_test PRIVATE fission_reactor_core)

add_test(
    NAME mass_production_activation
    COMMAND mass_production_activation_test
)
