// Domain: contract-proof
#include "encode.hpp"

#include <functional>
#include <optional>
#include <stdexcept>
#include <utility>
#include <z3++.h>

namespace augur::prove {
namespace {

struct Unsupported : std::runtime_error { using std::runtime_error::runtime_error; };

struct Type {
    enum Kind { boolean, integer, pointer, nothing } kind = nothing;
    unsigned bits = 0;
    bool is_signed = false;
    std::string pointee;
};

std::string trim_const(std::string name) {
    while (name.starts_with("const ")) name.erase(0, 6);
    while (name.ends_with(" const")) name.erase(name.size() - 6);
    return name;
}

Type parse_type(const std::string& written) {
    std::string name = trim_const(written);
    if (name.ends_with("*const")) name.erase(name.size() - 5);
    if (name == "void") return {};
    static const std::map<std::string, std::string> aliases{{"int8_t", "signed char"}, {"uint8_t", "unsigned char"}, {"int16_t", "short"},
        {"uint16_t", "unsigned short"}, {"int32_t", "int"}, {"uint32_t", "unsigned int"}, {"int64_t", "long"}, {"uint64_t", "unsigned long"},
        {"size_t", "unsigned long"}, {"ptrdiff_t", "long"}};
    if (const auto plain = aliases.find(name.starts_with("std::") ? name.substr(5) : name); plain != aliases.end()) name = plain->second;
    if (name == "std::nullptr_t" || name == "nullptr_t") return {Type::pointer, 0, false, "void"};
    if (name.ends_with("*")) {
        name.pop_back();
        while (name.ends_with(' ')) name.pop_back();
        return {Type::pointer, 0, false, trim_const(name)};
    }
    if (name == "bool") return {Type::boolean, 1, false, {}};
    // 幅は x86-64 Linux。Windows では long が 32 ビットなので、表を対象ごとに持つ必要がある
    static const std::map<std::string, std::pair<unsigned, bool>> widths{
        {"char", {8, true}}, {"signed char", {8, true}}, {"unsigned char", {8, false}},
        {"short", {16, true}}, {"unsigned short", {16, false}}, {"int", {32, true}},
        {"unsigned int", {32, false}}, {"long", {64, true}}, {"unsigned long", {64, false}},
        {"long long", {64, true}}, {"unsigned long long", {64, false}}};
    const auto at = widths.find(name);
    if (at == widths.end()) throw Unsupported("型 " + written);
    return {Type::integer, at->second.first, at->second.second, {}};
}

struct Value {
    z3::expr is; // 整数はビット列、bool は真偽、ポインタは「null でない」
    std::set<std::string> origins;
    bool abstracted = false;
};

struct State {
    std::map<std::string, Value> variables;
    std::set<std::string> uninitialized;
    std::vector<z3::expr> path;
    std::set<std::string> path_origins;
    bool abstracted = false;
    enum Flow { next, breaks, continues } flow = next;
};
using States = std::vector<State>;

constexpr std::size_t most_paths = 256;

class Encoder {
public:
    Encoder(const Program& program, const Function& function, Encoded& out)
        : program_(program), function_(function), out_(out) {}

    void run() {
        if (!function_.contract.post.empty()) {
            // 差し込んだ形では、条件が見る引数は本体が書き換えた後の値になる。入口の値で示すと食い違う
            std::set<std::string> names;
            changed_in(*function_.body, names);
            for (const Node* param : function_.params)
                if (names.contains(text_of(*param, "id"))) throw Unsupported("引数 " + text_of(*param, "name") + " を書き換える関数の post");
        }
        State start = bind(function_, "");
        assume_contract_pre(start);
        out_.assumed[function_.name] = smt(start.path);
        if (function_.has_contract || !in_body_pre(function_).empty())
            add("vacuous", "前提を満たす入力がある", function_.line, start, z3::expr(z().bool_val(false)));
        entry_ = start;
        States ends = run_statement(*function_.body, {start});
        for (const State& end : ends) {
            if (end.flow != State::next) throw Unsupported("ループの外の break・continue");
            if (function_.result != "void") add("ub", "値を返さずに終わらない", function_.line, end, z().bool_val(false));
            else check_post(end, nullptr, function_.line);
        }
        weak_post();
    }

private:
    z3::context& z() { return context_; }

