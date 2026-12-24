// Domain: contract-observation
#include "contracts/manifest.hpp"
#include "contracts/paths.hpp"
#include "contracts/project.hpp"
#include "contracts/summary.hpp"
#include "project_folder.hpp"
#include "support/js_parse.hpp"

#include "lapilli/test/check.hpp"

#include <string>

namespace {

namespace contracts = augur::contracts;
using lapilli::Json;

Json entry(const std::string& file = "src/budget.cpp",
           const std::string& module = "contracts/budget.hpp") {
    return {{"id", "C-1"},
            {"criterion", "C-1 budget.ms > 0"},
            {"symbol", "resolveBudget"},
            {"file", file},
            {"module", module}};
}
Json manifest(Json contracts) { return {{"version", 1}, {"contracts", std::move(contracts)}}; }
Json with(Json value, const std::string& key, Json item) {
    value[key] = std::move(item);
    return value;
}
std::string error_of(const Json& value) {
    const auto parsed = contracts::parse_contracts_manifest(value);
    LAPILLI_CHECK(!parsed);
    LAPILLI_CHECK_EQ(parsed.error().exit_code, 1);
    return parsed.error().message;
}

} // namespace

LAPILLI_TEST("書かれていない項目は既定値になる") {
    const auto parsed =
        contracts::parse_contracts_manifest(manifest(Json::array({entry("./src\\a.cpp")}))).value();
    LAPILLI_CHECK_EQ(parsed.import_from, std::string("@ludiars/log-weaver"));
    LAPILLI_CHECK(!parsed.runtime_file);
    LAPILLI_CHECK_EQ(parsed.contracts.at(0).sample, 1.0);
    LAPILLI_CHECK_EQ(parsed.contracts.at(0).file, std::string("src/a.cpp"));
}

LAPILLI_TEST("重なる番号、知らない項目、範囲の外は断る") {
    LAPILLI_CHECK_EQ(error_of(manifest(Json::array({entry(), entry()}))),
                     std::string("contracts.1.id: duplicate contract id 'C-1'"));
    LAPILLI_CHECK_EQ(error_of(manifest(Json::array({with(entry(), "extra", 1)}))),
                     std::string("contracts.0: Unrecognized key(s) in object: 'extra'"));
    LAPILLI_CHECK(error_of(manifest(Json::array({with(entry(), "sample", 2)})))
                      .starts_with("contracts.0.sample: "));
    LAPILLI_CHECK(error_of(with(manifest(Json::array()), "version", 2)).starts_with("version: "));
}

LAPILLI_TEST("リポの外へ出るパスは断る") {
    for (const char* file : {"../outside.cpp", "/outside.cpp", "C:\\outside.cpp",
                             "src/bad\nname.cpp", "a/../../b.cpp", ".", ""})
        LAPILLI_CHECK(error_of(manifest(Json::array({entry(file)}))).starts_with("contracts.0."));
    LAPILLI_CHECK_EQ(
        error_of(with(manifest(Json::array()), "contractsDir", "..")),
        std::string("contractsDir: must be a repository-relative path contained by the project"));
}

LAPILLI_TEST("posix の normalize と relative") {
    LAPILLI_CHECK_EQ(contracts::posix_normalize("a//b/./../c/"), std::string("a/c/"));
    LAPILLI_CHECK_EQ(contracts::posix_normalize("../../a/.."), std::string("../.."));
    LAPILLI_CHECK_EQ(contracts::posix_normalize("/../a"), std::string("/a"));
    LAPILLI_CHECK_EQ(contracts::posix_normalize("/"), std::string("/"));
    LAPILLI_CHECK_EQ(contracts::posix_normalize("./"), std::string("./"));
    LAPILLI_CHECK_EQ(contracts::relative_from_file("src/a/b.cpp", "contracts/b.hpp"),
                     std::string("../../contracts/b.hpp"));
    LAPILLI_CHECK_EQ(contracts::relative_from_file("src/b.cpp", "src/b.hpp"), std::string("b.hpp"));
    LAPILLI_CHECK_EQ(contracts::relative_from_file("b.cpp", "contracts/b.hpp"),
                     std::string("contracts/b.hpp"));
}

LAPILLI_TEST("C++ 以外のファイルを挙げた宣言だけを Node 版へ渡す") {
    const auto script = [](const Json& contracts) {
        const ProjectFolder project;
        project.write("augur.contracts.json", manifest(contracts).dump());
        return augur::has_script_contracts(project.path);
    };
    LAPILLI_CHECK(!script(Json::array()));
    LAPILLI_CHECK(!script(Json::array({entry(), with(entry("src/B.HPP"), "id", "C-2")})));
    LAPILLI_CHECK(script(Json::array({entry(), with(entry("src/b.ts"), "id", "C-2")})));
    LAPILLI_CHECK(script(Json::array({entry("src/b.cpp", "contracts/b.contract.ts")})));

    // 宣言が無い・読めないときは C++ 版が自分で誤りを言う
    const ProjectFolder project;
    LAPILLI_CHECK(!augur::has_script_contracts(project.path));
    LAPILLI_CHECK(!augur::has_script_contracts(project.path + "/none"));
    project.write("augur.contracts.json", "{");
    LAPILLI_CHECK(!augur::has_script_contracts(project.path));
}

LAPILLI_TEST("リンクでリポの外へ出るファイルは読まない") {
    const ProjectFolder project, outside;
    outside.write("secret.hpp", "x");
    project.write("inside.hpp", "y");
    LAPILLI_CHECK_EQ(contracts::read_project_file(project.path, "inside.hpp").value().value(),
                     std::string("y"));
    LAPILLI_CHECK(!contracts::read_project_file(project.path, "none.hpp").value());
    std::error_code error;
    std::filesystem::create_symlink(augur::to_path(outside.path + "/secret.hpp"),
                                    augur::to_path(project.path + "/link.hpp"), error);
    if (error) return; // Windows では権限が要る
    LAPILLI_CHECK_EQ(contracts::read_project_file(project.path, "link.hpp").error().message,
                     std::string("contract path leaves project: link.hpp"));
    LAPILLI_CHECK_EQ(contracts::real_path(project.path + "/none/x").error().message,
                     "ENOENT: no such file or directory, lstat '" +
                         augur::resolve_path(project.path, "none") + "'");
}
