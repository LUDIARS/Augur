---
title: 実行計画・ノード結果・封印 (Augur ⇄ Revisor)
type: interface
service: augur
domain: test-lifecycle
status: planned
tags:
  - test-lifecycle
  - revisor
  - execution-plan
updated: 2026-12-23
---

# 実行計画・ノード結果・封印 (Augur ⇄ Revisor)

Augur が作る実行計画を Revisor が起動し、その結果を Augur が解釈して `RunRecord` にするまでの
受け渡し。**何をどの順で起動するかは Augur が決め、起動と停止は Revisor が受け持つ。**
Augur はこの経路ではプロセスを起動しない。

- 既存の `augur tests run --for-revisor` は変えない。Revisor がこの契約に切り替わるまで現行経路として残す。
- 範囲外: Revisor の資源リースと世代管理、Revisor の予測の出し方 (§5.3 は参考)、Cloud の交換形式。
- 実装: `src/tests/execution/` (`types.ts` / `plan.ts` / `predictability.ts` / `ingest.ts`)、
  `src/cli/tests/exec-plan.ts`。

| 用語 | 意味 |
|---|---|
| ノード | 1 回のプロセス起動。ランナーの invocation に当たる。依存・資源・取消の単位 |
| 検証対象 (subject) | `{ prHeadSha, baseSha, treeHash }`。試験するツリーを表す |
| 世代 | 同じ系列で検証対象が変わるたびに Revisor が進める番号。Augur は新旧を判断しない |
| 封印 | 全ノードの結果から `RunRecord` を確定すること |

## 1. 流れ

```
Revisor                                   Augur
  │  exec-plan (bundles, subject, policy, base ledger)
  │ ─────────────────────────────────────▶│  選定 → 依存の閉包 → 予測可能性 → ノード化 → 順位
  │◀──────────────── ExecutionPlan ───────│
  │  ノードを order 順に、資源と容量が許すだけ並列に起動
  │  ノードごとに NodeOutcome と stdout / stderr を書く
  │  ingest (plan, outcome)               │
  │ ─────────────────────────────────────▶│  テスト単位の RunResult
  │  seal (plan, outcomes)                │
  │ ─────────────────────────────────────▶│  RunRecord を確定して実行キャッシュへ
```

## 2. コマンド

3 つとも台帳 (`tests.jsonl`) を書かない。`seal` だけが実行キャッシュに `RunRecord` を保存する。

| コマンド | 出力 |
|---|---|
| `augur tests exec-plan --repo <wt> --bundle <b>… --subject <file> [--policy <file>] [--base-ledger <file>] [--base-config <file>] [--changed-anchors <file>] [--changed-paths <file>] [--bus <name>] [--plan-schema <n>] --json` | `ExecutionPlan` |
| `augur tests ingest --plan <file> --outcome <file> --json` | `{ nodeId, results: RunResult[] }` |
| `augur tests seal --plan <file> --outcomes <dir> [--repo <wt>] --json` | `RunRecord` |

- `--bundle` は繰り返せる。複数バンドルの和集合を 1 つの計画にし、同じテストは 1 回だけ入れる。
- `--subject`: `{ "prHeadSha", "baseSha", "treeHash" }`。Augur は worktree の HEAD が `prHeadSha` と
  一致することだけを確かめる。`treeHash` は Revisor が求めた値をそのまま計画に写す。
- `--policy`: ホスト方針 (§7)。省略すると資源 ID と環境 profile の照合をしない (単独利用向け)。
- `--base-ledger` / `--base-config`: base 側の `.augur/tests.jsonl` と `.augur/tests.config.json`。
  省略すると全レコードを「実行宣言が変わった」として扱う (§7)。
- `--changed-anchors` / `--changed-paths`: 今回の変更が触れる anchor / パスの JSON 配列 (§5.1)。
  `pr` バンドルでは Anatomia の解析結果から変更 anchor を得るので `--changed-anchors` は要らない。
- `--bus`: `bus:<名前>` タグのないテストに使うバス。省略時はリポの `defaultBus`。
- `ingest` は状態を持たない変換で、同じ入力には同じ出力を返す。
- `seal` は計画の全ノードについて NodeOutcome を要求する。欠けたノードのテストは `not_run`
  (`reason: missing_outcome`) になり、記録は passed にならない。

### Exit code とエラー出力

| code | `exec-plan` | `ingest` | `seal` |
|---|---|---|---|
| 0 | 計画を返した | 変換した (結果が failed でも 0) | 封印した (合否は出力の `status`) |
| 1 | 使い方の誤り、契約違反 | 同左 | 同左 |
| 2 | 内部エラー | 同左 | 同左 |
| 3 | 必須テスト集合が空。`{ "empty": true }` を出す | 使わない | 使わない |

