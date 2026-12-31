// Domain: contract-proof
// augur prove の試作: prove [選択肢] <ファイル> -- <clang の引数>
#include "encode.hpp"
#include "solve.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

namespace {
using namespace augur::prove;

std::string quoted(const std::string& word) {
    std::string out = "'";
    for (const char c : word) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// 式の幅と符号に合わせて、反例の値を C++ の値として書く
std::string spelled(const std::string& raw, const std::string& type) {
    if (type.ends_with("*")) return raw == "0" ? "null" : "null でない";
    if (type == "bool") return raw == "0" ? "false" : "true";
    if (type.find("unsigned") != std::string::npos) return raw;
    const unsigned long long value = std::stoull(raw);
    const unsigned bits = type.find("long") != std::string::npos ? 64 : type.find("short") != std::string::npos ? 16
                          : type.find("char") != std::string::npos ? 8 : 32;
    if (bits == 64) return std::to_string(static_cast<long long>(value));
    const unsigned long long half = 1ULL << (bits - 1);
    return std::to_string(value >= half ? static_cast<long long>(value) - static_cast<long long>(half * 2) : static_cast<long long>(value));
}

std::string example_text(const Function& function, const Answer& answer, std::vector<std::string>* values = nullptr) {
    std::string text;
    for (const Node* param : function.params) {
        const std::string name = text_of(*param, "name");
        const auto at = answer.example.find(name);
        const std::string value = spelled(at == answer.example.end() ? "0" : at->second, type_of(*param));
        text += (text.empty() ? "" : ", ") + name + "=" + value;
        if (values != nullptr) values->push_back(value);
    }
    return text;
}

struct Options {
    std::string file, scope, replay, json;
    std::vector<std::string> flags;
    Solver solver;
};

int run(const Options& options) {
    using clock = std::chrono::steady_clock;
    const auto began = clock::now();
    std::string command = "clang++ -fsyntax-only -Xclang -ast-dump=json -Xclang " + quoted("-ast-dump-filter=" + options.scope + "::");
    for (const std::string& flag : options.flags) command += " " + quoted(flag);
    FILE* pipe = popen((command + " " + quoted(options.file)).c_str(), "r");
    if (pipe == nullptr) return 2;
    std::string text;
    std::array<char, 1 << 16> block;
    for (std::size_t got; (got = fread(block.data(), 1, block.size(), pipe)) > 0;) text.append(block.data(), got);
    if (pclose(pipe) != 0) { std::cerr << "clang が失敗した\n"; return 2; }
    const Program program = load(text);
    const auto parsed = clock::now();
    const Encoded encoded = encode(program);
    const auto written = clock::now();
    std::vector<std::string> questions;
    for (const Obligation& each : encoded.obligations) questions.push_back(each.smt);
    const std::vector<Answer> answers = solve(questions, options.solver);
    const auto solved = clock::now();

    // 自分の分がすべて示せた関数から、示せていない呼び先を使うものを外していく
    std::map<std::string, std::string> state;
    for (const auto& [name, function] : program.functions) state[name] = encoded.unsupported.contains(name) ? "対象外" : "証明済み";
    for (std::size_t i = 0; i < answers.size(); ++i) {
        const Obligation& each = encoded.obligations[i];
        if (each.kind == "weak") continue;
        std::string& now = state[each.function];
        const bool good = each.kind == "vacuous" ? answers[i].verdict == Verdict::fails : answers[i].verdict == Verdict::holds;
        if (good || now == "反例あり") continue;
        const bool certain = each.kind == "vacuous" ? answers[i].verdict == Verdict::holds : answers[i].verdict == Verdict::fails && !each.abstracted;
        now = certain ? "反例あり" : "不明";
    }
    for (bool moved = true; moved;) {
        moved = false;
        for (const auto& [caller, callees] : encoded.callees)
            for (const std::string& callee : callees)
                if (state[caller] == "証明済み" && state[callee] != "証明済み") { state[caller] = "条件つき"; moved = true; }
    }

    std::ifstream source(options.file, std::ios::binary);
    const std::string code((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
    const auto line_at = [&](const Function& function, long offset) {
        if (function.in_header || offset < 0) return std::string("ヘッダ");
        const auto end = code.begin() + std::min<std::ptrdiff_t>(offset, static_cast<std::ptrdiff_t>(code.size()));
        return std::to_string(std::count(code.begin(), end, '\n') + 1) + " 行";
    };
    nlohmann::ordered_json report{{"file", options.file}, {"functions", nlohmann::ordered_json::array()}};
    std::vector<std::pair<const Function*, std::vector<std::string>>> replays;
    for (const std::string& problem : program.problems) std::cout << "!! 契約を読めない: " << problem << "\n";
    for (const auto& [name, function] : program.functions) {
        nlohmann::ordered_json entry{{"name", name}, {"state", state[name]}, {"findings", nlohmann::ordered_json::array()}, {"values", nlohmann::ordered_json::array()}};
        std::cout << "\n■ " << name << "  [" << state[name] << "]\n";
        const auto find = [&](const std::string& kind, const std::string& line) {
            std::cout << "  " << line << "\n";
            entry["findings"].push_back({{"kind", kind}, {"text", line}});
        };
        if (encoded.unsupported.contains(name)) find("unsupported", "読めない: " + encoded.unsupported.at(name));
        if (state[name] == "条件つき")
            for (const std::string& callee : encoded.callees.at(name))
                if (state[callee] != "証明済み") find("depends", "呼び先 " + callee + " が示せるまで確定しない");
        std::size_t good = 0;
        for (std::size_t i = 0; i < answers.size(); ++i) {
            const Obligation& each = encoded.obligations[i];
            if (each.function != name) continue;
            const std::string at = line_at(function, each.line) + " " + each.what;
            if (each.kind == "vacuous") {
                if (answers[i].verdict == Verdict::holds) find("vacuous", "前提がどの入力でも成り立たない。証明は中身が無い");
                continue;
            }
            if (each.kind == "weak") {
                if (answers[i].verdict == Verdict::fails)
                    find("weak", "契約が緩い: " + example_text(function, answers[i]) + " のとき、結果が " +
                        spelled(answers[i].example.count("結果A") ? answers[i].example.at("結果A") : "0", function.result) + " でも " +
                        spelled(answers[i].example.count("結果B") ? answers[i].example.at("結果B") : "0", function.result) + " でも通る");
                continue;
            }
            if (answers[i].verdict == Verdict::holds) { ++good; continue; }
            if (answers[i].verdict == Verdict::unknown) { find("timeout", "時間切れ: " + at); continue; }
            std::vector<std::string> values;
            const std::string example = example_text(function, answers[i], &values);
            find(each.abstracted ? "unproved" : "counterexample",
                 (each.abstracted ? "示せない (不変条件か呼び先の契約が足りない可能性): " : "反例: ") + at + (example.empty() ? "" : "  " + example));
            if (!each.abstracted && function.has_contract) replays.emplace_back(&function, values);
        }
        std::cout << "  示せた条件 " << good << "\n";
        for (std::size_t p = 0; p < function.params.size(); ++p) {
            const std::string param = text_of(*function.params[p], "name"), type = type_of(*function.params[p]);
            const auto note = function.contract.origins.find(param);
            const std::string declared = note == function.contract.origins.end() ? "" : note->second;
            std::set<std::string> outside;
            std::optional<Range> seen;
            bool whole = true;
            std::size_t calls = 0;
            const bool is_signed = type.find("unsigned") == std::string::npos;
            const bool is_number = !type.ends_with("*") && type != "bool";
            for (const Passed& each : encoded.passed) {
                if (each.callee != name || each.index != p) continue;
                ++calls;
                outside.insert(each.origins.begin(), each.origins.end());
                const auto range = is_number ? range_of(each.smt, "渡す値", is_signed, options.solver.timeout_ms) : std::nullopt;
                if (!range) { whole = false; continue; }
                seen = seen ? Range{std::min(seen->first, range->first), std::max(seen->second, range->second)} : *range;
            }
            const auto allowed = is_number && encoded.assumed.contains(name) ? range_of(encoded.assumed.at(name), param, is_signed, options.solver.timeout_ms) : std::nullopt;
            const std::string guessed = calls == 0 ? "不明 (この範囲に呼び出しが無い)" : outside.empty() ? "類推できる" : "不定";
            std::string line = param + ": " + guessed;
            for (const std::string& each : outside) line += " <- " + each;
            if (seen && whole) line += "  呼び出し側の範囲 [" + std::to_string(seen->first) + ", " + std::to_string(seen->second) + "]";
            if (allowed) line += "  契約が許す範囲 [" + std::to_string(allowed->first) + ", " + std::to_string(allowed->second) + "]";
            std::cout << "  値 " << line << (declared.empty() ? "" : "  (宣言 " + declared + ")") << "\n";
            nlohmann::ordered_json value{{"name", param}, {"inferred", guessed}, {"declared", declared}, {"from", outside}};
            if (seen && whole) value["callers"] = {seen->first, seen->second};
            if (allowed) value["allowed"] = {allowed->first, allowed->second};
            entry["values"].push_back(value);
            if (declared == "derived" && !outside.empty()) find("origin", param + " は derived と書いてあるが、不定の値が渡る");
            if (declared == "input")
                for (const Condition& pre : function.contract.pre) {
                    const std::string wanted = pre.params.at(p);
                    if (pre.expression->dump().find(wanted) != std::string::npos)
                        find("origin", param + " は input なので PRE「" + pre.text + "」で仮定できない。境界で調べて拒否する");
                }
        }
        report["functions"].push_back(std::move(entry));
    }
    const auto ms = [](auto from, auto to) { return std::chrono::duration<double, std::milli>(to - from).count(); };
    const auto cached = std::ranges::count_if(answers, &Answer::from_cache);
    std::printf("\n関数 %zu  式 %zu (前の答え %td)  clang+読み取り %.0f ms  式作り %.0f ms  解く %.0f ms (%u 並列)\n", program.functions.size(),
                answers.size(), cached, ms(began, parsed), ms(parsed, written), ms(written, solved), options.solver.jobs);
    if (!options.json.empty()) std::ofstream(options.json) << report.dump(2) << "\n";
    if (!options.replay.empty()) {
        // 反例を本物の関数に入れ、Lorica の test で確かめるプログラム
        std::ofstream out(options.replay);
        out << "#include \"" << options.file << "\"\n#include <cstdio>\n#include <cstdlib>\nint main(int argc, char** argv) {\n"
               "  [[maybe_unused]] static long long there[2] = {};\n  const int which = argc > 1 ? std::atoi(argv[1]) : -1;\n  bool good = true;\n";
        for (std::size_t i = 0; i < replays.size(); ++i) {
            const Function& function = *replays[i].first;
            const std::string name = options.scope + "::" + function.name;
            out << "  if (which == " << i << ") { const auto found = " << options.scope << "::contract::" << function.name << "(LORICA_CONTRACT(" << name << ")).test(";
            for (std::size_t p = 0; p < function.params.size(); ++p) {
                const std::string type = type_of(*function.params[p]), value = replays[i].second[p];
                out << (p == 0 ? "" : ", ") << "static_cast<" << type << ">(";
                if (type.ends_with("*")) out << (value == "null" ? "nullptr" : "static_cast<const void*>(there)");
                else out << value << (type == "bool" ? "" : type.find("unsigned") == std::string::npos ? "LL" : "ULL");
                out << ")";
            }
            out << "); good = static_cast<bool>(found); std::printf(\"%s: %s\\n\", \"" << function.name << "\", found.condition ? found.condition : \"契約どおり\"); }\n";
        }
        out << "  if (which < 0) std::printf(\"" << replays.size() << "\\n\");\n  return good ? 0 : 1;\n}\n";
    }
    if (!program.problems.empty()) return 1;
    return std::ranges::any_of(state, [](const auto& each) { return each.second != "証明済み"; }) ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
    Options options;
    options.solver.jobs = std::max(1U, std::thread::hardware_concurrency());
    const std::vector<std::string> words(argv + 1, argv + argc);
    for (std::size_t i = 0; i < words.size(); ++i) {
        const auto next = [&] { return i + 1 < words.size() ? words[++i] : std::string(); };
        if (words[i] == "--") { options.flags.assign(words.begin() + static_cast<std::ptrdiff_t>(i) + 1, words.end()); break; }
        if (words[i] == "--scope") options.scope = next();
        else if (words[i] == "--jobs") options.solver.jobs = static_cast<unsigned>(std::stoul(next()));
        else if (words[i] == "--timeout") options.solver.timeout_ms = static_cast<unsigned>(std::stoul(next()));
        else if (words[i] == "--cache") options.solver.cache = next();
        else if (words[i] == "--replay") options.replay = next();
        else if (words[i] == "--json") options.json = next();
        else options.file = words[i];
    }
    if (options.file.empty() || options.scope.empty()) { std::cerr << "使い方: prove --scope <名前空間> [--jobs N] [--timeout ms] [--cache 場所] [--json 先] [--replay 先] <ファイル> -- <clang の引数>\n"; return 2; }
    try { return run(options); } catch (const std::exception& error) { std::cerr << "error: " << error.what() << "\n"; return 2; }
}
