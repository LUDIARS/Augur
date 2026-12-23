# tree-sitter 0.25.10 と C++ 文法 0.20.5: Node 版の web-tree-sitter・tree-sitter-wasms と同じ版で、
# 取得元と sha256 は Anatomia native の固定と同じ。上流の CMake は動かさず、C のソースだけを使う。
include_guard(GLOBAL)
include(FetchContent)
FetchContent_Declare(ts_runtime
  URL https://codeload.github.com/tree-sitter/tree-sitter/tar.gz/da6fe9beb4f7f67beb75914ca8e0d48ae48d6406
  URL_HASH SHA256=d7ccf512347cac69a151ff174140ae6563ea01c6424b62dd963c977cfa8a0992
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE SOURCE_SUBDIR lib/include)
FetchContent_Declare(ts_cpp
  URL https://registry.npmjs.org/tree-sitter-cpp/-/tree-sitter-cpp-0.20.5.tgz
  URL_HASH SHA256=9caa0a196fe14c195268321f4e527c6b1a223a86a7341e015f13b9e8dd4c5950
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE SOURCE_SUBDIR src/tree_sitter)
FetchContent_MakeAvailable(ts_runtime ts_cpp)

add_library(tree_sitter_runtime STATIC "${ts_runtime_SOURCE_DIR}/lib/src/lib.c")
target_include_directories(tree_sitter_runtime PRIVATE "${ts_runtime_SOURCE_DIR}/lib/src")
target_include_directories(tree_sitter_runtime SYSTEM PUBLIC "${ts_runtime_SOURCE_DIR}/lib/include")

# 本体は状態を消すときに (NULL, 0) を渡すが、文法の scanner はそれを memcpy に回す (未定義の動作)。
# scanner の側だけ名前を変え、間に入る scanner_reset.c が番地を渡す (Anatomia と同じ)。
add_library(tree_sitter_cpp STATIC
  "${ts_cpp_SOURCE_DIR}/src/parser.c"
  "${ts_cpp_SOURCE_DIR}/src/scanner.c"
  "${CMAKE_CURRENT_LIST_DIR}/../src/contracts/scanner_reset.c")
set_source_files_properties("${ts_cpp_SOURCE_DIR}/src/scanner.c" PROPERTIES
  COMPILE_DEFINITIONS "tree_sitter_cpp_external_scanner_deserialize=augur_cpp_scanner_deserialize")
target_include_directories(tree_sitter_cpp PRIVATE "${ts_cpp_SOURCE_DIR}/src")

foreach(component IN ITEMS tree_sitter_runtime tree_sitter_cpp)
  lorica_harden_target(${component})
  if(LUDIARS_CXX_SANITIZE STREQUAL "asan-ubsan")
    ludiars_cxx_enable_sanitizers(${component})
  endif()
endforeach()
if(LUDIARS_CXX_SANITIZE STREQUAL "asan-ubsan")
  # UBSan の関数の型の検査のため、create() と create(void) を同じ型とみなす C23 にする。
  # Windows の clang-cl は C23 の指定を受けないので、ほかの構成では既定のままにする
  set_target_properties(tree_sitter_cpp PROPERTIES C_STANDARD 23 C_STANDARD_REQUIRED YES)
endif()
