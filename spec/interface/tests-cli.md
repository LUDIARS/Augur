---
title: augur tests — テスト管理サブコマンド
type: interface
service: augur
domain: test-lifecycle
status: planned
tags:
  - test-lifecycle
  - cli
updated: 2026-12-23
---

# `augur tests …` (CLI)

テスト管理の**正本の操作面**。MCP / HTTP ([tests-api.md](./tests-api.md)) は同じ
operations 層 (`src/operations/tests.ts`) を呼ぶ薄皮で、CLI に無い機能は持たない。

既存 [cli.md](./cli.md) の流儀に揃える: `node <augurFolder>/bin/augur.mjs tests <verb>`、
shell 不要、`--json` で機械可読、exit code は下表。

## コマンド

| verb | 役割 | 台帳書込 |
|---|---|---|
| `list [--repo <wt>] [--domain <name>] [--kind k] [--status s] [--business\|--program]` | 台帳一覧。`--domain` はビジネス / プログラムどちらにも一致 | − |
| `show <testId>` | 1 件 + 直近 run 履歴 | − |
| `register --repo <wt> --file <f> --name <n> --runner r [--selector] [--kind k] [--program <id>…] [--business <name>…] [--anchor <id>…] [--runtime] [--always]` | 既存 (手書き) テストを台帳へ | ○ |
| `register --from-plan <planId> --repo <wt>` | セッションが書いたテストを計画の target と突き合わせて一括登録 (`@augur test:` コメントか `file`+`title` で照合) | ○ |
| `lint --repo <wt>` | 台帳の整合検査 ([test-lifecycle.md](../feature/test-lifecycle.md) §1) | − |
| `plan --repo <wt> (--analyze [--base <ref>] \| --analysis <file>) [--pr <n>] [--json]` | PR からの計画 ([test-authoring.md](../feature/test-authoring.md)) | − (plan ストアへ) |
| `plan --repo <wt> --incident <file\|run:<runId>> [--json]` | incident からの計画 | − |
| `author --plan <planId> --repo <wt> [--author session\|claude-cli] [--before <sha>] [--bus <name>]` | 計画の target を作成。`session` は brief を出すだけ | ○ (`claude-cli` 時) |
| `run --repo <wt> --bundle pr[:<base>]\|domain:<name>\|all\|ids:<id,…> [--head <sha>] [--bus <name>] [--cached] [--no-promote] [--for-revisor] [--json]` | バンドル実行 → `runId` | ○ (`--for-revisor` 時は×) |
| `exec-plan --repo <wt> --bundle <b>… --subject <file> [--policy <file>] [--base-ledger <file>] [--base-config <file>] [--changed-anchors <file>] [--changed-paths <file>] [--bus <name>] [--plan-schema <n>] --json` | Revisor が起動する実行計画 ([execution-plan.md](./execution-plan.md))。何も起動しない | − |
| `ingest --plan <file> --outcome <file> --json` | Revisor が書いたノード結果からテスト単位の結果を導く | − |
| `seal --plan <file> --outcomes <dir> [--repo <wt>] --json` | 全ノードの結果から `RunRecord` を確定 | − (キャッシュへ) |
| `report <runId> [--json\|--markdown]` | 判断者向け報告 | − |
| `verdict <runId> --accept\|--reject --by <who> [--note <text>]` | 判断を記録 | − (キャッシュへ) |
| `flag <runId> --pr <revisorPrId> [--revisor-url <u>]` | Revisor へ保証フラグ ([revisor-verification.md](./revisor-verification.md)) | − |
| `evidence <runId> [--repo <wt>] [--dry-run] [--json]` | run 結果を Praeforma の scenario / use case evidence として登録 | ○ (run cache) |
| `runs [--repo] [--head <sha>] [--since <iso>] [--status s] [--json]` | キャッシュ一覧 | − |
| `sweep --repo <wt> [--now <iso>] [--apply]` | 退役判定。既定は提案表示、`--apply` で台帳更新 | ○ (`--apply`) |
| `revive <testId> --repo <wt>` | `retired` → `active` | ○ |
| `prune --repo <wt> [--apply]` | `retired` テストのファイル削除提案 / 実施 | ○ (`--apply`) |
| `latency --repo <wt> [--service <code>] [--iterations N] [--threshold <ms>] [--timeout <ms>] [--json]` | 起動中サービスの引数なし GET route の p95 を実測 ([experience-driven-constraints](../feature/experience-driven-constraints.md#latency-runner-augur-tests-latency))。既定 N=20、閾値 1000ms、1 要求の timeout 10000ms | − |

`--repo` 省略時は cwd。worktree を渡すのが通常 (Revisor / セッションとも)。

## `plan` の入力の決め方

- `--analyze`: Augur が `AUGUR_ANATOMIA_DIR` の Anatomia CLI を spawn し `pr-review` /
  `domains program` / `callers` を取る。Anatomia が無ければ exit 2。
  `pr-review` には `--caller-depth` を付け、`impact` が返れば `callers` を spawn しない
  (`--no-impact` では付けない)。
- `--analysis <file>`: Revisor など、既に `PrDiffReview` JSON を持つ呼び出し元が渡す。
  `callers` / `domains program` は `--analyze` と同様に Augur が補完する
  (`--no-impact` で補完を止め、影響範囲 = 変更 anchor のみ)。

### 既定 latency guardrail

PR / experience 計画は、対象が Web/API サービス (Anatomia の `http-route` 入口がある、または
`<repo>/excubitor.catalog.yaml` に `port` がある) なら `experienceGoals` が無くても
`guardrail:latency:api_latency:p95:<=1000ms:*` を必ず計画する (quota 対象外)。
Elegantia (`GET /api/antipatterns`、base URL は Excubitor catalog の `elegantia` から解決) の
`augur` 指定も guardrail にし、target と台帳に `elegantiaRefs` を載せる。
判定根拠と Elegantia の到達状態は `TestPlan.guardrailSources` に残り、text 出力でも
`web/api:` / `elegantia:` 行と `! <diagnostic>` 行で示す。Elegantia 不達時は既定 guardrail
だけで計画し、その旨を diagnostic に書く (黙って省かない)。

## 出力 (text)

`run` の text 出力は既存 cli.md の Text Output Format に倣い、見出し → ドメイン別 →
1 テスト 1 行 (`✔ / ✘ / – / !`、id、name、duration)。末尾に `run: <runId>`。
`report` は台帳に `elegantiaRefs` があるテストの name の後ろに `[AP01, AP02]` を付ける。

`latency` の text 出力は 1 route 1 行 (`✔ GET /v1/health (handler) p95 30ms max 41ms`)。
skip / error は理由を ` — ` の後に書く (例 `requires authentication (HTTP 401)`、
`POST route; only GET routes are measured`)。

## 契約観測の合流 (`report` / `flag`)

[オンライブ契約テスト](../plan/2026-09-05-live-contract-testing.md) §6.3 の合流点。
対象リポジトリに `augur.contracts.json` がある場合だけ現れ、無いリポジトリでは
節そのものを出さない (空節を出さない)。

- `report <runId>` に `contracts` 節を足す。窓は run の `[startedAt, finishedAt]` で、
  集計内容は [`augur contracts report`](./inject-cli.md#augur-contracts-report) と同一
  (同じ集計関数を通す)。text / markdown は 1 契約 1 行、`--json` は
  `contracts: { window, totals, diagnostics, contracts[] }`。
  判断者はテスト結果と契約観測を 1 画面で読む。
- `flag <runId> --pr <id>` が Revisor へ送る `summary` に
  `contracts: { covered, violated, uncovered }` を足す
  ([revisor-verification.md](./revisor-verification.md) §2)。契約ファイルが無ければ
  このキーは付かない。
- 契約ファイルやログが読めない場合、節を落とすだけで `report` / `flag` は失敗しない。
  報告は判断の材料であって gate ではない (設計書 §2.5)。

## Exit codes

| code | 意味 |
|---|---|
| 0 | 成功 (`run` は結果が passed / failed どちらでも 0。結果は出力で見る。ただし `--for-revisor` は failed で 1) |
| 1 | 使い方の誤り、入力契約違反、前提未達 (`flag` の verdict 無し等) |
| 2 | 内部エラー / 外部ツール不在 (Anatomia / claude CLI / バス起動失敗) |
| 3 | バンドルが空 (走っていない)。`--for-revisor` では使わない (下記) |
| 4 | `plan` が `blocked_by_domain` |

`latency` の exit code は別表: 0 = 実測した全 route が予算内、1 = 予算超過の route がある
(または使い方の誤り・catalog に対象サービスが無い)、2 = 実測できない route がある
(5xx / 接続失敗 / Anatomia 不在)、3 = 実測できる route が 0 件。

`run --head <sha>` は記録する SHA の上書きではなく、対象 worktree の実際の Git HEAD と
一致することを確認する事前条件。不一致なら実行前に exit 1 とし、別の head を保証した形の
`RunRecord` を作らない。

`exec-plan` / `ingest` / `seal` の exit code とエラー出力は [execution-plan.md](./execution-plan.md) §2 にある
(0 = 成功、1 = 使い方の誤り・契約違反、2 = 内部エラー、`exec-plan` だけ 3 = 必須テスト集合が空)。
`--json` のとき、エラーは stdout に `{ "error": { "code", "message", "details" } }` として出る。

`run` は `requires` / `role: setup` / `role: cleanup` を持つレコードを含むバンドルを実行前に exit 1 で断る。
前提と後始末の順序は実行計画 (`exec-plan`) でしか守れないためである。`--bundle` を 2 回渡すのも exit 1。

`--for-revisor` だけ failed → 1 にするのは、Revisor の登録テストは exit code で成否を
見るため。同じ理由で `--for-revisor` は**バンドルが空でも 0** を返す (docs-only PR で
`pr` バンドルが空になるのは正常で、「テストが落ちた」ではない)。`--for-revisor` が
非 0 になるのは failed (1) と内部エラー (2) だけ。

## 関連

- [cli.md](./cli.md)
- [tests-api.md](./tests-api.md)
- [execution-plan.md](./execution-plan.md)
- [../feature/test-lifecycle.md](../feature/test-lifecycle.md)
- [../feature/test-authoring.md](../feature/test-authoring.md)
- [../plan/2026-09-05-live-contract-testing.md](../plan/2026-09-05-live-contract-testing.md)
