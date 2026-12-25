augur_add_unit(ledger
  SOURCES bundle.cpp bus.cpp chains.cpp commands.cpp evidence.cpp execution.cpp execution_ingest.cpp
    execution_plan.cpp flag.cpp git.cpp http.cpp operations.cpp registry.cpp report.cpp
    retirement.cpp run.cpp run_store.cpp runners.cpp vitest.cpp
  LINK augur_model augur_anatomia augur_contracts lapilli::sqlite Lapilli::net)
augur_add_test(ledger execution)
augur_add_test(ledger operations)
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
    add_test(NAME ledger.chains
      COMMAND ${AUGUR_NODE} "${PROJECT_SOURCE_DIR}/tests/ledger/chains.mjs" $<TARGET_FILE:augur>)
    set_tests_properties(ledger.chains PROPERTIES LABELS ledger TIMEOUT 180)
    add_test(NAME ledger.delivery_chains
      COMMAND ${AUGUR_NODE} "${PROJECT_SOURCE_DIR}/tests/ledger/delivery_chains.mjs" $<TARGET_FILE:augur>)
    set_tests_properties(ledger.delivery_chains PROPERTIES LABELS ledger TIMEOUT 180)
  endif()
endif()
