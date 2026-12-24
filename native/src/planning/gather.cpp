// Domain: test-planning-engine
#include "planning/gather.hpp"

#include "support/files.hpp"
#include "support/js_parse.hpp"

#include "lapilli/process.hpp"
#include "lapilli/text.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace augur::planning {

using lapilli::text::js_trim;
using zod::Json;

namespace {

// Node の spawnSync の既定。標準出力と標準エラーを合わせてこれを超えると、git は失敗とみなされる
constexpr std::size_t max_output = 1024 * 1024;
constexpr std::chrono::seconds git_timeout{60};

// テストの道具は、よくある名前の依存から見当をつける。--project で言い直せる
constexpr std::array<std::pair<const char*, const char*>, 5> runners{{
    {"vitest", "vitest"},
    {"jest", "jest"},
    {"@playwright/test", "playwright"},
    {"playwright", "playwright"},
    {"cypress", "cypress"},
}};

} // namespace

GitResult run_git(const std::vector<std::string>& args, const std::string& cwd) {
    lapilli::process::Spec spec;
    spec.argv = {"git"};
    spec.argv.insert(spec.argv.end(), args.begin(), args.end());
    spec.cwd = to_path(cwd);
    spec.timeout = git_timeout;
    spec.max_stdout = spec.max_stderr = max_output;
    const lapilli::process::Result result = lapilli::process::run(spec);
    if (result.spawn_error) return {false, {}, "spawnSync git " + result.spawn_error->errno_name};
    if (result.timed_out)
        return {false,
                {},
                "git did not finish within " + std::to_string(git_timeout.count()) + " seconds"};
    return {result.ok() && result.out.size() + result.err.size() <= max_output,
            lapilli::text::sanitize_utf8(result.out), lapilli::text::sanitize_utf8(result.err)};
}

std::optional<Json> gather_change(const GatherIo& io, const std::string& base) {
    const GitResult diff = io.git({"diff", "--no-ext-diff", base}, io.cwd);
    if (!diff.ok) {
        io.warn("git diff " + base +
                " failed; planning without change signals: " + js_trim(diff.err));
        return std::nullopt;
    }
    const GitResult names = io.git({"diff", "--name-only", base}, io.cwd);
    Json files = Json::array();
    if (names.ok) {
        const auto lines = lapilli::text::split(names.out, '\n');
        for (std::size_t index = 0; index < lines.size(); ++index) {
            std::string line = lines[index];
            // split(/\r?\n/)。最後の行の後ろには改行が無い
            if (index + 1 < lines.size() && line.ends_with('\r')) line.pop_back();
            if (!line.empty()) files.push_back(line);
        }
    } else {
        io.warn("git diff --name-only " + base + " failed; changed file list is empty");
    }
    Json change = Json::object();
    if (!js_trim(diff.out).empty()) change["diff"] = diff.out;
    if (!files.empty()) change["changedFiles"] = files;
    if (change.empty()) return std::nullopt;
    return change;
}

std::optional<std::string> read_signal(const GatherIo& io, const std::string& path) {
    if (path == "-") return io.read_stdin();
    auto text = read_text(path);
    if (text) return std::move(text).value();
    io.warn("could not read " + path + "; planning without it: " + text.error().message);
    return std::nullopt;
}

std::optional<Json> read_json_signal(const GatherIo& io, const std::string& path,
                                     std::string_view label) {
    const auto text = read_signal(io, path);
    if (!text) return std::nullopt;
    std::string why;
    auto value = js_parse(*text, &why);
    if (!value)
        io.warn(std::string(label) + " at " + path +
                " is not valid JSON; planning without it: " + why);
    return value;
}

Json coverage_from(std::string_view path, const std::string& text) {
    const char* format =
        path.ends_with(".info") ? "lcov" : (path.ends_with(".json") ? "json" : "text");
    return Json{{"format", format}, {"content", text}};
}

Expected<std::optional<Json>> infer_project(const GatherIo& io) {
    using Found = std::optional<Json>;
    const std::string path = from_path(to_path(io.cwd) / "package.json");
    if (!file_exists(path)) return Found{};
    std::string why;
    std::optional<Json> manifest;
    if (const auto text = read_text(path))
        manifest = js_parse(text.value(), &why);
    else
        why = text.error().message;
    if (!manifest) {
        io.warn("package.json is not valid JSON; project context is empty: " + why);
        return Found{};
    }
    if (manifest->is_null())
        return Unexpected(failed("Cannot read properties of null (reading 'devDependencies')"));

    // オブジェクトでなければ、どの項目も無いのと同じ
    const auto has_dependency = [&](const char* name) {
        const auto listed = [&](const char* group) {
            const auto found = manifest->find(group);
            return found != manifest->end() && found->is_object() && found->contains(name);
        };
        return listed("devDependencies") || listed("dependencies");
    };
    const auto text_of = [&](const char* key) -> std::optional<std::string> {
        const auto found = manifest->find(key);
        if (found == manifest->end() || !found->is_string()) return std::nullopt;
        return found->get<std::string>();
    };
    Json context = Json::object(), used = Json::array();
    if (const auto name = text_of("name")) context["name"] = *name;
    if (const auto manager = text_of("packageManager")) {
        const std::string name = manager->substr(0, manager->find('@'));
        if (!name.empty()) context["packageManager"] = name;
    }
    for (const auto& [dependency, runner] : runners)
        if (has_dependency(dependency) &&
            std::find(used.begin(), used.end(), Json(runner)) == used.end())
            used.push_back(runner);
    if (!used.empty()) context["testRunners"] = used;
    return context.empty() ? Found{} : Found{std::move(context)};
}

} // namespace augur::planning
