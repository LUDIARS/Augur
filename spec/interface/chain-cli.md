---
title: 途中の状態を返す入口 (augur chain)
type: interface
service: augur
domain: service-runtime
---

# 途中の状態を返す入口 (`augur chain`)

仕事を単位に分け、終わった所から一行ずつ返す入口。AIFormat の `protocol/chain-carriage.md`「子プロセス」に従い、
行の形と単位の意味は `protocol/stateful-process-chain.md` を正本とする。**C++ 版だけが持つ。** 今の CLI、HTTP、MCP の引数、
出力、終了コードは変えない。

```sh
augur chain <操作の名前>
```

操作の名前と要求の項目は、[common.md](./common.md) から始まる操作の定義の表のとおり。実装した操作は、下の
「使える操作」に載せる。

## 標準入力

| 行 | 内容 |
|---|---|
| 一行目 | 操作の項目と `ctx`。1 MiB まで。資格を入れない |
| 二行目から | 取消だけ。`{ "type": "cancel", "cancelId": "...", "reason": "..." }`。読めない行は無視する |

- 標準入力を閉じても、仕事は続く。閉じずに待っていてもよい。
- `ctx.waitMs` と `ctx.deadline` は、操作の宣言より短くするときに渡す。

例 (見やすく折り返した。実際は一行):

```json
{ "repo": "/work/app", "bundle": "all",
  "ctx": { "chain": "018f3c1e-7f0a-4c57-9d3e-6b1f7a3e9a10", "call": "1", "unitLimit": 256 } }
```

## 標準出力

| `type` | いつ |
|---|---|
| `response` | 最初の一行。規定時間 (`waitMs`) に終われば終端の封筒、終わらなければ `pending` |
| `push` | その後。単位が終わるたびに、変わった単位だけを入れる。最後の行の `chainState` が終端になる |
| `error` | 要求を断ったとき。この一行だけを書く |

- 標準エラーには、失敗した単位の文面を `error: ` の行で書く。封筒に入るのは理由の名前だけである。
- `ReadChain` は無く、`durable` は `false` とする。プロセスが終われば、待つ相手も終わっているからである。操作の定義の
  `durable` と `retainMs` は、サービス間で運ぶときの宣言になる。
- 一回の起動が一つの操作なので、「同時に進める数」は起動する側が守る。

## 終了コード

**結果を終了コードで決めない。** 終端の封筒を読む。終端の封筒の前にプロセスが終わったら、起動した側がその単位を `failed`
(`interrupted`、`effect` は `unknown`) とする。

| 値 | 意味 |
|---|---|
| 0 | 終端の封筒を書いた。仕事の失敗と取消もここに入る |
| 1 | 要求を断った |
| 2 | Augur の失敗 |

## 取消

- 取消の行が届くか、標準出力を読む相手がいなくなったら、動いている子プロセスを子孫ごと止める。
- 期限を過ぎたら `timed_out` の封筒を書き、同じように止める。
- 取消と競合して先に終わった単位は、その結果のままになる。

## 使える操作

| 操作 | 定義 |
|---|---|
| `test.run` | [test-operations.md](./test-operations.md#testrun) |
| `test.execution.plan` | [test-operations.md](./test-operations.md#testexecutionplan) |
| `test.plan.create` | [test-operations.md](./test-operations.md#testplancreate) |
| `test.author.run` | [test-operations.md](./test-operations.md#testauthorrun) |
| `test.flag.send` | [test-operations.md](./test-operations.md#testflagsend) |
| `test.evidence.publish` | [test-operations.md](./test-operations.md#testevidencepublish) |
| `service.latency.measure` | [test-operations.md](./test-operations.md#servicelatencymeasure) |
| `contract.report.read` | [contract-operations.md](./contract-operations.md#contractreportread) |
| `contract.log.inject` | [contract-operations.md](./contract-operations.md#contractloginject) |

`bin/native.json` に `chain` を載せたので、C++ の実行ファイルがあれば `node bin/augur.mjs chain <操作>` でも動く。無ければ、
Node 版が `unknown command` で断る。

## 確かめ方

操作ごとの受け入れケースは `native/tests/ledger/chains.mjs`、`delivery_chains.mjs`、`native/tests/authoring/chains.mjs`、`native/tests/contracts/chains.mjs` が、本物の `augur` で確かめる。`native/tests/app/test_chain.cpp` が決まりを、`native/tests/app/chain_process.mjs` が本物のプロセスと管での動き
(標準入力を閉じない相手、取消、読む相手がいなくなったとき) を確かめる。
