// Domain: contract-observation
#include "contracts/cpp_symbols.hpp"

#include "lapilli/text.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

extern "C" const TSLanguage* tree_sitter_cpp(void);

namespace augur::contracts {

namespace {

constexpr std::uint32_t unit_bytes = 2;
static_assert(std::endian::native == std::endian::little, "tree-sitter には UTF-16LE で渡す");

using Path = std::vector<std::string>;

struct Tree {
    std::u16string_view text;
    std::unique_ptr<TSTree, decltype(&ts_tree_delete)> tree{nullptr, ts_tree_delete};

    explicit Tree(std::u16string_view source) : text(source) {
        if (source.size() > std::numeric_limits<std::uint32_t>::max() / unit_bytes)
            throw std::length_error("tree-sitter could not parse the C++ source");
        const std::unique_ptr<TSParser, decltype(&ts_parser_delete)> parser(ts_parser_new(),
                                                                            ts_parser_delete);
        if (ts_parser_set_language(parser.get(), tree_sitter_cpp()))
            tree.reset(ts_parser_parse_string_encoding(
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): C API の型 (§C2.5)
                parser.get(), nullptr, reinterpret_cast<const char*>(source.data()),
                static_cast<std::uint32_t>(source.size() * unit_bytes), TSInputEncodingUTF16LE));
        if (!tree) throw std::runtime_error("tree-sitter could not parse the C++ source");
    }
};

// 木の 1 点。無いことがある (Node の null)
class Node {
public:
    Node() = default;
    Node(const Tree& tree, TSNode node) : tree_(&tree), node_(node) {}

