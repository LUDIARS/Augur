augur_add_unit(ledger
  SOURCES commands.cpp registry.cpp run.cpp run_store.cpp
  LINK augur_model augur_anatomia augur_contracts lapilli::sqlite)
augur_add_test(ledger registry)
augur_add_test(ledger run_store)