エラー時は、`--json` があれば stdout に `{ "error": { "code", "message", "details" } }` を出し、
stderr に `error: <code>: <文>` を出す。符号は §8。この 3 コマンドの呼び出し元は Revisor なので、
他の verb (stderr に文だけ) と違い機械可読にする。

## 3. `ExecutionPlan`

同じ台帳・設定・バス定義・方針・検証対象・バンドル・実行履歴からは、同じノード列 (順序を含む) と
同じ `planDigest` が出る。実行履歴は予測可能性と順位に効くので、履歴が増えれば `planDigest` は変わる。

| 欄 | 内容 |
|---|---|
| `schema` | `augur.execution-plan/1` |
| `executionPlanId` | `xp_<時刻>_<乱数>`。呼び出しごとに新しい |
| `createdAt` | ISO 8601 |
| `planDigest` | 計画から `executionPlanId`・`createdAt`・`planDigest` を除き、正規化 JSON (キーを UTF-16 コード単位の昇順、空白なし) にしたものの SHA-256 |
| `repository` | `tests.config.json` の `repository` |
| `subject` | `--subject` の写し |
| `definitionDigest` | 対象の TestRecord (履歴欄を除く)、使うランナー設定、解決済みのバス定義、`timeoutMs` の SHA-256 |
| `bundles` | 入力の `--bundle` の列 |
| `requiredTestIds` | `role` が `test` のレコードの ID。昇順。封印の合否はこの集合で決まる |
| `selectedBy` | テスト ID → 選んだバンドルの配列。依存で入ったレコードは空配列 |
| `reason` | テスト ID → 選定理由。現行の語彙に加え、`requires:<依存元>`、`cleanup-of:<setup>` |
| `ordering` | `{ "policy": "least-predictable-first/1" }` (§5.2) |
| `tests` | テスト ID → `{ name, file, selector?, role }`。`ingest` が台帳なしでランナー出力を読むための写し |
| `predictability` | テスト ID → 予測可能性 (§5.1) |
| `nodes` | ノードの配列。`order` の昇順 |

ノード:

| 欄 | 内容 |
|---|---|
| `nodeId` | `n-<12 桁>`。`role` と `testIds` から決まり、同じ入力なら同じ ID |
| `order` | 起動の優先順位。0 が最初で、計画の中で一意。前提ノードの `order` は必ず小さい |
| `role` | `test` / `setup` / `cleanup` |
| `runner` / `bus` | ランナーとバスの名前 |
| `testIds` | このノードが結果を出すレコードの ID |
| `requires` | 前提ノードの `nodeId`。全部が成功 (exit 0) するまで起動しない |
| `cleanupOf` | `role: cleanup` のとき、対応する setup の `nodeId`。cleanup は `requires` を持たない |
| `resources` | `[{ id, mode, scope }]`。束ねたテストの和集合 (shared と exclusive が混じれば exclusive) |
| `isolation` | `declared` / `unknown`。束ねたテストが全部 `declared` で、宣言が変わっていないときだけ `declared` |
| `declarationChanged` | base と比べて実行宣言が変わった、または新規のレコードを含む (§7) |
| `predictability` | 束ねたテストのうち最も早いクラス (§5.1) |
| `environment` | `{ profile?, os?, arch?, cloud }`。v1 の `cloud` は常に false |
| `cost` | `{ cpu, ramMb, gpu, expectedMs, expectedMsSource }`。方針の上限で頭打ちにした後の値 |
| `launch` | 起動仕様 (§4) |

束ね方: `role: test`・`runner: vitest`・`selector` なしのテストは、バス・前提・資源・isolation・環境・
宣言変更の有無が同じものを 1 ノードにまとめる (現行の `run` と同じ 1 起動)。ほかは 1 テスト 1 ノード。

依存の閉包: 選ばれたテストの `requires` をたどり、前提のレコード (setup も) を計画に入れる。
計画に入った setup を `cleanupOf` で指す cleanup も入れる。setup / cleanup はバンドルからは直接選ばれない。

## 4. 起動仕様 (`launch`)

