# An INTERFACE target that carries our warning flags. Linking a target to
# matchbook::warnings applies the flags to that target only, so third-party
# code (GoogleTest, Google Benchmark) is not affected.
add_library(matchbook_warnings INTERFACE)
add_library(matchbook::warnings ALIAS matchbook_warnings)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(matchbook_warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wsign-conversion
    -Wold-style-cast
    -Wnon-virtual-dtor
    -Woverloaded-virtual
    -Wnull-dereference
    -Wdouble-promotion
    -Wimplicit-fallthrough)
  if(MATCHBOOK_WARNINGS_AS_ERRORS)
    target_compile_options(matchbook_warnings INTERFACE -Werror)
  endif()
endif()
