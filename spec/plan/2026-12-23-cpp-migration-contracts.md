---
title: C++ 移行で保つ約束の一覧
type: plan
service: augur
domain: service-runtime
status: in-progress
updated: 2026-12-23
---

# Augur の外から見える約束の一覧

対象: Augur `98a3102`。C++ 版が同じに保つべきものを、コードから書き出した。「実行確認」は、クラウドで今の Node 版を動かして確かめたもの。

## 1. 入口

- 呼び方は `node <Augur>/bin/augur.mjs <コマンド>`。設定とデータの場所は、呼んだ場所ではなく Augur のフォルダを基準に決まる。
- 起動に失敗したときと、受け止められなかった例外は終了コード 2。

| 終了コード | 意味 |
|---:|---|
| 0 | 成功 |
| 1 | 使い方か入力の誤り（文面は `error: 項目: 理由`）。一部のコマンドは「問題あり」 |
| 2 | Augur の内部の失敗。`inject` は使い方の誤りも 2 |
| 3 | `tests run` の対象が0件（`--for-revisor` のときは 0） |
| 4 | `tests plan` がドメイン未定義で止まった |

## 2. CLI

引数の決まり: 繰り返せるのは `--quality --rule --program --business --anchor --ux` だけ。ほかの重複は誤り。`--` で始まる値は「値なし」とみなす。`--business` と `--program` は `list` のときだけ値を取らない。

| コマンド | 引数 | 標準入力 | 標準出力 | 終了 |
|---|---|---|---|---|
| （なし）・`help`・`--help` | | | 使い方 | 0 |
| `plan` | `--kind --description`（または位置引数）`--outcome --base`（既定 HEAD）`--no-git --failure-log --failure-command --failure-exit --coverage --signals --goals --quality --domain --project --request --json --out` | `-` を指定した項目。1回だけ読む | 文章、`--json` で2字下げ JSON | 0/1/2 |
| `review-plan` | `--json` | version 1 の JSON | `{stages, testCases}` の2字下げ JSON。理由は日本語 | 0/1/2 |
| `inject scan・apply・check・remove` | `--project` か `--fleet`、`--json --dry-run --strict --rule --diff-base --analysis --include-existing` | | 文章か JSON | 0/1/2 |
| `contracts lint` | `--project` | | 文章 | 問題があれば 1 |
| `contracts report` | `--project --logs`、`--since` か `--all` のどちらか、`--acceptance --json --markdown` | | 文章・JSON・Markdown | 0/1/2 |
| `contracts runtime sync・check` | `--project --path` | | 文章 | 古ければ `check` が 1 |
| `tests list` | `--repo --domain --business --program --kind --status --json` | | 一覧 | 0 |
| `tests show <id>` | `--repo --json` | | 1件 | 無ければ 1 |
| `tests register` | `--repo --file --name --runner --selector --kind --program --business --anchor --ux --runtime --always`、または `--from-plan`（command 型の登録は CLI からはできない） | | 登録結果 | 0/1/2 |
| `tests lint` | `--repo --json` | | 結果 | 問題があれば 1 |
| `tests plan` | `--repo --pr --base --incident --analyze --analysis --no-impact --json` | | 計画 | 0、止まれば 4 |
| `tests author` | `--plan --author session・claude-cli --before --bus --json` | | 結果 | 0/1/2 |
| `tests run` | `--repo --bundle --bus --head --cached --no-promote --for-revisor --json` | | 実行記録 | 0、error は 2、0件は 3。`--for-revisor` では failed が 1、0件が 0 |
| `tests report <runId>` | `--json --markdown` | | 報告 | 0/1/2 |
| `tests verdict <runId>` | `--accept` か `--reject`、`--by --note --json` | | 記録 | 0/1/2 |
| `tests flag <runId>` | `--pr --revisor-url --json` | | 結果 | ok・not_supported は 0、rejected は 1、error は 2 |
| `tests evidence <runId>` | `--repo --dry-run --json` | | 結果 | 失敗が1件でもあれば 1 |
| `tests runs` | `--repo --head --since --status --json` | | 一覧 | 0 |
| `tests sweep`・`prune` | `--repo --apply --json`（sweep は `--now` も） | | 変更の一覧 | 0 |
| `tests revive <id>` | `--repo --json` | | 1件 | 0/1 |
| `tests latency` | `--repo --service --iterations --threshold --timeout --json` | | 測定 | 0/1/2/3 |
| `serve`・`mcp` | | mcp は JSON-RPC | | |

