// Domain: contract-observation
#pragma once
// 1 つの C++ のソースへの契約の差し込み・点検・取り外し
// (src/inject/{contract-scan,cpp-contract-apply,cpp-contract-remove,check,markers}.ts)。
// ディスクには触れない。位置は全部 UTF-16 の数。
//
//   int f(int a) { BODY }
//   int f(int a) { return ::augur::invoke_observed(::augur::ContractSpec{"C-1", "<番号>",
//   "src/f.cpp:3"}, contracts::f_checks, [&]() -> int { /*印*/ BODY }, a); /*終わりの印*/ }
//
// と、条件のヘッダ・実行時のヘッダの #include
// を足す。どれも挿入だけなので、外せば元のバイトに戻る。
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace augur::contracts {

// 宣言の 1 件を、差し込みに要るものだけにしたもの
struct ContractTarget {
    std::string contract_id;
    std::string import_from; // 実行時のヘッダ
    std::string file;
    std::string symbol;
    std::string module; // 条件のヘッダ
    double sample = 1;
    // 条件のヘッダにある augur::predicates(…) の名前。無い・壊れているなら空 (stale-module)
    std::optional<std::string> predicate_name;
};

struct InjectionPoint {
    std::string rule;
    std::string id;
    std::string file;
    std::size_t line = 1;
    std::string anchor;
    std::string state; // applied・pending・orphaned・unresolved・stale-module
};

/* augur-inject:<規則>:<番号> */
struct Marker {
    std::string rule;
    std::string id;
    std::size_t start = 0;
    std::size_t end = 0;
};
std::vector<Marker> find_markers(std::u16string_view text);

// 印の番号。1 文字でも変わると、差し込み済みの所にもう一度差し込まれる
std::string point_id(std::string_view rule, std::string_view file, std::string_view anchor);
std::string contract_point_id(const ContractTarget& target);
// "area (C-1)"
std::string contract_anchor(const ContractTarget& target);

std::vector<InjectionPoint> check_source(const std::string& file, std::u16string_view text,
                                         const std::vector<ContractTarget>& targets);
// 変わらなければ空
std::optional<std::u16string> apply_contracts(const std::string& file, std::u16string_view text,
                                              const std::vector<ContractTarget>& targets);
std::optional<std::u16string> remove_contracts(std::u16string_view text);

} // namespace augur::contracts
