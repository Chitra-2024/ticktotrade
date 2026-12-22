cmake_minimum_required(VERSION 3.16)
project(ticktotrade CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Default to a Release build. We set the flags ourselves (-O2, no -DNDEBUG)
# so that assert() in the tests still works.
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2")
add_compile_options(-Wall -Wextra)

find_package(Threads REQUIRED)

# The order books that need a .cpp file (the pool book is header-only)
add_library(engine src/order_book.cpp src/flat_order_book.cpp)
target_include_directories(engine PUBLIC include)

add_executable(test_order_book tests/test_order_book.cpp)
target_link_libraries(test_order_book engine)

add_executable(bench_books bench/bench.cpp)
target_link_libraries(bench_books engine)

add_executable(pipeline bench/pipeline.cpp)
target_link_libraries(pipeline engine Threads::Threads)

add_executable(demo app/demo.cpp)
target_link_libraries(demo engine Threads::Threads)
if(WIN32)
  target_link_libraries(demo ws2_32)   # Windows socket library
endif()

enable_testing()
add_test(NAME order_book COMMAND test_order_book)