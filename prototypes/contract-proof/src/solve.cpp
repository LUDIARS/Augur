// Domain: contract-proof
#include "solve.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <thread>
#include <z3++.h>

namespace augur::prove {
namespace {

Answer ask(const std::string& question, unsigned timeout_ms) {
    Answer answer;
    try {
        z3::context context;
        z3::solver solver(context);
        solver.set("timeout", timeout_ms);
        solver.from_string(question.c_str());
        const z3::check_result result = solver.check();
        if (result == z3::unknown) return answer;
        answer.verdict = result == z3::unsat ? Verdict::holds : Verdict::fails;
        if (result != z3::sat) return answer;
        const z3::model model = solver.get_model();
        for (unsigned i = 0; i < model.num_consts(); ++i) {
            const z3::func_decl each = model.get_const_decl(i);
            const std::string name = each.name().str();
            const z3::expr value = model.get_const_interp(each);
            if (name.find('#') != std::string::npos) continue;
            answer.example[name] = value.is_bool() ? (value.is_true() ? "1" : "0") : value.get_decimal_string(0);
        }
    } catch (const z3::exception&) {
        answer = {};
    }
    return answer;
}

// 中身の全文を比べるので、名前がぶつかっても別の式の答えは使わない。分からなかった答えは残さない
const std::string edition = std::string("; augur-prove 1 z3 ") + Z3_get_full_version() + "\n";

std::filesystem::path place(const std::string& folder, const std::string& question) {
    return std::filesystem::path(folder) / (std::to_string(std::hash<std::string>{}(question)) + ".smt2");
}

std::optional<Answer> recall(const std::string& folder, const std::string& question) {
    std::ifstream in(place(folder, question), std::ios::binary);
    std::string first, second, values;
    if (!std::getline(in, first) || !std::getline(in, second) || !std::getline(in, values)) return std::nullopt;
    std::ostringstream rest;
    rest << in.rdbuf();
    if (first + "\n" != edition || rest.str() != question) return std::nullopt;
    if (second != "; holds" && second != "; fails") return std::nullopt;
    Answer answer{second == "; holds" ? Verdict::holds : Verdict::fails, {}, true};
    std::istringstream words(values.substr(1));
    for (std::string name, value; words >> name >> value;) answer.example[name] = value;
    return answer;
}

void remember(const std::string& folder, const std::string& question, const Answer& answer) {
    if (answer.verdict == Verdict::unknown) return;
    const auto to = place(folder, question);
    auto part = to;
    part += "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".part";
    {
        std::ofstream out(part, std::ios::binary);
        out << edition << (answer.verdict == Verdict::holds ? "; holds\n;" : "; fails\n;");
        for (const auto& [name, value] : answer.example) out << ' ' << name << ' ' << value;
        out << '\n' << question;
    }
    std::error_code ignored;
    std::filesystem::rename(part, to, ignored);
}

} // namespace

std::vector<Answer> solve(const std::vector<std::string>& questions, const Solver& how) {
    std::vector<Answer> answers(questions.size());
    if (!how.cache.empty()) std::filesystem::create_directories(how.cache);
    std::atomic<std::size_t> cursor = 0;
    {
        std::vector<std::jthread> workers;
        for (unsigned i = 0; i < how.jobs; ++i)
            workers.emplace_back([&] {
                for (std::size_t at = cursor++; at < questions.size(); at = cursor++) {
                    if (!how.cache.empty())
                        if (const auto known = recall(how.cache, questions[at])) { answers[at] = *known; continue; }
                    answers[at] = ask(questions[at], how.timeout_ms);
                    if (!how.cache.empty()) remember(how.cache, questions[at], answers[at]);
                }
            });
    }
    return answers;
}

std::optional<Range> range_of(const std::string& smt, const std::string& name, bool is_signed, unsigned timeout_ms) {
    try {
        z3::context context;
        z3::solver parsed(context);
        parsed.from_string(smt.c_str());
        std::optional<z3::expr> target;
        const std::function<void(const z3::expr&)> look = [&](const z3::expr& each) {
            if (target) return;
            if (each.is_const() && each.decl().name().kind() == Z3_STRING_SYMBOL && each.decl().name().str() == name && each.is_bv()) target = each;
            else if (each.is_app()) for (unsigned i = 0; i < each.num_args(); ++i) look(each.arg(i));
        };
        for (const z3::expr& each : parsed.assertions()) look(each);
        if (!target) return std::nullopt;
        const unsigned bits = target->get_sort().bv_size();
        const std::uint64_t flip = is_signed ? std::uint64_t{1} << (bits - 1) : 0;
        // 符号の桁を反転すると、符号つきの順が符号なしの順になる。上の桁から 1 つずつ決める
        const z3::expr key = *target ^ context.bv_val(flip, bits);
        long long ends[2];
        for (const bool most : {false, true}) {
            z3::solver solver(context);
            solver.set("timeout", timeout_ms);
            for (const z3::expr& each : parsed.assertions()) solver.add(each);
            if (solver.check() != z3::sat) return std::nullopt;
            std::uint64_t found = 0;
            for (unsigned bit = bits; bit-- > 0;) {
                const z3::expr wanted = key.extract(bit, bit) == context.bv_val(most ? 1 : 0, 1);
                solver.push();
                solver.add(wanted);
                const z3::check_result result = solver.check();
                if (result == z3::unknown) return std::nullopt;
                solver.pop();
                const bool one = (result == z3::sat) == most;
                solver.add(key.extract(bit, bit) == context.bv_val(one ? 1 : 0, 1));
                if (one) found |= std::uint64_t{1} << bit;
            }
            found ^= flip;
            if (is_signed && bits < 64 && (found >> (bits - 1)) != 0) found |= ~std::uint64_t{0} << bits;
            if (!is_signed && bits == 64 && found > static_cast<std::uint64_t>(INT64_MAX)) return std::nullopt;
            ends[most ? 1 : 0] = static_cast<long long>(found);
        }
        return Range{ends[0], ends[1]};
    } catch (const z3::exception&) {
        return std::nullopt;
    }
}

} // namespace augur::prove
