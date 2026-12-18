# Sanitizers are applied to every target in the build (including GoogleTest)
# because ThreadSanitizer in particular reports false positives when only part
# of the program is instrumented.
#
#   -DMATCHBOOK_SANITIZE=address,undefined   AddressSanitizer + UBSan
#   -DMATCHBOOK_SANITIZE=thread              ThreadSanitizer
#
# ASan and TSan cannot be combined in one binary.

if(MATCHBOOK_SANITIZE STREQUAL "")
  return()
endif()

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  message(FATAL_ERROR "MATCHBOOK_SANITIZE requires Clang or GCC")
endif()

string(REPLACE "," ";" _matchbook_sanitizers "${MATCHBOOK_SANITIZE}")
foreach(_san IN LISTS _matchbook_sanitizers)
  if(NOT _san MATCHES "^(address|undefined|thread)$")
    message(FATAL_ERROR "Unknown sanitizer '${_san}' in MATCHBOOK_SANITIZE")
  endif()
endforeach()

if("thread" IN_LIST _matchbook_sanitizers AND "address" IN_LIST _matchbook_sanitizers)
  message(FATAL_ERROR "AddressSanitizer and ThreadSanitizer cannot be combined")
endif()

message(STATUS "matchbook: sanitizers enabled: ${MATCHBOOK_SANITIZE}")

set(_matchbook_san_flags
  -fsanitize=${MATCHBOOK_SANITIZE}
  -fno-omit-frame-pointer   # readable stack traces
  -fno-sanitize-recover=all # make UBSan findings fail the test run
  -g)

add_compile_options(${_matchbook_san_flags})
# Lets slow tests (the fuzz suite) shrink their workload under sanitizers.
add_compile_definitions(MATCHBOOK_SANITIZER_BUILD)
if("thread" IN_LIST _matchbook_sanitizers AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  # GCC warns that TSan does not model std::atomic_thread_fence. The server only
  # uses fences for its wake-up handshake; data is passed through acquire/release
  # atomics, which TSan does check.
  add_compile_options(-Wno-tsan)
endif()
add_link_options(-fsanitize=${MATCHBOOK_SANITIZE})
