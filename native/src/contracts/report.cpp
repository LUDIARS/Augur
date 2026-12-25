// Domain: contract-observation
#include "contracts/report.hpp"

#include "contracts/summary.hpp"
#include "support/js_text.hpp"

#include "lapilli/json.hpp"
#include "lapilli/text.hpp"

#include <vector>

namespace augur {

using zod::Json;

namespace {

std::string text_of(const Json& value) { return value.get<std::string>(); }
std::string number_of(const Json& value) {
    return lapilli::json::number_to_js_string(value.get<double>());
}
std::string text_or(const Json& value, const std::string& fallback) {
    return value.is_null() ? fallback : text_of(value);
}

// 状態ごとに、数のほかに読み手が要る 1 つ
std::string detail(const Json& entry) {
    const std::string state = text_of(entry.at("state"));
    if (state == "violated")
        return "(" + contract_phase_breakdown(entry) + ") " + contract_latest_text(entry);
    if (state == "uncovered") return "(" + text_of(entry.at("uncoveredReason")) + ")";
    return text_of(entry.at("file"));
}

std::string escape_cell(const std::string& text) {
    std::string out;
    for (const char c : text) {
        if (c == '|') out += '\\';
        out += c == '\n' ? ' ' : c;
    }
    return out;
}

constexpr const char* unrecorded_note =
    "unrecorded: the contract log directory does not exist, so nothing was counted";

bool is_unrecorded(const Json& summary) { return summary.at("totals").is_null(); }

std::string note(const Json& entry) {
    if (entry.at("state") == "unrecorded") return unrecorded_note;
    const std::string counts = "calls " + number_of(entry.at("calls")) + ", observed " +
                               number_of(entry.at("observed")) + ", violations " +
                               number_of(entry.at("violationTotal"));
    const std::string state = text_of(entry.at("state"));
    if (state == "uncovered")
        return "uncovered (" + text_of(entry.at("uncoveredReason")) + "): " + counts;
    if (state == "covered")
        return "covered: " + counts +
               (entry.at("lastSeen").is_null() ? ""
                                               : ", last seen " + text_of(entry.at("lastSeen")));
    return "violated: " + counts + " [" + contract_phase_breakdown(entry) + "]; latest " +
           contract_latest_text(entry);
}

} // namespace

std::string contract_phase_breakdown(const Json& entry) {
    std::vector<std::string> parts;
    for (const auto& [phase, count] : entry.at("violations").items())
        if (count.get<double>() > 0) parts.push_back(phase + "=" + number_of(count));
    return parts.empty() ? "none" : lapilli::text::js_join(parts, " ");
}

std::string contract_latest_text(const Json& entry) {
    std::vector<std::string> parts;
    for (const Json& reason : entry.at("latestReasons"))
        parts.push_back(
            text_of(reason.at("phase")) + ": " + text_of(reason.at("reason")) +
            (reason.at("where").is_null() ? "" : " (" + text_of(reason.at("where")) + ")"));
    return parts.empty() ? "(no reason recorded)" : lapilli::text::js_join(parts, " | ");
}

std::string contract_summary_line(const Json& summary) {
    const Json& totals = summary.at("totals");
    const Json& events = summary.at("diagnostics");
    return "summary: covered=" + number_of(totals.at("covered")) +
           " violated=" + number_of(totals.at("violated")) +
           " uncovered=" + number_of(totals.at("uncovered")) +
           " (events matched=" + number_of(events.at("matched")) +
           " foreign=" + number_of(events.at("foreign")) +
           " out-of-window=" + number_of(events.at("outOfWindow")) +
           " undated=" + number_of(events.at("undated")) + ")";
}

namespace contracts {

std::string pad_end(std::string text, std::size_t width) {
    const std::size_t length = lapilli::text::js_length(text);
    if (length < width) text.append(width - length, ' ');
    return text;
}

std::string format_contracts_text(const Json& summary) {
    std::string out;
    if (is_unrecorded(summary)) {
        for (const Json& entry : summary.at("contracts"))
            out += "unrecorded " + pad_end(text_of(entry.at("id")), 6) + " " +
                   pad_end(text_of(entry.at("symbol")), 20) + " " + text_of(entry.at("file")) +
                   "\n";
        return to_well_formed(out + "summary: " + unrecorded_note + "\n");
    }
    for (const Json& entry : summary.at("contracts")) {
        const std::string line = pad_end(text_of(entry.at("state")), 9) + " " +
                                 pad_end(text_of(entry.at("id")), 6) + " " +
                                 pad_end(text_of(entry.at("symbol")), 20) + " calls " +
                                 pad_end(number_of(entry.at("calls")), 5) + " violations " +
                                 number_of(entry.at("violationTotal")) + " " + detail(entry);
        // js_trim_end は対にならないサロゲートを読めないので、先に外へ出す形にする
        out += lapilli::text::js_trim_end(to_well_formed(line)) + "\n";
    }
    return out + contract_summary_line(summary) + "\n";
}

std::string format_contracts_markdown(const Json& summary) {
    if (is_unrecorded(summary)) {
        std::string rows =
            "## Contracts\n\n| state | id | symbol | file |\n| --- | --- | --- | --- |\n";
        for (const Json& entry : summary.at("contracts"))
            rows += "| unrecorded | `" + text_of(entry.at("id")) + "` | `" +
                    text_of(entry.at("symbol")) + "` | " + text_of(entry.at("file")) + " |\n";
        return to_well_formed(rows + "\nsummary: " + unrecorded_note + "\n");
    }
    const Json& window = summary.at("window");
    std::string out = "## Contracts\n\nWindow: " + text_or(window.at("since"), "(all)") + " → " +
                      text_or(window.at("until"), "(now)") +
                      "\n\n| state | id | symbol | calls | violations | detail |\n"
                      "| --- | --- | --- | --- | --- | --- |\n";
    for (const Json& entry : summary.at("contracts"))
        out += "| " + text_of(entry.at("state")) + " | `" + text_of(entry.at("id")) + "` | `" +
               text_of(entry.at("symbol")) + "` | " + number_of(entry.at("calls")) + " | " +
               number_of(entry.at("violationTotal")) + " | " + escape_cell(detail(entry)) + " |\n";
    return to_well_formed(out + "\n" + contract_summary_line(summary) + "\n");
}

Expected<Json> to_acceptance_report(const Json& summary) {
    std::vector<std::string> sampled;
    Json out = Json::array();
    for (const Json& entry : summary.at("contracts")) {
        if (entry.at("sample").get<double>() < 1)
            sampled.push_back(text_of(entry.at("id")) + " (sample " +
                              number_of(entry.at("sample")) + ")");
        out.push_back({{"criterion", entry.at("criterion")},
                       {"met", entry.at("state") == "covered"},
                       {"note", note(entry)}});
    }
    if (!sampled.empty())
        return Unexpected(usage("--acceptance needs sample 1 for every contract; sampled: " +
                                lapilli::text::js_join(sampled, ", ")));
    return out;
}

} // namespace contracts

} // namespace augur
