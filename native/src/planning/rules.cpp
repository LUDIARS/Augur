// Domain: test-planning-engine
// 目的の種類ごとの規則 (spec/feature/{purpose-driven-test-plan,purpose-driven-fix-policy}.md)。
#include "planning/suggestions.hpp"

#include "lapilli/js_math.hpp"
#include "lapilli/text.hpp"

#include <algorithm>

namespace augur::planning {

namespace {

using Ids = std::vector<std::string>;

Ids operator+(Ids left, const Ids& right) {
    left.insert(left.end(), right.begin(), right.end());
    return left;
}

bool drop_suffix(std::string_view& text, std::string_view suffix) {
    if (!text.ends_with(suffix)) return false;
    text.remove_suffix(suffix.size());
    return true;
}

// /\.(test|spec)\.[cm]?[jt]sx?$|(^|\/)(tests?|__tests__|spec)\//
bool is_test_file(std::string_view file) {
    const auto folders = lapilli::text::split(file, '/');
    if (std::any_of(folders.begin(), folders.end() - 1, [](const std::string& folder) {
            return folder == "test" || folder == "tests" || folder == "__tests__" ||
                   folder == "spec";
        }))
        return true;
    drop_suffix(file, "x");
    if (!drop_suffix(file, "s") || (!drop_suffix(file, "j") && !drop_suffix(file, "t")))
        return false;
    if (!drop_suffix(file, "c")) drop_suffix(file, "m");
    return file.ends_with(".test.") || file.ends_with(".spec.");
}

// 規則が見るもの。どの規則も同じ並びで根拠を挙げる
struct Inputs {
    const Facts& facts;
    Ids objective, failure, change;
    std::vector<std::string> tests, code;
    int corroborating = 0; // 失敗の記録と変更のうち、あるものの数

