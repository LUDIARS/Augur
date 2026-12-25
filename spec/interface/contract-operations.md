---
title: 契約の観測と差し込みの操作
type: interface
service: augur
domain: contract-observation
status: planned
---

# 契約の観測と差し込みの操作

[inject-cli.md](./inject-cli.md) の操作のうち、大きな記録の読み取りと Anatomia を待つものを、チェーンの形で定める。引数と出力の
意味は同書、共通の決まりは [common.md](./common.md) が正本である。版はどちらも 1 とする。

| 名前 | 使うとき | 今の口 |
|---|---|---|
| [`contract.report.read`](#contractreportread) | 契約が守られたかを、動いた記録から数える | CLI `contracts report` |
| [`contract.log.inject`](#contractloginject) | 記録を出すコードを差し込む、調べる、外す | CLI `inject scan`、`apply`、`check`、`remove` |

`contracts lint` と `contracts runtime sync`、`check` は、宣言と一つのファイルを読むだけなので単発のままとする。

## contract.report.read

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | Concordia が、委託した作業の契約が満たされたかを受け取る |
| 口 | `augur chain contract.report.read`。今の口は `augur contracts report` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり |
| 副作用 | なし |
| 使う相手 | `concordia`、`cli` |
| `waitMs` | 1000 |
| `timeoutMs` | 300000。`manifest` 10、`logs` 240、`summary` 10 の合計 260 秒に、余裕を足した |
| `retainMs` | 3600000 |
| `durable` | `false` |
| `cancel` | `cooperative` |
| 同時に進める数 | project ごとに 2。超えたら `CHAIN_BUSY` |

### 要求

| 項目 | 型 | 必須 | 値域 |
|---|---|---|---|
| `project` | 文字列 | 任意 | 作業ツリーの場所。省くと今の場所 |
| `logs` | 文字列 | 任意 | 記録のフォルダ。省くと、`VESTIGIUM_LOGS_DIR`、無ければ `<project>/logs` |
| `since` | Time \| null | 必須 | `null` は全部の期間 (CLI の `--all`) |
| `acceptance` | 真偽 | 任意 | 既定は `false`。`since` が `null` のときと、一部だけ記録する契約があるときは使えない |

### チェーンの形

```text
contract-report
├─ manifest                     宣言と、今のコードの印を読む
├─ logs       after manifest
│  └─ log × ファイルの数 (上限 200、4 つまで並列)
└─ summary    after logs        契約ごとにまとめる
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `manifest` | - | 必須 | `contracts:整数, injected:整数` | `manifest-missing`、`manifest-invalid`、`sampling-refused`、`script-contracts` (C++ 以外の契約があり、今の CLI でしか数えられない。どれも再試行不可) | 自分 | 0.1 秒、上限 10 秒 |
| `logs` | `manifest` | 必須 | `files:整数, skipped:整数` | `logs-missing` (フォルダが無い)、`unit-limit` (200 を超える。どちらも再試行不可)、子の失敗は `child-failed` | 自分 | 上限 240 秒 |
| `log`。`key` はファイルの名前の要約 (16 進 24 桁) | - | 必須 | `file:文字列, lines:整数, events:整数, undated:整数` | `log-unreadable` (再試行可) | 自分 | 大きさによる。上限 120 秒 |
| `summary` | `logs` | 必須 | `contracts:{ id:文字列, state:"covered"\|"violated"\|"uncovered", calls:整数, violations:整数, reasons:文字列[] }[]` (最大 500) | なし | 自分 | 0.1 秒、上限 10 秒 |

- 深さは 3、単位の数は最大 204。
- `since` より前に書き終えたファイルは読まずに飛ばし、`skipped` に数える。
- 一つの記録が読めなければ、根を `failed` にする。読めなかった分を「呼ばれていない」と数えない。
- `events` は契約の観測の行だけを数える。ほかの行と壊れた行は、`lines` にだけ入る。
- 並べて読んでも、まとめは名前の順に読んだときと同じになる。
- `reasons` は、契約ごとに新しい 3 件、1 件 300 文字まで。合わせて 128 KiB を超える分は省く。

### 応答とエラー

`data` は `covered:整数, violated:整数, uncovered:整数, undated:整数, acceptance:{ criterion:文字列, met:真偽, note:文字列 }[]|null`。`note` は 1000 文字まで。
契約が破られたことは失敗ではない。拒否は共通の拒否だけである。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 小さな記録 | 1 秒以内に `succeeded` |
| 合わせて 2 GB の記録 | 1 秒で `pending`、ファイルごとに push が届く |
| 記録のフォルダが無い | `logs` が `logs-missing`、根は `failed`。全部が「呼ばれていない」にはしない |
| 同じ記録と宣言で二度読む | 同じ `summary` になる |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 終わるまで何も出ない。`--since` より前に書き終えた記録は開かない。フォルダが無いと、契約を `unrecorded` とし、数を出さない |
| 今の相手 | Concordia (120 秒で打ち切る)、`tests report` と `tests flag` の中の節 |
| 変わること | 読んでいる途中の数が見える |
| 並べて動かす間 | CLI の引数と出力は変えない |

## contract.log.inject

### 基本

| 項目 | 内容 |
|---|---|
| 目的 | 人かセッションが、記録を出すコードを、決まった場所に差し込む |
| 口 | `augur chain contract.log.inject`。今の口は `augur inject` |
| 認証と認可 | [common.md](./common.md#認証と認可)のとおり |
| 副作用 | `apply` と `remove` は、作業ツリーのソースを書き換える。`scan` と `check` は何も変えない |
| 使う相手 | `cli` |
| `waitMs` | 1000 |
| `timeoutMs` | 1800000。`selection` 960 と `projects` 640 の合計 1600 秒に、余裕を足した |
| `retainMs` | 3600000 |
| `durable` | `true` |
| `cancel` | `cooperative`。書き終えた project は残る |
| 同時に進める数 | 作業ツリーごとに 1。超えたら `CHAIN_BUSY` |

### 要求

`mode:"scan"|"apply"|"check"|"remove"` (必須)、`projects:文字列[]` (必須。作業ツリーの場所。1〜32 件、`diffBase` があれば 4 件まで)、`rules:Name[]` (任意)、`dryRun:真偽` (任意)、
`diffBase:文字列` か `analysis:文字列` (任意。どちらか一つ)、`includeExisting:真偽` (任意)。

### チェーンの形

```text
contract-inject
├─ selection                    (diffBase があるときだけ) 変わった契約を選ぶ
│  └─ review × project の数 (上限 4、並列)   Anatomia に差分を聞く
└─ projects    after selection
   └─ project × project の数 (上限 32。一つずつ)
```

| 単位 | `after` | 必須 | 結果 | 失敗の理由 | 実行する所 | 目安の時間 |
|---|---|---|---|---|---|---|
| `selection` | - | 必須 | なし。結果は子にある | 子の失敗は `child-failed` | 自分 | 上限 960 秒 |
| `review`。`key` は project の番号 (0 から) | - | 必須 | `changed:整数`。宣言の無い project では聞かずに 0 | [`impact`](./common.md#共通の単位-impact) と同じ | `anatomia` の CLI `pr-review` | 上限 900 秒 |
| `projects` | `selection` があれば `selection` | 必須 | `filesChanged:整数` | 子の失敗は `child-failed` | 自分 | 上限 640 秒 |
| `project`。`key` は project の番号 | - | 必須 | `project:文字列, applied:整数, pending:整数, orphaned:整数, unresolved:整数, staleModule:整数, filesChanged:整数, files:RepoPath[]` (`files` は最大 500) | `config-invalid`、`script-contracts` (C++ 以外の差し込み先があり、今の CLI でしかできない。再試行不可)、`path-refused` (外を指す。再試行不可)、`write-failed` (書けた分は残る。`effect` は `partial`。再試行可) | 自分 | 1 秒、上限 20 秒 |

深さは 3、単位の数は最大 34。`includeExisting` があれば `selection` は作らない。一つの project の失敗で、ほかは止めない。同じ場所への差し込みは一度だけなので、やり直してよい。

### 応答とエラー

`data` は `applied:整数, pending:整数, orphaned:整数, unresolved:整数, staleModule:整数, filesChanged:整数`。ずれが見つかることは失敗ではない
(CLI の `check --strict` では終了コード 1)。拒否は共通の拒否だけである。

### 状態と受け入れケース

| 入力・状況 | 期待結果 |
|---|---|
| 一つの project の `check` | 1 秒以内に `succeeded` |
| `diffBase` を付けた `apply` | 1 秒で `pending`、Anatomia の後に差し込みの結果が届く |
| 3 つのうち一つの設定が壊れている | その `project` は `failed`、残りの 2 つは差し込み済み、根は `failed` |
| 二度続けて `apply` する | 二度目は何も書かない |

### 切り替え

| 項目 | 内容 |
|---|---|
| 今の口 | 終わるまで何も出ない。Anatomia は 15 分で打ち切る |
| 今の相手 | 人とセッション |
| 変わること | どの project まで進んだかが分かる |
| 並べて動かす間 | CLI の引数と終了コードは変えない |
