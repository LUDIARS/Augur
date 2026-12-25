# Augur native (C++)

Augur の C++ 版。計画は [spec/plan/2026-12-23-cpp-migration.md](../spec/plan/2026-12-23-cpp-migration.md)、保つべき約束は
[spec/plan/2026-12-23-cpp-migration-contracts.md](../spec/plan/2026-12-23-cpp-migration-contracts.md)。
呼び出し側は今も `node bin/augur.mjs` を呼ぶ。`bin/native.json` に載せたコマンドだけが、この版で動く (今は、この版にしかない `chain` だけ)。

## ビルドと試験

clang 18 以上 (Windows は clang-cl)、CMake 3.24 以上、Ninja、OpenSSL 3 の開発用部品が要る。ほかの部品は固定した版を取ってくる。

```sh
git submodule update --init lib/lapilli lib/portus
cd native
cmake --preset ninja-dev
cmake --build --preset ninja-dev
ctest --preset ninja-dev
```

| プリセット | 用途 |
|---|---|
| `ninja-dev` | 普段の作業 |
| `verify` | Release。警告を誤りにする |
| `asan-ubsan` | サニタイザ |

- sqlite.org に届かない所では `-DAUGUR_SYSTEM_SQLITE=ON` (OS の SQLite 3.45 以上を使う)。
- 2 つ目のプリセットからは `-DFETCHCONTENT_SOURCE_DIR_BOOST=$PWD/build/ninja-dev/_deps/boost-src` で、Boost を取り直さずに済む。
- clang のサニタイザの実行時が無い所では `CC=gcc CXX=g++ cmake --preset asan-ubsan`。

CI (`.github/workflows/native.yml`) が、固定した SQLite で Linux と Windows のビルドと試験、
Node 版との突き合わせを行う。Windows は、その場で動かした Node 版と比べる。

## Node 版との突き合わせ

[parity/README.md](parity/README.md)。

```sh
node native/parity/run.mjs --native native/build/ninja-dev/src/app/augur
```

## 部の分け方

| フォルダ | 中身 | 状態 |
|---|---|---|
| `support` | JS と同じ JSON・zod の検査・並べ順・番号・時刻・ファイル | できた |
| `config` | Augur の設定、対象リポの設定 | できた |
| `model` | 台帳と実行記録の形 | できた |
| `anatomia` | Anatomia の CLI を呼ぶ所 | できた |
| `app` | 入口、引数、コマンドの表、Node 版への引き渡し | できた |
| `ledger` | 台帳・実行・記録・報告・退役・flag・evidence、実行計画 (`tests exec-plan・ingest・seal`) | できた |
| `planning` | `plan`、`review-plan` | できた |
| `authoring` | `tests plan・author・register・latency` | できた |
| `contracts` | `contracts`、C++ への差し込み (TS・JS への差し込みは Node 版へ渡す) | できた |
| `mcp` | stdio の MCP | できた |

向きは `app → mcp → authoring → ledger → contracts → anatomia → config・model → support`。`planning` は `support` だけに乗り、
`authoring` は `planning` の判断も使う。

コマンドを移すときは、その部の `commands.cpp` の表に 1 行足す。表に無いコマンドは、Node 版 (`bin/augur-node.mjs`) にそのまま渡る。

## 書き方

- 失敗は `Expected<T>` で返し、終了コードは `Error::exit_code` に入れる。画面に出すのは `app/cli.cpp` だけ。
- 台帳・記録・計画は schema を通した `Json` のまま持つ。キーは定義の順に並ぶので、そのまま書けば Node 版と同じになる。
- 並べ替えは、TS が `localeCompare` なら `locale_compare`、引数なしの `sort()` なら `lapilli::text::JsLess`。
- 文字数は UTF-16 で数える。子プロセスの出力や人の文を切るときは `support/js_text` の `js_cut`、それを含む JSON を書くときは同じ所の
  `stringify` を使う (絵文字の途中で切れたときの `\ude00` まで Node 版と同じになる)。
- 検査で落ちたとき、画面には最初の 1 件を "項目: 理由" で出す。Node 版が `Error#message` をそのまま使う所では `issue_list` で
  zod と同じ一覧にする。
- 正規表現の部品・ICU・YAML の部品は使わない。
