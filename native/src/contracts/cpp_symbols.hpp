// Domain: contract-observation
#pragma once
// C++ のソースから、契約の関数と条件を見つける (src/contracts/cpp/)。
//   位置は全部 UTF-16 の数。Node 版がその位置で切り貼りし、tree-sitter の誤りの直し方も入力の
//   バイト数で変わるので、構文解析にも UTF-16 のまま渡す
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur::contracts {

// 本体を包む場所
struct CppFunctionSite {
    std::size_t line = 1;                // 定義の行 (1 から)
    std::size_t body_open = 0;           // 本体の { の直後
    std::size_t body_close = 0;          // 本体の } の位置
    std::string return_type;             // ラムダに書く戻り値の型 ("const std::string&")
    std::vector<std::string> parameters; // 条件に渡す引数の名前
};

struct CppResolution {
    std::optional<CppFunctionSite> site;
    // 関数はあるが包めないときの理由。site も理由も無ければ、無いか、多重定義で 1 つに決まらない
    std::string unsupported;
};

// symbol は `fn`・`ns::fn`・`Class.method`
CppResolution resolve_cpp_symbol(std::u16string_view text, const std::string& symbol);

// 条件のヘッダにある、ただ 1 つの `… = augur::predicates(…)` の名前 ("contracts::parse_input")。
// pre_only・post_only でもよい。名前空間の直下に 1 つだけでなければ空
std::optional<std::string> cpp_predicate_name(std::u16string_view text);

} // namespace augur::contracts