    z3::expr fresh(const Type& type, const std::string& name) {
        switch (type.kind) {
        case Type::integer: return z().bv_const(name.c_str(), type.bits);
        case Type::boolean:
        case Type::pointer: return z().bool_const(name.c_str());
        case Type::nothing: break;
        }
        throw Unsupported("void の値");
    }
    std::string next_name(const std::string& stem) { return stem + "#" + std::to_string(++counter_); }

    // smt の文字列にして渡す。別のスレッドの別の文脈で解け、そのままキャッシュの鍵になる
    std::string smt(const std::vector<z3::expr>& terms) {
        z3::solver solver(z());
        for (const z3::expr& term : terms) solver.add(term);
        return solver.to_smt2();
    }

    void add(const std::string& kind, const std::string& what, long line, const State& state, const z3::expr& holds,
             bool abstracted = false) {
        std::vector<z3::expr> terms = state.path;
        terms.insert(terms.end(), guards_.begin(), guards_.end());
        terms.push_back(!holds);
        const std::string text = smt(terms);
        // ループの途中や呼び先の結果に触れる式は、反例が出ても本物とは限らない
        const bool rough = state.abstracted || abstracted || text.find("call#") != std::string::npos || text.find("loop#") != std::string::npos;
        out_.obligations.push_back({function_.name, what, line, kind, text, rough});
    }
    // 示すべきことを積んでから、以後は成り立つものとして進む
    void require(const std::string& kind, const std::string& what, State& state, const z3::expr& holds, bool abstracted = false) {
        if (!assuming_) add(kind, what, line_, state, holds, abstracted);
        state.path.push_back(guarded(holds));
    }
    z3::expr guarded(const z3::expr& fact) {
        z3::expr all = z().bool_val(true);
        for (const z3::expr& guard : guards_) all = all && guard;
        return z3::implies(all, fact);
    }

    State bind(const Function& function, const std::string& suffix) {
        State state;
        for (const Node* param : function.params) {
            const std::string name = text_of(*param, "name");
            const auto note = function.contract.origins.find(name);
            const bool outside = note != function.contract.origins.end() && note->second == "input";
            state.variables.insert_or_assign(text_of(*param, "id"),
                Value{fresh(parse_type(type_of(*param)), (name.empty() ? "arg" : name) + suffix),
                      outside ? std::set<std::string>{"入力 " + name} : std::set<std::string>{}, false});
        }
        return state;
    }

    static std::vector<InBody> in_body_pre(const Function& function) {
        std::vector<InBody> found;
        for (const Node& statement : children(*function.body)) {
            InBody each = in_body_contract(statement);
            if (each.kind != "pre") break;
            found.push_back(each);
        }
        return found;
    }

    // 契約の条件を、与えた値の下での真偽の式にする。条件の中で未定義動作が起きないことも示す
    z3::expr condition(const Condition& what, const std::vector<Value>& arguments, State& state) {
        State inner = state;
        inner.variables.clear();
        for (std::size_t i = 0; i < arguments.size(); ++i) inner.variables.insert_or_assign(what.params.at(i), arguments[i]);
        const std::size_t before = inner.path.size();
        const Value value = as_bool(evaluate(*what.expression, inner));
        for (std::size_t i = before; i < inner.path.size(); ++i) state.path.push_back(inner.path[i]);
        return value.is;
    }

    std::vector<Value> parameter_values(const State& state, const Function& function) {
        std::vector<Value> values;
        for (const Node* param : function.params) values.push_back(state.variables.at(text_of(*param, "id")));
        return values;
    }

    void assume_contract_pre(State& state) {
        for (const Condition& each : function_.contract.pre)
            state.path.push_back(condition(each, parameter_values(state, function_), state));
        for (const InBody& each : in_body_pre(function_)) state.path.push_back(as_bool(evaluate(*each.expression, state)).is);
    }

    void check_post(const State& end, const Value* result, long line) {
        for (const Condition& each : function_.contract.post) {
            State state = end;
            // Lorica の overlay に合わせ、条件には呼び出し側が渡した値を見せる (値渡しだけを扱うので、入口の値)
            std::vector<Value> values = parameter_values(entry_, function_);
            if (result != nullptr) values.insert(values.begin(), *result);
            line_ = line;
            const z3::expr holds = condition(each, values, state);
            add("post", each.text, line, state, holds);
        }
    }

