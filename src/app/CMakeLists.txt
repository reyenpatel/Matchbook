add_library(matchbook_server_lib STATIC
  server.cpp)
add_library(matchbook::server ALIAS matchbook_server_lib)
target_link_libraries(matchbook_server_lib
  PUBLIC matchbook::net
  PRIVATE matchbook::warnings)

add_executable(matchbook_server main.cpp)
target_link_libraries(matchbook_server PRIVATE matchbook::server matchbook::warnings)