| 欄 | 内容 |
|---|---|
| `argv` | 起動する argv。wrapper バスは展開済みで、`{cmd}` の中身は Augur が POSIX quote している |
| `cwd` | worktree からの相対パス (v1 は常に `.`) |
| `envAllow` | 子プロセスに通してよい環境変数の名前。バスの `env` と必須の名前 (`PATH` など)。`AUGUR_` で始まるものは入らない |
| `timeoutMs` | ノードの時間制限 (`tests.config.json` の `timeoutMs`) |
| `stop` | `{ "mode": "kill-tree" }`。形式は `command` (`argv`, `graceMs`) と `none` も定義するが、v1 の Augur は `kill-tree` だけを出す |

Revisor が守ること:

1. `argv[0]` を、残りを引数として shell を介さずに起動する。`launch` を書き換えない。
2. `cwd` が worktree の中に解決されることを確かめる。外に出るなら起動せず `launch_failed` とする。
3. 子プロセスに渡す環境変数は `envAllow` と Revisor 自身の規則の両方を通ったものだけにする。
4. `timeoutMs` を超えたら `stop` に従って止め、`timed_out` とする。
5. stdout と stderr を切り詰めずにファイルへ保存する。上限を超えたら止めて `output_overflow` とする。
6. ノードの開始前と終了後に作業ツリーの tree hash を取り、NodeOutcome に書く。

## 5. 通過の予測可能性と並び替え

### 5.1 予測可能性

テストが今回も通るかを、実行前にどこまで言えるかを表すクラス。実行キャッシュにあるそのテストの
直近 20 件の結果 (passed / failed / error。skipped・not_run・cancelled は数えない) から決める。
上から順に調べ、最初に当たったものを採る。

| クラス | 条件 |
|---|---|
| `failing` | 直近の結果が failed または error |
| `unknown` | 結果が 3 件未満、`declarationChanged`、テストのファイルが `--changed-paths` にある、台帳の `status` が `candidate` |
| `volatile` | 窓の中で合否の入れ替わりが 2 回以上、または通過率が 0.9 未満 |
| `exposed` | テストの `anchors` のどれかが今回の変更 anchor にある |
| `stable` | 上のどれでもない |

`predictability[testId]` は `{ class, passRate, samples, flips, lastStatus, proximity, expectedMs }`。
`proximity` は `changed` / `unrelated` / `unknown` (変更 anchor が渡されないとき)。`expectedMs` は直近 5 件の
所要時間の中央値。判定に使うのは `class` だけで、数値は記録と後の較正のために載せる。

閾値 (20 件、3 件、2 回、0.9、5 件) は仮の値で、影運転の記録で見直す。

限界: 履歴にはほかの PR での失敗も混ざる。変更 anchor もパスも渡されなければ `exposed` は付かず、
テスト自体の変更も検出できない。台帳の `passStreak` / `runs` は使わない (`--for-revisor` の実行と
封印した記録は台帳を更新しないため)。

### 5.2 並び替え (`least-predictable-first/1`)

1. test ノードの鍵は (クラスの順位、`isolation: unknown` を先、`cost.expectedMs` の昇順、
   資源の組、`nodeId`)。クラスの順位は `failing` → `unknown` → `volatile` → `exposed` → `stable`。
   - 同じクラスの中では、単独で走るノード (`isolation: unknown`) を先に置く。並列に走れるノードの
     途中に挟まると、その前後で枠が空くためである。
   - 見込み時間まで同じなら、同じ資源を同じ mode で使うノードを隣に置く。shared 同士が続けば
     同時に走れる。exclusive を挟むと 1 つずつになる。
2. 前提になるノード (setup も) の鍵は、それに依存するノードのうち最も早い鍵 (クラス、isolation、
   見込み時間) と同じにする。
3. 依存を守ったまま、起動できるノードのうち鍵が最小のものを順に取り出して `order` を振る。
4. cleanup は、対応する setup に依存する全ノードの後に置く。

結果の読めないノードを先に走らせるので、失敗が早く出て、残りが `stable` だけになる時点が前に寄る。

### 5.3 Revisor の予測 (参考)

計画ができた後の Revisor の予測は、ノードが終わるたびに次で更新する想定である。予測は検証の状態を変えない。

| 条件 (上から順) | 判定 |
|---|---|
| setup か test のノードが成功以外で終わった (取消を除く)、または終わっていない test ノードに `failing` がある | hold |
| 終わっていない test ノードに `unknown`・`volatile`・`exposed` がある | uncertain |
| 残りが `stable` だけ、または全ノードが成功した | continue |

## 6. `NodeOutcome` と結果の導出

Revisor はノードが終端に達するたびに NodeOutcome を 1 つ書く。起動しなかったノードにも書く。

