add_executable(book_viewer book_viewer.cpp)
target_link_libraries(book_viewer PRIVATE matchbook::net matchbook::warnings)
