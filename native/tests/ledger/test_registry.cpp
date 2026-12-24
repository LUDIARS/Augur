// Domain: test-lifecycle
#include "ledger/registry.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"
#include "support/js_parse.hpp"

#include "lapilli/test/check.hpp"

#include <filesystem>
#include <string>

namespace {
struct Repo {
    std::string path = augur::from_path(std::filesystem::temp_directory_path() /
                                        ("augur-registry-" + augur::run_id(augur::now())));
    Repo() {
        std::filesystem::create_directories(augur::to_path(path + "/test"));
        LAPILLI_CHECK(static_cast<bool>(augur::write_text(path + "/test/a.ts", "")));
    }
    ~Repo() { std::filesystem::remove_all(augur::to_path(path)); }
};

augur::TestRecord record(const std::string& name) {
    auto value =
        augur::js_parse(
            R"({"runs":0,"name":"","id":"","repository":"a/b","file":"test/a.ts","runner":"vitest","kind":"assurance",
		"domains":{"program":["p"],"business":[]},"anchors":[],"origin":{"type":"manual","ref":""},"runtime":false,"always":false,
		"status":"active","createdAt":"2026-01-01T00:00:00.000Z","passStreak":0})")
            .value();
    value["name"] = name;
    value["id"] = augur::test_id("a/b", "test/a.ts", name);
    return value;
}
} // namespace

LAPILLI_TEST("書いた行は定義の順で、番号の順に並ぶ") {
    const Repo repo;
    for (const char* name : {"one", "two", "three"})
        LAPILLI_CHECK(static_cast<bool>(augur::upsert_test(repo.path, record(name))));
    const std::string text = augur::read_text(augur::registry_path(repo.path)).value();
    LAPILLI_CHECK(text.starts_with(R"({"id":"t-)"));
    LAPILLI_CHECK(text.find(R"("domains":{"business":[],"program":["p"]})") != std::string::npos);
    const auto records = augur::load_validated_registry(repo.path).value();
    LAPILLI_CHECK_EQ(records.size(), std::size_t{3});
    LAPILLI_CHECK(records[0].at("id") < records[1].at("id") &&
                  records[1].at("id") < records[2].at("id"));
    LAPILLI_CHECK(!augur::file_exists(augur::registry_path(repo.path) + ".lock"));
}

LAPILLI_TEST("登録し直しても履歴は残る") {
    const Repo repo;
    auto first = record("one");
    first["runs"] = 7;
    first["status"] = "probation";
    LAPILLI_CHECK(static_cast<bool>(augur::upsert_test(repo.path, first)));
    auto again = record("one");
    again["kind"] = "regression";
    const auto saved = augur::upsert_test(repo.path, again).value();
    LAPILLI_CHECK_EQ(saved.at("runs").get<int>(), 7);
    LAPILLI_CHECK_EQ(saved.at("status").get<std::string>(), std::string("probation"));
    LAPILLI_CHECK_EQ(saved.at("kind").get<std::string>(), std::string("regression"));
}

LAPILLI_TEST("リポの外へ出るファイルは通さない") {
    const Repo repo;
    std::filesystem::create_directory_symlink(std::filesystem::temp_directory_path(),
                                              augur::to_path(repo.path + "/test/link"));
    LAPILLI_CHECK(augur::validate_repository_file(repo.path, "test/a.ts").empty());
    LAPILLI_CHECK_EQ(augur::validate_repository_file(repo.path, "../x").at(0),
                     std::string("file must not contain .."));
    LAPILLI_CHECK_EQ(augur::validate_repository_file(repo.path, "test/none.ts").at(0),
                     std::string("file does not exist"));
    LAPILLI_CHECK(augur::validate_repository_file(repo.path, "test/new.ts", false).empty());
    LAPILLI_CHECK_EQ(augur::validate_repository_file(repo.path, "test/link/new.ts", false).at(0),
                     std::string("file resolves outside repository through a symlink"));
    LAPILLI_CHECK_EQ(augur::validate_repository_file(repo.path, "test").at(0),
                     std::string("file is not a regular file"));
}
