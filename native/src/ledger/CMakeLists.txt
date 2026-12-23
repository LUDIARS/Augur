augur_add_unit(ledger
  SOURCES bundle.cpp bus.cpp commands.cpp git.cpp operations.cpp registry.cpp retirement.cpp run.cpp
    run_store.cpp runners.cpp vitest.cpp
  LINK augur_model augur_anatomia augur_contracts lapilli::sqlite)
augur_add_test(ledger registry)
augur_add_test(ledger run_store)
augur_add_test(ledger runners)
augur_add_test(ledger selection)
if(BUILD_TESTING)
  find_program(AUGUR_NODE node)
  if(AUGUR_NODE)
    add_test(NAME ledger.mixed_editions
      COMMAND ${AUGUR_NODE} "${PROJECT_SOURCE_DIR}/tests/ledger/mixed_editions.mjs" $<TARGET_FILE:augur>)
    set_tests_properties(ledger.mixed_editions PROPERTIES LABELS ledger TIMEOUT 120 SKIP_RETURN_CODE 77)
  endif()
endif()