    explicit operator bool() const { return tree_ != nullptr && !ts_node_is_null(node_); }
    [[nodiscard]] std::string_view type() const { return ts_node_type(node_); }
    [[nodiscard]] bool named() const { return ts_node_is_named(node_); }
    [[nodiscard]] std::size_t start() const { return ts_node_start_byte(node_) / unit_bytes; }
    [[nodiscard]] std::size_t end() const { return ts_node_end_byte(node_) / unit_bytes; }
    [[nodiscard]] std::size_t row() const { return ts_node_start_point(node_).row; }
    [[nodiscard]] std::string text() const {
        return lapilli::text::to_utf8(tree_->text.substr(start(), end() - start()));
    }
    [[nodiscard]] Node parent() const { return {*tree_, ts_node_parent(node_)}; }
    [[nodiscard]] Node field(std::string_view name) const {
        return {*tree_, ts_node_child_by_field_name(node_, name.data(),
                                                    static_cast<std::uint32_t>(name.size()))};
    }
    [[nodiscard]] std::vector<Node> children() const {
        std::vector<Node> out;
        TSTreeCursor cursor = ts_tree_cursor_new(node_);
        for (bool more = ts_tree_cursor_goto_first_child(&cursor); more;
             more = ts_tree_cursor_goto_next_sibling(&cursor))
            out.emplace_back(*tree_, ts_tree_cursor_current_node(&cursor));
        ts_tree_cursor_delete(&cursor);
        return out;
    }
    [[nodiscard]] std::vector<Node> named_children() const {
        std::vector<Node> out = children();
        std::erase_if(out, [](const Node& node) { return !node.named(); });
        return out;
    }
    friend bool operator==(const Node& a, const Node& b) { return ts_node_eq(a.node_, b.node_); }

private:
    const Tree* tree_ = nullptr;
    TSNode node_{};
};

template <class Test>
Node first(const std::vector<Node>& nodes, Test test) {
    const auto found = std::find_if(nodes.begin(), nodes.end(), test);
    return found == nodes.end() ? Node() : *found;
}

// 木の全部の名前つきの点を見る。結果は順番によらない使い方だけをする
template <class Visit>
void walk(const Tree& tree, Visit visit) {
    std::vector<Node> stack{{tree, ts_tree_root_node(tree.tree.get())}};
    while (!stack.empty()) {
        const Node node = stack.back();
        stack.pop_back();
        visit(node);
        for (const Node& child : node.named_children()) stack.push_back(child);
    }
}

// 宣言子を 1 段もぐる: declarator の欄、無ければ最初の子
Node inner_declarator(const Node& node) {
    if (Node next = node.field("declarator")) return next;
    return first(node.named_children(), [](const Node&) { return true; });
}

Node function_declarator(const Node& definition) {
    Node current = definition.field("declarator");
    while (current && current.type() != "function_declarator") current = inner_declarator(current);
    return current;
}

// 定義の `ns::Class::name`: 囲んでいる名前と、自分で書いた修飾
Path qualified_path(const Node& definition, const Node& declarator) {
    Path out;
    for (Node scope = definition.parent(); scope; scope = scope.parent()) {
        const std::string_view type = scope.type();
        if (type != "namespace_definition" && type != "class_specifier" &&
            type != "struct_specifier")
            continue;
        if (const Node name = scope.field("name")) out.push_back(name.text());
    }
    std::reverse(out.begin(), out.end());
    const Node written = declarator.field("declarator");
    for (const std::string& part : lapilli::text::js_split(written ? written.text() : "", "::"))
        if (std::string name = lapilli::text::js_trim(part); !name.empty())
            out.push_back(std::move(name));
    return out;
}

Path wanted_path(const std::string& symbol) {
    const std::size_t dot = symbol.find('.');
    if (dot == std::string::npos || dot == 0) return lapilli::text::js_split(symbol, "::");
    Path out = lapilli::text::js_split(symbol.substr(0, dot), "::");
    out.push_back(symbol.substr(dot + 1));
    return out;
}

bool ends_with(const Path& path, const Path& suffix) {
    return suffix.size() <= path.size() &&
           std::equal(suffix.rbegin(), suffix.rend(), path.rbegin());
}

bool word_character(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// \bco_(?:await|yield|return)\b
bool uses_coroutine(std::string_view text) {
    for (std::size_t at = text.find("co_"); at != std::string_view::npos;
         at = text.find("co_", at + 1)) {
        if (at > 0 && word_character(text[at - 1])) continue;
        std::size_t end = at;
        while (end < text.size() && word_character(text[end])) ++end;
        const std::string_view word = text.substr(at, end - at);
        if (word == "co_await" || word == "co_yield" || word == "co_return") return true;
    }
    return false;
}

// 失敗の理由は CppResolution::unsupported に入れて、空を返す
std::optional<std::string> return_type(const Node& definition, const Node& declarator,
                                       std::string& unsupported) {
    const Node type = definition.field("type");
    if (!type) {
        unsupported = "constructors and destructors have no return value to observe";
        return std::nullopt;
    }
    if (type.type() == "placeholder_type_specifier") {
        const Node trailing = first(declarator.named_children(), [](const Node& child) {
            return child.type() == "trailing_return_type";
        });
        if (trailing)
            if (const std::vector<Node> spelled = trailing.named_children(); !spelled.empty())
                return spelled.front().text();
        unsupported = "a deduced (auto) return type needs a trailing return type to be wrapped";
        return std::nullopt;
    }
    std::string out;
    for (const Node& child : definition.named_children())
        if (child.type() == "type_qualifier" && child.start() < type.start())
            out += child.text() + " ";
    out += type.text();
    // ポインタと参照は、定義と function_declarator の間にある
    for (Node current = definition.field("declarator"); current && !(current == declarator);
         current = inner_declarator(current)) {
        if (current.type() == "pointer_declarator") out += '*';
        if (current.type() == "reference_declarator") {
            const std::vector<Node> parts = current.children();
            out += parts.empty() ? "&" : parts.front().text();
        }
    }
    return out;
}

std::optional<std::vector<std::string>> parameter_names(const Node& declarator,
                                                        std::string& unsupported) {
    std::vector<std::string> names;
    const Node list = declarator.field("parameters");
    if (!list) return names;
    if (first(list.children(), [](const Node& child) { return child.type() == "..."; })) {
        unsupported = "variadic functions cannot be forwarded";
        return std::nullopt;
    }
    for (const Node& parameter : list.named_children()) {
        const std::string_view type = parameter.type();
        if (type == "variadic_parameter_declaration") {
            unsupported = "parameter packs cannot be forwarded";
            return std::nullopt;
        }
        if (type != "parameter_declaration" && type != "optional_parameter_declaration") continue;
        if (lapilli::text::js_trim(parameter.text()) == "void") continue; // f(void)
        Node current = parameter.field("declarator");
        while (current && current.type() != "identifier") {
            Node next = current.field("declarator");
            if (!next)
                next = first(current.named_children(), [](const Node& child) {
                    return child.type() == "identifier" || child.type().ends_with("_declarator");
                });
            current = next;
        }
        if (!current) {
            unsupported = "an unnamed parameter cannot be handed to the predicates";
            return std::nullopt;
        }
        names.push_back(current.text());
    }
    return names;
}

CppResolution site_of(const Node& definition, const Node& declarator) {
    CppResolution out;
    const Node body = definition.field("body");
    if (!body || body.type() != "compound_statement") {
        out.unsupported = "only definitions with a body can be wrapped";
        return out;
    }
    const auto compile_time = [](const Node& child) {
        if (child.type() == "constexpr") return true;
        const std::string text = child.text();
        return text == "consteval" || text == "constexpr";
    };
    if (first(definition.children(), compile_time)) {
        out.unsupported = "constexpr/consteval functions cannot record at runtime";
        return out;
    }
    if (uses_coroutine(body.text())) {
        out.unsupported = "coroutines cannot be wrapped in a lambda";
        return out;
    }
    auto type = return_type(definition, declarator, out.unsupported);
    if (!type) return out;
    auto parameters = parameter_names(declarator, out.unsupported);
    if (!parameters) return out;
    out.site = CppFunctionSite{definition.row() + 1, body.start() + 1, body.end() - 1,
                               std::move(*type), std::move(*parameters)};
    return out;
}

// augur::predicates・pre_only・post_only の呼び出しか
bool is_factory_call(const Node& value) {
    if (!value || value.type() != "call_expression") return false;
    const Node callee = value.field("function");
    if (!callee || callee.type() != "qualified_identifier") return false;
    std::string name = callee.text();
    if (name.starts_with("::")) name.erase(0, 2);
    return name == "augur::predicates" || name == "augur::pre_only" || name == "augur::post_only";
}

} // namespace

CppResolution resolve_cpp_symbol(std::u16string_view text, const std::string& symbol) {
    const Path wanted = wanted_path(symbol);
    const bool member = symbol.find('.') != std::string::npos;
    const Tree tree(text);
    std::vector<std::pair<Node, Node>> matches;
    walk(tree, [&](const Node& node) {
        if (node.type() != "function_definition") return;
        const Node declarator = function_declarator(node);
        if (!declarator) return;
        // クラスの中の定義は member の書き方でだけ指せる。外に書いた A::f は、クラスか名前空間かを
        // 構文では見分けられないので、どちらでもよい
        const Node parent = node.parent();
        if (!member && parent && parent.type() == "field_declaration_list") return;
        if (ends_with(qualified_path(node, declarator), wanted))
            matches.emplace_back(node, declarator);
    });
    if (matches.size() != 1) return {};
    return site_of(matches.front().first, matches.front().second);
}

std::optional<std::string> cpp_predicate_name(std::u16string_view text) {
    const Tree tree(text);
    std::vector<std::string> names;
    walk(tree, [&](const Node& node) {
        if (node.type() != "init_declarator" || !is_factory_call(node.field("value"))) return;
        const Node name = node.field("declarator");
        if (!name || name.type() != "identifier") return;
        Path path{name.text()};
        for (Node scope = node.parent(); scope; scope = scope.parent()) {
            // 関数やクラスの中の条件には、包む側から届かない
            if (scope.type() == "function_definition" || scope.type() == "field_declaration_list")
                return;
            if (scope.type() != "namespace_definition") continue;
            if (const Node space = scope.field("name")) path.push_back(space.text());
        }
        std::reverse(path.begin(), path.end());
        names.push_back(lapilli::text::js_join(path, "::"));
    });
    return names.size() == 1 ? std::optional(names.front()) : std::nullopt;
}

} // namespace augur::contracts