    // 同じ引数に、契約を通る答えが 2 つあるか。あれば、契約は実装の誤りを見逃しうる
    void weak_post() {
        if (function_.contract.post.empty() || function_.result == "void") return;
        const Type type = parse_type(function_.result);
        State state = entry_;
        assuming_ = true; // 任意の答えの下での条件の中身は、この関数の誤りではない
        const Value one{fresh(type, "結果A"), {}, false}, two{fresh(type, "結果B"), {}, false};
        for (const Value& result : {one, two})
            for (const Condition& each : function_.contract.post) {
                std::vector<Value> values = parameter_values(entry_, function_);
                values.insert(values.begin(), result);
                state.path.push_back(condition(each, values, state));
            }
        add("weak", "契約だけで答えが 1 つに決まる", function_.line, state, one.is == two.is);
    }

    // ---- 文 ----
    States run_statement(const Node& node, States states) {
        States done, going;
        for (State& state : states) (state.flow == State::next ? going : done).push_back(std::move(state));
        if (const long at = offset_of(node); at >= 0) line_ = at;
        for (State& state : going)
            for (State& after : step(node, std::move(state))) done.push_back(std::move(after));
        if (done.size() > most_paths) throw Unsupported("道筋が多すぎる");
        return done;
    }

    States step(const Node& node, State state) {
        const std::string kind = text_of(node, "kind");
        if (kind == "CompoundStmt") {
            States states{std::move(state)};
            for (const Node& child : children(node)) states = run_statement(child, std::move(states));
            return states;
        }
        if (kind == "NullStmt") return {std::move(state)};
        if (kind == "DeclStmt") {
            for (const Node& child : children(node)) declare(child, state);
            return {std::move(state)};
        }
        if (kind == "ReturnStmt") {
            const long line = line_;
            if (children(node).empty()) { check_post(state, nullptr, line); return {}; }
            const Value value = evaluate(children(node)[0], state);
            check_post(state, &value, line);
            return {};
        }
        if (kind == "BreakStmt" || kind == "ContinueStmt") {
            state.flow = kind == "BreakStmt" ? State::breaks : State::continues;
            return {std::move(state)};
        }
        if (kind == "IfStmt") {
            for (const char* key : {"hasInit", "hasVar", "isConstexpr", "isConsteval"})
                if (node.contains(key)) throw Unsupported("if の中の宣言・constexpr");
            const Value value = as_bool(evaluate(children(node)[0], state));
            State other = state;
            take(state, value, true);
            take(other, value, false);
            States states = run_statement(children(node)[1], {std::move(state)});
            States rest = children(node).size() > 2 ? run_statement(children(node)[2], {std::move(other)}) : States{std::move(other)};
            states.insert(states.end(), rest.begin(), rest.end());
            return states;
        }
        if (kind == "WhileStmt") {
            if (children(node).size() != 2) throw Unsupported("while の中の宣言");
            return loop(&children(node)[0], children(node)[1], nullptr, std::move(state));
        }
        if (kind == "ForStmt") {
            const auto& parts = children(node); // 初期化・宣言・条件・進め方・本体
            if (parts.size() != 5 || !text_of(parts[1], "kind").empty()) throw Unsupported("for の形");
            States states = text_of(parts[0], "kind").empty() ? States{std::move(state)} : run_statement(parts[0], {std::move(state)});
            States all;
            for (State& each : states)
                for (State& after : loop(text_of(parts[2], "kind").empty() ? nullptr : &parts[2], parts[4],
                                         text_of(parts[3], "kind").empty() ? nullptr : &parts[3], std::move(each)))
                    all.push_back(std::move(after));
            return all;
        }
        if (const InBody contract = in_body_contract(node); !contract.kind.empty()) {
            if (contract.kind == "pre") {
                for (const InBody& each : in_body_pre(function_))
                    if (each.expression == contract.expression) return {std::move(state)}; // 入口で仮定した
                throw Unsupported("関数の先頭にない LORICA_PRE");
            }
            const Value holds = as_bool(evaluate(*contract.expression, state));
            require("assert", contract.text, state, holds.is);
            return {std::move(state)};
        }
        static const std::set<std::string> expressions{"BinaryOperator", "CompoundAssignOperator", "UnaryOperator",
            "CallExpr", "ExprWithCleanups", "ParenExpr", "CStyleCastExpr", "ImplicitCastExpr", "ConditionalOperator"};
        if (!expressions.contains(kind)) throw Unsupported("文 " + kind);
        evaluate(node, state);
        return {std::move(state)};
    }