```json
{
  "schema": "revisor.node-outcome/1",
  "executionPlanId": "xp_20261223T101500_4f2a",
  "planDigest": "9c1e…",
  "nodeId": "n-0a1b2c3d4e5f",
  "nodeRunId": "nr_01JG…",
  "generation": 3,
  "termination": "exited",
  "exitCode": 1,
  "startedAt": "2026-12-23T10:15:07.120Z",
  "finishedAt": "2026-12-23T10:15:38.904Z",
  "treeHashAtStart": "e5f6…",
  "treeHashAtEnd": "e5f6…",
  "environment": { "os": "linux", "arch": "x64", "profile": "node22" },
  "stdout": { "file": "n-0a1b2c3d4e5f.stdout", "sha256": "…", "size": 48213 },
  "stderr": { "file": "n-0a1b2c3d4e5f.stderr", "sha256": "…", "size": 912 }
}
```

- `termination`: `exited` / `timed_out` / `cancelled` / `not_started` / `launch_failed` / `output_overflow`。
- `blockedBy`: `not_started` のとき、原因になったノードの `nodeId`。
- `stdout` / `stderr`: NodeOutcome ファイルと同じディレクトリからの相対名、SHA-256、サイズ。Augur は照合し、
  合わなければ `outcome_invalid` とする。
- 起動したノード (`exited` / `timed_out` / `output_overflow`) では tree hash が必須。

終わり方から `RunResult` へ:

| `termination` | `status` | `reason` |
|---|---|---|
| `exited` | ランナーの出力を現行どおり解釈する | (ランナーの結果に無いテストは error、`missing_result`) |
| `timed_out` | error | `timed_out` |
| `output_overflow` | error | `output_overflow` |
| `launch_failed` | error | `launch_failed` |
| `cancelled` | cancelled | `cancelled` |
| `not_started` | not_run (`blockedBy` を写す) | `prerequisite_not_met` |
| 未知の値 | error | `unknown_termination` |

起動したノードでは、結果を解釈する前に次を照合する。当たればそのノードの全テストを error にする。

1. `treeHashAtStart` か `treeHashAtEnd` が `subject.treeHash` と違う → `tree_changed`。
2. ノードが求める `os` / `arch` / `profile` と NodeOutcome の `environment` が違う → `environment_mismatch`。

未追跡で ignore されていないファイルをテストが作ると `tree_changed` になる。並列に走る別のノードが
作ったファイルでも同じである。

### 封印した `RunRecord`

`RunResult` に `nodeId` / `reason` / `blockedBy` を、`status` に `not_run` / `cancelled` を足す。
`RunRecord` に `plan: { executionPlanId, planDigest, definitionDigest, generation, subject, bundles, requiredTestIds }` と
`nodes: [{ nodeId, nodeRunId, termination, durationMs }]` を、`summary` に `notRun` / `cancelled` を足す。
`bus` は `execution-plan`、`bundle.kind` は `ids` とする。

| 条件 (上から順) | `status` |
|---|---|
| 必須テストに failed が 1 件以上 | failed |
| 必須テストの全件が passed | passed |
| それ以外 (error・not_run・cancelled・skipped が残る) | error |

- 現行の `run` は「passed が 1 件以上あれば passed」だが、封印した記録は全件 passed を要求する。
- NodeOutcome の `generation` が 1 つに揃っていなければ `outcome_invalid` とする。
- 同じ `nodeId` の NodeOutcome が 2 つあれば `outcome_duplicate` とする。
- 封印した記録は台帳の `passStreak` / `runs` を更新しない。予測可能性 (§5.1) の履歴には入る。
- 封印した記録は `augur tests flag` に使えない (未決。§11)。

## 7. ホスト方針と宣言変更

```json
{
  "schema": "revisor.test-policy/1",
  "resources": [{ "id": "test-db", "scope": "service", "modes": ["shared", "exclusive"] }],
  "environments": [{ "profile": "node22", "os": "linux", "arch": "x64" }],
  "cost": {
    "default": { "cpu": 2, "ramMb": 2048, "gpu": 0, "expectedMs": 60000 },
    "max": { "cpu": 8, "ramMb": 16384, "gpu": 0 }
  }
}
```

- 台帳が方針にない資源 ID (または許されない mode / scope) や profile を指していれば計画エラーにする。
- `cost` は方針の `max` で頭打ちにする。未宣言なら `default` を使う。
- 同時実行数やリースの状態は Augur に渡さない。

