// Domain: service-runtime
#include "config/augur_config.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/test/check.hpp"

#include <cstdlib>
#include <filesystem>
#include <string>

namespace {
struct Folder {
    std::string path = augur::from_path(std::filesystem::temp_directory_path() /
                                        ("augur-config-" + augur::run_id(augur::now())));
    Folder() { std::filesystem::create_directories(augur::to_path(path + "/.augur")); }
    ~Folder() { std::filesystem::remove_all(augur::to_path(path)); }
    void write(const std::string& name, const std::string& text) const {
        LAPILLI_CHECK(static_cast<bool>(augur::write_text(path + "/" + name, text)));
    }
};
} // namespace

LAPILLI_TEST("テスト設定の既定値と、領域ごとの上限") {
    const Folder folder;
    folder.write(
        ".augur/tests.config.json",
        R"({"repository":"a/b","quota":{"domains":{"x":{"max":3},"y":{"priority":"high"}}},"buses":{"w":{"type":"wrapper","command":["sh"]}}})");
    const auto config = augur::load_tests_config(folder.path).value();
    LAPILLI_CHECK_EQ(config.default_bus, std::string("local"));
    LAPILLI_CHECK_EQ(config.timeout_ms, 600000.0);
    LAPILLI_CHECK_EQ(config.quota.for_domain("x"), 3.0);
    LAPILLI_CHECK_EQ(config.quota.for_domain("y"), 16.0);
    LAPILLI_CHECK_EQ(config.quota.for_domain("z"), 12.0);
    LAPILLI_CHECK_EQ(config.retirement.exempt_kinds.size(), std::size_t{1});
    LAPILLI_CHECK_EQ(config.buses.get("w")->command.at(0), std::string("sh"));
}

LAPILLI_TEST("設定の誤りは項目の名前つき") {
    const Folder folder;
    LAPILLI_CHECK(augur::load_tests_config(folder.path)
                      .error()
                      .message.starts_with("test configuration not found: "));
    folder.write(".augur/tests.config.json",
                 R"({"repository":"a/b","buses":{"w":{"type":"ssh"}}})");
    LAPILLI_CHECK_EQ(
        augur::load_tests_config(folder.path).error().message,
        std::string("buses.w.type: Invalid discriminator value. Expected 'local' | 'wrapper'"));
    folder.write(".augur/tests.config.json", R"({"repository":"a/b","zzz":1})");
    LAPILLI_CHECK_EQ(augur::load_tests_config(folder.path).error().message,
                     std::string("Unrecognized key(s) in object: 'zzz'"));
}

LAPILLI_TEST("Augur の設定: 相対パスは Augur のフォルダから、手元の一覧はその場所から") {
    const Folder folder;
    folder.write("augur.config.json",
                 R"({"port":4210,"logLevel":"info","repositories":{"a/b":"."},"dataDir":"data"})");
    std::filesystem::create_directories(augur::to_path(folder.path + "/data"));
    folder.write("data/repositories.json", R"({"c/d":"../elsewhere"})");
    const auto config = augur::load_config(folder.path).value();
    LAPILLI_CHECK_EQ(config.data_dir, augur::resolve_path(folder.path, "data"));
    LAPILLI_CHECK_EQ(*config.repositories.get("a/b"), folder.path);
    LAPILLI_CHECK_EQ(*config.repositories.get("c/d"),
                     augur::resolve_path(folder.path, "elsewhere"));
    LAPILLI_CHECK_EQ(augur::resolve_bus(config, "local", {}).value().command.size(),
                     std::size_t{0});
    LAPILLI_CHECK_EQ(augur::resolve_bus(config, "x", {}).error().message,
                     std::string("unknown bus: x"));
    folder.write("data/repositories.json", R"({"a/b":"."})");
    LAPILLI_CHECK_EQ(
        augur::load_config(folder.path).error().message,
        std::string("repositories defined in both augur.config.json and the local file: a/b"));
}
