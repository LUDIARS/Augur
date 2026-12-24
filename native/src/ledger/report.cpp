// Domain: test-lifecycle
#include "ledger/report.hpp"

#include "contracts/summary.hpp"
#include "ledger/fields.hpp"
#include "support/collate.hpp"
#include "support/js_text.hpp"

#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <utility>
#include <vector>

namespace augur {

using zod::Json;

namespace {

// 台帳から消えたテストは nullptr
const Json* test_of(const Report& report, const Json& result) {
    return member(report.at("tests"), text_at(result, "testId").c_str());
}

int rank(const Json& result) {
    const std::string& status = text_at(result, "status");
    constexpr std::array order{"failed", "error", "not_run", "cancelled", "passed", "skipped"};
    return static_cast<int>(std::find(order.begin(), order.end(), status) - order.begin());
}

// 業務ドメインごとに、落ちたものから並べる。複数のドメインに属すテストは、それぞれに出る
std::map<std::string, std::vector<Json>, LocaleLess> group_results(const Report& report) {
    std::map<std::string, std::vector<Json>, LocaleLess> groups;
    for (const Json& result : report.at("results")) {
        const Json* test = test_of(report, result);
        const Json owned = test == nullptr ? Json::array() : test->at("domains").at("business");
        if (owned.empty()) groups["(unowned)"].push_back(result);
        for (const Json& domain : owned) groups[domain.get<std::string>()].push_back(result);
    }
    for (auto& [domain, results] : groups)
        std::stable_sort(results.begin(), results.end(), [](const Json& left, const Json& right) {
            return rank(left) != rank(right)
                       ? rank(left) < rank(right)
                       : locale_compare(text_at(left, "testId"), text_at(right, "testId")) < 0;
        });
    return groups;
}

// 名前と、そのテストが守る Elegantia の番号
std::string title_of(const Report& report, const Json& result) {
    const Json* test = test_of(report, result);
    std::string title = test == nullptr ? "(registry entry unavailable)" : text_at(*test, "name");
    const Json* refs = test == nullptr ? nullptr : member(*test, "elegantiaRefs");
    if (refs != nullptr && !refs->empty())
        title += " [" + lapilli::text::js_join(refs->get<std::vector<std::string>>(), ", ") + "]";
    return title + " (" + stringify(result.at("durationMs")) + "ms)";
}

std::string count_at(const Json& object, const char* key) { return stringify(object.at(key)); }

std::size_t size_of(const Json& object, const char* key) {
    const Json* list = member(object, key);
    return list == nullptr ? 0 : list->size();
}

bool has_evidence(const Report& report) {
    return report.contains("evidence") || report.contains("unresolvedUxRefs");
}

// 契約 1 件につき 1 行。判定する人が、テストの結果と同じ画面で読めるようにする
std::string contracts_text(const Json& contracts) {
    std::string text = "Contracts\n";
    for (const Json& entry : contracts.at("contracts")) {
        const std::string& state = text_at(entry, "state");
        text += "  " + pad_end(state, 9) + " " + pad_end(text_at(entry, "id"), 6) + " " +
                text_at(entry, "symbol") + " calls " + count_at(entry, "calls") + " violations " +
                count_at(entry, "violationTotal");
        if (state == "violated")
            text += " (" + contract_phase_breakdown(entry) + ") " + contract_latest_text(entry);
        if (state == "uncovered") {
            const Json* reason = member(entry, "uncoveredReason");
            text += " (" +
                    (reason != nullptr && reason->is_string() ? reason->get<std::string>()
                                                              : "not-called") +
                    ")";
        }
        text += "\n";
    }
    return text + "  " + contract_summary_line(contracts) + "\n";
}

} // namespace

const char* status_symbol(const std::string& status) {
    if (status == "not_run" || status == "cancelled") return "·";
    return status == "passed" ? "✔" : status == "failed" ? "✘" : status == "skipped" ? "–" : "!";
}

std::string pad_end(std::string text, std::size_t width) {
    const std::size_t length = js_length(text);
    if (length < width) text.append(width - length, ' ');
    return text;
}

Report create_report(const RunRecord& run, const TestRecords& records,
                     const std::optional<Json>& contracts) {
    Json tests = Json::object();
    for (const Json& id : run.at("bundle").at("testIds"))
        for (const TestRecord& record : records)
            if (record.at("id") == id) tests[id.get<std::string>()] = record;
    Report report = run;
    report["tests"] = std::move(tests);
    if (contracts) report["contracts"] = *contracts;
    return report;
}

std::string report_text(const Report& report) {
    std::string text = "Augur test report — " + text_at(report, "runId") +
                       "\nRepository: " + text_at(report, "repository") +
                       "\nHead: " + text_at(report, "headSha") +
                       "\nStatus: " + text_at(report, "status") + "\n\n";
    for (const auto& [domain, results] : group_results(report)) {
        text += domain + "\n";
        for (const Json& result : results) {
            text += std::string("  ") + status_symbol(text_at(result, "status")) + " " +
                    text_at(result, "testId") + " " + title_of(report, result) + "\n";
            if (const Json* message = member(result, "failureMessage"))
                text += "    " + message->get<std::string>() + "\n";
        }
        text += "\n";
    }
    if (const Json* contracts = member(report, "contracts"))
        text += contracts_text(*contracts) + "\n";
    if (has_evidence(report))
        text += "Evidence: " + std::to_string(size_of(report, "evidence")) + " registered, " +
                std::to_string(size_of(report, "unresolvedUxRefs")) + " unresolved uxRefs\n\n";
    const Json& summary = report.at("summary");
    text += "Summary: " + count_at(summary, "passed") + " passed, " + count_at(summary, "failed") +
            " failed, " + count_at(summary, "error") + " error, " + count_at(summary, "skipped") +
            " skipped\n";
    if (const Json* verdict = member(report, "verdict"))
        text +=
            "Verdict: " + text_at(*verdict, "decision") + " by " + text_at(*verdict, "by") + "\n";
    return text;
}

std::string report_markdown(const Report& report) {
    std::string text = "## Augur test report `" + text_at(report, "runId") + "`\n\n**" +
                       lapilli::text::ascii_upper(text_at(report, "status")) + "** — `" +
                       text_at(report, "headSha") + "`\n\n";
    for (const auto& [domain, results] : group_results(report)) {
        text += "### " + domain + "\n\n";
        for (const Json& result : results) {
            text += std::string("- ") + status_symbol(text_at(result, "status")) + " `" +
                    text_at(result, "testId") + "` " + title_of(report, result) + "\n";
            if (const Json* message = member(result, "failureMessage")) {
                std::string line = message->get<std::string>();
                std::replace(line.begin(), line.end(), '\n', ' ');
                text += "  - " + line + "\n";
            }
        }
        text += "\n";
    }
    if (const Json* contracts = member(report, "contracts")) {
        text += "### Contracts\n\n";
        for (const Json& entry : contracts->at("contracts")) {
            const std::string& state = text_at(entry, "state");
            text += "- " + state + " `" + text_at(entry, "id") + "` `" + text_at(entry, "symbol") +
                    "` calls " + count_at(entry, "calls") + ", violations " +
                    count_at(entry, "violationTotal") +
                    (state == "violated" ? " — " + contract_latest_text(entry) : "") + "\n";
        }
        text += "\n" + contract_summary_line(*contracts) + "\n\n";
    }
    if (has_evidence(report)) {
        const Json* unresolved = member(report, "unresolvedUxRefs");
        const std::string refs =
            unresolved == nullptr
                ? ""
                : lapilli::text::js_join(unresolved->get<std::vector<std::string>>(), ", ");
        text += "### Evidence\n\nRegistered " + std::to_string(size_of(report, "evidence")) +
                "; unresolved uxRefs: " + (refs.empty() ? "none" : refs) + ".\n\n";
    }
    const Json& summary = report.at("summary");
    return text + "Passed " + count_at(summary, "passed") + "/" + count_at(summary, "total") +
           "; failed " + count_at(summary, "failed") + "; errors " + count_at(summary, "error") +
           "; skipped " + count_at(summary, "skipped") + ".\n";
}

} // namespace augur
