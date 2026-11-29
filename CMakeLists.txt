cmake_minimum_required(VERSION 3.16)
project(qrscan VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(QRSCAN_BUILD_TOOLS "Build command line tools" ON)
option(QRSCAN_BUILD_TESTS "Build unit tests" ON)
option(QRSCAN_NATIVE "Optimise for the build machine (-march=native)" OFF)

set(QRSCAN_SOURCES
  src/binarizer.cpp
  src/bitstream.cpp
  src/decoder.cpp
  src/finder.cpp
  src/gridcodec.cpp
  src/homography.cpp
  src/reader.cpp
  src/reedsolomon.cpp
  src/tables.cpp
)

add_library(qrscan ${QRSCAN_SOURCES})
target_include_directories(qrscan PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
if(MSVC)
  target_compile_options(qrscan PRIVATE /W4 /O2)
else()
  target_compile_options(qrscan PRIVATE -Wall -Wextra -O3 -fno-math-errno)
  if(QRSCAN_NATIVE)
    target_compile_options(qrscan PRIVATE -march=native)
  endif()
endif()

if(QRSCAN_BUILD_TOOLS)
  add_executable(qrscan-cli tools/qrscan_cli.cpp)
  target_link_libraries(qrscan-cli PRIVATE qrscan)
  set_target_properties(qrscan-cli PROPERTIES OUTPUT_NAME qrscan)

  enable_language(C)
  add_executable(c_example examples/c_example.c)
  target_link_libraries(c_example PRIVATE qrscan)
  set_target_properties(c_example PROPERTIES LINKER_LANGUAGE CXX)
endif()

if(QRSCAN_BUILD_TESTS)
  enable_testing()
  add_executable(test_rs tests/test_rs.cpp)
  target_link_libraries(test_rs PRIVATE qrscan)
  target_include_directories(test_rs PRIVATE src)
  add_test(NAME reed_solomon COMMAND test_rs)

  add_executable(test_grid tests/test_grid.cpp)
  target_link_libraries(test_grid PRIVATE qrscan)
  target_include_directories(test_grid PRIVATE src)
  add_test(NAME grid_decoder COMMAND test_grid ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/grid_vectors.txt)
endif()

install(TARGETS qrscan ARCHIVE DESTINATION lib LIBRARY DESTINATION lib)
install(DIRECTORY include/qrscan DESTINATION include)