    void take(State& state, const Value& condition, bool when) {
        state.path.push_back(when ? condition.is : !condition.is);
        state.path_origins.insert(condition.origins.begin(), condition.origins.end());
        state.abstracted |= condition.abstracted;
    }

    void declare(const Node& node, State& state) {
        if (text_of(node, "kind") != "VarDecl") throw Unsupported("宣言 " + text_of(node, "kind"));
        if (node.contains("storageClass")) throw Unsupported("static な変数");
        const Type type = parse_type(type_of(node));
        const std::string id = text_of(node, "id");
        if (children(node).empty()) {
            state.variables.insert_or_assign(id, Value{fresh(type, next_name(text_of(node, "name"))), {"未初期化"}, false});
            state.uninitialized.insert(id);
            return;
        }
        const Value value = evaluate(children(node)[0], state);
        state.variables.insert_or_assign(id, value);
        state.uninitialized.erase(id); // ループの中では同じ宣言を通り直す
    }

    void changed_in(const Node& node, std::set<std::string>& names) {
        const std::string kind = text_of(node, "kind"), code = text_of(node, "opcode");
        if (kind == "VarDecl") names.insert(text_of(node, "id"));
        if ((kind == "BinaryOperator" && code == "=") || kind == "CompoundAssignOperator" ||
            (kind == "UnaryOperator" && (code == "++" || code == "--")))
            if (const auto target = variable(children(node)[0])) names.insert(*target);
        for (const Node& child : children(node)) changed_in(child, names);
    }

    // 1 周ぶんだけ見る。変わる変数を任意の値に置き、本体の先頭の契約 (不変条件) だけを手がかりにする。
    // 出口に来るのは、1 度も回らなかったときか、不変条件が成り立つ周を終えたときのどちらか
    States loop(const Node* condition, const Node& body, const Node* advance, State state) {
        std::vector<InBody> invariants;
        for (const Node& child : children(body)) {
            const InBody each = in_body_contract(child);
            if (each.kind != "assert") break;
            invariants.push_back(each);
        }
        const long line = line_;
        const auto enter = [&](State& at, bool entering) {
            const Value value = condition == nullptr ? Value{z().bool_val(true), {}, false} : as_bool(evaluate(*condition, at));
            take(at, value, entering);
        };
        const auto check_invariants = [&](State at, const char* when) {
            for (const InBody& each : invariants) {
                const z3::expr holds = as_bool(evaluate(*each.expression, at)).is;
                line_ = line;
                require("invariant", std::string(when) + each.text, at, holds);
            }
        };
        States exits;
        State first = state;
        enter(first, true);
        check_invariants(first, "ループの前: ");
        State skipped = state;
        enter(skipped, false);
        exits.push_back(std::move(skipped));

        std::set<std::string> names;
        changed_in(body, names);
        if (condition != nullptr) changed_in(*condition, names);
        if (advance != nullptr) changed_in(*advance, names);
        State any = std::move(state);
        // どの周でも同じ道の記録は残せるが、変わる変数は入口の値とのつながりを失う
        for (const std::string& id : names) {
            const auto at = any.variables.find(id);
            if (at == any.variables.end()) continue; // 本体の中で宣言する変数
            if (any.uninitialized.contains(id)) throw Unsupported("ループの前に初期化していない変数");
            const z3::sort sort = at->second.is.get_sort();
            at->second.is = z().constant(next_name("loop").c_str(), sort);
            at->second.abstracted = true;
        }
        if (!names.empty()) any.abstracted = true;
        enter(any, true);
        for (const InBody& each : invariants) any.path.push_back(as_bool(evaluate(*each.expression, any)).is);
        for (State& end : run_statement(body, {std::move(any)})) {
            if (end.flow == State::breaks) { end.flow = State::next; exits.push_back(std::move(end)); continue; }
            end.flow = State::next;
            if (advance != nullptr) evaluate(*advance, end);
            State again = end;
            enter(again, true);
            check_invariants(std::move(again), "次の周でも: ");
            enter(end, false);
            exits.push_back(std::move(end));
        }
        return exits;
    }

