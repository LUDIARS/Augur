// Domain: contract-proof
#pragma once
// clang の構文木 (JSON) から、関数・契約・値の出どころを集める
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

namespace augur::prove {

using Node = nlohmann::json;

struct Condition {
    std::vector<std::string> params; // 引数の id。順番で渡す
    std::vector<std::string> types;
    const Node* expression = nullptr;
    std::string text;
};

struct Contract {
    std::vector<Condition> pre, post;
    std::map<std::string, std::string> origins; // 引数名 → input・nullable・derived
};

struct Function {
    std::string name;
    std::set<std::string> ids; // 定義と、前もっての宣言
    std::vector<const Node*> params;
    std::string result;
    const Node* body = nullptr;
    long line = 0; // ファイルの先頭からのバイト数。表示のときに行へ直す
    bool in_header = false;
    Contract contract;
    bool has_contract = false;
};

struct Program {
    std::vector<Node> documents;
    std::map<std::string, Function> functions; // 名前 → 定義
    std::vector<std::string> problems;         // 読めなかった契約。黙って捨てない
};

Program load(const std::string& json_text);
std::string text_of(const Node& node, const char* key);
std::string type_of(const Node& node);
long offset_of(const Node& node);
// Lorica の PRE・ASSERT・POST の呼び出しなら、その種類と条件の式
struct InBody {
    std::string kind;
    const Node* expression = nullptr;
    std::string text;
};
InBody in_body_contract(const Node& statement);
const std::vector<Node>& children(const Node& node);

} // namespace augur::prove
