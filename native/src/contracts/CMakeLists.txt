include("${PROJECT_SOURCE_DIR}/cmake/tree-sitter.cmake")
augur_add_unit(contracts
  SOURCES aggregate.cpp chains.cpp commands.cpp cpp_symbols.cpp events.cpp inject_command.cpp
          inject_manifest.cpp inject_project.cpp inject_source.cpp lint.cpp log_lines.cpp
          manifest.cpp operations.cpp paths.cpp project.cpp report.cpp runtime.cpp summary.cpp
  LINK augur_anatomia)
target_link_libraries(augur_contracts PRIVATE tree_sitter_cpp tree_sitter_runtime)
foreach(name IN ITEMS aggregate inject manifest runtime)
  augur_add_test(contracts ${name})
endforeach()

if(BUILD_TESTING)
  find_program(AUGUR_NODE node)
  if(AUGUR_NODE)
    add_test(NAME contracts.chains
      COMMAND ${AUGUR_NODE} "${PROJECT_SOURCE_DIR}/tests/contracts/chains.mjs" $<TARGET_FILE:augur>)
    set_tests_properties(contracts.chains PROPERTIES LABELS contracts TIMEOUT 180)
  endif()
  set(augur_root "${PROJECT_SOURCE_DIR}/..")
  # 配る雛形は C++17 で、対象リポの厳しい警告の下でも通ること
  function(augur_contract_program name)
    add_executable(${name} ${ARGN})
    set_target_properties(${name} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS OFF)
    if(MSVC) # clang-cl も
      target_compile_options(${name} PRIVATE /W4 /WX /utf-8)
    else()
      target_compile_options(${name} PRIVATE -Wall -Wextra -Werror)
    endif()
    ludiars_cxx_enable_strict_warnings(${name})
  endfunction()
  augur_contract_program(contract_runtime_driver "${augur_root}/test/contracts/cpp-runtime/driver.cpp")
  # 雛形は写した先の標準で組み立てられる (C++17 と C++23 で本体が一部変わる)
  foreach(standard IN ITEMS 17 23)
    add_library(contract_runtime_shapes_${standard} OBJECT "${PROJECT_SOURCE_DIR}/tests/contracts/runtime_shapes.cpp")
    set_target_properties(contract_runtime_shapes_${standard} PROPERTIES
      CXX_STANDARD ${standard} CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS OFF)
    target_link_libraries(contract_runtime_shapes_${standard} PRIVATE ludiars_cxx_warnings)
    ludiars_cxx_mark_warnings_compliant(contract_runtime_shapes_${standard})
    ludiars_cxx_enable_strict_warnings(contract_runtime_shapes_${standard})
  endforeach()

  # 小さなリポを写し、できたばかりの augur で契約を差し込んでから組み立てる
  set(fixture "${PROJECT_SOURCE_DIR}/tests/contracts/wrapped")
  set(wrapped "${CMAKE_CURRENT_BINARY_DIR}/wrapped")
  file(GLOB_RECURSE fixture_files CONFIGURE_DEPENDS "${fixture}/*")
  set(augur_here ${CMAKE_COMMAND} -E env "AUGUR_HOME=${augur_root}" AUGUR_NO_HANDOVER=1 $<TARGET_FILE:augur>)
  add_custom_command(
    OUTPUT "${wrapped}/src/geo/shape.cpp" "${wrapped}/src/main.cpp"
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${wrapped}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${fixture}" "${wrapped}"
    COMMAND ${augur_here} contracts runtime sync --project "${wrapped}"
    COMMAND ${augur_here} inject apply --project "${wrapped}"
    COMMAND ${augur_here} inject check --project "${wrapped}" --strict
    DEPENDS augur ${fixture_files} "${augur_root}/templates/contract-runtime/contract-runtime.hpp"
    VERBATIM)
  augur_contract_program(contract_wrapped "${wrapped}/src/geo/shape.cpp" "${wrapped}/src/main.cpp")
  target_include_directories(contract_wrapped PRIVATE "${wrapped}/include")

  target_compile_definitions(augur_test_contracts_aggregate PRIVATE AUGUR_ROOT="${augur_root}")
  target_compile_definitions(augur_test_contracts_runtime PRIVATE AUGUR_ROOT="${augur_root}"
    RUNTIME_DRIVER="$<TARGET_FILE:contract_runtime_driver>" WRAPPED_PROGRAM="$<TARGET_FILE:contract_wrapped>")
  add_dependencies(augur_test_contracts_runtime contract_runtime_driver contract_wrapped)
endif()
