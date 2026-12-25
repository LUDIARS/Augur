---
title: Augur の API の一覧
type: interface
service: augur
domain: service-runtime
---

# Augur の API の一覧

Augur の外から呼ばれる口の全部を載せる。書き方は AIFormat の `FORMAT_API.md` に従う。正本の口は CLI で、HTTP と MCP は
同じ操作を別の形で出す。HTTP は、使うと決めた人だけが `augur serve` で始める。

| 文書 | 内容 |
|---|---|
| [common.md](./common.md) | チェーンで返す操作の共通の決まり。認証、エラー、大きさ、共通の単位 `impact` |
| [test-operations.md](./test-operations.md) | 試験の計画、作成、実行、報告 |
| [contract-operations.md](./contract-operations.md) | 契約の観測と差し込み |
| [chain-cli.md](./chain-cli.md) | 途中の状態を一行ずつ返す入口 `augur chain`。C++ 版だけが持つ |
| [cli.md](./cli.md)、[tests-cli.md](./tests-cli.md)、[inject-cli.md](./inject-cli.md)、[review-plan-cli.md](./review-plan-cli.md) | 今ある CLI の動き |
| [execution-plan.md](./execution-plan.md) | Revisor が動かす実行計画の形 |
| [http-api.md](./http-api.md)、[tests-api.md](./tests-api.md) | 今ある HTTP と MCP の動き |
| [revisor-verification.md](./revisor-verification.md)、[praeforma-evidence.md](./praeforma-evidence.md) | Augur から Revisor、Praeforma を呼ぶ形 |

## 表の読み方

- `チェーン` は、[`augur chain <名前>`](./chain-cli.md) で途中の状態を受け取れる口を示す。表の「口」に書いた今の CLI は、
  これまでどおり終わってから答える。
- `チェーン (これから)` は、Anatomia、LLM、子プロセス、大きな記録、ほかのサービスを待つので、これからチェーンにする
  口を示す。まだ実装していない。今は、終わるまで答えない。
- `waitMs` と `timeoutMs` は、これからの宣言である。今は、多くの口に時間の上限が無い。`単発` の 1000 も目標とする。
- `見つからない` は、公開のリポジトリの中に呼ぶ所が無いことを示す (2026-12-25 に確認)。非公開のリポジトリは見ていない。
- どの口も、既定では Node 版が動く (`bin/native.json` に載せたのは、C++ 版にしかない `chain` だけ)。HTTP は Node 版だけが持つ。