宣言変更: base 側のレコードと `role` / `requires` / `cleanupOf` / `resources` / `isolation` / `environment` /
`cost` / `runner` / `command` / `selector` / バスを比べる。違うレコード、base にないレコード、使うランナー設定や
リポ側のバス定義が変わったレコードは `declarationChanged: true` かつ `isolation: unknown` にする。
`timeoutMs` が変わったとき、base 側のファイルが渡されないとき、base の設定が読めないときは全レコードを
そう扱う。PR が自分の並列実行の条件を書き換えても、その PR の審査では効かない。

## 8. エラー符号

| 符号 | 出るコマンド | 意味 | exit |
|---|---|---|---|
| `usage` | すべて | 引数の誤り、入力ファイルが読めない | 1 |
| `schema_unsupported` | すべて | 求められた版、または渡されたファイルの版を読めない | 1 |
| `ledger_version_unsupported` | exec-plan | 実行宣言があるのに `tests.config.json` の `version` が 2 でない | 1 |
| `ledger_invalid` | exec-plan | 台帳や設定が検証に落ちた。`details.errors` に行番号 | 1 |
| `plan_cycle` | exec-plan | `requires` が循環している | 1 |
| `plan_unknown_requirement` | exec-plan | `requires` が未登録または retired の ID を指す | 1 |
| `plan_duplicate_id` | exec-plan | 台帳に同じ ID が 2 つある | 1 |
| `plan_invalid_role` | exec-plan | `cleanupOf` が setup を指していない、cleanup を前提にしている、など | 1 |
| `policy_unknown_resource` | exec-plan | 方針にない資源 | 1 |
| `policy_unknown_environment` | exec-plan | 方針にない profile | 1 |
| `subject_head_mismatch` | exec-plan | worktree の HEAD が `subject.prHeadSha` と違う | 1 |
| `plan_digest_mismatch` | ingest、seal | 計画ファイルが digest と合わない、または NodeOutcome が別の計画のもの | 1 |
| `node_unknown` | ingest、seal | 計画にない `nodeId` | 1 |
| `outcome_invalid` | ingest、seal | 形が不正、ログの hash・サイズが合わない、世代が混在 | 1 |
| `outcome_duplicate` | seal | 同じ `nodeId` の NodeOutcome が 2 つある | 1 |
| `internal` | すべて | 内部エラー | 2 |

Revisor は未知の符号と未知の `termination` を error として扱い、通過にしない。

## 9. 互換と版

| 版 | 現在 | 上げる条件 |
|---|---|---|
| 計画の `schema` | `augur.execution-plan/1` | 欄の削除、意味の変更、必須欄の追加 |
| NodeOutcome の `schema` | `revisor.node-outcome/1` | 同上 |
| 台帳 (`tests.config.json` の `version`) | 1、2 | 台帳の形式を変えるとき |

- 任意欄の追加では版を上げない。読む側は知らない欄を無視する。
- 台帳 version 2 は実行宣言の欄 ([test-registry.md](../data/test-registry.md) §2.2) を使うときに要る。
  実行宣言のある台帳を version 1 のまま置くと `ledger_version_unsupported` になる。version 2 の設定を
  この契約より前の Augur に読ませると、設定の検証で明示エラーになる。
- 台帳 version 1 のリポは、全ノードが `isolation: unknown`・資源なしの計画になる。Revisor はこれを
  直列に実行するので、現行と同じ挙動になる。
- `augur tests run` は `requires` / setup / cleanup を扱わない。そうしたレコードを含むバンドルは
  実行前に exit 1 で断る (順序を守れないまま走らせない)。

## 10. 契約テスト

`test/tests/execution-plan.test.ts`。2 バンドルの和集合で 1 回だけ入ること、決定性、クラスごとの並び順、
setup / cleanup の順序、宣言変更、各エラー符号、各 `termination` の導出、`tree_changed` /
`environment_mismatch`、欠落・重複・世代混在の封印、封印結果が予測可能性に入ることを確かめる。

## 11. 未決事項

1. skipped を含む計画を passed にするか (現在はしない)。
2. vitest を 1 ノードに束ねる上限 (件数または見込み時間)。束ねると 1 件の時間切れでノード全体が error になる。
3. 封印した記録を `flag` / `evidence` に使ってよいか。使うなら区別の欄を足す。
4. ツールチェーンの版の照合 (現在は `os` / `arch` / `profile` だけ)。
5. `stop` の `command` / `none` をバス設定から宣言する方法。
6. `augur tests run` で `requires` / setup / cleanup を直列に実行する (単独 CLI の計画実行)。

## 関連

- [tests-cli.md](./tests-cli.md)
- [revisor-verification.md](./revisor-verification.md)
- [../data/test-registry.md](../data/test-registry.md)
- [../feature/test-lifecycle.md](../feature/test-lifecycle.md)
