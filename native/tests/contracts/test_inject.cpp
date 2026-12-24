// Domain: contract-observation
// C++ への差し込み (test/unit/inject/{contract-wrap-cpp,glob}.test.ts)
#include "contracts/cpp_symbols.hpp"
#include "contracts/inject_manifest.hpp"
#include "contracts/inject_source.hpp"

#include "lapilli/test/check.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace {

namespace contracts = augur::contracts;
using contracts::resolve_cpp_symbol;

const std::string file = "src/geo/shape.cpp";
// 日本語と絵文字は、位置の数え方 (UTF-16) がずれると壊れるように、包む所より前に置く
const std::u16string source =
    uR"(#include "geo/shape.hpp"
#include <string>

// 面積 😀
namespace geo {

int area(int width, int height) {
  return width * height; // 猫🐈
}

const std::string& Shape::name() const {
  return name_;
}

void Shape::rename(std::string next) { name_ = next; }

auto later(int x) -> long { return x; }
auto deduced(int x) { return x; }
int overloaded(int x) { return x; }
int overloaded(double x) { return 1; }
int unnamed(int) { return 0; }

}  // namespace geo
)";
const std::u16string predicates =
    uR"(#pragma once
#include "augur/contract_runtime.hpp"
namespace contracts {
inline const auto area_checks = augur::predicates(
    [](int w, int h) { return w >= 0 && h >= 0; },
    [](int result, int, int) { return result >= 0; });
}
)";

std::vector<contracts::ContractTarget> target(const std::string& symbol, double sample = 1) {
    return {{"C-1", "augur/contract_runtime.hpp", file, symbol, "contracts/shape.contract.hpp",
             sample, "contracts::area_checks"}};
}
std::string states(std::u16string_view text,
                   const std::vector<contracts::ContractTarget>& targets) {
    std::string out;
    for (const auto& point : contracts::check_source(file, text, targets)) out += point.state + ",";
    return out;
}
bool contains(std::u16string_view text, std::u16string_view part) {
    return text.find(part) != std::u16string_view::npos;
}
std::u16string crlf(std::u16string_view text) {
    std::u16string out;
    for (const char16_t c : text) {
        if (c == u'\n') out += u'\r';
        out += c;
    }
    return out;
}
std::string refusal(std::u16string_view text, const std::string& symbol) {
    const auto resolved = resolve_cpp_symbol(text, symbol);
    LAPILLI_CHECK(!resolved.site);
    return resolved.unsupported;
}
bool matches(const std::string& pattern, const std::string& path) {
    return contracts::matches_any(path, {pattern}).value();
}

} // namespace

LAPILLI_TEST("定義の行、戻り値の型、引数の名前") {
    const auto area = resolve_cpp_symbol(source, "area").site.value();
    LAPILLI_CHECK_EQ(area.line, std::size_t{7});
    LAPILLI_CHECK_EQ(area.return_type, std::string("int"));
    LAPILLI_CHECK(area.parameters == (std::vector<std::string>{"width", "height"}));
    LAPILLI_CHECK(source.substr(area.body_open - 1, 1) == u"{");
    LAPILLI_CHECK(source.substr(area.body_close, 1) == u"}");
    LAPILLI_CHECK_EQ(resolve_cpp_symbol(source, "geo::area").site->line, std::size_t{7});
    LAPILLI_CHECK_EQ(resolve_cpp_symbol(source, "Shape.name").site->return_type,
                     std::string("const std::string&"));
    LAPILLI_CHECK_EQ(resolve_cpp_symbol(source, "later").site->return_type, std::string("long"));
    // クラスの中の定義は member の書き方でだけ指せる
    constexpr std::u16string_view box = u"struct Box {\n  int area(int w) { return w; }\n};\n";
    LAPILLI_CHECK_EQ(resolve_cpp_symbol(box, "Box.area").site->line, std::size_t{2});
    LAPILLI_CHECK(!resolve_cpp_symbol(box, "area").site);
}

LAPILLI_TEST("包めない関数は理由を言う") {
    LAPILLI_CHECK_EQ(refusal(source, "overloaded"), std::string());
    LAPILLI_CHECK_EQ(refusal(source, "missing"), std::string());
    LAPILLI_CHECK(contains(lapilli::text::to_utf16(refusal(source, "deduced")), u"trailing"));
    LAPILLI_CHECK(refusal(source, "unnamed").starts_with("an unnamed parameter"));
    LAPILLI_CHECK(refusal(u"int sum(int n, ...) { return n; }", "sum").starts_with("variadic"));
    LAPILLI_CHECK(refusal(u"task run(int n) { co_return n; }", "run").starts_with("coroutines"));
    LAPILLI_CHECK(refusal(u"constexpr int sq(int n) { return n; }", "sq").starts_with("constexpr"));
    LAPILLI_CHECK(
        refusal(u"struct S { S(int v) { (void)v; } };", "S.S").starts_with("constructors"));
}

