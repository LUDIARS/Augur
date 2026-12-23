# augur_add_unit(<name> SOURCES … [LINK …])   a static library src/<name>, hardened, with the warning set
# augur_add_test(<unit> <name> [LINK …])      tests/<unit>/test_<name>.cpp as ctest <unit>.<name>
include_guard(GLOBAL)

function(augur_configure target)
  target_link_libraries(${target} PUBLIC ludiars_cxx_usage PRIVATE ludiars_cxx_warnings)
  target_include_directories(${target} PUBLIC "${PROJECT_SOURCE_DIR}/src")
  # The CRT marks fopen and the like deprecated in favor of its own _s variants.
  target_compile_definitions(${target} PRIVATE "$<$<PLATFORM_ID:Windows>:_CRT_SECURE_NO_WARNINGS>")
  ludiars_cxx_mark_warnings_compliant(${target})
  lorica_harden_target(${target})
endfunction()

function(augur_add_unit name)
  cmake_parse_arguments(PARSE_ARGV 1 unit "" "" "SOURCES;LINK")
  add_library(augur_${name} STATIC ${unit_SOURCES})
  augur_configure(augur_${name})
  target_link_libraries(augur_${name} PUBLIC ${unit_LINK})
endfunction()

function(augur_add_test unit name)
  cmake_parse_arguments(PARSE_ARGV 2 test "" "" "LINK")
  if(NOT BUILD_TESTING)
    return()
  endif()
  set(target "augur_test_${unit}_${name}")
  add_executable(${target} "${PROJECT_SOURCE_DIR}/tests/${unit}/test_${name}.cpp")
  augur_configure(${target})
  target_link_libraries(${target} PRIVATE augur_${unit} Lapilli::test_main ${test_LINK})
  add_test(NAME ${unit}.${name} COMMAND ${target})
  set_tests_properties(${unit}.${name} PROPERTIES LABELS "${unit}" TIMEOUT 120)
endfunction()
