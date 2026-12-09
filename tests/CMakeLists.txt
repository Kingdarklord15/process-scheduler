include(GoogleTest)

add_executable(process_tests
  process/test_process_state.cpp
  process/test_burst.cpp
  process/test_pcb.cpp
  process/test_process_manager.cpp
  process/test_process_manager_concurrency.cpp
)
target_link_libraries(process_tests PRIVATE scheduler_core GTest::gtest_main)
gtest_discover_tests(process_tests DISCOVERY_TIMEOUT 30)

add_executable(scheduler_tests
  scheduler/test_algorithms.cpp
  scheduler/test_multilevel.cpp
  events/test_engine.cpp
  cpu/test_multicore.cpp
  cpu/test_concurrent.cpp
  resources/test_resources.cpp
  resources/test_engine_resources.cpp
  workload/test_workload.cpp
)
target_include_directories(scheduler_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(scheduler_tests PRIVATE scheduler_core GTest::gtest_main)
gtest_discover_tests(scheduler_tests DISCOVERY_TIMEOUT 30)

add_executable(cli_tests cli/test_cli.cpp)
target_link_libraries(cli_tests PRIVATE scheduler_cli GTest::gtest_main)
gtest_discover_tests(cli_tests DISCOVERY_TIMEOUT 30)
