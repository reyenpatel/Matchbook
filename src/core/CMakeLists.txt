# Generate version.hpp from the project version declared in the root CMakeLists.txt.
configure_file(
  "${PROJECT_SOURCE_DIR}/include/matchbook/version.hpp.in"
  "${PROJECT_BINARY_DIR}/generated/include/matchbook/version.hpp"
  @ONLY)

add_library(matchbook_core STATIC
  order_book.cpp
  version.cpp)
add_library(matchbook::core ALIAS matchbook_core)

target_include_directories(matchbook_core
  PUBLIC
    "${PROJECT_SOURCE_DIR}/include"
    "${PROJECT_BINARY_DIR}/generated/include")

target_compile_features(matchbook_core PUBLIC cxx_std_20)
target_link_libraries(matchbook_core PRIVATE matchbook::warnings)
