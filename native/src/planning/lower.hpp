// Domain: test-planning-engine
#pragma once
#include <string>
#include <string_view>

namespace augur::planning {

// String#toLowerCase。表は Node 22 で作った (tests/planning/test_lower.cpp が全部の文字を比べる)。
// 前後の文字で変わるのはギリシャ文字の語末の Σ だけで、いつも σ にする (Node は語末なら ς)
std::string js_lower(std::string_view text);

} // namespace augur::planning
