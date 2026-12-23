augur_add_unit(contracts
  SOURCES commands.cpp manifest.cpp paths.cpp project.cpp summary.cpp
  LINK augur_anatomia)
augur_add_test(contracts manifest)
