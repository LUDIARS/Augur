---
title: C++ 移行の棚卸し
type: plan
service: augur
domain: service-runtime
status: in-progress
updated: 2026-12-23
---

# Augur 棚卸し（C++ 移行の範囲）

対象: LUDIARS/Augur `98a3102`（2026-12-14）。行数は空行とコメントを含む実測。
数えた利用状況は、公開されている LUDIARS リポ57本のもの。非公開の11本は読めていない。

## 結論

- コード 14,466 行のうち、C++ へ移すのは約 13,000 行。移さない見込みは約 1,400 行（TS/JS 向けの契約差し込みとログ規則、HTTP）。
- 実際にいつも使われている道は、Revisor からの `tests run --for-revisor`。台帳 1,633 件のうち 1,506 件が vitest、127 件が command。cargo・gtest・unity は 0 件。
- TS/JS への契約差し込みは、隠れた実行時の依存として `typescript` 本体（package.json では開発用の扱い）を使っている。ここは C++ に移さず、必要な間だけ今の Node 版を裏で呼ぶ。

## src

| 場所 | 行数 | 役目 | 外の部品 | 仕様 | テスト | 判断 | 理由 |
|---|---:|---|---|---|---|---|---|
| `cli/`（tests 以外） | 1,085 | 引数の解析、各コマンドの入口、`plan`・`review-plan`・`contracts` | zod | interface/cli, review-plan-cli | test/cli | 移す | 外から見える約束の中心 |
| `cli/tests/` | 449 | `tests` の16個の操作 | なし | interface/tests-cli | test/tests, test/cli | 移す | Revisor・Concordia・Thaleia が使う |
| `engine/` | 1,753 | テスト計画と直し方の方針を作る規則 | なし | feature/planning-engine ほか | test/golden, test/unit | 移す | 純粋な計算で、正解データ14件がある |
| `catalog/` | 957 | 体験の目標値などの静的データ | なし | data/experience-goal-catalog | unit/catalog, media | 移す | データを C++ の表に置き換えるだけ |
| `schema/` | 349 | 計画の入出力の形 | zod | data/core-schema | golden | 移す | 出力のキー順がこの定義で決まる |
| `config/` | 132 | `augur.config.json` と手元のリポ一覧 | zod | data/persistence | unit/config, local-repositories | 移す | 全コマンドの土台 |
| `bus/` | 153 | 子プロセスの起動と時間切れ | なし | feature/test-lifecycle | runner-bus | 移す | Lapilli の `process` を使う。Windows の後始末は `taskkill` から Job Object に変わる |
| `tests/`（下以外） | 2,126 | 台帳、実行、記録、束ね、報告、退役、evidence、flag | zod, node:sqlite | data/test-registry, feature/test-lifecycle | test/tests | 移す | Revisor が毎回通る道 |
| `tests/runners/` | 388 | vitest・command・cargo・gtest・unity | なし | feature/test-lifecycle | runner-bus, vitest-* | 移す | vitest は起動して JSON を読むだけ（約290行）。TS のテストが残る間は必要 |
| `tests/plan/` | 1,176 | Anatomia の結果からテスト計画を作る | Anatomia（子プロセス） | feature/test-authoring | test/tests/plan | 移す | |
| `tests/author/` | 552 | テスト作成。`claude -p` を呼ぶ | Lapilli one-shot | feature/test-authoring | author | 移す | Lapilli に C++ 版の one-shot がある |
| `tests/latency/` | 768 | 応答時間の測定と予算 | なし（HTTP） | interface/tests-cli | unit/latency | 移す | |
| `contracts/`（C++ 用と共通） | 約1,300 | 契約の宣言・点検・集計・実行時ファイルの同期 | web-tree-sitter | plan/2026-09-05, tasks/2026-11-07 | test/contracts | 移す | C++ のリポ10本、221件の契約が使う。集計は全リポが使う |
| `contracts/symbols.ts`・`predicate.ts` の TS 側 | 約200 | TS の関数と条件の検出 | typescript | 同上 | contracts/symbols | 移さない | TypeScript 本体が要る |
| `inject/`（C++ 用と共通） | 約1,020 | C++ への契約の差し込み・点検・取り外し | web-tree-sitter | interface/inject-cli, tasks/2026-11-07 | contract-wrap-cpp, runtime-cpp-inject | 移す | |
| `inject/`（TS/JS 用） | 約840 | TS/JS への差し込みと、5つのログ規則 | typescript | feature/log-injection | unit/inject | 移さない | 下の「移さないもの」 |
| `mcp/` | 147 | MCP（stdio）の10個の道具 | MCP SDK, zod | interface/tests-api | mcp-plan-author | 移す | 公開リポに登録は見つからないが、手元の設定で使っている可能性がある |
| `operations/` | 475 | CLI・MCP・HTTP が共通で呼ぶ処理 | なし | feature/test-lifecycle | operations | 移す | |
| `app.ts`・`server.ts`・`routes/` | 323 | 任意で起動する HTTP | hono, pino | interface/http-api, tests-api | test/api | 消せる見込み | 公開リポに呼び出しが無い。起動も autostart=false |

