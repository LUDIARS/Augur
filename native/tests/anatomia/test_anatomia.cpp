// Domain: test-lifecycle
// Anatomia の代わりに、引数で答えを選ぶ小さなスクリプトを置いて確かめる。
#include "anatomia/anatomia.hpp"
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/test/check.hpp"

#include <filesystem>
#include <string>

namespace {
struct Stand {
    augur::Anatomia anatomia{augur::from_path(std::filesystem::temp_directory_path() /
                                              ("augur-anatomia-" + augur::run_id(augur::now())))};
    explicit Stand(const std::string& script) {
        std::filesystem::create_directories(augur::to_path(anatomia.directory + "/bin"));
        LAPILLI_CHECK(static_cast<bool>(
            augur::write_text(anatomia.directory + "/bin/anatomia.mjs",
                              "const [command, name] = process.argv.slice(2);\n" + script)));
    }
    ~Stand() { std::filesystem::remove_all(augur::to_path(anatomia.directory)); }
};
constexpr const char* graph = R"(
const hit = (anchor, fanIn) => ({ name: anchor, signature: "", filePath: "a.ts", startLine: 1, endLine: 2, anchor, fanIn, fanOut: 0 });
const callers = { a: [hit("c", 1), hit("b", 0), { ...hit("x", 0), anchor: null }], c: [hit("d", 3), hit("a", 1)], d: [hit("e", 0)] };
process.stdout.write(JSON.stringify({ hits: callers[name] ?? [] }));
)";
} // namespace

LAPILLI_TEST("呼び出し元を決めた段までたどる") {
    const Stand stand(graph);
    const auto one = stand.anatomia.callers("a", ".", 1).value();
    LAPILLI_CHECK_EQ(one.size(), std::size_t{2});
    LAPILLI_CHECK_EQ(one[0].at("anchor").get<std::string>(), std::string("b"));
    const auto impacted = stand.anatomia.collect_callers(".", {"a"}, 2).value();
    LAPILLI_CHECK((impacted == std::vector<std::string>{"b", "c", "d"}));
}

LAPILLI_TEST("失敗の理由を伝える") {
    const Stand broken("process.stderr.write('壊れた'); process.exit(3);"),
        text("process.stdout.write('not json');"), shape("process.stdout.write('{}');");
    LAPILLI_CHECK_EQ(broken.anatomia.domains_program(".").error().message,
                     std::string("Anatomia exited 3: 壊れた"));
    LAPILLI_CHECK_EQ(text.anatomia.domains_program(".").error().message,
                     std::string("Anatomia returned invalid JSON: Unexpected token 'o', \"not "
                                 "json\" is not valid JSON"));
    LAPILLI_CHECK_EQ(shape.anatomia.domains_program(".").error().message,
                     std::string("modules: Required"));
    LAPILLI_CHECK_EQ(augur::Anatomia{"/nowhere"}.pr_review(".").error().message,
                     "Anatomia CLI not found: " + augur::resolve_path("/nowhere/bin/anatomia.mjs"));
}
