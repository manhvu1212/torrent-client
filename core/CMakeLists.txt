cmake_minimum_required(VERSION 3.20)
project(torrent_core CXX)
if(WIN32)
  enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LibtorrentRasterbar REQUIRED)
find_package(Boost REQUIRED COMPONENTS json)
find_package(Threads REQUIRED)
find_package(CURL REQUIRED)
find_package(pugixml REQUIRED)
find_package(unofficial-sqlite3 CONFIG QUIET) # the name in vcpkg
if(NOT unofficial-sqlite3_FOUND)
  find_package(SQLite3 REQUIRED)
endif()

# openapi.json becomes a byte array: MSVC limits the length of string literals.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS openapi.json)
file(READ openapi.json openapi HEX)
string(REGEX REPLACE "(..)" "0x\\1," openapi "${openapi}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/openapi.hpp "#pragma once\ninline constexpr unsigned char openapi_json[] = {${openapi}};\n")

add_executable(torrent-core src/main.cpp src/server.cpp src/engine.cpp src/settings.cpp src/store.cpp src/log.cpp src/session_end.cpp
  src/creator.cpp src/fetch.cpp src/health.cpp src/ip_list.cpp src/net.cpp src/qbittorrent.cpp src/request.cpp src/rss.cpp src/stream.cpp src/watcher.cpp src/webhook.cpp)
target_include_directories(torrent-core PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(torrent-core PRIVATE LibtorrentRasterbar::torrent-rasterbar Boost::json Threads::Threads CURL::libcurl pugixml::pugixml)
if(unofficial-sqlite3_FOUND)
  target_link_libraries(torrent-core PRIVATE unofficial::sqlite3::sqlite3)
else()
  target_link_libraries(torrent-core PRIVATE SQLite::SQLite3)
endif()

if(WIN32)
  # The manifest makes UTF-8 the code page of the process, so paths in argv and std::string are UTF-8.
  target_sources(torrent-core PRIVATE src/utf8.manifest src/version.rc)
  target_compile_definitions(torrent-core PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(torrent-core PRIVATE user32 iphlpapi psapi)
  target_compile_options(torrent-core PRIVATE /W4 /utf-8 /bigobj)
else()
  target_compile_options(torrent-core PRIVATE -Wall -Wextra)
endif()
