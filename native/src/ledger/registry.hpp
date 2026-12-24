// Domain: test-lifecycle
#pragma once
// テスト台帳 <リポ>/.augur/tests.jsonl の読み書き (spec/data/test-registry.md §2)。
// Node 版と同じ lock・同じ並び・同じ項目の順で書くので、どちらの版からも同時に使える。
#include "support/error.hpp"

#include <functional>
#include <string>
#include <vector>

namespace augur {

using TestRecord = zod::Json; // test_record_schema() を通ったもの
using TestRecords = std::vector<TestRecord>;

// 台帳が壊れている (RegistryValidationError)。error は一覧を 1 行ずつ
struct RegistryProblem {
    std::string message;
    std::vector<std::string> errors;
    // false は、台帳のファイルそのものが読めなかった (Node 版ではただの Error)
    bool validation = true;
};
template <class T>
using RegistryExpected = BasicExpected<T, RegistryProblem>;

std::string registry_path(const std::string& repo_path);
//"t-" + sha1(repository \n file \n name) の先頭 12 桁
std::string test_id(const std::string& repository, const std::string& file,
                    const std::string& name);

// ファイルが無ければ空。番号の順
RegistryExpected<TestRecords> read_registry(const std::string& repo_path);
Expected<TestRecords> load_registry(const std::string& repo_path);
// 読んだうえで、番号・重複・ファイルの有無まで確かめる
Expected<TestRecords> load_validated_registry(const std::string& repo_path);
// 同じ確かめ方で、誤りの一覧も返す
RegistryExpected<TestRecords> read_validated_registry(const std::string& repo_path);
// 問題の一覧。空なら正しい。実行宣言 (requires・cleanupOf など) のつじつまも見る
std::vector<std::string> lint_registry(const std::string& repo_path);
// lock を取り、読み、update が返したものを書く。update が失敗したら書かない
Expected<Done> update_registry(const std::string& repo_path,
                               const std::function<Expected<TestRecords>(TestRecords)>& update);
// 同じ番号があれば置き換える。履歴 (作成日時・回数・状態など) は元のものを残す。書いた 1 件を返す
Expected<TestRecord> upsert_test(const std::string& repo_path, const TestRecord& input);

// file がリポの中の普通のファイルかを見る。シンボリックリンクで外へ出るものは通さない。空なら正しい
std::vector<std::string> validate_repository_file(const std::string& repo_path,
                                                  const std::string& file,
                                                  bool require_existing = true);
// 通れば絶対パス
Expected<std::string> resolve_repository_file(const std::string& repo_path, const std::string& file,
                                              bool require_existing = true);

} // namespace augur