    // ---- 式 ----
    std::optional<std::string> variable(const Node& node) {
        const std::string kind = text_of(node, "kind");
        if (kind == "ParenExpr") return variable(children(node)[0]);
        if (kind == "DeclRefExpr") return text_of(node.at("referencedDecl"), "id");
        if (kind == "UnaryOperator" && (text_of(node, "opcode") == "++" || text_of(node, "opcode") == "--") &&
            !node.value("isPostfix", false)) return variable(children(node)[0]);
        return std::nullopt;
    }

    Value read(const Node& place, State& state) {
        const std::string kind = text_of(place, "kind");
        if (kind == "ParenExpr") return read(children(place)[0], state);
        if (kind == "ImplicitCastExpr" && text_of(place, "castKind") == "NoOp") return read(children(place)[0], state);
        if (kind == "DeclRefExpr") {
            const std::string id = text_of(place.at("referencedDecl"), "id"), name = text_of(place.at("referencedDecl"), "name");
            const auto at = state.variables.find(id);
            if (at == state.variables.end()) // 広域の変数。読むたびに別の値かもしれない
                return {fresh(parse_type(type_of(place)), next_name(name)), {"広域変数 " + name}, false};
            if (state.uninitialized.contains(id)) require("uninit", name + " を読む前に値が入っている", state, z().bool_val(false));
            return at->second;
        }
        if (kind == "UnaryOperator" && text_of(place, "opcode") == "*") {
            dereference(children(place)[0], state);
            return {fresh(parse_type(type_of(place)), next_name("指す先")), {"ポインタの指す先"}, false};
        }
        if (kind == "UnaryOperator" || kind == "BinaryOperator" || kind == "CompoundAssignOperator") return evaluate(place, state);
        throw Unsupported("読み取り " + kind);
    }

    void dereference(const Node& pointer, State& state) {
        const Value value = evaluate(pointer, state);
        const Node* named = &pointer;
        while (!children(*named).empty()) named = &children(*named)[0];
        const std::string name = named->contains("referencedDecl") ? text_of(named->at("referencedDecl"), "name") : "ポインタ";
        require("null", name + " が null でない", state, value.is, value.abstracted);
    }

    Value write(const Node& place, const Value& value, State& state) {
        if (!guards_.empty()) throw Unsupported("&&・||・?: の中の代入");
        if (text_of(place, "kind") == "ParenExpr") return write(children(place)[0], value, state);
        if (text_of(place, "kind") == "UnaryOperator" && text_of(place, "opcode") == "*") {
            dereference(children(place)[0], state); // & を扱わないので、手元の変数には届かない
            return value;
        }
        const auto id = variable(place);
        if (!id || !state.variables.contains(*id)) throw Unsupported("代入先");
        state.variables.insert_or_assign(*id, value);
        state.uninitialized.erase(*id);
        return value;
    }

    Value as_bool(Value value) {
        if (value.is.is_bv()) value.is = value.is != z().bv_val(0, value.is.get_sort().bv_size());
        return value;
    }

    Value convert(Value value, const Type& from, const Type& to) {
        if (to.kind == Type::boolean) return as_bool(std::move(value));
        if (to.kind != Type::integer) throw Unsupported("型の変換");
        if (from.kind == Type::boolean) {
            value.is = z3::ite(value.is, z().bv_val(1, to.bits), z().bv_val(0, to.bits));
            return value;
        }
        if (from.kind != Type::integer) throw Unsupported("型の変換");
        if (to.bits > from.bits) value.is = from.is_signed ? z3::sext(value.is, to.bits - from.bits) : z3::zext(value.is, to.bits - from.bits);
        if (to.bits < from.bits) value.is = value.is.extract(to.bits - 1, 0);
        return value;
    }

