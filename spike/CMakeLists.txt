cmake_minimum_required(VERSION 3.20)
project(tc_spike CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LibtorrentRasterbar REQUIRED)

add_executable(tc tc.cpp)
target_link_libraries(tc PRIVATE LibtorrentRasterbar::torrent-rasterbar)
if(WIN32)
  target_sources(tc PRIVATE ../core/src/utf8.manifest) # paths in argv are UTF-8
endif()
if(NOT MSVC)
  target_compile_options(tc PRIVATE -Wall -Wextra)
endif()
