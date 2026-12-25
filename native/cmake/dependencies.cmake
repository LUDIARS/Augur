# Dependencies of Augur native. Every download is pinned by commit or by SHA-256.
#   - Lapilli native and cpp/sqlite: the lib/lapilli submodule (the Node edition pins the same
#     commit). Lapilli brings Lorica 8ca65b8, nlohmann_json 3.11.3, Boost 1.87.0 headers and OpenSSL 3.
#   - Portus 4484da0: the lib/portus submodule. Only the step-by-step output (src/chain) uses it.
#   - SQLite 3.47.2 amalgamation: the same pin as Excubitor native.
#   - tree-sitter: cmake/tree-sitter.cmake (the contracts unit adds it).
# FETCHCONTENT_SOURCE_DIR_<NAME> points a declaration at a local copy, as FetchContent allows.
include_guard(GLOBAL)
include(FetchContent)

set(augur_lapilli "${CMAKE_CURRENT_LIST_DIR}/../../lib/lapilli")
if(NOT EXISTS "${augur_lapilli}/native/include/lapilli/one_shot.hpp" OR NOT EXISTS "${augur_lapilli}/cpp/sqlite/CMakeLists.txt")
  message(FATAL_ERROR "lib/lapilli is missing or too old; run `git submodule update --init lib/lapilli`")
endif()

find_package(Threads REQUIRED)
if(WIN32)
  # OpenSSL の DLL は OS に無いので、実行ファイルに含める (無い機械や PATH でも動くように)
  set(OPENSSL_USE_STATIC_LIBS ON)
endif()
find_package(OpenSSL 3 REQUIRED)
# OpenSSL 4 marks some EVP calls deprecated; the replacements do not exist in 3.0.
set_property(TARGET OpenSSL::Crypto APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS OPENSSL_SUPPRESS_DEPRECATED)
set(LAPILLI_NATIVE_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${augur_lapilli}/native" "${CMAKE_BINARY_DIR}/_deps/lapilli-build")

set(augur_portus "${CMAKE_CURRENT_LIST_DIR}/../../lib/portus/cpp")
if(NOT EXISTS "${augur_portus}/include/portus/chain_json.hpp")
  message(FATAL_ERROR "lib/portus is missing or too old; run `git submodule update --init lib/portus`")
endif()
# Portus asks for an installed Lorica; answer with the one Lapilli brought.
file(WRITE "${CMAKE_BINARY_DIR}/find/lorica/LoricaConfig.cmake" "set(Lorica_FOUND TRUE)\n")
file(WRITE "${CMAKE_BINARY_DIR}/find/lorica/LoricaConfigVersion.cmake" "set(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
set(Lorica_DIR "${CMAKE_BINARY_DIR}/find/lorica" CACHE PATH "" FORCE)
set(PORTUS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PORTUS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(PORTUS_WITH_POSTGRES OFF CACHE STRING "" FORCE)
add_subdirectory("${augur_portus}" "${CMAKE_BINARY_DIR}/_deps/portus-build" EXCLUDE_FROM_ALL)

# The pin is what ships. The system library is for build hosts that cannot reach sqlite.org.
option(AUGUR_SYSTEM_SQLITE "Link the system SQLite3 instead of the pinned amalgamation" OFF)
if(AUGUR_SYSTEM_SQLITE)
  find_package(SQLite3 3.45 REQUIRED)
else()
  FetchContent_Declare(augur_sqlite
    URL https://www.sqlite.org/2024/sqlite-amalgamation-3470200.zip
    URL_HASH SHA256=aa73d8748095808471deaa8e6f34aa700e37f2f787f4425744f53fdd15a89c40)
  FetchContent_MakeAvailable(augur_sqlite)
  add_library(augur_sqlite STATIC "${augur_sqlite_SOURCE_DIR}/sqlite3.c")
  target_include_directories(augur_sqlite SYSTEM PUBLIC "${augur_sqlite_SOURCE_DIR}")
  target_compile_definitions(augur_sqlite PRIVATE SQLITE_DQS=0 SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)
  target_link_libraries(augur_sqlite PUBLIC Threads::Threads)
  lorica_harden_target(augur_sqlite)
  # Lapilli's wrapper asks for the system library with find_package(SQLite3); answer with the pin.
  add_library(SQLite::SQLite3 ALIAS augur_sqlite)
  file(WRITE "${CMAKE_BINARY_DIR}/find/FindSQLite3.cmake" "set(SQLite3_FOUND TRUE)\n")
  list(PREPEND CMAKE_MODULE_PATH "${CMAKE_BINARY_DIR}/find")
endif()
set(LAPILLI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${augur_lapilli}/cpp/sqlite" "${CMAKE_BINARY_DIR}/_deps/lapilli-sqlite-build")
lorica_harden_target(lapilli_sqlite)