LAPILLI_TEST("条件のヘッダは、名前空間の直下に 1 組だけ") {
    LAPILLI_CHECK_EQ(contracts::cpp_predicate_name(predicates).value(),
                     std::string("contracts::area_checks"));
    LAPILLI_CHECK_EQ(
        contracts::cpp_predicate_name(u"inline const auto only = ::augur::post_only(f);").value(),
        std::string("only"));
    LAPILLI_CHECK(!contracts::cpp_predicate_name(u"namespace c { int x = 1; }"));
    LAPILLI_CHECK(!contracts::cpp_predicate_name(u"void f() { auto x = augur::pre_only(g); }"));
    LAPILLI_CHECK(!contracts::cpp_predicate_name(predicates + u"auto again = augur::pre_only(g);"));
}

LAPILLI_TEST("印の番号は Node 版が差し込んだものと同じ") {
    // 公開リポに差し込まれている番号。変わると、全部がもう一度差し込まれる
    LAPILLI_CHECK_EQ(contracts::point_id("contract-wrap", "src/contracts/acceptance.ts",
                                         std::string("toAcceptanceReport\0C3-2", 23)),
                     std::string("85d03709"));
}

LAPILLI_TEST("差し込んで、点検して、外すと元のバイトに戻る") {
    for (const std::u16string& text : {source, crlf(source)}) {
        for (const char* symbol : {"area", "Shape.name", "Shape.rename", "later"}) {
            const auto targets = target(symbol, 0.25);
            LAPILLI_CHECK_EQ(states(text, targets), std::string("pending,"));
            const std::u16string applied = contracts::apply_contracts(file, text, targets).value();
            LAPILLI_CHECK_EQ(states(applied, targets), std::string("applied,"));
            LAPILLI_CHECK(!contracts::apply_contracts(file, applied, targets));
            LAPILLI_CHECK(contracts::remove_contracts(applied).value() == text);
        }
    }
    const std::u16string applied = contracts::apply_contracts(file, source, target("area")).value();
    LAPILLI_CHECK(contains(applied,
                           u"int area(int width, int height) { return "
                           u"::augur::invoke_observed(::augur::ContractSpec{\"C-1\", \""));
    LAPILLI_CHECK(contains(applied,
                           u"\"src/geo/shape.cpp:7\"}, contracts::area_checks, [&]() -> "
                           u"int { /* augur-inject:contract-wrap:"));
    LAPILLI_CHECK(contains(applied, u"\n}, width, height); /* augur-inject:contract-end:"));
    LAPILLI_CHECK(
        contains(applied, u"#include <string>\n#include \"augur/contract_runtime.hpp\" /*"));
}

LAPILLI_TEST("差し込めない契約と、残った印") {
    auto targets = target("area");
    targets.front().import_from = "@ludiars/log-weaver";
    LAPILLI_CHECK_EQ(states(source, targets), std::string("unresolved,"));
    targets = target("area");
    targets.front().predicate_name.reset();
    LAPILLI_CHECK_EQ(states(source, targets), std::string("stale-module,"));
    LAPILLI_CHECK_EQ(states(source, target("deduced")), std::string("unresolved,"));
    const std::u16string applied = contracts::apply_contracts(file, source, target("area")).value();
    LAPILLI_CHECK_EQ(states(applied, {}), std::string("orphaned,"));
    LAPILLI_CHECK_EQ(states(u"void f() { try { g(); } catch (...) {} }\n", {}), std::string());
}

LAPILLI_TEST("対象の選び方") {
    LAPILLI_CHECK(matches("src/**/*.ts", "src/a.ts"));
    LAPILLI_CHECK(matches("src/**/*.ts", "src/db/repo.ts"));
    LAPILLI_CHECK(!matches("src/**/*.ts", "tools/a.ts"));
    LAPILLI_CHECK(!matches("*.ts", "a/b.ts"));
    LAPILLI_CHECK(matches("**/*.test.ts", "deep/nested/x.test.ts"));
    LAPILLI_CHECK(matches("dist/**", "dist/x/y.js"));
    LAPILLI_CHECK(matches("a.b/c.ts", "a.b/c.ts"));
    LAPILLI_CHECK(!matches("a.b/c.ts", "axb/c.ts"));
    LAPILLI_CHECK(!matches("src/**/a.ts", "src/xa.ts"));
    LAPILLI_CHECK(matches("ab?c", "ac"));
    LAPILLI_CHECK(!matches("ab?c", "axc"));
    LAPILLI_CHECK_EQ(contracts::matches_any("a", {"?a"}).error().message,
                     std::string("Invalid regular expression: /^?a$/: Nothing to repeat"));
}
