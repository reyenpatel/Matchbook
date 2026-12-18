# Networking: wire protocol, POSIX sockets, poll() event loop, order-entry gateway.
add_library(matchbook_net STATIC
  client.cpp
  gateway.cpp
  poller.cpp
  protocol.cpp
  socket.cpp)
add_library(matchbook::net ALIAS matchbook_net)

target_link_libraries(matchbook_net
  PUBLIC matchbook::core
  PRIVATE matchbook::warnings)
