// Domain: test-lifecycle
#include "authoring/author.hpp"

#include "authoring/patterns.hpp"
#include "authoring/write.hpp"
#include "config/tests_config.hpp"
#include "support/collate.hpp"
#include "support/files.hpp"
#include "support/js_text.hpp"

#include "lapilli/process.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>

namespace augur::authoring {

namespace {

using Ids = std::set<std::string, lapilli::text::JsLess>;

// リポの中の、あるファイル。無ければ空。リポの外を指すものは失敗
Expected<std::optional<std::string>> repository_file(const std::string& repo_path,
                                                     const std::string& file) {
    if (!file_exists(resolve_path(repo_path, "./" + file))) return std::optional<std::string>();
    AUGUR_TRY(std::string path, resolve_repository_file(repo_path, file));
    return std::optional<std::string>(std::move(path));
}

// 対象の行の 10 行前から 40 行
Expected<std::string> source_excerpt(const std::string& repo_path, const Json& subject) {
    AUGUR_TRY(const auto path, repository_file(repo_path, text_of(subject, "file")));
    if (!path) return std::string();
    AUGUR_TRY(const std::string text, read_text(*path));
    const std::vector<std::string> lines = split_lines(text);
    const double line = std::max(0.0, subject.at("line").get<double>() - 10);
    if (line >= static_cast<double>(lines.size())) return std::string();
    const auto from = lines.begin() + static_cast<std::ptrdiff_t>(line);
    const auto to = lines.end() - from > 40 ? from + 40 : lines.end();
    return lapilli::text::js_join({from, to}, "\n");
}

// 1 件を書かせて、ファイルと台帳に足す。stop は、次の 1 件に進んでも無駄な失敗 (CLI が無い)
Expected<TestRecord> author_target(const Registration& registration, const std::string& model,
                                   const ClaudeOptions& options, bool& stop) {
    const std::string& repo = registration.repo_path;
    const Json& brief = registration.target.at("brief");
    ClaudeRequest request;
    request.model = model;
    request.file = text_of(registration.target, "file");
    request.runner = text_of(registration.target, "runner");
    request.brief = brief;
    if (const Json& exemplars = brief.at("exemplars"); !exemplars.empty()) {
        const std::string file = text_of(exemplars[0], "file");
        AUGUR_TRY(const auto path, repository_file(repo, file));
        if (path) {
            AUGUR_TRY(const std::string text, read_text(*path));
            request.exemplar = {file, js_cut(text, 0, 8000)};
        }
    }
    AUGUR_TRY(request.source_excerpt, source_excerpt(repo, brief.at("subject")));
    AUGUR_TRY(const auto existing, repository_file(repo, request.file));
    request.existing_file = existing.has_value();
    const auto body = generate_with_claude(request, options);
    if (body) return write_authored_target(registration, *body);
    stop = body.error().exit_code == 2;
    return Unexpected(body.error());
}

constexpr std::chrono::seconds git_timeout{60};

Expected<Done> git(const std::string& repo_path, const std::vector<std::string>& arguments) {
    lapilli::process::Spec spec;
    spec.argv = {"git", "-C", repo_path};
    spec.argv.insert(spec.argv.end(), arguments.begin(), arguments.end());
    spec.timeout = git_timeout;
    spec.capture_stdout = false;
    spec.stderr_tail_only = true;
    const auto result = lapilli::process::run(spec);
    if (result.spawn_error)
        return Unexpected(
            failed("git failed to start: spawn git " + result.spawn_error->errno_name));
    const std::string what = "git " + lapilli::text::js_join(arguments, " ");
    if (result.timed_out)
        return Unexpected(failed(what + " did not finish within " +
                                 std::to_string(git_timeout.count()) + " seconds"));
    if (result.exit_code == 0) return Done{};
    return Unexpected(failed(what + " exited " +
                             (result.signal != 0 ? "by signal" : std::to_string(result.exit_code)) +
                             ": " + js_cut(lapilli::text::sanitize_utf8(result.err), -2000)));
}

// 書いたばかりのテストと台帳を、直す前の作業フォルダへ写す
Expected<Done> copy_authored(const std::string& from, const std::string& to,
                             const TestRecords& authored) {
    std::set<std::string> files{".augur/tests.jsonl", ".augur/tests.config.json"};
    for (const TestRecord& test : authored) files.insert(text_of(test, "file"));
    for (const std::string& file : files) {
        AUGUR_TRY(const auto source, repository_file(from, file));
        if (!source) continue;
        AUGUR_TRY(const std::string target, resolve_repository_file(to, file, false));
        AUGUR_TRY([[maybe_unused]] const Done made, make_directories(resolve_path(target, "..")));
        std::error_code error;
        std::filesystem::copy_file(to_path(*source), to_path(target),
                                   std::filesystem::copy_options::overwrite_existing, error);
        if (error)
            return Unexpected(
                failed(error.message() + ", copyfile '" + *source + "' -> '" + target + "'"));
    }
    return Done{};
}

Json run_result(const RunRecord& run) {
    Json out{{"runId", run.at("runId")}, {"status", run.at("status")}};
    out.update(run.at("summary"));
    return out;
}

// sha を別の作業フォルダに開き、prepare で中身をそろえて operation を動かし、必ず片付ける。
// 片付けは、取り消された後でも行う
Expected<RunRecord> with_detached_worktree(
    const std::string& repo_path, const std::string& sha, const Step& parent,
    const std::function<Expected<Done>(const std::string& worktree)>& prepare,
    const std::function<Expected<RunRecord>(const std::string& worktree, const Step& step)>&
        operation) {
    Step checkout = parent.begin({.name = "checkout"});
    Step trial = parent.plan({.name = "run", .after = checkout.unit(), .required = false});
    Step cleanup = parent.plan({.name = "cleanup", .after = trial.unit()});
    const auto opened = [&](auto result) {
        return checkout.guard(because(std::move(result), "git-failed", true));
    };
    const std::string directory = from_path(std::filesystem::temp_directory_path() /
                                            ("augur-before-" + run_id(now()).substr(20)));
    std::error_code ignored;
    AUGUR_TRY([[maybe_unused]] const Done made, opened(make_directories(directory)));
    if (const auto added = opened(git(repo_path, {"worktree", "add", "--detach", directory, sha}));
        !added) {
        std::filesystem::remove_all(to_path(directory), ignored);
        // 途中で止めた git は、作業フォルダの控えを残す
        [[maybe_unused]] const auto pruned = git(repo_path, {"worktree", "prune"});
        return Unexpected(added.error());
    }
    Expected<RunRecord> result = Unexpected(stopped_error());
    if (const auto prepared = opened(prepare(directory)); !prepared) {
        result = Unexpected(prepared.error());
    } else {
        checkout.done();
        if (!trial.start())
            result = Unexpected(trial.not_started());
        else if (result = trial.guard(operation(directory, trial), StepEffect::unknown); result)
            trial.done(run_result(result.value()), StepEffect::unknown);
    }
    (void)cleanup.start();
    if (!git(repo_path, {"worktree", "remove", "--force", directory})) {
        std::filesystem::remove_all(to_path(directory), ignored);
        AUGUR_TRY(
            [[maybe_unused]] const Done pruned,
            cleanup.guard(because(git(repo_path, {"worktree", "prune"}), "cleanup-failed", true),
                          StepEffect::partial));
    }
    cleanup.done();
    return result;
}

Ids ids_with(const RunRecord& run, const char* status) {
    Ids out;
    for (const Json& result : run.at("results"))
        if (result.at("status") == status) out.insert(text_of(result, "testId"));
    return out;
}

RunInput run_input(const std::string& repo_path, const Ids& ids,
                   const std::optional<std::string>& bus) {
    RunInput input;
    input.repo_path = repo_path;
    input.bundle = {"ids", lapilli::text::js_join({ids.begin(), ids.end()}, ",")};
    input.bus = bus;
    input.promote = false;
    return input;
}

// claude-cli での作成の途中経過
class Authoring {
public:
    Authoring(const AuthorInput& input, std::string repo_path, const Json& plan,
              const std::function<Millis()>& clock, const AuthorDependencies& dependencies,
              const Step& root)
        : input_(input),
          repo_path_(std::move(repo_path)),
          plan_(plan),
          clock_(clock),
          dependencies_(dependencies),
          root_(root) {}

