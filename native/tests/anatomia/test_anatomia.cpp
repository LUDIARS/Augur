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

LAPILLI_TEST("PR の影響は、分析に入っていれば 1 回の起動で決め、足りない分だけ聞く") {
    const std::string review =
        "if (command === 'callers') { require_callers(); } else "
        "process.stdout.write(JSON.stringify({"
        " temporary: true, diff: { available: true, files: [], anchors: { added: ['new'], changed: "
        "['a'],"
        " all: ['a', 'new'] } }, domain: { targetDomains: [], dualLayer: { unclassifiedAnchors: [] "
        "} },"
        " quality: { changedFunctions: [] }, architecture: { changedViolations: [] },"
        " asked: process.argv.slice(2).join(' '), ...extra }));\n";
    const auto stand = [&](const std::string& extra, const std::string& callers) {
        return Stand("const extra = " + extra + ";\nconst require_callers = () => {" + callers +
                     "};\n" + review);
    };
    const std::string refuse = "process.stderr.write('起動しすぎ'); process.exit(4);";
    const std::string answer =
        "const hit = (anchor) => ({ name: anchor, signature: '', filePath: 'a.ts', startLine: 1,"
        " endLine: 2, anchor, fanIn: 0, fanOut: 0 });"
        " process.stdout.write(JSON.stringify({ hits: name === 'a' ? [hit('c')] : [hit('a')] }));";
    const std::vector<std::string> expected{"c"};
    const auto run = [](const Stand& at) { return analyze_pr(at.anatomia, ".", "main", 2); };

    const auto listed =
        stand("{ impact: { callerDepth: 2, callers: { a: ['c'], new: ['a'] } } }", refuse);
    const auto once = run(listed).value();
    LAPILLI_CHECK((once.changed_anchors == std::vector<std::string>{"a", "new"}));
    LAPILLI_CHECK(once.impacted_anchors == expected);
    LAPILLI_CHECK(
        once.analysis.at("asked").get<std::string>().ends_with("--base main --caller-depth 2"));

    // 引数を知らない版の Anatomia、ほかの段数、一部だけのもの
    LAPILLI_CHECK(run(stand("{}", answer)).value().impacted_anchors == expected);
    LAPILLI_CHECK(run(stand("{ impact: { callerDepth: 1, callers: { a: [], new: [] } } }", answer))
                      .value()
                      .impacted_anchors == expected);
    LAPILLI_CHECK(run(stand("{ impact: { callerDepth: 2, callers: { new: ['a'] } } }", answer))
                      .value()
                      .impacted_anchors == expected);
    LAPILLI_CHECK_EQ(run(stand("{}", refuse)).error().message,
                     std::string("Anatomia exited 4: 起動しすぎ"));
}

LAPILLI_TEST("終わらない Anatomia は、上限で止める") {
    Stand stand("setTimeout(() => {}, 60000);");
    stand.anatomia.timeout = std::chrono::milliseconds(300);
    LAPILLI_CHECK_EQ(stand.anatomia.pr_review(".").error().message,
                     std::string("Anatomia timed out after 300ms"));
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
    LAPILLI_CHECK_EQ(augur::Anatomia{.directory = "/nowhere"}.pr_review(".").error().message,
                     "Anatomia CLI not found: " + augur::resolve_path("/nowhere/bin/anatomia.mjs"));
}
