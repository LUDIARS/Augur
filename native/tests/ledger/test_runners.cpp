// Domain: test-lifecycle
#include "fixtures.hpp"
#include "ledger/bus.hpp"
#include "ledger/fields.hpp"
#include "ledger/runners.hpp"
#include "ledger/vitest.hpp"

#include "lapilli/test/check.hpp"

#include <string>
#include <vector>

using augur::testing::record;
using Argv = std::vector<std::string>;

LAPILLI_TEST("vitest は既定でも npx でも、リポの中の本体を node で直接動かす") {
    const Argv head{"node", "node_modules/vitest/vitest.mjs", "run", "test/example.test.ts",
                    "--reporter=json"};
    augur::RunnerConfig config;
    LAPILLI_CHECK(augur::build_calls("vitest", {record()}, config).at(0).argv == head);
    config.command = Argv{"npx", "vitest", "run"};
    LAPILLI_CHECK(augur::build_calls("vitest", {record()}, config).at(0).argv == head);
    config.command = Argv{"node", "tools/vitest.mjs", "run"};
    LAPILLI_CHECK_EQ(augur::build_calls("vitest", {record()}, config).at(0).argv.at(1),
                     std::string("tools/vitest.mjs"));
}

LAPILLI_TEST("設定が無いときの cargo・gtest・unity の引数") {
    const augur::TestRecords tests{record({{"selector", "Suite.Case"}})};
    const auto argv = [&](const char* runner) {
        return augur::build_calls(runner, tests, {}).at(0).argv;
    };
    LAPILLI_CHECK(argv("cargo") == (Argv{"cargo", "test", "Suite.Case"}));
    LAPILLI_CHECK(argv("gtest") ==
                  (Argv{"ctest", "--output-on-failure", "--gtest_filter=Suite.Case"}));
    LAPILLI_CHECK(argv("unity") ==
                  (Argv{"unity", "-batchmode", "-runTests", "-testFilter", "Suite.Case"}));
}

LAPILLI_TEST("reporter の絶対パスを台帳の相対パスに当てる") {
    const std::string file = "tests/blocks/session/end.block.test.ts",
                      worktree = "E:/Work/.wt-blocks";
    LAPILLI_CHECK(augur::same_test_file(worktree + "/" + file, file, true));
    LAPILLI_CHECK(augur::same_test_file(
        R"(E:\Work\.wt-blocks\tests\blocks\session\end.block.test.ts)", file, true));
    LAPILLI_CHECK(augur::same_test_file(worktree + "/" + file, "./" + file, true));
    LAPILLI_CHECK(!augur::same_test_file(worktree + "/other-" + file, file, true));
    const std::string upper = "e:/work/.wt-x/TESTS/BLOCKS/SESSION/END.BLOCK.TEST.TS";
    LAPILLI_CHECK(augur::same_test_file(upper, file, true));
    LAPILLI_CHECK(!augur::same_test_file(upper, file, false));
}

LAPILLI_TEST("自分のファイル名を名前にしたものだけが、ファイル全体を指す") {
    const std::string file = "src/a/request.test.ts";
    LAPILLI_CHECK(augur::is_file_level(record({{"name", file}, {"file", file}})));
    LAPILLI_CHECK(
        augur::is_file_level(record({{"name", R"(src\a\request.test.ts)"}, {"file", file}})));
    LAPILLI_CHECK(!augur::is_file_level(
        record({{"name", file}, {"file", file}, {"selector", "suite works"}})));
    LAPILLI_CHECK(!augur::is_file_level(record({{"file", file}})));
}

LAPILLI_TEST("wrapper は引数を 1 つずつ囲み、Windows のパスを /mnt の形にもする") {
    LAPILLI_CHECK_EQ(augur::posix_quote("it's spaced"), std::string(R"('it'\''s spaced')"));
    LAPILLI_CHECK(augur::expand_wrapper({"docker", "{cmd}", "{cwd}", "{cwd_posix}"},
                                        {"node", "a b", "it's"},
                                        R"(E:\Work Tree; touch escaped)") ==
                  (Argv{"docker", R"('node' 'a b' 'it'\''s')", R"(E:\Work Tree; touch escaped)",
                        "'/mnt/e/Work Tree; touch escaped'"}));
}

LAPILLI_TEST("子に渡す環境変数は、決まった名前と許した名前だけ。AUGUR_ は許しても渡さない") {
    const auto env = augur::allowed_environment(
        {"VISIBLE", "AUGUR_HOME"},
        {{"PATH", "/bin"}, {"SECRET", "x"}, {"AUGUR_HOME", "/a"}, {"VISIBLE", "y"}});
    LAPILLI_CHECK_EQ(env.size(), std::size_t{2});
    LAPILLI_CHECK(env[0].first == "PATH" && env[1].first == "VISIBLE");
}

LAPILLI_TEST("塊の境目で分かれた文字も化けない") {
    const augur::BusConfig local;
    const augur::BusInput input{"/",
                                {"sh", "-c", R"(printf '\343\201'; sleep 0.1; printf '\202')"},
                                {{"PATH", "/usr/bin:/bin"}},
                                20000};
#ifndef _WIN32
    LAPILLI_CHECK_EQ(augur::run_on_bus(local, input).out, std::string("あ"));
#endif
}

LAPILLI_TEST("出しすぎた runner は止めて error にし、起動できない runner も結果で返す") {
    const augur::BusConfig local;
    augur::BusInput input{"/", {""}, {{"PATH", "/usr/bin:/bin"}}, 20000};
    const augur::BusOutput empty = augur::run_on_bus(local, input);
    LAPILLI_CHECK(!empty.exit_code);
    LAPILLI_CHECK_EQ(empty.err, std::string("bus argv must not be empty"));
#ifndef _WIN32
    input.argv = {"sh", "-c", "echo note >&2; yes; echo end"};
    const augur::BusOutput loud = augur::run_on_bus(local, input);
    LAPILLI_CHECK(loud.output_limit && !loud.timed_out && !loud.exit_code);
    LAPILLI_CHECK(loud.out.size() <= (64U << 20U));
    LAPILLI_CHECK(augur::stop_reason(loud) == "runner output exceeded 64 MiB");
#endif
}
