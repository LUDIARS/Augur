---
title: 試験の計画、実行、報告の操作
type: interface
service: augur
domain: test-lifecycle
status: planned
---

# 試験の計画、実行、報告の操作

試験の操作のうち、Anatomia、LLM、子プロセス、ほかのサービスを待つものを、チェーンの形で定める。引数の細かい意味は
[tests-cli.md](./tests-cli.md)、共通の決まりと単位 `impact` は [common.md](./common.md) が正本である。版はすべて 1 とする。

| 名前 | 使うとき | 今の口 |
|---|---|---|
| [`test.plan.create`](#testplancreate) | PR か障害から、足す試験を決める | CLI `tests plan`、`POST /v1/tests/plans`、MCP `augur_tests_plan` |
| [`test.author.run`](#testauthorrun) | 計画の試験を書かせ、落ちることを確かめる | CLI `tests author`、`POST /v1/tests/plans/:planId/author`、MCP `augur_tests_author` |
| [`test.run`](#testrun) | 束を選んで動かし、記録する | CLI `tests run`、`POST /v1/tests/runs`、MCP `augur_tests_run` |
| [`test.execution.plan`](#testexecutionplan) | Revisor が動かす順序の計画を作る | CLI `tests exec-plan` |
| [`test.flag.send`](#testflagsend) | 判断の済んだ実行を、Revisor に保証として届ける | CLI `tests flag`、`POST /v1/tests/runs/:runId/flag`、MCP `augur_tests_flag` |
| [`test.evidence.publish`](#testevidencepublish) | 結果を Praeforma の証拠として登録する | CLI `tests evidence` |
| [`service.latency.measure`](#servicelatencymeasure) | 動いているサービスの応答の時間を計る | CLI `tests latency` |

運び方は [`augur chain`](./chain-cli.md) で、今使えるのは同書の「使える操作」にあるもの。HTTP と MCP では運ばない。一覧を読むだけの操作と、台帳の書き換えは単発のままとする。

## test.plan.create

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | セッションか Revisor が、PR か障害に足りない試験を知る |
| 口 | `augur chain test.plan.create`。今の口は `augur tests plan` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり |
| 副作用 | 計画を Augur の保存場所に一件足す。リポジトリは変えない |
| 使う相手 | `cli`、AI の host |
| `waitMs` | 1000 |
| `timeoutMs` | 1200000。`source` 960、`guardrails` 30、`targets` 30、`store` 10 の合計 1030 秒に、余裕を足した |
| `retainMs` | 3600000 |
| `durable` | `true` |
| `cancel` | `cooperative` |
| 同時に進める数 | 作業ツリーごとに 2。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `repo` | 文字列 | 必須 | 作業ツリーの場所 |
| `source` | `"analyze"` \| `"analysis"` \| `"incident"` | 必須 | `analysis` は、渡した Anatomia の結果を使う |
| `base` | 文字列 | 任意 | `analyze` の比べる ref。256 文字まで。ほかの `source` では渡せない |
| `file` | 文字列 | `analysis` と `incident` で必須 | 入力のファイル。64 MiB まで。`incident` では、残っている実行の記録を指す `run:<RunId>` も使える |
| `impact` | 真偽 | 任意 | 既定は `true`。`false` なら、変わった関数だけを見る |

### チェーンの形

```text
test-plan
├─ source                          変更か障害を読む
│  └─ impact                       Anatomia に聞く
├─ guardrails   after source       必ず足す試験を調べる
├─ targets      after guardrails   足りない試験を決める
└─ store        after targets      計画を保存する
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `source` | - | 必須 | `kind:"analyze"\|"analysis"\|"incident", changed:整数, impacted:整数` | `input-invalid` (再試行不可)、子の失敗は `child-failed` | 自分 | 0.1 秒、上限 960 秒 |
| `impact` | - | 必須 | [共通の単位](./common.md#共通の単位-impact) | 同左 | `anatomia` | 上限 900 秒 |
| `guardrails` | `source` | 任意 | `webApi:真偽, guardrails:整数, diagnostics:文字列[]` | `catalog-unreachable` (Elegantia が見つからない、答えない、答えの形が違う。再試行可)。既定の一つだけで続ける | 自分。Elegantia に聞く | 0.2 秒、上限 30 秒 |
| `targets` | `guardrails` | 必須 | `status:"ready"\|"empty"\|"blocked_by_domain", targets:{ key:文字列, kind:Name, domain:文字列\|null, file:RepoPath }[]` (最大 100) | なし | 自分 | 0.1 秒、上限 30 秒 |
| `store` | `targets` | 必須 | `planId:PlanId` | `write-failed` (再試行可) | 自分 | 0.1 秒、上限 10 秒 |

深さは 3、単位の数は 6。`targets` の結果は確定である。計画の全文は `planId` で読む。

- `impact` は `source` によらず作る。関数がどのドメインに入るかを、いつも Anatomia に聞くためである。
- `incident` と `blocked_by_domain` では番人を調べず、`guardrails` は 0 件で終わる。

### 応答とエラー

`data` は `planId:PlanId, status:"ready"|"empty"|"blocked_by_domain", targets:整数`。`blocked_by_domain` は失敗ではない (CLI では終了コード 4)。
拒否は共通の拒否だけである。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| `incident` のファイルから作る | Anatomia が答え次第 `succeeded` |
| `analyze` で、Anatomia の解析に 170 秒かかる | 1 秒で `pending`。`impact` の下に Anatomia の進み具合が見える。終わりは push で届く |
| Anatomia が入っていない | `impact` が `anatomia-unavailable`、根は `failed`。計画は保存しない |
| Elegantia に届かない | 根は `succeeded`。`guardrails` が `failed` で、既定の一つが計画に入る |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 終わるまで何も出ない。Anatomia は 1 回の起動ごとに 15 分で打ち切る |
| 今の相手 | 人と AI のセッション |
| 変わること | Anatomia への頼みが一回になる。どこまで進んだかが分かる |
| 並べて動かす間 | CLI の引数と終了コードは変えない。運び方が決まったら、途中の単位を足して出す |

## test.author.run

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | セッションが、計画の試験を書かせ、直す前の版で落ちることを確かめる |
| 口 | `augur chain test.author.run`。今の口は `augur tests author` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり |
| 副作用 | 試験のファイルと台帳を作業ツリーに書く。`session` では何も書かない |
| 使う相手 | `cli`、AI の host |
| `waitMs` | 1000 |
| `timeoutMs` | 7200000。`load` 10、`targets` 3000 (一件 120 秒で 25 件)、`verify` 3700 の合計 6710 秒に、余裕を足した |
| `retainMs` | 86400000。書いた試験を後から見直すため、一日残す |
| `durable` | `true` |
| `cancel` | `cooperative`。書き終えた分は残る |
| 同時に進める数 | 作業ツリーごとに 1。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `repo` | 文字列 | 必須 | 作業ツリーの場所 |
| `plan` | PlanId | 必須 | |
| `author` | `"session"` \| `"claude-cli"` | 必須 | `session` は、書くための説明を返すだけ |
| `before` | 文字列 | 任意 | 直す前の commit (16 進で 7〜64 桁)。省くか、障害の再現の試験が無ければ、`verify` を作らない |
| `bus` | Name | 任意 | 動かす所 |

### チェーンの形

```text
test-author
├─ load                            計画を読む
├─ targets     after load
│  └─ target × 試験の数 (上限 25。一つずつ)   書いて、台帳に足す
├─ verify      after targets       (before があるときだけ) 直す前の版で動かす
│  ├─ checkout                     別の作業ツリーを開き、書いた試験を写す
│  ├─ run      after checkout      動かす
│  └─ cleanup  after run           片付ける
└─ run         after verify        今の版で動かし、通った試験を本採用にする
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `load` | - | 必須 | `targets:整数` | `plan-not-found`、`repository-mismatch`、`model-missing` (Augur の設定に使うモデルが無い)、`unit-limit` (`claude-cli` で 25 件を超える)。どれも再試行不可 | 自分 | 0.1 秒、上限 10 秒 |
| `targets` | `load` | 必須 | `written:整数, briefs:map[]` (`briefs` は `session` のとき) | 一件も書けなければ `child-failed`。`target` が `llm-unavailable` なら、同じ理由。`briefs-too-large` (200 KiB を超える) | 自分 | 子による。上限 3000 秒 |
| `target`。`key` は計画の中の `key` の要約 (16 進 24 桁) | - | 任意 | `key:文字列, testId:TestId, file:RepoPath` | `llm-unavailable` (残りも止める。再試行不可)、`llm-failed`、`llm-bad-output` (再試行可)、`time-limit`、`write-refused` (リポジトリの外を指す。再試行不可)、`write-failed` (再試行可) | LLM (claude の CLI) | 40 秒、上限 120 秒 |
| `verify` | `targets` | 任意 | `red:TestId[], green:TestId[]` (`green` は、落ちなかったもの) | 子の失敗は `child-failed` | 自分 | 上限 3700 秒 |
| `checkout` | - | 必須 | なし | `git-failed` (再試行可) | 自分 (git) | 1 秒、上限 60 秒 |
| `run` (`verify` の下) | `checkout` | 任意 | [`test.run`](#testrun) の `data` から `cached` を除いたもの。子も `test.run` と同じ | 子の失敗は `child-failed` | 自分 | 上限 3600 秒 |
| `cleanup` | `run` | 必須 | なし | `cleanup-failed` (git に作業ツリーの控えが残る。再試行可) | 自分 (git) | 1 秒、上限 120 秒 |
| `run` | `verify`、無ければ `targets` | 必須 | 上の `run` と同じ項目と、`promoted:整数` | 子の失敗は `child-failed`、`write-failed` (再試行可) | 自分 | 上限 3600 秒 |

深さは最大 5。単位の数は、`targets` までで最大 28、`verify` と `run` は、それぞれ中の `test.run` の分が加わる。

- 一つの試験を書けなくても、ほかは続ける。書けた試験は `verify` を待たずに見てよい。
- `session` では `targets` で終わる。一件も書けなければ、`verify` と `run` は作らない。
- 取り消した後も、開いた作業ツリーは必ず片付ける。

### 応答とエラー

`data` は `written:整数, failed:文字列[], runId:RunId, beforeRunId:RunId`。`runId` と `beforeRunId` は、動かしたときだけ付く。

- `failed` は、書けなかった、今の版で通らなかった、直す前の版で落ちなかった対象の、計画の中の `key`。
- 直す前の版で落ちなかった試験は、`verify` の `green` にも出る。根は `succeeded` とし、使う側が直す。
- 拒否は共通の拒否だけである。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| `session` | 1 秒以内に `succeeded`、`targets` の結果に `briefs` が入る |
| `claude-cli` で 3 件 | 1 秒で `pending`、一件ごとに push が届く |
| 2 件目の答えが形に合わない | その `target` だけ `failed`、根は `succeeded`、`failed` に 1 件 |
| claude の CLI が無い | 最初の `target` が `llm-unavailable`、残りは作らず、根は `failed` |
| 直す前の版で動かす所を取り消す | `cleanup` は必ず動き、別の作業ツリーは残らない |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 全部が終わるまで何も出ない。git は 1 回 60 秒、試験は起動ごとの `timeoutMs` で打ち切る。直す前の版での実行全体には上限が無い |
| 今の相手 | 人と AI のセッション |
| 変わること | 一件ずつ見える。片付けの失敗が分かる |
| 並べて動かす間 | `test.plan.create` と同じ |

## test.run

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | Revisor、Concordia、セッションが、試験の束を動かして結果を受け取る |
| 口 | `augur chain test.run`。今の口は `augur tests run` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり |
| 副作用 | 実行の記録を一件足す。`forRevisor` でなければ、台帳の回数と状態も変える。動かす試験そのものの副作用は、試験による |
| 使う相手 | `revisor`、`concordia`、`cli`、AI の host |
| `waitMs` | 1000 |
| `timeoutMs` | 14400000 (4 時間)。`select` 960、`execute` 13200、`record` 30、`registry` 30 の合計 14220 秒を収め、Revisor が一つの束に許す最長に合わせる。`deadline` を渡されたら早い方を使う |
| `retainMs` | 3600000。中身は実行の記録に残る |
| `durable` | `true` |
| `cancel` | `cooperative`。動いている起動を、子孫のプロセスごと止める |
| 同時に進める数 | 作業ツリーごとに 1 (同じ場所で並べると壊し合う)。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `repo` | 文字列 | 必須 | 作業ツリーの場所 |
| `bundle` | Bundle | 必須 | 一つだけ |
| `head` | 文字列 | 任意 | 40 桁か 64 桁の commit。HEAD と違えば始めずに拒否する |
| `bus` | Name | 任意 | 動かす所。省くとリポジトリの既定 |
| `cached` | 真偽 | 任意 | 既定は `false`。同じ HEAD、同じ束の記録があれば、それを返す |
| `promote`、`forRevisor` | 真偽 | 任意 | [tests-cli.md](./tests-cli.md) の `--no-promote`、`--for-revisor` と同じ |

### チェーンの形

```text
test-run
├─ select                            台帳から試験を選ぶ
│  └─ impact                         (bundle が pr のときだけ) Anatomia に聞く
├─ execute     after select
│  └─ call × 起動の数 (上限 128。一つずつ)   runner を一回起動する
├─ record      after execute         まとめて、実行の記録に残す
└─ registry    after record          (forRevisor でないときだけ) 台帳を更新する
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `select` | - | 必須 | `tests:整数, reason:文字列 (束), cachedRun:RunId\|null` | `bundle-empty` (再試行不可)、`needs-plan` (前提か後始末を持つ試験がある。`test.execution.plan` を使う。再試行不可)、子の失敗は `child-failed` | 自分 | 0.1 秒、上限 960 秒 |
| `impact` | - | 必須 | [共通の単位](./common.md#共通の単位-impact) | 同左 | `anatomia` | 上限 900 秒 |
| `execute` | `select` | 必須 | `calls:整数` | `unit-limit` (128 を超える) | 自分 | 子による。上限 13200 秒。残りの `call` は始めずに `skipped` とする |
| `call`。`key` は runner の名前と番号 | - | 任意 | `runner:Name, total:整数, passed:整数, failed:整数, skipped:整数, error:整数, durationMs:整数` | `runner-unavailable`、`bus-failed` (再試行可)、`output-limit`、`time-limit` (上限を超えた。再試行不可)。失敗した `call` の `effect` は `unknown` | 子プロセス (`bus` による) | 試験による。上限は `.augur/tests.config.json` の `timeoutMs` (既定 600 秒) |
| `record` | `execute` | 必須 | `runId:RunId, status:"passed"\|"failed"\|"error", failures:{ testId:TestId, message:文字列 }[]` | `write-failed` (再試行可) | 自分 | 0.1 秒、上限 30 秒 |
| `registry` | `record` | 任意 | `promoted:整数, retired:整数` | `registry-changed` (ほかが先に変えた。再試行可)、`write-failed` | 自分 | 0.1 秒、上限 30 秒 |

- 深さは最大 5、単位の数は最大 149 (根 1、段 4、起動 128、Anatomia 16)。呼ぶ側の単位の深さは 4 までとする。
- 試験が落ちることは、単位の失敗ではない。`call` は `succeeded` で、数に出る。
- 起動そのものに失敗した `call` の試験は、今の CLI と同じ数え方で記録に入れ、残りの起動は続ける。
- `failures` は、合わせて 48 KiB を超える分を省く。全部は実行の記録から読む。
- 台帳の更新 (`registry`) は記録の後に行い、失敗しても根は `succeeded` のままにする。今の CLI は先に台帳を更新し、
  失敗したら記録も残さない。
- `cachedRun` があれば、`execute` から後を作らずに終える。
- `call` の結果は確定なので、最初に落ちた時点で、呼ぶ側が取り消してもよい。

### 応答とエラー

`data` は `runId:RunId|null, status:"passed"|"failed"|"error"|"empty", total:整数, passed:整数, failed:整数, skipped:整数, error:整数, cached:真偽`。
試験が落ちても根は `succeeded` とする。合否は `status` で見る。`empty` は `forRevisor` で束が空だったときだけで、`runId` は `null`。

| `code` | `retryable` | 条件 | 復旧 |
|---|---|---|---|
| `AUGUR_HEAD_MISMATCH` | 0 | `head` が HEAD と違う | 作業ツリーを合わせる |

ほかは共通の拒否だけである。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| `cached` で、同じ HEAD の記録がある | 1 秒以内に `succeeded`、`cached` が真 |
| 3 つの runner、合わせて 5 分 | 1 秒で `pending`。runner が一つ終わるごとに push が届く |
| 2 つ目の runner を起動できない | その `call` は `failed`。1 つ目と 3 つ目の結果は残り、`status` は `error` か `failed` |
| 束が空 | `select` が `bundle-empty`、根は `failed`。`forRevisor` では `succeeded` で、`status` が `empty`、`total` が 0 |
| 途中で取り消す | 動いているプロセスが子孫ごと止まり、記録は作らない |
| Augur が途中で落ちる | 終端の行が無いので、起動した側がこの単位を `interrupted` で `failed`、`effect` を `unknown` とする。自動では動かし直さない |
| 台帳をほかが同時に変えた | 根は `succeeded`、`registry` だけが `failed` |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 全部が終わるまで何も出ない。起動できない runner は、その試験だけを `error` にして残りを続ける。HTTP の `?async=1` は、失敗が記録に残らず、後から 404 になる |
| 今の相手 | Revisor (束ごとに既定 30 分、最長 4 時間)、Concordia (10 分)、セッション |
| 変わること | 途中の結果が届く。Concordia は 10 分で打ち切らず、待つ間の状態を見せられる |
| 並べて動かす間 | CLI の引数、出力、終了コードは変えない。HTTP の `?async=1` は、使う相手が見つからないので、チェーンに替えるときに消す承認を求める |

## test.execution.plan

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | Revisor が、動かす順序と前提を決めた計画を受け取る |
| 口 | `augur chain test.execution.plan`。今の口は `augur tests exec-plan` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり |
| 副作用 | なし |
| 使う相手 | `revisor` |
| `waitMs` | 1000 |
| `timeoutMs` | 1200000。`select` 960 と `order` 30 の合計 990 秒に、余裕を足した |
| `retainMs` | 3600000 |
| `durable` | `false` |
| `cancel` | `cooperative` |
| 同時に進める数 | 作業ツリーごとに 2。超えたら `CHAIN_BUSY` |

### 要求

[execution-plan.md](./execution-plan.md) の `exec-plan` の引数と同じ意味とし、ファイルの場所ではなく中身を渡す。

| 項目 | 型 | 必須 | 今の引数 |
|---|---|---|---|
| `repo` | 文字列 | 必須 | `--repo` |
| `bundles` | Bundle[] (1 件以上) | 必須 | `--bundle` |
| `subject` | map | 必須 | `--subject` の中身 |
| `policy`、`baseConfig` | map | 任意 | `--policy`、`--base-config` の中身 |
| `baseLedger` | map[] | 任意 | `--base-ledger` の各行 |
| `changedAnchors`、`changedPaths` | 文字列[] | 任意 | `--changed-anchors`、`--changed-paths` の中身 |
| `bus` | Name | 任意 | `--bus` |
| `out` | 文字列 | 任意 | 計画を書くファイル。省くと `data.plan` で返す |

一行目は 1 MiB までで、小数を使えない。それを超える `baseLedger` は、今の口で渡す。

### チェーンの形

```text
execution-plan
├─ select                 束を選ぶ
│  └─ impact × pr の束の数
└─ order   after select   前提と後始末を並べ、計画を作る
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `select` | - | 必須 | `tests:整数` | `bundle-empty` (再試行不可)、子の失敗は `child-failed` | 自分 | 0.1 秒、上限 960 秒 |
| `impact` | - | 必須 | [共通の単位](./common.md#共通の単位-impact) | 同左 | `anatomia` | 上限 900 秒 |
| `order` | `select` | 必須 | `nodes:整数` | [execution-plan.md](./execution-plan.md) §8 の符号の `_` を `-` に替えたもの (`plan-cycle`、`ledger-invalid` など。再試行不可) | 自分 | 0.1 秒、上限 30 秒 |

深さは最大 3、単位の数は `pr` の束の数に 3 を足したもの。

### 応答とエラー

`data` は `executionPlanId:Id, nodes:整数, planDigest:文字列` と、`plan:文字列` か `planFile:文字列`。

- 計画には小数 (過去に通った割合) が入り、封筒の値にはできない。`plan` は、計画の JSON をそのまま文字列にしたものとする。
- `plan` は 128 KiB まで。超えたら根を `plan-too-large` で `failed` にする。`out` を渡すと、大きさによらずファイルに書く。
- `out` に書けなければ、根を `write-failed` (再試行可) で `failed` にする。
- `subject.prHeadSha` が HEAD と違えば、始めずに `AUGUR_HEAD_MISMATCH` で拒否する。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| `pr` の束が無い | Anatomia を呼ばず、1 秒以内に `succeeded` |
| `pr` の束だけを渡す | 1 秒で `pending`、Anatomia の後に push で終わる |
| 前提が輪になっている | 台帳の検査で `AUGUR_REPOSITORY_INVALID`。計画の途中で見つかれば `order` が `plan-cycle` で、根は `failed` |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 終わるまで何も出ない |
| 今の相手 | Revisor (導入の途中) |
| 変わること | Anatomia を待っていることが見える |
| 並べて動かす間 | CLI の形は変えない。計画の版は [execution-plan.md](./execution-plan.md) に従う |

## test.flag.send

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 判断した人の結論を、Revisor の PR に保証として届ける |
| 口 | `augur chain test.flag.send`。今の口は `augur tests flag` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり。Revisor の側の資格は [revisor-verification.md](./revisor-verification.md) |
| 副作用 | Revisor の PR に保証が一件付き、実行の記録に届けた印が付く |
| 使う相手 | `cli`、AI の host |
| `waitMs` | 1000 |
| `timeoutMs` | 120000。`check` 10、`resolve` 30、`send` 30、`record` 10 の合計 80 秒に、余裕を足した |
| `retainMs` | 3600000 |
| `durable` | `true` |
| `cancel` | `cooperative`。`send` を始めた後は、`record` まで進める |
| 同時に進める数 | 実行の記録ごとに 1。超えたら `CHAIN_BUSY` |

### 要求

`run:RunId`、`pullRequest:文字列` (1〜256 文字。Revisor の ID か `#12` の形)。どちらも必須。

### チェーンの形

```text
test-flag
├─ check                     通っていて、人が受け入れたかを確かめ、まとめを作る
├─ resolve   after check     (#12 の形のときだけ) PR の ID を調べる
├─ send      after resolve   Revisor に届ける
└─ record    after send      届けた印を残す
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `check` | - | 必須 | `total:整数, passed:整数` | `run-not-found`、`run-not-passed`、`run-sealed` (実行計画から作った記録)、`verdict-missing`、`verdict-rejected`、`script-contracts` (C++ 以外の契約があり、件数を今の CLI でしか出せない)、`revisor-token-missing`、`revisor-token-invalid`、`revisor-not-local` (どれも再試行不可) | 自分 | 0.1 秒、上限 10 秒 |
| `resolve` | `check` | 必須 | `pullRequest:Id` | `pull-request-not-found` (再試行不可)、`revisor-unavailable` (再試行可) | `revisor` | 0.2 秒、上限 30 秒 |
| `send` | `resolve`、無ければ `check` | 必須 | なし | `revisor-refused` (Revisor の `code` と文は標準エラーに出す。再試行不可)、`revisor-unavailable` (再試行可)、`revisor-unsupported` (その口が無い版。再試行不可) | `revisor` | 0.2 秒、上限 30 秒 |
| `record` | `send` | 任意 | なし | `write-failed` (Revisor には届いている。再試行可) | 自分 | 0.1 秒、上限 10 秒 |

深さは 2、単位の数は最大 5。`send` の時間切れでは、届いたかが分からないので `effect` を `unknown` とし、自動でやり直さない。

### 応答とエラー

`data` は `pullRequest:Id` (Revisor の ID)。拒否は共通の拒否だけである。

今の CLI は、届かなかったことも実行の記録の `flag` に残す。この操作は、届いたときだけ残す。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| Revisor がすぐ答える | 1 秒以内に `succeeded` |
| Revisor が 20 秒かかる | 1 秒で `pending`、push で終わる |
| 判断が済んでいない、または落ちた試験がある | `check` が `verdict-missing` か `run-not-passed`。Revisor には何も送らない |
| Revisor が断る | `send` が `revisor-refused`、`record` は `skipped` |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 一回の要求に 300 秒まで待つ。終わるまで何も出ない |
| 今の相手 | セッション |
| 変わること | 届いたかどうかが、記録の失敗と分かれて見える |
| 並べて動かす間 | `test.plan.create` と同じ |

## test.evidence.publish

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 試験の結果を、Praeforma のシナリオの証拠として登録する |
| 口 | `augur chain test.evidence.publish`。今の口は `augur tests evidence` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり。Praeforma の側の決まりは [praeforma-evidence.md](./praeforma-evidence.md) |
| 副作用 | Praeforma に証拠が増え、実行の記録に登録の印が残る。`dryRun` ではどちらも変えない |
| 使う相手 | `cli` |
| `waitMs` | 1000 |
| `timeoutMs` | 900000。`resolve` 10、`workspaces` 120、`posts` 600 の合計 730 秒に、余裕を足した |
| `retainMs` | 3600000 |
| `durable` | `true` |
| `cancel` | `cooperative`。登録した分は残る |
| 同時に進める数 | 実行の記録ごとに 1。超えたら `CHAIN_BUSY` |

### 要求

`run:RunId` (必須)、`repo:文字列` (任意。渡すなら、実行の記録と同じ場所)、`dryRun:真偽` (任意、既定 `false`)。

### チェーンの形

```text
test-evidence
├─ resolve                         登録する先を決める
├─ workspaces   after resolve
│  └─ workspace × シナリオの数 (上限 32、4 つまで並列)   今の版を読む
└─ posts        after workspaces   (dryRun でないときだけ)
   └─ post × 登録の数 (上限 200、4 つまで並列)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `resolve` | - | 必須 | `targets:整数, already:整数, unresolved:文字列[]` | `mapping-missing` (`.augur/praeforma.json` が無い)、`mapping-invalid`、`run-not-found`、`repository-mismatch`、`ledger-invalid` (どれも再試行不可) | 自分 | 0.1 秒、上限 10 秒 |
| `workspaces` | `resolve` | 必須 | なし。結果は子にある | `unit-limit`、全部が失敗したら `child-failed` | 自分 | 上限 120 秒 |
| `workspace`。`key` はシナリオの ID | - | 任意 | `revision:整数, useCases:整数` | `praeforma-unavailable` (再試行可)、`praeforma-refused`、`praeforma-bad-output` (再試行不可) | `praeforma` | 0.1 秒、上限 30 秒 |
| `posts` | `workspaces` | 必須 | `posted:整数` | `unit-limit`、全部が失敗したら `child-failed`、`write-failed` (記録に残せない。残りは送らない。再試行可) | 自分 | 上限 600 秒 |
| `post`。`key` は試験と登録先から作る要約 (16 進 24 桁) | - | 任意 | `evidenceId:Id` | `workspace` と同じ。加えて `target-missing` (登録先が無い。再試行不可) | `praeforma` | 0.1 秒、上限 30 秒 |

- 深さは 3、単位の数は最大 236。Praeforma は Augur のチェーンの子にはせず、今の HTTP の口を呼ぶ。
- 登録できた分はすぐ実行の記録に残すので、やり直しても二重にならない。
- 送り始めた一件は、取り消された後も答えを待って記録に残す。
- もう登録してある分と、読めなかったシナリオの分は、`post` の単位を作らない。

### 応答とエラー

`data` は `posted:整数, already:整数, unresolved:文字列[]`。登録できないものがあれば根は `failed` (`posts-incomplete`、再試行可) とし、
登録できた分は実行の記録に残す。拒否は共通の拒否だけである。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 登録先が 2 つで、Praeforma が速い | 1 秒以内に `succeeded` |
| 登録先が 60 | 1 秒で `pending`、一つずつ push が届く |
| 一つが断られる | 残りは登録し、根は `failed`。やり直すと、残りの一つだけを送る |
| `dryRun` | `workspaces` まで進み、何も送らない |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 一つずつ順に送り、終わるまで何も出ない |
| 今の相手 | 人とセッション |
| 変わること | どの登録が失敗したかがすぐ分かる |
| 並べて動かす間 | `test.plan.create` と同じ |

## service.latency.measure

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 人かセッションが、動いているサービスの読み取りの口の時間を計る |
| 口 | `augur chain service.latency.measure`。今の口は `augur tests latency` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり。計る先には資格を送らない |
| 副作用 | なし。計る先には、引数の無い GET だけを送る |
| 使う相手 | `cli` |
| `waitMs` | 1000 |
| `timeoutMs` | 3600000。`routes` 960 と `probes` 2400 の合計 3360 秒に、余裕を足した |
| `retainMs` | 3600000 |
| `durable` | `false` |
| `cancel` | `cooperative` |
| 同時に進める数 | 計る先ごとに 1。超えたら `CHAIN_BUSY` |

### 要求

`repo:文字列` (省くと今の場所)、`service:文字列`、`iterations:整数` (1〜1000)、`thresholdMs:整数` (1〜600000)、`requestTimeoutMs:整数`
(1〜60000)。どれも任意で、既定は [tests-cli.md](./tests-cli.md) と同じ。

### チェーンの形

```text
latency
├─ routes                   計る口を決める
│  └─ entrypoints           Anatomia に入口を聞く
├─ probes   after routes
│  └─ probe × 口の数 (上限 100。一つずつ)
└─ verdict  after probes
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `routes` | - | 必須 | `probes:整数, skipped:整数` | `service-not-found` (決められない、場所が分からない場合も)、`catalog-invalid`、`unit-limit` (100 を超える。どれも再試行不可)、子の失敗は `child-failed` | 自分 | 上限 960 秒 |
| `entrypoints` | - | 必須 | `entries:整数` | [`impact`](./common.md#共通の単位-impact) と同じ | `anatomia` の CLI `entrypoints` | 上限 900 秒 |
| `probes` | `routes` | 必須 | `measured:整数` | なし | 自分 | 上限 2400 秒 |
| `probe`。`key` は口の要約 (16 進 24 桁) | - | 任意 | `path:文字列, status:"passed"\|"failed"\|"skipped"\|"error", samples:整数, p95Us:整数\|null, maxUs:整数\|null, reason:文字列\|null` | なし。届かないことは `status` で返す | 計る先の HTTP | 口による。上限 600 秒 |
| `verdict` | `probes` | 必須 | `passed:整数, failed:整数, skipped:整数, error:整数` | なし | 自分 | 0.1 秒、上限 5 秒 |

深さは 3、単位の数は最大 105。時間はマイクロ秒の整数で返す (今の CLI と同じく、0.1 ミリ秒に丸めた値)。`routes` で除いた口は、
`skipped` に数え、`probe` は作らない。

### 応答とエラー

`data` は `verdict` と同じ。予算を超えたことは失敗ではない (CLI では終了コード 1)。拒否は共通の拒否だけである。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 計る口が無い | 入口を調べた後、`measured` が 0 |
| 20 の口 | 1 秒で `pending`、一つずつ push が届く |
| 一つの口が 500 を返す | その `probe` の `status` が `error`、ほかは続く |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 終わるまで何も出ない。Anatomia は 15 分で打ち切る |
| 今の相手 | 人とセッション |
| 変わること | 口ごとに結果が見える |
| 並べて動かす間 | `test.plan.create` と同じ |