    Inputs(const Facts& source, const Evidence& evidence)
        : facts(source),
          objective{evidence.objective},
          failure(evidence.failure()),
          change(evidence.change()),
          corroborating((failure.empty() ? 0 : 1) + (change.empty() ? 0 : 1)) {
        for (const std::string& file : facts.changed_files)
            (is_test_file(file) ? tests : code).push_back(file);
    }
};

// 裏づけが 1 種類あるごとに 0.05 上げる。1 まで
double confidence(double base, int corroborating) {
    const double boosted = base + 0.05 * corroborating;
    return std::min(1.0, lapilli::js_math::js_round(boosted * 100) / 100);
}

Suggestion suggestion(const char* kind, Priority priority, double confidence, std::string title,
                      const char* rationale, std::string draft, Ids evidence,
                      std::vector<std::string> files = {}) {
    Suggestion out;
    out.title = std::move(title);
    out.kind = kind;
    out.priority = priority;
    out.confidence = confidence;
    out.target_files = std::move(files);
    out.rationale = rationale;
    out.draft = std::move(draft);
    out.evidence = std::move(evidence);
    return out;
}

FixStep first(const char* title, const char* description, Ids evidence,
              std::vector<std::string> files = {}) {
    return {.title = title,
            .description = description,
            .target_files = std::move(files),
            .evidence = std::move(evidence)};
}
FixStep then(const char* title, const char* description, Ids evidence,
             std::vector<std::string> files = {}) {
    FixStep step = first(title, description, std::move(evidence), std::move(files));
    step.after_previous = true;
    return step;
}

RulePlan bug_fix(const Inputs& in) {
    const bool reproduced = in.facts.failure.has_value();
    const auto& outcome = in.facts.objective.desired_outcome;
    const Ids all = in.objective + in.failure + in.change;
    RulePlan plan;
    plan.suggestions = {suggestion(
        "regression", Priority::high, confidence(reproduced ? 0.8 : 0.55, in.corroborating),
        "Regression test reproducing: " + in.facts.objective.description,
        reproduced ? "A failure signal was supplied; a regression test that reproduces it locks "
                     "the bug out."
                   : "No failure signal was supplied; a regression test should be written from "
                     "the described behavior.",
        "Given the conditions described in the objective, when the buggy path runs, then the "
        "expected behavior" +
            (outcome ? " (" + *outcome + ")" : "") + " must hold.",
        all, in.tests)};
    plan.strategy = reproduced ? "test_first" : "investigate_first";
    if (reproduced)
        plan.steps = {first("Add failing regression coverage",
                            "Add a test that reproduces the reported failure before touching the "
                            "implementation.",
                            in.objective + in.failure, in.tests),
                      then("Apply the narrowest fix that passes the new test",
                           "Change only what the regression test demands; avoid opportunistic "
                           "refactoring.",
                           all, in.code)};
    else
        plan.steps = {
            first("Reproduce the bug first",
                  "Capture a failing command, log, or trace so the fix has evidence to aim at.",
                  in.objective),
            then("Convert the reproduction into a regression test, then fix narrowly",
                 "Once reproduced, lock it in as a test and apply the smallest change that passes.",
                 in.objective + in.change)};
    plan.risks = {{Priority::medium,
                   "A narrow fix may mask a broader defect class; check "
                   "neighboring code paths for the same pattern."}};
    plan.rollback =
        "Revert the fix commit; keep the regression test as documentation of the "
        "expected behavior.";
    return plan;
}

RulePlan new_feature(const Inputs& in) {
    const auto& outcome = in.facts.objective.desired_outcome;
    const Ids base = in.objective + in.change;
    const int corroborating = in.change.empty() ? 0 : 1;
    RulePlan plan;
    plan.suggestions = {
        suggestion("unit", Priority::high, confidence(outcome ? 0.7 : 0.5, corroborating),
                   "Happy path: " + in.facts.objective.description,
                   "A new feature needs its primary flow verified before anything else.",
                   "Given valid inputs, when the feature runs, then it produces the intended "
                   "outcome" +
                       (outcome ? " (" + *outcome + ")" : "") + ".",
                   base, in.tests),
        suggestion("unit", Priority::medium, confidence(outcome ? 0.6 : 0.45, corroborating),
                   "Edge cases and invalid inputs",
                   "Boundary and invalid-input behavior is where new features usually break.",
                   "Given boundary and invalid inputs, when the feature runs, then it fails safely "
                   "with the documented behavior.",
                   base, in.tests),
        suggestion("contract", Priority::medium, confidence(0.5, corroborating),
                   "Contract with consumers of the new surface",
                   "Whatever the feature exposes (API, events, props) should be pinned as a "
                   "contract.",
                   "Given the exposed surface of the feature, when consumers use it as documented, "
                   "then the shape and semantics hold.",
                   base)};
    plan.strategy = outcome ? "test_first" : "investigate_first";
    if (outcome)
        plan.steps = {first("Write the happy-path test first",
                            "Encode the desired outcome as a failing test, then implement until it "
                            "passes.",
                            base),
                      then("Implement the feature minimally",
                           "Build the smallest implementation that satisfies the tests, then "
                           "extend edge-case coverage.",
                           base, in.code)};
    else
        plan.steps = {first("Clarify the expected behavior",
                            "The objective lacks a desired outcome; pin down observable behavior "
                            "before writing code.",
                            in.objective),
                      then("Then proceed test-first",
                           "Once behavior is agreed, encode it as tests and implement against "
                           "them.",
                           base)};
    plan.risks = {{Priority::low,
                   "New surfaces tend to grow; keeping the initial contract small "
                   "reduces later breaking changes."}};
    return plan;
}

// 上限から作る提案は suggestions.cpp が足す。ここは、上限が無いときだけ提案する
RulePlan performance(const Inputs& in, const Evidence& evidence) {
    const Ids base = in.objective + in.change;
    const bool located = in.facts.failure && in.facts.failure->stack_trace;
    RulePlan plan;
    if (in.facts.budgets.empty() && !in.facts.runtime.empty())
        plan.suggestions = {suggestion(
            "performance", Priority::high, confidence(0.65, 1),
            "Pin the current measurement as an external guardrail",
            "Runtime measurements were supplied without an explicit budget; pinning them stops "
            "silent regressions while the target is negotiated.",
            "Given the supplied measurement as a provisional baseline, when the metric is measured "
            "externally in CI, then it must not regress beyond the agreed tolerance.",
            in.objective + Ids{evidence.runtime.front()})};
    else if (in.facts.budgets.empty())
        plan.suggestions = {suggestion(
            "performance", Priority::high, confidence(0.4, 0),
            "Establish an external measurement before optimizing",
            "No budget or measurement was supplied; optimization without a measurement cannot be "
            "verified.",
            "Given the flow described in the objective, when an external runner measures it under "
            "a fixed profile, then a baseline exists to set a budget against.",
            in.objective)};
    plan.strategy = located ? "minimal" : "investigate_first";
    if (located)
        plan.steps = {first("Fix the identified bottleneck narrowly",
                            "A trace locates the bottleneck; apply the smallest change that moves "
                            "the measurement.",
                            in.objective + in.failure),
                      then("Verify externally against the budget",
                           "Re-run the external measurement and compare against the budget before "
                           "and after.",
                           base)};
    else
        plan.steps = {
            first("Profile before changing code",
                  "Measure and locate the bottleneck first; optimization guesses usually miss.",
                  in.objective),
            then("Optimize the located hotspot, guarded by the measurement",
                 "Apply the smallest effective change and keep the external guardrail as the "
                 "arbiter.",
                 base)};
    plan.risks = {{Priority::medium,
                   "Optimizations often trade readability or memory for speed; "
                   "the measurement must justify the trade."}};
    plan.rollback =
        "Revert the optimization if the external measurement shows no improvement or a "
        "regression elsewhere.";
    return plan;
}

RulePlan refactor(const Inputs& in) {
    const Ids base = in.objective + in.change;
    const int corroborating = in.change.empty() ? 0 : 1;
    RulePlan plan;
    plan.suggestions = {
        suggestion("unit", Priority::high, confidence(in.change.empty() ? 0.5 : 0.7, corroborating),
                   "Behavior-preserving characterization tests",
                   "A refactor must not change behavior; characterization tests pin the current "
                   "behavior before code moves.",
                   "Given the current observable behavior of the refactored area, when the "
                   "refactored code runs, then outputs match the pre-refactor baseline exactly.",
                   base, in.code),
        suggestion("contract", Priority::high, confidence(0.6, corroborating),
                   "Existing contract checks stay green",
                   "Consumers of the refactored surface must see no difference.",
                   "Given the public surface of the refactored modules, when existing contract "
                   "tests run, then all pass unchanged.",
                   base)};
    plan.strategy = "behavior_preserving";
    plan.steps = {first("Pin current behavior",
                        "Add or verify characterization tests over the code to be moved before "
                        "changing structure.",
                        base, in.code),
                  then("Refactor in reviewable steps",
                       "Restructure in small, individually green steps; never combine behavior "
                       "changes with structure changes.",
                       base)};
    plan.risks = {{Priority::medium,
                   "Uncovered behavior in the refactored area can change "
                   "silently; coverage gaps are the main refactor risk."}};
    plan.rollback =
        "Each refactor step is independently revertible; revert the latest step on any "
        "behavioral difference.";
    return plan;
}

RulePlan regression(const Inputs& in) {
    const Ids all = in.objective + in.failure + in.change;
    const std::size_t changed = in.facts.changed_files.size();
    const bool narrow = changed > 0 && changed <= 3;
    RulePlan plan;
    plan.suggestions = {
        suggestion("regression", Priority::critical,
                   confidence(in.failure.empty() ? 0.55 : 0.8, in.corroborating),
                   "Narrow test around the failing behavior",
                   "Something that used to work broke; the first test should pin the exact failing "
                   "behavior.",
                   "Given the previously working scenario, when it runs against the current build, "
                   "then the prior behavior must hold.",
                   all, in.tests),
        suggestion("unit", Priority::medium, confidence(0.5, in.corroborating),
                   "Boundary checks around the regressed area",
                   "Regressions cluster; nearby boundaries of the same code path deserve checks.",
                   "Given inputs adjacent to the regressed scenario, when they run, then behavior "
                   "matches the pre-regression baseline.",
                   all, in.code)};
    plan.strategy = narrow ? "minimal" : "test_first";
    plan.steps = {
        first("Bisect to the causing change",
              "Use the changed files and failure signal to locate which change introduced the "
              "regression.",
              all, in.code),
        then(narrow ? "Apply a minimal correction" : "Lock the behavior with tests, then correct",
             narrow ? "The blast radius is small; correct the causing change directly and keep the "
                      "pinning test."
                    : "The change surface is wide; add pinning tests around the regressed behavior "
                      "before correcting.",
             all)};
    plan.risks = {{Priority::medium,
                   "Reverting or correcting the causing change may undo an "
                   "intended improvement shipped with it."}};
    plan.rollback =
        "If the correction is risky, revert the causing change entirely and reland it "
        "with the pinning test.";
    return plan;
}

RulePlan security(const Inputs& in) {
    const Ids base = in.objective + in.change;
    const int corroborating = in.change.empty() ? 0 : 1;
    RulePlan plan;
    plan.suggestions = {
        suggestion("security", Priority::critical,
                   confidence(in.change.empty() ? 0.55 : 0.7, corroborating),
                   "Input validation at the trust boundary",
                   "Every externally reachable input needs validation tests: type, range, size, "
                   "and encoding.",
                   "Given malformed, oversized, and hostile inputs at the boundary, when they are "
                   "submitted, then each is rejected with a safe error and no side effects.",
                   base, in.code),
        suggestion("security", Priority::critical, confidence(0.6, corroborating),
                   "Authorization checks for the affected operations",
                   "Authentication is not authorization; each operation must verify the caller may "
                   "perform it on that resource.",
                   "Given a caller without permission for the target resource, when the operation "
                   "is attempted, then it is denied and audited.",
                   base),
        suggestion("security", Priority::high, confidence(0.5, corroborating),
                   "Abuse-case scenarios",
                   "Beyond single requests: replay, enumeration, and rate abuse are how the "
                   "surface actually gets attacked.",
                   "Given scripted abuse patterns (replay, enumeration, burst rates), when they "
                   "run against the surface, then limits and protections engage as documented.",
                   base)};
    plan.strategy = "contract_first";
    plan.steps = {first("Define the validation and authorization contract",
                        "Write down what is accepted, who may do what, and what every rejection "
                        "looks like — before code.",
                        in.objective),
                  then("Enforce the contract at the boundary",
                       "Implement validation and authorization exactly where untrusted data "
                       "enters, with tests per contract clause.",
                       base, in.code)};
    plan.risks = {{Priority::high,
                   "Tightening validation can break existing legitimate callers; "
                   "stage the rollout and monitor rejections."}};
    plan.rollback =
        "Relax to log-only enforcement if legitimate traffic is rejected, then "
        "re-tighten with corrected rules.";
    return plan;
}

RulePlan stability(const Inputs& in) {
    const Ids all = in.objective + in.failure + in.change;
    // 起こす命令と場所の両方が分かっていれば、いつでも起こせるとみなす
    const bool reproducible =
        in.facts.failure && in.facts.failure->command && in.facts.failure->stack_trace;
    RulePlan plan;
    plan.suggestions = {
        suggestion("flaky", Priority::high,
                   confidence(in.failure.empty() ? 0.5 : 0.7, in.corroborating),
                   "Repeat-run flakiness check on the affected flow",
                   "Intermittent behavior only shows under repetition; N consecutive runs expose "
                   "the flake rate.",
                   "Given the affected flow, when it is executed N times consecutively by the "
                   "external runner, then all runs must pass.",
                   all),
        suggestion("unit", Priority::medium, confidence(0.5, in.corroborating),
                   "Nondeterminism audit (time, ordering, shared state)",
                   "Flaky behavior usually traces to clocks, unordered collections, races, or "
                   "leaked state between tests.",
                   "Given the suspected code paths, when time, ordering, and shared state are "
                   "controlled, then results are identical across runs.",
                   all)};
    plan.strategy = reproducible ? "minimal" : "investigate_first";
    if (reproducible)
        plan.steps = {first("Fix the located nondeterminism narrowly",
                            "The reproduction locates the flake; remove the nondeterministic "
                            "dependency directly.",
                            all),
                      then("Keep the repeat-run check as a guard",
                           "Retain the N-run check in CI for the affected flow to catch "
                           "recurrence.",
                           all)};
    else
        plan.steps = {first("Make the failure reproducible first",
                            "Capture seeds, timing, and environment until the failure reproduces "
                            "deterministically.",
                            in.objective + in.failure),
                      then("Then remove the source of nondeterminism",
                           "With a deterministic reproduction in hand, apply a minimal fix and "
                           "keep the repeat-run guard.",
                           all)};
    plan.risks = {{Priority::medium,
                   "Retry-based mitigation hides flakes instead of fixing them; "
                   "prefer removing the nondeterminism."}};
    return plan;
}

RulePlan unknown(const Inputs& in) {
    const Ids all = in.objective + in.failure + in.change;
    RulePlan plan;
    plan.suggestions = {suggestion(
        in.failure.empty() ? "unit" : "regression", Priority::medium,
        confidence(0.4, in.corroborating),
        "Characterize current behavior around the available evidence",
        "The objective kind is unknown; tests that pin what the evidence shows create a safe base "
        "for whatever comes next.",
        "Given the flows touched by the supplied signals, when they run, then current behavior is "
        "recorded as the baseline.",
        all)};
    plan.strategy = "investigate_first";
    plan.steps = {first("Clarify the objective",
                        "Determine whether this is a bug, feature, refactor, or performance "
                        "concern; the plan differs for each.",
                        in.objective),
                  then("Gather the missing signal",
                       "Collect the diff, failure log, or measurement that the clarified objective "
                       "needs.",
                       all)};
    plan.risks = {{Priority::low,
                   "Acting before the objective is clear risks solving the wrong "
                   "problem; prefer reversible steps."}};
    return plan;
}

} // namespace

RulePlan plan_for_objective(const Facts& facts, const Evidence& evidence) {
    const Inputs in(facts, evidence);
    const std::string& kind = facts.objective.kind;
    if (kind == "new_feature") return new_feature(in);
    if (kind == "bug_fix") return bug_fix(in);
    if (kind == "regression") return regression(in);
    if (kind == "refactor") return refactor(in);
    if (kind == "performance") return performance(in, evidence);
    if (kind == "stability") return stability(in);
    if (kind == "security") return security(in);
    return unknown(in);
}

} // namespace augur::planning
