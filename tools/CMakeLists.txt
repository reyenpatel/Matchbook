add_executable(book_viewer book_viewer.cpp)
target_link_libraries(book_viewer PRIVATE matchbook::net matchbook::warnings)

add_executable(loadgen loadgen.cpp)
target_link_libraries(loadgen PRIVATE matchbook::net matchbook::warnings)

add_executable(replay replay.cpp)
target_link_libraries(replay PRIVATE matchbook::core matchbook::warnings)
