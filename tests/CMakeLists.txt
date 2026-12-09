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