    // load は、計画を読んだ単位の番号
    Expected<Json> run(const std::string& model, const std::string& load) {
        Step targets = root_.begin({.name = "targets", .after = load});
        AUGUR_TRY([[maybe_unused]] const Done written, targets.guard(write_all(model, targets)));
        // 知らせる先があるときは、1 件も書けなければ失敗とする
        if (authored_.empty() && !failed_.empty() && root_.stop() != nullptr)
            return targets.guard(Expected<Json>(
                Unexpected(because(failed("no test could be written"), "child-failed", true))));
        targets.done({{"written", authored_.size()}},
                     authored_.empty() ? StepEffect::none : StepEffect::committed);
        if (authored_.empty()) return result(Json::array());
        const std::string verified = verify_before(targets.unit());

        Ids ids;
        for (const TestRecord& test : authored_) ids.insert(text_of(test, "id"));
        Step trial = root_.plan({.name = "run", .after = verified});
        if (!trial.start()) return Unexpected(trial.not_started());
        AUGUR_TRY(const RunRecord current,
                  trial.guard(dependencies_.run(run_input(repo_path_, ids, input_.bus), trial),
                              StepEffect::unknown));
        const Ids passing = ids_with(current, "passed");
        std::set<std::string> promotable;
        for (const TestRecord& test : authored_) {
            const std::string id = text_of(test, "id");
            if (!passing.contains(id)) continue;
            if (test.at("kind") == "regression" && input_.before && !before_failed_.contains(id))
                continue;
            promotable.insert(id);
        }
        AUGUR_TRY(
            [[maybe_unused]] const Done promoted,
            trial.guard(because(promote_candidates(repo_path_, promotable), "write-failed", true),
                        StepEffect::partial));
        Json outcome = run_result(current);
        outcome["promoted"] = promotable.size();
        trial.done(outcome, StepEffect::committed);
        for (const TestRecord& test : authored_) {
            const std::string id = text_of(test, "id"), key = target_key(id);
            const bool known = std::any_of(failed_.begin(), failed_.end(),
                                           [&](const Json& item) { return item.at("key") == key; });
            if (!passing.contains(id) && !known) fail(key, "new test did not pass");
        }
        AUGUR_TRY(const TestRecords records, load_registry(repo_path_));
        Json final_records = Json::array();
        for (const TestRecord& test : records)
            if (ids.contains(text_of(test, "id"))) final_records.push_back(test);
        std::stable_sort(failed_.begin(), failed_.end(), [](const Json& left, const Json& right) {
            return locale_compare(text_of(left, "key"), text_of(right, "key")) < 0;
        });
        std::stable_sort(dropped_.begin(), dropped_.end(), [](const Json& left, const Json& right) {
            return locale_compare(text_of(left.at("target"), "key"),
                                  text_of(right.at("target"), "key")) < 0;
        });
        Json out = result(std::move(final_records));
        out["runId"] = current.at("runId");
        if (before_run_) out["beforeRunId"] = before_run_->at("runId");
        return out;
    }

private:
    const AuthorInput& input_;
    std::string repo_path_;
    const Json& plan_;
    const std::function<Millis()>& clock_;
    const AuthorDependencies& dependencies_;
    const Step& root_;
    TestRecords authored_;
    std::vector<Json> failed_, dropped_;
    std::optional<RunRecord> before_run_;
    Ids before_failed_;