実行確認（終了コード）: 使い方 0、未知のコマンド 1、`plan --kind zzz` 1、空の `review-plan` 1、未知の `tests` 操作 1、`tests show` 該当なし 1、`inject zzz` 2、`tests run` 0件 3 と `--for-revisor` で 0。0件のときの出力はどちらも `{"empty":true,"message":"test bundle is empty"}` の1行。

違いとして許すもの: Node 版は SQLite を開くたびに `ExperimentalWarning` を標準エラーに出す。C++ 版では出ない。

## 3. MCP（stdio、名前 `augur`、版 0.1.0）

道具は10個: `augur_tests_catalog`、`augur_tests_list`、`augur_tests_plan`、`augur_tests_register_from_plan`、`augur_tests_author`、`augur_tests_run`、`augur_tests_report`（既定は Markdown）、`augur_tests_verdict`、`augur_tests_flag`、`augur_tests_runs`。資料の型は `augur://tests/{repository}/catalog`。名前・入力の形・返す文を同じに保つ。

## 4. HTTP（`127.0.0.1:4210`、任意で起動）

`GET /v1/health`、`POST /v1/plans`、`GET /v1/tests`、`GET /v1/tests/catalog`、`POST /v1/tests/plans`、`GET /v1/tests/plans/:planId`、`POST /v1/tests/plans/:planId/author`、`POST /v1/tests/runs`（`?async=1` で 202、実行中は 409）、`GET /v1/tests/runs`、`GET /v1/tests/runs/:runId`（実行中は 202）、`GET /v1/tests/runs/:runId/report`、`POST /v1/tests/runs/:runId/verdict`、`POST /v1/tests/runs/:runId/flag`、`GET /v1/tests/:testId`。外から転送された書き込みは 403。誤りの形は `{error:{code,message,details?}}`。

公開リポにこの HTTP を呼ぶコードは見つからない。

## 5. ファイル

| ファイル | 形 | 守ること |
|---|---|---|
| `<リポ>/.augur/tests.jsonl` | 1行1件のテスト台帳 | 番号は `t-` と sha1(リポ名＋改行＋ファイル＋改行＋名前) の先頭12桁。番号順。項目の順は定義順。一時ファイルに書いて置き換える |
| `<リポ>/.augur/tests.jsonl.lock` | 排他のための空ファイル | 新規作成できた側が持つ。2秒待つ。30秒で古いとみなす |
| `<リポ>/.augur/tests.config.json` | テスト実行の設定（version 1） | 未知の項目は誤り |
| `<リポ>/.augur/praeforma.json` | Praeforma への送り先 | 無ければ終了コード 2 |
| `<リポ>/augur.contracts.json` | 契約の宣言（version 1） | 未知の項目は誤り |
| `<リポ>/augur.inject.json`・fleet ファイル | 差し込みの設定 | 同上 |
| `<リポ>/contracts/*` | 条件の宣言 | C++ はヘッダ1つに `augur::predicates(…)` が1つ |
| ソース内の印 | `/* augur-inject:<規則>:<8桁> */` | 番号は sha256(規則、ファイル、目印、順番) の先頭8桁。両方の版が同じ番号を出さないと、二重に差し込まれる |
| 配った実行時 | 先頭行 `// augur-contract-runtime version=3 sha256=…` | 本文は1バイトも変えない |
| `<logs>/*.jsonl` | 契約の観測 `{time,msg,ctx}` | 1行の上限は UTF-16 で 8Mi |
| `<データ>/runs.sqlite` | 表 `runs(run_id, repository, started_at, data)`、WAL、待ち30秒 | 30日・リポごと200件。判定・旗・evidence 付きは3倍残す |
| `<データ>/runs.jsonl` | SQLite が使えない Node 用の代わり | C++ 版は読み書きしない（`runs.sqlite` を必ず使う） |
| `<データ>/test-plans/plan_<ULID>.json` | テスト計画 | 古い置き場 `plans/` も読む |
| `<Augur>/augur.config.json`・`<データ>/repositories.json` | Augur の設定と手元のリポ | **未知の項目は誤り**。C++ 用の設定をここに足すと、今の Node 版が起動しなくなる |
| `<ARS_ROOT>/…/excubitor.catalog.yaml` | latency が読むサービスの一覧 | 読むだけ |