    Value evaluate(const Node& node, State& state) {
        const std::string kind = text_of(node, "kind");
        if (kind == "ParenExpr" || kind == "ExprWithCleanups" || kind == "MaterializeTemporaryExpr" || kind == "ConstantExpr")
            return evaluate(children(node).at(0), state);
        if (kind == "IntegerLiteral") return {z().bv_val(text_of(node, "value").c_str(), parse_type(type_of(node)).bits), {}, false};
        if (kind == "CXXBoolLiteralExpr") return {z().bool_val(node.at("value").get<bool>()), {}, false};
        if (kind == "CXXNullPtrLiteralExpr") return {z().bool_val(false), {}, false};
        if (kind == "ImplicitCastExpr" || kind == "CStyleCastExpr" || kind == "CXXStaticCastExpr" || kind == "CXXFunctionalCastExpr") {
            const std::string cast = text_of(node, "castKind");
            const Node& from = children(node).at(0);
            if (cast == "LValueToRValue") return read(from, state);
            if (cast == "NoOp") return evaluate(from, state);
            if (cast == "NullToPointer") return {z().bool_val(false), {}, false};
            if (cast == "PointerToBoolean") return evaluate(from, state);
            if (cast == "IntegralCast" || cast == "IntegralToBoolean")
                return convert(evaluate(from, state), parse_type(type_of(from)), parse_type(type_of(node)));
            throw Unsupported("変換 " + cast);
        }
        if (kind == "UnaryOperator") return unary(node, state);
        if (kind == "BinaryOperator") return binary(node, state);
        if (kind == "CompoundAssignOperator") {
            const Type own = parse_type(type_of(children(node)[0]));
            const Type wide = parse_type(text_of(node.at("computeLHSType"), "qualType"));
            const Type done = parse_type(text_of(node.at("computeResultType"), "qualType"));
            const Value right = evaluate(children(node)[1], state); // C++17: 右が先
            const Value left = convert(read(children(node)[0], state), own, wide);
            std::string code = text_of(node, "opcode");
            code.pop_back();
            return write(children(node)[0], convert(arithmetic(code, left, right, wide, state), done, own), state);
        }
        if (kind == "ConditionalOperator") {
            const Value chosen = as_bool(evaluate(children(node)[0], state));
            guards_.push_back(chosen.is);
            const Value yes = evaluate(children(node)[1], state);
            guards_.back() = !chosen.is;
            const Value no = evaluate(children(node)[2], state);
            guards_.pop_back();
            Value merged = join(z3::ite(chosen.is, yes.is, no.is), yes, no);
            merged.origins.insert(chosen.origins.begin(), chosen.origins.end());
            merged.abstracted |= chosen.abstracted;
            return merged;
        }
        if (kind == "CallExpr") return call(node, state);
        if (kind == "DeclRefExpr") return read(node, state); // const 参照で受けた値
        throw Unsupported("式 " + kind);
    }

    static Value join(z3::expr is, const Value& a, const Value& b) {
        Value value{std::move(is), a.origins, a.abstracted || b.abstracted};
        value.origins.insert(b.origins.begin(), b.origins.end());
        return value;
    }

    Value unary(const Node& node, State& state) {
        const std::string code = text_of(node, "opcode");
        const Node& operand = children(node)[0];
        if (code == "++" || code == "--") {
            const Type type = parse_type(type_of(operand));
            if (type.kind != Type::integer) throw Unsupported("ポインタの計算");
            const Value before = read(operand, state);
            const Type wide = type.bits < 32 ? Type{Type::integer, 32, true, {}} : type;
            const Value one{z().bv_val(1, wide.bits), {}, false};
            const Value after = convert(arithmetic(code == "++" ? "+" : "-", convert(before, type, wide), one, wide, state), wide, type);
            write(operand, after, state);
            return node.value("isPostfix", false) ? before : after;
        }
        if (code == "&") throw Unsupported("変数の番地");
        if (code == "*") return read(node, state);
        Value value = evaluate(operand, state);
        if (code == "!") { value = as_bool(std::move(value)); value.is = !value.is; return value; }
        const Type type = parse_type(type_of(node));
        if (code == "+") return value;
        if (code == "~") { value.is = ~value.is; return value; }
        if (code == "-") return arithmetic("-", {z().bv_val(0, type.bits), {}, false}, value, type, state);
        throw Unsupported("演算 " + code);
    }

