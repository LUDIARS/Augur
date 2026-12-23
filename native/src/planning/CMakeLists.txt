augur_add_unit(planning
  SOURCES catalog.cpp catalog_common.cpp catalog_game.cpp catalog_web.cpp commands.cpp create_plan.cpp
          evidence.cpp experience.cpp facts.cpp gather.cpp lower.cpp plan_text.cpp request.cpp
          review_plan.cpp rules.cpp schema.cpp suggestions.cpp target.cpp
  LINK augur_support)
augur_add_test(planning catalog)
augur_add_test(planning lower)
augur_add_test(planning plan)
augur_add_test(planning request LINK augur_app)
augur_add_test(planning review)
if(BUILD_TESTING)
  foreach(name catalog plan)
    # 仕様書と、Node 版の正解データを読む
    target_compile_definitions(augur_test_planning_${name}
      PRIVATE AUGUR_ROOT="${PROJECT_SOURCE_DIR}/..")
  endforeach()
endif()
