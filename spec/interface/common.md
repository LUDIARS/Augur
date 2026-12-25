---
title: チェーンで返す操作の共通の決まり
type: interface
service: augur
domain: service-runtime
status: planned
---

# チェーンで返す操作の共通の決まり

[API の一覧](./README.md)のうち、答えがチェーンのものに共通の決まりをまとめる。書き方は AIFormat の `FORMAT_API.md`、仕事を
単位に分けて返す仕組みは `protocol/stateful-process-chain.md` (以下「チェーンの仕様」) に従う。まだ実装していない目標の
契約であり、今の動きは [tests-cli.md](./tests-cli.md)、[inject-cli.md](./inject-cli.md)、[execution-plan.md](./execution-plan.md) が
正本になる。

## Augur の立ち位置

- Augur は、呼ばれるたびに起動する CLI が正本の口である。常駐の HTTP は、使うと決めた人だけが起動する。
- 呼ぶのは Revisor、Concordia、Anatomia と、人と AI のセッションである。呼んだサービスのチェーンでは、Augur の仕事は一つの
  単位の下に入る。
- Augur の中の木は、呼んだ側の木の下に、番号を続けて足す。Augur が Anatomia、Revisor、Praeforma を呼ぶ所も、その単位の
  下に相手の木を足す。
- [実行計画](./execution-plan.md)は、前提と後始末を持つ有向グラフのままとする。木に直さず、Revisor がノードを一つずつ
  単位にして進める。

## 運び方

チェーンは、新しい入口 [`augur chain <操作>`](./chain-cli.md) が標準入出力で運ぶ。今の CLI の出力、終了コード、標準入力の形は
変えず、呼ぶ側が移るまで残す。操作の番号は、サービス間 transport を持つと決めてから、AIFormat の `protocol/README.md` の
台帳に載せる。

## 認証と認可

| 口 | 今の形 |
|---|---|
| CLI | 起動した利用者の権限で動く。呼び出し元を確かめる仕組みは持たない |
| MCP | 標準入出力でつながった AI の host の権限で動く |
| HTTP | loopback だけで待ち受ける。書く口は、loopback の外からの要求を 403 とする ([tests-api.md](./tests-api.md#2-http-augur-serve)) |

HTTP をほかの利用者やほかの端末に開かない。サービスの資格の形が決まったら、loopback からでも書く口に求める。

## 型と大きさ

| 名前 | 形 |
|---|---|
| RunId、PlanId | Id。今の `runId` と `planId` のまま |
| TestId | Id。台帳の `id` |
| TestKey | Id。TestId をそのまま使う |
| Bundle | `pr` か `pr:<base>`、`domain:<名前>`、`all`、`ids:<id,…>` |
| RepoPath | リポジトリからの相対の道筋。絶対の道筋と `..` は使えない |

- 一つの単位の結果は 64 KiB まで、封筒の全体は 900 KiB までを目安にする。
- 動かしたものの出力は、一つの起動ごとに標準出力 64 MiB、標準エラーの終わりの 1 MiB までを受け取る。超えたら止めて
  `output-limit` とする。
- 失敗の文は、一件 2000 文字、一回の実行で 200 件まで結果に入れる。全部は [実行の記録](../feature/test-lifecycle.md) から読む。
- 結果に、環境変数と、資格と、リポジトリの外の絶対の道筋を入れない。

## 要求を拒否する code

| `code` | `retryable` | 条件 | 復旧 | 今の CLI の終了コード |
|---|---|---|---|---|
| `AUGUR_INVALID_ARGUMENT` | 0 | 要求の表に合わない | 要求を直す | 1 |
| `AUGUR_REPOSITORY_INVALID` | 0 | 台帳か設定が無い、壊れている | 台帳と設定を直す | 1 |
| `AUGUR_HEAD_MISMATCH` | 0 | 渡した commit と、作業ツリーの HEAD が違う | 作業ツリーを合わせる | 1 |
| `CHAIN_BUSY` | 1 | 同時に進める数の上限 | 時間を置いて出し直す | - |

以下の定義では「共通の拒否」と呼び、足すものだけを書く。

## 共通の単位 `impact`

変わった関数と、それを呼ぶ側を Anatomia に聞く。試験の計画と、`pr` の束の選び方が、これを待つ。

| 項目 | 内容 |
|---|---|
| 実行する所 | `anatomia` の CLI `pr-review` (`--caller-depth` を付ける)。Anatomia がチェーンで答えるようになったら、`change.review.run` に替えて、その木をこの単位の下に入れる |
| 結果 | `changed:整数, impacted:整数` |
| 失敗の理由 | `anatomia-unavailable` (入っていない。再試行不可)、`anatomia-failed` (再試行可)、`anatomia-bad-output` (再試行不可) |
| 目安の時間 | リポジトリの大きさによる。上限 900 秒 |
| 単位の数 | Anatomia の分は最大 11。`unitLimit` は 16 を渡す |

今は、`pr-review` を一回と、変わった関数の数だけ `callers` を起動し、そのたびに Anatomia が全体を解析し直す。
2026-12-25 の実測 (クラウドの 4 コア、Node 版) で、`callers` の一回は 467 ファイルのリポジトリで 7.5 秒、4,810 ファイルで
121 秒かかった。関数を 10 個変えた後者の PR では、これだけで 20 分を超える。一回の呼び出しにまとめるまでは、上限を短くしない。

## LLM と子プロセス

- 子プロセスには必ず上限を置く。今の上限は、Anatomia が 1 回 15 分、git が 1 回 60 秒、試験が起動ごとに設定の `timeoutMs`。
- LLM の一回の上限は 120 秒とする。

## 書く操作

サービス間で運ぶときは `durable` を `true` とし、同じ `chain` と `call` の要求が二度届いても一度だけ実行する。
`augur chain` は一回の起動が一つの操作で、終われば待つ相手もいないので `false` とし、受付の記録を持たない。
