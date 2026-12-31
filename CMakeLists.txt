cmake_minimum_required(VERSION 3.20)
project(Aegis_Scheduler VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(HPX QUIET)
find_package(PkgConfig QUIET)

if(PKG_CONFIG_FOUND)
    pkg_check_modules(HWLOC QUIET hwloc)
    pkg_check_modules(NCURSES QUIET ncursesw)
endif()

if(NOT HWLOC_FOUND)
    find_path(HWLOC_INCLUDE_DIRS hwloc.h)
    find_library(HWLOC_LIBRARIES hwloc)
    if(NOT HWLOC_INCLUDE_DIRS OR NOT HWLOC_LIBRARIES)
        message(FATAL_ERROR
            "hwloc development library not found.\n"
            "Install it using one of:\n"
            "  Ubuntu/Debian : sudo apt install pkg-config libhwloc-dev\n"
            "  macOS (brew)  : brew install pkg-config hwloc\n"
            "  vcpkg         : vcpkg install hwloc")
    endif()
endif()

if(NOT NCURSES_FOUND)
    find_path(NCURSES_INCLUDE_DIRS NAMES ncursesw/ncurses.h ncurses.h)
    find_library(NCURSES_LIBRARIES NAMES ncursesw ncurses)
    if(NOT NCURSES_INCLUDE_DIRS OR NOT NCURSES_LIBRARIES)
        message(FATAL_ERROR
            "ncursesw development library not found.\n"
            "Install it using one of:\n"
            "  Ubuntu/Debian : sudo apt install pkg-config libncurses-dev\n"
            "  macOS (brew)  : brew install pkg-config ncurses\n"
            "  vcpkg         : vcpkg install ncurses")
    endif()
endif()

include(GNUInstallDirs)

add_library(aegis_core STATIC
        src/model/job_state.cpp
        src/model/job.cpp
        src/model/resource.cpp
        src/model/node_state.cpp
        src/model/node.cpp
        src/scheduling/job_queue.cpp
        src/scheduling/scheduler.cpp
        src/scheduling/workload_profiler.cpp
        src/scheduling/effinciomer_engine.cpp
        src/runtime/executor.cpp
        src/runtime/job_monitor.cpp
        src/runtime/failure_detector.cpp
        src/runtime/recovery_manager.cpp
        src/runtime/hwloc_topology.cpp
        src/runtime/state_store.cpp
        src/runtime/cluster_engine.cpp
        src/runtime/telemetry_collector.cpp
        src/runtime/experiment_csv_logger.cpp
        src/runtime/trace_simulator.cpp
        src/adapter/local_cluster_adapter.cpp
        src/adapter/trace_replay_adapter.cpp
        src/adapter/slurm_adapter.cpp)

target_include_directories(aegis_core PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        ${HWLOC_INCLUDE_DIRS})

target_link_libraries(aegis_core PUBLIC ${HWLOC_LIBRARIES} ${CMAKE_DL_LIBS})

add_library(aegis_ui STATIC
        src/ui/aegis_cli.cpp
        src/ui/aegis_tui.cpp)

target_include_directories(aegis_ui PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        ${NCURSES_INCLUDE_DIRS})

target_link_libraries(aegis_ui PUBLIC aegis_core ${NCURSES_LIBRARIES})

if(HPX_FOUND)
    message(STATUS "HPX found: building Aegis_Scheduler runtime binary")
    add_executable(Aegis_Scheduler apps/main.cpp)
    target_link_libraries(Aegis_Scheduler PRIVATE aegis_ui HPX::hpx HPX::wrap_main)
    install(TARGETS Aegis_Scheduler RUNTIME DESTINATION bin)
else()
    message(STATUS "HPX not found: skipping Aegis_Scheduler binary; building aegis_core and CTest suite")
endif()

install(TARGETS aegis_core aegis_ui
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/aegis DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES README.md LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR})

set(CPACK_PACKAGE_NAME "aegis-scheduler")
set(CPACK_PACKAGE_VENDOR "Aegis Scheduler")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "C++20 HPC Job Scheduler & Self-Healing Orchestration Engine")
set(CPACK_GENERATOR "TGZ")
include(CPack)

enable_testing()

set(AEGIS_TEST_TARGETS
        test_job
        test_resource_node
        test_queue_scheduler
        test_failure_recovery
        test_execution_monitor
        test_profiler_backfill
        test_hwloc_topology
        test_persistence
        test_fault_injection
        test_cli
        test_moldable_dual_limits
        test_energy_benchmarks
        test_effinciomer_adapters)

foreach(TEST_NAME ${AEGIS_TEST_TARGETS})
    add_executable(${TEST_NAME} tests/${TEST_NAME}.cpp)
    target_link_libraries(${TEST_NAME} PRIVATE aegis_core)
    add_test(NAME ${TEST_NAME} COMMAND ${TEST_NAME})
endforeach()

# The CLI lives in aegis_ui (it needs ncurses), so its test links that target too.
target_link_libraries(test_cli PRIVATE aegis_ui)

find_package(Doxygen QUIET)
if(DOXYGEN_FOUND)
    add_custom_target(docs
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_SOURCE_DIR}/build/docs
        COMMAND ${DOXYGEN_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/Doxyfile
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        COMMENT "Generating Doxygen API documentation into build/docs/html"
        VERBATIM)
endif()