    // C++ が順序を決めていない並びの中で値を変えると、決めた順での証明は正しくない
    void no_change(const Node& node) {
        std::set<std::string> names;
        changed_in(node, names);
        if (!names.empty()) throw Unsupported("順序の決まらない式の中の代入");
    }

    Value binary(const Node& node, State& state) {
        const std::string code = text_of(node, "opcode");
        const Node &left = children(node)[0], &right = children(node)[1];
        if (code != "=" && code != ",") { no_change(left); no_change(right); }
        if (code == "=") { const Value value = evaluate(right, state); return write(left, value, state); }
        if (code == ",") { evaluate(left, state); return evaluate(right, state); }
        if (code == "&&" || code == "||") {
            const Value a = as_bool(evaluate(left, state));
            guards_.push_back(code == "&&" ? a.is : !a.is);
            const Value b = as_bool(evaluate(right, state));
            guards_.pop_back();
            return join(code == "&&" ? (a.is && b.is) : (a.is || b.is), a, b);
        }
        const Value a = evaluate(left, state), b = evaluate(right, state);
        const Type type = parse_type(type_of(left));
        static const std::set<std::string> compares{"==", "!=", "<", "<=", ">", ">="};
        if (!compares.contains(code)) return arithmetic(code, a, b, parse_type(type_of(node)), state);
        if (type.kind == Type::pointer) {
            // 両方 null なら等しい。片方だけ null なら違う。両方あるときは分からない
            if (code != "==" && code != "!=") throw Unsupported("ポインタの大小");
            const z3::expr same = z3::ite(a.is && b.is, z().bool_const(next_name("同じ番地").c_str()), a.is == b.is);
            return join(code == "==" ? same : !same, a, b);
        }
        if (code == "==") return join(a.is == b.is, a, b);
        if (code == "!=") return join(a.is != b.is, a, b);
        if (type.kind != Type::integer) throw Unsupported("比べる型");
        const bool s = type.is_signed;
        if (code == "<") return join(s ? a.is < b.is : z3::ult(a.is, b.is), a, b);
        if (code == "<=") return join(s ? a.is <= b.is : z3::ule(a.is, b.is), a, b);
        if (code == ">") return join(s ? a.is > b.is : z3::ugt(a.is, b.is), a, b);
        return join(s ? a.is >= b.is : z3::uge(a.is, b.is), a, b);
    }

    Value arithmetic(const std::string& code, const Value& a, const Value& b, const Type& type, State& state) {
        if (type.kind != Type::integer) throw Unsupported("計算する型");
        const bool s = type.is_signed, rough = a.abstracted || b.abstracted;
        const z3::expr zero = z().bv_val(0, type.bits);
        const auto fits = [&](const z3::expr& holds) { if (s) require("ub", code + " があふれない", state, holds, rough); };
        if (code == "+") { fits(z3::bvadd_no_overflow(a.is, b.is, true) && z3::bvadd_no_underflow(a.is, b.is)); return join(a.is + b.is, a, b); }
        if (code == "-") { fits(z3::bvsub_no_overflow(a.is, b.is) && z3::bvsub_no_underflow(a.is, b.is, true)); return join(a.is - b.is, a, b); }
        if (code == "*") { fits(z3::bvmul_no_overflow(a.is, b.is, true) && z3::bvmul_no_underflow(a.is, b.is)); return join(a.is * b.is, a, b); }
        if (code == "/" || code == "%") {
            require("ub", "0 で割らない", state, b.is != zero, rough);
            const z3::expr least = z3::shl(z().bv_val(1, type.bits), z().bv_val(type.bits - 1, type.bits));
            fits(!(a.is == least && b.is == ~zero));
            if (code == "/") return join(s ? a.is / b.is : z3::udiv(a.is, b.is), a, b);
            return join(s ? z3::srem(a.is, b.is) : z3::urem(a.is, b.is), a, b);
        }
        if (code == "&") return join(a.is & b.is, a, b);
        if (code == "|") return join(a.is | b.is, a, b);
        if (code == "^") return join(a.is ^ b.is, a, b);
        if (code == "<<" || code == ">>") {
            const unsigned width = b.is.get_sort().bv_size();
            require("ub", "ずらす数が幅より小さい", state, z3::ult(b.is, z().bv_val(type.bits, width)), rough);
            const z3::expr by = width < type.bits ? z3::zext(b.is, type.bits - width) : width > type.bits ? b.is.extract(type.bits - 1, 0) : b.is;
            if (code == "<<") return join(z3::shl(a.is, by), a, b);
            return join(s ? z3::ashr(a.is, by) : z3::lshr(a.is, by), a, b);
        }
        throw Unsupported("演算 " + code);
    }

