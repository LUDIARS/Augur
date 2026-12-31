// Domain: contract-proof
#include "ast.hpp"

#include <functional>

namespace augur::prove {

const std::vector<Node>& children(const Node& node) {
    static const std::vector<Node> none;
    const auto at = node.find("inner");
    return at == node.end() ? none : at->get_ref<const std::vector<Node>&>();
}

std::string text_of(const Node& node, const char* key) {
    const auto at = node.find(key);
    return at != node.end() && at->is_string() ? at->get<std::string>() : std::string();
}

std::string type_of(const Node& node) {
    const auto at = node.find("type");
    if (at == node.end()) return {};
    const std::string plain = text_of(*at, "desugaredQualType");
    return plain.empty() ? text_of(*at, "qualType") : plain;
}

long offset_of(const Node& node) {
    const auto range = node.find("range");
    if (range == node.end() || !range->contains("begin")) return -1;
    const Node& begin = (*range)["begin"];
    const Node& at = begin.contains("expansionLoc") ? begin["expansionLoc"] : begin;
    return at.value("offset", -1L);
}

namespace {

const Node* find(const Node& node, const std::function<bool(const Node&)>& wanted) {
    if (wanted(node)) return &node;
    for (const Node& child : children(node))
        if (const Node* hit = find(child, wanted)) return hit;
    return nullptr;
}

const Node* find_kind(const Node& node, const char* kind) {
    return find(node, [&](const Node& each) { return text_of(each, "kind") == kind; });
}

std::string literal(const Node& node) {
    const Node* hit = find_kind(node, "StringLiteral");
    if (hit == nullptr) return {};
    // clang は ASCII 以外を \\343 のような 8 進で書く
    const std::string quoted = text_of(*hit, "value");
    std::string out;
    for (std::size_t i = 1; i + 1 < quoted.size(); ++i) {
        if (quoted[i] != '\\') { out += quoted[i]; continue; }
        const char next = quoted[++i];
        if (next < '0' || next > '7') { out += next == 'n' ? '\n' : next == 't' ? '\t' : next; continue; }
        int code = 0;
        std::size_t digits = 0;
        for (; digits < 3 && i < quoted.size() && quoted[i] >= '0' && quoted[i] <= '7'; ++digits, ++i) code = code * 8 + (quoted[i] - '0');
        --i;
        out += static_cast<char>(code);
    }
    return out;
}

// ラムダの引数と、ただ 1 つの return の式。ほかの文があれば読めない
bool read_lambda(const Node& argument, Condition& into) {
    const Node* lambda = find_kind(argument, "LambdaExpr");
    if (lambda == nullptr) return false;
    const Node* method = find(*lambda, [](const Node& each) {
        return text_of(each, "kind") == "CXXMethodDecl" && text_of(each, "name") == "operator()"; });
    if (method == nullptr) return false;
    for (const Node& child : children(*method)) {
        if (text_of(child, "kind") == "ParmVarDecl") {
            into.params.push_back(text_of(child, "id"));
            into.types.push_back(type_of(child));
        }
        if (text_of(child, "kind") != "CompoundStmt") continue;
        if (children(child).size() != 1 || text_of(children(child)[0], "kind") != "ReturnStmt") return false;
        into.expression = &children(children(child)[0])[0];
    }
    return into.expression != nullptr;
}

// ….pre(λ, "…").post(λ, "…") を外側から順にたどる
void read_chain(const Node& node, const std::string& name, Contract& contract, std::vector<std::string>& problems) {
    if (text_of(node, "kind") != "CallExpr" && text_of(node, "kind") != "CXXMemberCallExpr") {
        for (const Node& child : children(node)) read_chain(child, name, contract, problems);
        return;
    }
    const Node& callee = children(node).at(0);
    std::string member = text_of(callee, "member");
    if (member.empty()) member = text_of(callee, "name");
    read_chain(callee, name, contract, problems);
    if (member != "pre" && member != "post") return;
    Condition condition;
    if (children(node).size() != 3 || !read_lambda(children(node)[1], condition)) {
        problems.push_back(name + ": " + member + " の条件が「1 つの式を返すラムダ」でないので読めない");
        return;
    }
    condition.text = literal(children(node)[2]);
    (member == "pre" ? contract.pre : contract.post).push_back(std::move(condition));
}

void read_origins(const Node& node, Contract& contract) {
    if (text_of(node, "kind") == "InitListExpr" && type_of(node).find("value_note") != std::string::npos &&
        type_of(node).find('[') == std::string::npos) {
        const Node* from = find_kind(node, "DeclRefExpr");
        if (from != nullptr) contract.origins[literal(node)] = text_of(from->at("referencedDecl"), "name");
        return;
    }
    for (const Node& child : children(node)) read_origins(child, contract);
}

void collect_contracts(const Node& node, std::map<std::string, Contract>& found, std::vector<std::string>& problems) {
    for (const Node& child : children(node)) {
        if (text_of(child, "kind") != "VarDecl") continue;
        const std::string name = text_of(child, "name");
        if (name.ends_with("_values")) {
            read_origins(child, found[name.substr(0, name.size() - 7)]);
        } else if (const Node* body = find_kind(child, "ReturnStmt")) {
            Contract& contract = found[name];
            read_chain(*body, name, contract, problems);
            if (contract.pre.empty() && contract.post.empty()) problems.push_back(name + ": 契約から条件を 1 つも読めない");
        } else {
            found[name];
            problems.push_back(name + ": 契約の形ではない (別の契約の写しも読めない)");
        }
    }
}

} // namespace

InBody in_body_contract(const Node& statement) {
    const Node* node = &statement;
    if (text_of(*node, "kind") == "ExprWithCleanups") node = &children(*node).at(0);
    if (text_of(*node, "kind") != "CallExpr") return {};
    const Node* callee = find_kind(children(*node).at(0), "DeclRefExpr");
    if (callee == nullptr || text_of(callee->at("referencedDecl"), "name") != "check") return {};
    const Node* kind = find_kind(children(*node).at(1), "DeclRefExpr");
    if (kind == nullptr) return {};
    if (type_of(*kind) != "lorica::contracts::assertion_kind") return {};
    const Node* call = find(children(*node).at(2), [](const Node& each) {
        if (text_of(each, "kind") != "CallExpr") return false;
        const Node* to = find_kind(children(each).at(0), "DeclRefExpr");
        return to != nullptr && text_of(to->at("referencedDecl"), "name") == "holds"; });
    if (call == nullptr) return {};
    return {text_of(kind->at("referencedDecl"), "name"), &children(*call).at(1), literal(children(*node).at(3))};
}

Program load(const std::string& json_text) {
    Program program;
    std::size_t at = 0;
    while ((at = json_text.find('{', at)) != std::string::npos) {
        // 続けて並ぶ JSON を 1 つずつ読む。閉じ括弧は行頭にある (clang の整形)
        const std::size_t end = json_text.find("\n}\n", at);
        const std::size_t stop = end == std::string::npos ? json_text.size() : end + 2;
        program.documents.push_back(Node::parse(json_text.begin() + static_cast<std::ptrdiff_t>(at),
                                                json_text.begin() + static_cast<std::ptrdiff_t>(stop)));
        at = stop;
    }
    std::map<std::string, Contract> contracts;
    std::map<std::string, std::set<std::string>> declared; // 関数の印 (mangledName) → id
    for (const Node& document : program.documents)
        if (text_of(document, "kind") == "FunctionDecl") declared[text_of(document, "mangledName")].insert(text_of(document, "id"));
    for (const Node& document : program.documents) {
        const std::string kind = text_of(document, "kind"), name = text_of(document, "name");
        if (kind == "NamespaceDecl" && name == "contract") collect_contracts(document, contracts, program.problems);
        if (kind != "FunctionDecl") continue;
        Function function;
        function.name = name;
        function.ids = declared[text_of(document, "mangledName")];
        for (const Node& child : children(document)) {
            if (text_of(child, "kind") == "ParmVarDecl") function.params.push_back(&child);
            if (text_of(child, "kind") == "CompoundStmt") function.body = &child;
        }
        const std::string type = type_of(document);
        function.result = type.substr(0, type.find(" ("));
        function.in_header = document.contains("loc") && document["loc"].contains("includedFrom");
        function.line = offset_of(document);
        if (function.body == nullptr) continue;
        if (program.functions.contains(name)) {
            program.problems.push_back(name + ": 同じ名前の関数が 2 つある (多重定義は見分けられない)");
            continue;
        }
        program.functions.emplace(name, std::move(function));
    }
    for (auto& [name, contract] : contracts) {
        const auto to = program.functions.find(name);
        if (to == program.functions.end()) {
            program.problems.push_back(name + ": 契約の相手の関数が無い");
            continue;
        }
        // 型が違うと、実行時には変換が入る。黙って読み替えず、同じ型で書いてもらう
        const auto plain = [](std::string type) {
            if (type.starts_with("const ") && type.find('*') == std::string::npos) type.erase(0, 6);
            if (type.ends_with(" &")) type.erase(type.size() - 2);
            return type;
        };
        std::vector<std::string> types;
        for (const Node* param : to->second.params) types.push_back(plain(type_of(*param)));
        const auto check = [&](const Condition& each, const char* which, std::vector<std::string> wanted) {
            std::vector<std::string> written;
            for (const std::string& type : each.types) written.push_back(plain(type));
            if (written != wanted) program.problems.push_back(name + ": " + which + " の引数の型が関数と違う");
        };
        for (const Condition& each : contract.pre) check(each, "pre", types);
        std::vector<std::string> with_result = types;
        if (to->second.result != "void") with_result.insert(with_result.begin(), plain(to->second.result));
        for (const Condition& each : contract.post) check(each, "post", with_result);
        for (const auto& [param, from] : contract.origins) {
            bool known = false;
            for (const Node* each : to->second.params) known |= text_of(*each, "name") == param;
            if (!known) program.problems.push_back(name + ": 出どころを書いた引数 " + param + " が無い");
        }
        to->second.contract = std::move(contract);
        to->second.has_contract = true;
    }
    return program;
}

} // namespace augur::prove