## CLI (31)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`plan.create`](./cli.md#options) | `augur plan` | 単発 | 1000 / - | なし | `anatomia`、`cli` |
| [`review-plan.create`](./review-plan-cli.md#command) | `augur review-plan` | 単発 | 1000 / - | なし | `revisor` |
| [`contract.log.inject`](./contract-operations.md#contractloginject) | `augur inject scan` | チェーン (これから) | 1000 / 1800000 | なし | `cli` |
| [`contract.log.inject`](./contract-operations.md#contractloginject) | `augur inject apply` | チェーン (これから) | 1000 / 1800000 | あり | `cli` |
| [`contract.log.inject`](./contract-operations.md#contractloginject) | `augur inject check` | チェーン (これから) | 1000 / 1800000 | なし | `cli` |
| [`contract.log.inject`](./contract-operations.md#contractloginject) | `augur inject remove` | チェーン (これから) | 1000 / 1800000 | あり | `cli` |
| [`contract.lint`](./inject-cli.md#augur-contracts-lint) | `augur contracts lint` | 単発 | 1000 / - | なし | `cli` |
| [`contract.report.read`](./contract-operations.md#contractreportread) | `augur contracts report` | チェーン (これから) | 1000 / 300000 | なし | `concordia`、`cli` |
| [`contract.runtime.sync`](./inject-cli.md#augur-contracts-runtime) | `augur contracts runtime sync` | 単発 | 1000 / - | あり | `cli` |
| [`contract.runtime.check`](./inject-cli.md#augur-contracts-runtime) | `augur contracts runtime check` | 単発 | 1000 / - | なし | `cli` |
| [`test.list`](./tests-cli.md#コマンド) | `augur tests list` | 単発 | 1000 / - | なし | `concordia`、`cli` |
| [`test.show`](./tests-cli.md#コマンド) | `augur tests show` | 単発 | 1000 / - | なし | `cli` |
| [`test.register`](./tests-cli.md#コマンド) | `augur tests register` | 単発 | 1000 / - | あり | `cli` |
| [`test.lint`](./tests-cli.md#コマンド) | `augur tests lint` | 単発 | 1000 / - | なし | `cli` |
| [`test.plan.create`](./test-operations.md#testplancreate) | `augur tests plan` | チェーン (これから) | 1000 / 1200000 | あり | `cli`、AI の host |
| [`test.author.run`](./test-operations.md#testauthorrun) | `augur tests author` | チェーン (これから) | 1000 / 7200000 | あり | `cli`、AI の host |
| [`test.run`](./test-operations.md#testrun) | `augur tests run` | チェーン | 1000 / 14400000 | あり | `revisor`、`concordia`、`cli` |
| [`test.execution.plan`](./test-operations.md#testexecutionplan) | `augur tests exec-plan` | チェーン | 1000 / 1200000 | なし | `revisor` |
| [`test.execution.ingest`](./execution-plan.md) | `augur tests ingest` | 単発 | 1000 / - | なし | `revisor` |
| [`test.execution.seal`](./execution-plan.md) | `augur tests seal` | 単発 | 1000 / - | あり | `revisor` |
| [`test.report.read`](./tests-cli.md#コマンド) | `augur tests report` | 単発 | 1000 / - | なし | `cli` |
| [`test.verdict.write`](./tests-cli.md#コマンド) | `augur tests verdict` | 単発 | 1000 / - | あり | `cli` |
| [`test.flag.send`](./test-operations.md#testflagsend) | `augur tests flag` | チェーン (これから) | 1000 / 120000 | あり | `cli`、AI の host |
| [`test.evidence.publish`](./test-operations.md#testevidencepublish) | `augur tests evidence` | チェーン (これから) | 1000 / 900000 | あり | `cli` |
| [`test.run.list`](./tests-cli.md#コマンド) | `augur tests runs` | 単発 | 1000 / - | なし | `cli` |
| [`test.retire.sweep`](./tests-cli.md#コマンド) | `augur tests sweep` | 単発 | 1000 / - | あり (`--apply`) | `cli` |
| [`test.retire.revive`](./tests-cli.md#コマンド) | `augur tests revive` | 単発 | 1000 / - | あり | `cli` |
| [`test.retire.prune`](./tests-cli.md#コマンド) | `augur tests prune` | 単発 | 1000 / - | あり (`--apply`) | `cli` |
| [`service.latency.measure`](./test-operations.md#servicelatencymeasure) | `augur tests latency` | チェーン (これから) | 1000 / 3600000 | なし | `cli` |
| [`server.start`](./http-api.md#overview) | `augur serve` | 単発 | 1000 / - | 常駐を始める | `cli` |
| [`mcp.start`](./tests-api.md#3-mcp-augur-mcp) | `augur mcp` | 単発 | 1000 / - | 標準入出力で動き続ける | AI の host |

## HTTP (14)

`augur serve` の既定の port は 4210。loopback だけで待ち受け、自動では始まらない。

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`health.read`](./http-api.md#health-check) | `GET /api/health` (前の形の `GET /v1/health` も残す) | 単発 | 1000 / - | なし | `excubitor` |
| [`plan.create`](./http-api.md#create-plan) | `POST /v1/plans` | 単発 | 1000 / - | なし | 見つからない |
| [`test.list`](./tests-api.md#2-http-augur-serve) | `GET /v1/tests` | 単発 | 1000 / - | なし | 見つからない |
| [`test.catalog.read`](./tests-api.md#2-http-augur-serve) | `GET /v1/tests/catalog` | 単発 | 1000 / - | なし | 見つからない |
| [`test.plan.create`](./test-operations.md#testplancreate) | `POST /v1/tests/plans` | チェーン (これから) | 1000 / 1200000 | あり | 見つからない |
| [`test.plan.read`](./tests-api.md#2-http-augur-serve) | `GET /v1/tests/plans/:planId` | 単発 | 1000 / - | なし | 見つからない |
| [`test.author.run`](./test-operations.md#testauthorrun) | `POST /v1/tests/plans/:planId/author` | チェーン (これから) | 1000 / 7200000 | あり | 見つからない |
| [`test.run`](./test-operations.md#testrun) | `POST /v1/tests/runs` | チェーン (これから) | 1000 / 14400000 | あり | 見つからない |
| [`test.run.list`](./tests-api.md#2-http-augur-serve) | `GET /v1/tests/runs` | 単発 | 1000 / - | なし | 見つからない |
| [`test.run.read`](./tests-api.md#2-http-augur-serve) | `GET /v1/tests/runs/:runId` | 単発 | 1000 / - | なし | 見つからない |
| [`test.report.read`](./tests-api.md#2-http-augur-serve) | `GET /v1/tests/runs/:runId/report` | 単発 | 1000 / - | なし | 見つからない |
| [`test.verdict.write`](./tests-api.md#2-http-augur-serve) | `POST /v1/tests/runs/:runId/verdict` | 単発 | 1000 / - | あり | 見つからない |
| [`test.flag.send`](./test-operations.md#testflagsend) | `POST /v1/tests/runs/:runId/flag` | チェーン (これから) | 1000 / 120000 | あり | 見つからない |
| [`test.show`](./tests-api.md#2-http-augur-serve) | `GET /v1/tests/:testId` | 単発 | 1000 / - | なし | 見つからない |

## MCP (11)

| 名前 | 口 | 答え方 | `waitMs` / `timeoutMs` | 副作用 | 使う相手 |
|---|---|---|---|---|---|
| [`test.catalog.read`](./tests-api.md#3-mcp-augur-mcp) | `augur_tests_catalog` | 単発 | 1000 / - | なし | AI の host |
| [`test.list`](./tests-api.md#3-mcp-augur-mcp) | `augur_tests_list` | 単発 | 1000 / - | なし | AI の host |
| [`test.plan.create`](./test-operations.md#testplancreate) | `augur_tests_plan` | チェーン (これから) | 1000 / 1200000 | あり | AI の host |
| [`test.register-from-plan`](./tests-api.md#3-mcp-augur-mcp) | `augur_tests_register_from_plan` | 単発 | 1000 / - | あり | AI の host |
| [`test.author.run`](./test-operations.md#testauthorrun) | `augur_tests_author` | チェーン (これから) | 1000 / 7200000 | あり | AI の host |
| [`test.run`](./test-operations.md#testrun) | `augur_tests_run` | チェーン (これから) | 1000 / 14400000 | あり | AI の host |
| [`test.report.read`](./tests-api.md#3-mcp-augur-mcp) | `augur_tests_report` | 単発 | 1000 / - | なし | AI の host |
| [`test.verdict.write`](./tests-api.md#3-mcp-augur-mcp) | `augur_tests_verdict` | 単発 | 1000 / - | あり | AI の host |
| [`test.flag.send`](./test-operations.md#testflagsend) | `augur_tests_flag` | チェーン (これから) | 1000 / 120000 | あり | AI の host |
| [`test.run.list`](./tests-api.md#3-mcp-augur-mcp) | `augur_tests_runs` | 単発 | 1000 / - | なし | AI の host |
| [`test.catalog.read`](./tests-api.md#3-mcp-augur-mcp) | resource `augur://tests/<repository>/catalog` | 単発 | 1000 / - | なし | AI の host |