    void fail(const std::string& key, const std::string& reason) {
        failed_.push_back({{"key", key}, {"reason", reason}});
    }

    std::string target_key(const std::string& id) const {
        for (const Json& target : plan_.at("targets"))
            if (target_test_id(plan_, target) == id) return text_of(target, "key");
        return id;
    }

    Json result(Json authored) const {
        return {
            {"planId", plan_.at("planId")},    {"author", "claude-cli"}, {"briefs", Json::array()},
            {"authored", std::move(authored)}, {"failed", failed_},      {"dropped", dropped_}};
    }

    Expected<Done> write_all(const std::string& model, const Step& targets) {
        for (const Json& target : plan_.at("targets")) {
            const std::string key = text_of(target, "key");
            Step one = targets.plan({.name = "target", .key = step_key(key), .required = false});
            if (!one.start()) return Unexpected(one.not_started());
            Registration registration{repo_path_,       plan_,        target, "claude-cli",
                                      to_iso(clock_()), std::nullopt, {}};
            if (target.at("kind") == "regression" && !input_.before)
                registration.note = "pre-fix failure unverified";
            bool stop = false;
            auto test = author_target(registration, model, dependencies_.claude, stop);
            if (test) {
                one.done({{"key", key}, {"testId", test->at("id")}, {"file", test->at("file")}},
                         StepEffect::committed);
                authored_.push_back(std::move(test).value());
                continue;
            }
            // ファイルを書いた後の失敗では、書いたものが残っている
            one.fail(test.error(), test.error().reason == "write-failed" ? StepEffect::partial
                                                                         : StepEffect::none);
            if (stop || is_stopped(test.error())) return Unexpected(test.error());
            fail(key, issue_list(test.error()));
            dropped_.push_back({{"target", target}, {"reason", "author_failed"}});
        }
        return Done{};
    }

