include(GoogleTest)

add_executable(matchbook_tests
  smoke_test.cpp
  order_book_test.cpp
  matching_test.cpp
  cancel_modify_test.cpp
  fuzz_test.cpp
  containers_test.cpp
  protocol_test.cpp
  e2e_test.cpp
  spsc_ring_test.cpp
  market_data_test.cpp
  histogram_test.cpp)

target_link_libraries(matchbook_tests
  PRIVATE
    matchbook::core
    matchbook::server
    matchbook::warnings
    GTest::gtest_main)

# Registers each TEST() with CTest so `ctest` runs and reports them individually.
gtest_discover_tests(matchbook_tests DISCOVERY_MODE PRE_TEST)

# Long-running differential fuzzer (not part of ctest; run it directly).
add_executable(matchbook_fuzz fuzz_main.cpp)
target_link_libraries(matchbook_fuzz PRIVATE matchbook::core matchbook::warnings)
