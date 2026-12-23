augur_add_unit(app
  SOURCES args.cpp cli.cpp handover.cpp
  LINK augur_config augur_planning augur_ledger augur_authoring augur_contracts augur_mcp)
augur_add_test(app args)

add_executable(augur main.cpp)
augur_configure(augur)
target_link_libraries(augur PRIVATE augur_app)
if(WIN32)
  target_link_libraries(augur PRIVATE shell32)
endif()
