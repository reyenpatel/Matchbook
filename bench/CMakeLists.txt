add_executable(matchbook_bench
  smoke_bench.cpp)

target_link_libraries(matchbook_bench
  PRIVATE
    matchbook::core
    matchbook::warnings
    benchmark::benchmark_main)
