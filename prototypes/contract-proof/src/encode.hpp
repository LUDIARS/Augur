// Domain: contract-proof
#pragma once
// 関数ごとに「証明すべき式」を作る。呼び先は中を見ず、その契約だけを使う。
// だから関数どうしは独立で、並べて解ける (借用検査器と同じ単位)
#include "ast.hpp"

#include <set>
#include <string>
#include <vector>

namespace augur::prove {

struct Obligation {
    std::string function;
    std::string what;
    long line = 0; // バイト数
    std::string kind;        // post・call-pre・assert・invariant・ub・null・uninit・vacuous・weak
    std::string smt;         // 反例を探す式。unsat なら成り立つ
    bool abstracted = false; // ループや呼び先の結果を大きめに見積もった道筋。反例は本物とは限らない
};

// 呼び出し側が渡す値。範囲と出どころのヒントに使う
struct Passed {
    std::string caller, callee, param;
    std::size_t index = 0;
    std::set<std::string> origins; // 空なら、定数と契約から分かる値だけ
    std::string smt;
};

struct Encoded {
    std::vector<Obligation> obligations;
    std::vector<Passed> passed;
    std::map<std::string, std::string> unsupported;       // 関数 → 読めない所。証明とは呼ばない
    std::map<std::string, std::set<std::string>> callees; // 契約を使った呼び先
    std::map<std::string, std::string> assumed;           // 関数 → 前提だけの式。引数の境界値を出すのに使う
};

Encoded encode(const Program& program);

} // namespace augur::prove