## src 以外

| 場所 | 量 | 役目 | 判断 | 理由 |
|---|---:|---|---|---|
| `bin/augur.mjs` | 79行 | 全呼び出し側が使う入口 | 残して薄くし、最後に消す | 呼び出し側を同時に変えずに切り替えるため |
| `scripts/inject-logs.ts` | 148行 | `inject` の本体 | 移す（C++ 分） | |
| `scripts/update-golden.ts` | 18行 | 正解データの更新 | 消せる見込み | 比較の道具に置き換わる |
| `scripts/security/verify-qs-lock.ts` | 17行 | npm の lock の点検 | 消せる見込み | npm の依存ごと無くなる |
| `templates/contract-runtime/*.hpp` | 528行 | 各リポへ配る C++ の実行時 | そのまま | すでに C++。配布物なので1バイトも変えない |
| `templates/contract-runtime/*.ts`・`*.mjs` | 354行 | 各リポへ配る TS/JS の実行時 | そのまま（最後に消す） | TS/JS の契約が残るリポに配り続ける |
| `contracts/`（Augur 自身の契約） | 13本・195行 | 自分のコードの実行時の点検 | ctest に置き換える | 対象の TS が無くなる。Praeforma と同じ扱い |
| `test/` | 89ファイル・18,260行 | 445件のテスト（うち 9,252 行は1つの入力データ） | C++ へ移すものと、CLI の外から確かめるものに分ける | 下の「テスト」 |

## 移さないものと、その根拠

1. **TS/JS への契約の差し込み（約1,000行）。** `ts.createSourceFile` で TypeScript の構文を読む。C++ で同じ結果を出すには別の構文解析を足して差を埋める必要がある。使う側は TS のリポなので、TS が無くなれば消える。公開リポでは今も35リポ・845件ある。
2. **5つのログ規則（entry-runtime、silent-catch、spawn-watch、interval-guard、listener-guard）。** 公開リポに差し込み済みの印が1つも無い（Augur 自身のテストと文書を除く）。Node 版が残る間は使えるので、C++ 版だけに無い状態になる。
3. **HTTP（323行）。** 公開リポに呼び出しが無い。

## テスト

| 群 | 件数の目安 | C++ での扱い |
|---|---|---|
| test/golden | 計画14件 | 入力と正解の JSON をそのまま使う |
| test/contracts, test/unit | C++ 用と共通の分 | ctest へ移す。`cpp-runtime` の実際にコンパイルする試験も残す |
| test/tests | 26ファイル | ctest へ移す。共有ファイルの競合は、Node 版と C++ 版を同時に動かす試験を足す |
| test/cli, test/api | 5ファイル | CLI は比較の道具で両方の出力を比べる。api は HTTP を移さなければ不要 |
| TS/JS 差し込み、qs-lock | | 移さない |

クラウドで今の版を動かした結果: `npm ci` のあと、66ファイル・445件すべて成功（Node 22.24.0）。

## 途中で見つかった、今の版の不具合

移行とは別に直すか決めるもの。

- **gtest の実行が、選んだテストだけにならない。** 既定で `ctest --gtest_filter=…` を呼ぶが、ctest はこの指定を無視して全件を動かす（ctest 3.28 で確認）。今の台帳に gtest の登録は無いので、まだ実害は無い。
- **Revisor の体験欄がいつも「未確認」になる見込み。** Revisor の `src/augur-evidence.mjs` は対象リポの `.augur/runs/` を読むが、Augur は自分の `.augur-data/runs.sqlite` に書く。コードを読んだ結論で、画面では確かめていない。
- **ビルド済みの版が使われない。** `npm run build` は `dist/src/cli/main.js` に出すが、入口は `dist/cli/main.js` を探す。いつも TS を直接動かしている（実際にビルドして確認）。
- **規約と実物の食い違い。** AIFormat の C++ 規約 §C3.12 は「Augur の契約は TS/JS 専用なので C++ を登録しない」と定めているが、Augur には 2026-11-07 の指示で C++ 対応が入り、10リポ・221件が登録されている。