    Value call(const Node& node, State& state) {
        const Node* named = &children(node)[0];
        while (!children(*named).empty() && !named->contains("referencedDecl")) named = &children(*named)[0];
        if (!named->contains("referencedDecl")) throw Unsupported("呼び先が決まらない呼び出し");
        const std::string name = text_of(named->at("referencedDecl"), "name");
        const auto at = program_.functions.find(name);
        if (at == program_.functions.end() || !at->second.ids.contains(text_of(named->at("referencedDecl"), "id")))
            throw Unsupported("定義が見えない関数 " + name);
        const Function& callee = at->second;
        std::vector<Value> arguments;
        for (std::size_t i = 1; i < children(node).size(); ++i) {
            no_change(children(node)[i]);
            arguments.push_back(evaluate(children(node)[i], state));
        }
        if (arguments.size() != callee.params.size()) throw Unsupported("引数の数");
        bool rough = false;
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            rough |= arguments[i].abstracted;
            const std::string param = text_of(*callee.params[i], "name");
            std::vector<z3::expr> terms = state.path;
            terms.insert(terms.end(), guards_.begin(), guards_.end());
            terms.push_back(z().constant("渡す値", arguments[i].is.get_sort()) == arguments[i].is);
            out_.passed.push_back({function_.name, name, param, i, arguments[i].origins, smt(terms)});
        }
        const std::vector<InBody> own = in_body_pre(callee);
        const bool has_contract = callee.has_contract || !own.empty();
        for (const Condition& each : callee.contract.pre)
            require("call-pre", name + " の前提: " + each.text, state, condition(each, arguments, state), rough);
        for (const InBody& each : own) {
            State inner = state;
            for (std::size_t i = 0; i < arguments.size(); ++i) inner.variables.insert_or_assign(text_of(*callee.params[i], "id"), arguments[i]);
            const z3::expr holds = as_bool(evaluate(*each.expression, inner)).is;
            require("call-pre", name + " の前提: " + each.text, state, holds, rough);
        }
        out_.callees[function_.name].insert(name); // 契約が無くても、中の未定義動作はこの関数にも及ぶ
        if (callee.result == "void") return {z().bool_val(true), {}, false};
        Value result{fresh(parse_type(callee.result), next_name("call")), {}, true};
        if (!has_contract || callee.contract.post.empty()) result.origins.insert("契約の無い結果 " + name);
        std::vector<Value> values = arguments;
        values.insert(values.begin(), result);
        const bool before = std::exchange(assuming_, true); // 条件の中の未定義動作は、呼び先の側で示す
        for (const Condition& each : callee.contract.post) {
            const z3::expr holds = condition(each, values, state);
            state.path.push_back(guarded(holds));
        }
        assuming_ = before;
        return result;
    }

    const Program& program_;
    const Function& function_;
    Encoded& out_;
    z3::context context_;
    std::vector<z3::expr> guards_;
    State entry_;
    bool assuming_ = false;
    long line_ = 0;
    int counter_ = 0;
};

} // namespace

Encoded encode(const Program& program) {
    Encoded out;
    for (const auto& [name, function] : program.functions) {
        const std::size_t before = out.obligations.size(), passed = out.passed.size();
        const auto broken = [&](const std::string& why) {
            // 途中まで作った式は残さない。一部だけ示して「証明した」と読ませないため
            out.obligations.resize(before);
            out.passed.resize(passed);
            out.unsupported[name] = why;
        };
        try {
            for (const std::string& problem : program.problems)
                if (problem.starts_with(name + ":")) throw Unsupported(problem.substr(name.size() + 2));
            Encoder(program, function, out).run();
        } catch (const Unsupported& reason) { broken(reason.what()); }
        catch (const z3::exception& reason) { broken(std::string("Z3: ") + reason.msg()); }
        catch (const std::exception& reason) { broken(std::string("構文木の形: ") + reason.what()); }
    }
    return out;
}

} // namespace augur::prove