    // --before: 再現テストが、直す前のコミットで落ちるか。最後に終えた単位の番号を返す
    std::string verify_before(const std::string& after) {
        Ids regressions;
        for (const TestRecord& test : authored_)
            if (test.at("kind") == "regression") regressions.insert(text_of(test, "id"));
        if (!input_.before || regressions.empty()) return after;
        Step verify = root_.begin({.name = "verify", .after = after, .required = false});
        auto run = with_detached_worktree(
            repo_path_, *input_.before, verify,
            [&](const std::string& worktree) {
                return copy_authored(repo_path_, worktree, authored_);
            },
            [&](const std::string& worktree, const Step& step) {
                return dependencies_.run(run_input(worktree, regressions, input_.bus), step);
            });
        if (run) {
            before_failed_ = ids_with(*run, "failed");
            before_run_ = std::move(run).value();
            Json red = Json::array(), green = Json::array();
            for (const std::string& id : regressions)
                (before_failed_.contains(id) ? red : green).push_back(id);
            verify.done({{"red", red}, {"green", green}});
        } else {
            verify.fail(because(run.error(), "child-failed", true));
        }
        for (const TestRecord& test : authored_) {
            const std::string id = text_of(test, "id");
            if (!regressions.contains(id) || before_failed_.contains(id)) continue;
            fail(target_key(id), run.has_value()
                                     ? "pre-fix run did not fail"
                                     : "pre-fix verification failed: " + issue_list(run.error()));
        }
        return verify.unit();
    }
};

Json session_result(const Json& plan) {
    Json briefs = Json::array();
    for (const Json& target : plan.at("targets"))
        briefs.push_back({{"key", target.at("key")},
                          {"file", target.at("file")},
                          {"brief", target.at("brief")}});
    return {{"planId", plan.at("planId")}, {"author", "session"},     {"briefs", briefs},
            {"authored", Json::array()},   {"failed", Json::array()}, {"dropped", Json::array()}};
}

} // namespace

bool is_commit(const std::string& text) {
    return text.size() >= 7 && text.size() <= 64 &&
           std::all_of(text.begin(), text.end(), [](char c) {
               return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
           });
}

Expected<Json> author_tests(const AuthorInput& input, const Json& stored_plan,
                            const std::optional<std::string>& model,
                            const std::function<Millis()>& clock,
                            const AuthorDependencies& dependencies, const Step& root, Step& load) {
    {
        using namespace zod;
        static const SchemaPtr schema =
            object({{"author", enum_({"session", "claude-cli"})}})->strict();
        AUGUR_TRY([[maybe_unused]] const Json checked,
                  parse_with(*schema, {{"author", input.author}}));
    }
    const auto refuse = [&](const std::string& message, const char* reason) {
        return load.guard(Expected<Json>(Unexpected(because(failed(message, 1), reason))));
    };
    if (input.before && !is_commit(*input.before))
        return refuse("before must be a 7-64 character hexadecimal SHA", "input-invalid");
    const Json& plan = stored_plan.at("plan");
    const std::string repo_path =
        resolve_path(input.repo_path.empty() ? text_of(stored_plan, "repoPath") : input.repo_path);
    AUGUR_TRY(const TestsConfig config, load.guard(load_tests_config(repo_path)));
    if (config.repository != text_of(plan, "repository"))
        return refuse(
            "test plan belongs to " + text_of(plan, "repository") + ", not " + config.repository,
            "repository-mismatch");
    const std::size_t targets = plan.at("targets").size();
    if (input.author == "session") {
        load.done({{"targets", targets}});
        Json out = session_result(plan);
        Step briefs = root.begin({.name = "targets", .after = load.unit()});
        constexpr std::size_t most = 200 * 1024; // 1 つの単位の結果は 256 KiB まで
        if (root.stop() != nullptr && stringify(out.at("briefs")).size() > most)
            return briefs.guard(Expected<Json>(Unexpected(
                because(failed("the briefs are too large for the answer; use `augur tests author`"),
                        "briefs-too-large"))));
        briefs.done({{"written", 0}, {"briefs", out.at("briefs")}});
        return out;
    }
    if (!model || lapilli::text::js_trim(*model).empty())
        return refuse("augur.config.json authoring.model is required for --author claude-cli",
                      "model-missing");
    // 期限は、1 件ずつ書かせてこの数で終わるように決めてある
    constexpr std::size_t most = 25;
    if (root.stop() != nullptr && targets > most)
        return refuse(
            "the plan has " + std::to_string(targets) + " targets; at most " + std::to_string(most),
            "unit-limit");
    load.done({{"targets", targets}});
    return Authoring(input, repo_path, plan, clock, dependencies, root).run(*model, load.unit());
}

} // namespace augur::authoring
