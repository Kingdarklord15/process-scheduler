cmake_minimum_required(VERSION 3.20)
project(process_scheduler VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(SCHED_BUILD_TESTS     "Build unit tests"                         ON)
option(SCHED_BUILD_EXAMPLES  "Build example programs"                   ON)
option(SCHED_WARNINGS_AS_ERRORS "Treat compiler warnings as errors"     ON)
option(SCHED_ENABLE_ASAN     "Enable AddressSanitizer"                  OFF)
option(SCHED_ENABLE_UBSAN    "Enable UndefinedBehaviorSanitizer"        OFF)
option(SCHED_ENABLE_TSAN     "Enable ThreadSanitizer"                   OFF)

if(SCHED_ENABLE_TSAN AND SCHED_ENABLE_ASAN)
  message(FATAL_ERROR "ThreadSanitizer cannot be combined with AddressSanitizer")
endif()

find_package(Threads REQUIRED)

# ---- Shared compile settings ------------------------------------------------
add_library(sched_options INTERFACE)
target_compile_options(sched_options INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
  -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual
  $<$<BOOL:${SCHED_WARNINGS_AS_ERRORS}>:-Werror>)

set(_sanitizers "")
if(SCHED_ENABLE_ASAN)
  list(APPEND _sanitizers address)
endif()
if(SCHED_ENABLE_UBSAN)
  list(APPEND _sanitizers undefined)
endif()
if(SCHED_ENABLE_TSAN)
  list(APPEND _sanitizers thread)
endif()
if(_sanitizers)
  list(JOIN _sanitizers "," _san_list)
  target_compile_options(sched_options INTERFACE
    -fsanitize=${_san_list} -fno-omit-frame-pointer -fno-sanitize-recover=all)
  target_link_options(sched_options INTERFACE -fsanitize=${_san_list})
endif()

# ---- Core library -----------------------------------------------------------
add_library(scheduler_core
  src/common/errors.cpp
  src/process/process_state.cpp
  src/process/burst.cpp
  src/process/process_spec.cpp
  src/process/pcb.cpp
  src/process/process_manager.cpp
  src/scheduler/fcfs.cpp
  src/scheduler/shortest_job.cpp
  src/scheduler/round_robin.cpp
  src/scheduler/priority.cpp
  src/scheduler/multilevel_queue.cpp
  src/scheduler/mlfq.cpp
  src/scheduler/per_core.cpp
  src/scheduler/policy_factory.cpp
  src/cpu/dispatcher.cpp
  src/cpu/concurrent_executor.cpp
  src/events/simulation_engine.cpp
  src/metrics/metrics.cpp
  src/resources/resource_manager.cpp
  src/resources/deadlock.cpp
  src/memory/memory_manager.cpp
  src/workload/workload_generator.cpp
  src/metrics/report.cpp
  src/metrics/html_report.cpp
)
target_include_directories(scheduler_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(scheduler_core PUBLIC sched_options Threads::Threads)

# ---- Command-line tool ------------------------------------------------------
add_library(scheduler_cli STATIC src/cli/session.cpp src/cli/commands.cpp src/cli/style.cpp src/cli/pretty.cpp)
target_include_directories(scheduler_cli PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/cli)
target_link_libraries(scheduler_cli PUBLIC scheduler_core)
add_executable(scheduler src/cli/main.cpp)
target_link_libraries(scheduler PRIVATE scheduler_cli)

# ---- Examples ---------------------------------------------------------------
if(SCHED_BUILD_EXAMPLES)
  add_executable(phase1_demo examples/phase1_demo.cpp)
  target_link_libraries(phase1_demo PRIVATE scheduler_core)
  add_executable(compare_algorithms examples/compare_algorithms.cpp)
  target_link_libraries(compare_algorithms PRIVATE scheduler_core)
  add_executable(multicore_demo examples/multicore_demo.cpp)
  target_link_libraries(multicore_demo PRIVATE scheduler_core)
  add_executable(deadlock_demo examples/deadlock_demo.cpp)
  target_link_libraries(deadlock_demo PRIVATE scheduler_core)
endif()

# ---- Benchmarks -------------------------------------------------------------
option(SCHED_BUILD_BENCHMARKS "Build the benchmark suite" ON)
if(SCHED_BUILD_BENCHMARKS)
  add_executable(run_benchmarks benchmarks/run_benchmarks.cpp)
  target_link_libraries(run_benchmarks PRIVATE scheduler_core)
endif()

# ---- Tests ------------------------------------------------------------------
if(SCHED_BUILD_TESTS)
  enable_testing()
  find_package(GTest QUIET)
  if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(googletest
      URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.tar.gz)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
  endif()
  add_subdirectory(tests)
endif()