`<データ>` は `AUGUR_DATA_DIR`、設定の `dataDir`、`<Augur>/.augur-data` の順。

## 6. 環境変数

`AUGUR_DATA_DIR`、`AUGUR_PORT`、`AUGUR_LOG_LEVEL`、`AUGUR_REPOSITORIES_FILE`、`AUGUR_ANATOMIA_DIR`（既定は隣の Anatomia）、`AUGUR_REVISOR_URL`（既定 `http://127.0.0.1:4240`）、`ARS_ROOT`、`VESTIGIUM_LOGS_DIR`。配った実行時が読む `AUGUR_CONTRACT_LOG_RETENTION_DAYS`。子プロセスへは決まった名前だけを渡し、`AUGUR_` で始まるものは必ず落とす。

## 7. 外へ出る呼び出し

| 相手 | 何を |
|---|---|
| git | diff、worktree。`.git` は直接も読む |
| Anatomia | `<Anatomia>/bin/anatomia.mjs` の `pr-review`、`domains program`、`callers`、`find`、`where`、`entrypoints` |
| Claude CLI | `claude -p --model … --output-format json`（120秒） |
| Revisor | `POST /v1/local-prs/:id/verification` (token を `Authorization` で送る) |
| Elegantia | `GET /api/antipatterns` |
| Praeforma | workspace の GET と evidence の POST |

## 8. 呼び出し側が頼っていること

| 呼び出し側 | 呼ぶもの | 頼っている点 |
|---|---|---|
| **Revisor** `src/ci.mjs` | `tests run --repo … --bundle domain:X・ids:… [--bus] --for-revisor --json` | いつも通る道。ドメインごとに**同時に**起動する。既定30分・最長4時間。`runId・summary・status・durationMs`、終了コード 3、`{"empty":true}` を見る |
| Revisor `src/plan-advisor.mjs` | `review-plan --json` | 90秒。既定では使わない設定（`planAdvisor` が `none`）。`bin/augur.mjs` があるかを先に確かめる |
| Revisor `src/augur-test-buses.mjs` | ファイルを直接読む | `tests.config.json` の `buses` と台帳の `tags: bus:<名前>` |
| Revisor `src/augur-evidence.mjs` | ファイルを直接読む | `<対象>/.augur/runs/`。Augur が書かない場所 |
| Revisor の C++ 版の枝 | `bin/augur.mjs` を Node で起動 | C++ 版になっても入口は同じ |
| **Anatomia** `src/adapters/augur.ts` | `plan --request - --json` | `ANATOMIA_AUGUR_DIR`（既定は隣の Augur）、10分 |
| **Thaleia** `src/clients/augur.ts` | `tests list --repo … --json [--domain]`、`review-plan --json` | `AUGUR_BIN`（Curia が渡す） |
| **Concordia** `src/delegation/augur-acceptance.ts` | `contracts report --project … --acceptance --json --since` | 120秒、出力は8MiBまで |
| Concordia `src/developer-tools/augur.ts` | `tests list`、`tests run --bundle --head --no-promote --json` | |
| Concordia `src/taskflow/task-instructions.ts` | セッションへの指示文に `inject apply --project . --rule contract-wrap --diff-base …` | 文字列なので、呼び方を変えると指示文も直す必要がある |
| Concordia `tools/` の2本 | `tests register … --json`、契約の設置・点検・報告 | 場所が直接書かれている |
| Excubitor | `node bin/augur.mjs serve` | autostart=false |

非公開の11本は読めていない。
