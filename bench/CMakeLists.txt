add_executable(matchbook_bench
  book_bench.cpp)

target_link_libraries(matchbook_bench
  PRIVATE
    matchbook::core
    matchbook::warnings
    benchmark::benchmark)

# Record how the benchmark was built in its output.
string(TOUPPER "${CMAKE_BUILD_TYPE}" _bt)
target_compile_definitions(matchbook_bench PRIVATE
  MATCHBOOK_COMPILER="${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
  MATCHBOOK_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
  MATCHBOOK_CXX_FLAGS="${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_bt}}")
