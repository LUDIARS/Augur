augur_add_unit(authoring
  SOURCES author.cpp briefs.cpp claude.cpp commands.cpp elegantia.cpp guardrails.cpp
    http.cpp incident.cpp patterns.cpp latency.cpp operations.cpp plan.cpp plan_store.cpp quota.cpp
    routes.cpp service_catalog.cpp targets.cpp write.cpp
  LINK augur_ledger augur_planning Lapilli::one_shot Lapilli::net)
augur_add_test(authoring author)
augur_add_test(authoring latency)
augur_add_test(authoring plan)
augur_add_test(authoring quota)
