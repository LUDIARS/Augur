# Node 版との突き合わせ

`cases/<部>.mjs` の入力を C++ 版で動かし、標準出力・標準エラー・終了コード・書かれたファイルを、Node 版の記録
`golden/<部>.json` と比べる。

```sh
node native/parity/run.mjs --native <augur の実行ファイル> [--unit ledger] [--case text] [--verbose]
node native/parity/run.mjs --node      # 記録が今の Node 版と合っているか、毎回同じになるか
node native/parity/run.mjs --record    # 記録を作り直す (Node 版を直したとき、事例を足したとき)
```

- 事例ごとに使い捨てのリポとデータの場所を作る (`lib/sandbox.mjs`)。Anatomia・Claude・vitest・Revisor は身代わり。
- 毎回変わるもの (場所、今の時刻、実行・計画・実行計画の番号、かかった時間) だけを `lib/normalize.mjs` が置き換える。
- C++ 版が Node 版に渡すと、必ず一致してしまう。そこで渡すことを止めて (`AUGUR_NO_HANDOVER`) 動かす。渡すこと自体を確かめる事例だけ
  `handover: true` を付ける。
- 記録は手で直さない。
- 部の事例が全部一致したら、その `cases/<部>.mjs` に `export const ported = true;` を書く。CI は `--ported` で、書いてある部だけを確かめる。

## 許す違い

ここに無い違いは誤りとして扱う。

| 違い | 理由 |
|---|---|
| Node 版が SQLite を開くたびに標準エラーへ出す `ExperimentalWarning` が無い | `node:sqlite` の知らせで、C++ 版には出すものが無い。`normalize.mjs` が消す |
| 子プロセスの出力の、塊の境目にかかった文字が化けない | Node 版は塊ごとに文字へ直すので、運が悪いと U+FFFD になる |
| 標準入力を最後まで読むテストのコマンドが、時間切れにならずに終わる | Node 版は子の標準入力を開いたままにする。C++ 版は空の標準入力を渡す |
| 体験の範囲と単位を比べるとき、ギリシャ文字の語末の `Σ` が `ς` にならず `σ` になる | 比べるためだけの形で、出力には出ない。両方に同じ形で書いてあれば結果は同じ |
| Augur 自身の契約 (`C-1`・`C3-1`・`C-RT-1`・`C-LG-1` など 13 個) の観測を `logs/contracts.jsonl` に書かない | 差し込みは TS のコードに入っていて、C++ 版にはまだ入れていない。下の「Augur 自身の契約」を見る |
| ASCII 以外を含む名前どうしの並び順 | Node 版の `localeCompare` は動かす機械の言語の設定で変わる。C++ 版は、どの英字よりも後ろへ符号順に置く |
| vitest の報告の `testResults` に `null` があるとき、読み飛ばす | Node 版は落ちる。vitest は書かない |
| 契約の場所に `.//x` のような形を書いたときの正規化 | Node 版は先頭の `/` を残す。リポの中の相対パスとしては同じ |
| Elegantia への 3 秒の時間切れが、本文を読み終えるまでにかかる | Node 版は応答の頭が届くまでだけを計る |
| 待ち時間の計測が、1 回ごとに新しい接続を使う | Node 版の `fetch` は接続を使い回すので、2 回目からは接続の時間が入らない |
| Node の `fetch` が断る番号のポートへもつなぐ | ブラウザの決まりを写した制限で、手元のサービスには要らない |
| `ARS_ROOT` が空文字なら、無いものとして扱う | Node 版は今のフォルダを根と見なす |
| MCP の答えの順。Node 版は 1 本のスレッドで順に進み、C++ 版は呼び出しごとに別のスレッドで動く | 答えは番号で対応するので、順に意味は無い。突き合わせは行を並べ替えてから比べる |
| MCP の道具の名前に `toString` などを渡したとき、`disabled` ではなく `not found` と答える | Node 版の表が JS のオブジェクトなので起きる。どちらも同じ失敗の形 |
| MCP で 1 行が 10 MB を超えても読む | Node 版の部品は接続を閉じる |
| MCP の `augur_tests_report` と `augur_tests_flag` が、C++ の契約だけを持つリポで契約のまとめを付ける | Node 版の MCP は C++ の構文解析を用意しないので、まとめが黙って落ちる。CLI の `tests report` とは C++ 版の方が同じになる |
| Windows で、ほかのプログラムが台帳の lock を消している途中に当たったとき、少し待って取り直す | Node 版は `EACCES` で落ちる |
| 実行計画から `tests` の項目を抜き、`planDigest` を計算し直したものを `ingest`・`seal` に渡すと、終了コード 2 で終わる | Node 版は名前の無いテストとして続ける。Augur が出す計画では起きない |

## Augur 自身の契約

Augur は自分のコードにも契約を差し込んでいて、Node 版は動くたびに観測を `VESTIGIUM_LOGS_DIR` か、今のフォルダの
`logs/contracts.jsonl` に足す。読むのは Augur のリポを対象にした `augur contracts report` だけで、ほかのリポの報告には影響しない。

- コマンドを C++ 版に切り替えると、そのコマンドの普段の実行からの観測が無くなる。
- TS が残っている間は、Augur の `npm test` が 13 個すべてを通すので、受け入れの確認 (`--acceptance`) は今までどおりできる。確認の
  前に、その期間の中で `npm test` を動かすこと。
- TS を消す前に、13 個の契約を C++ のコードへ移す。条件を C++ で書き直し、`augur.contracts.json` の場所を
  `native/src` に直せば、差し込みは `augur contracts inject` でできる。移さずに消すと、全部が「未観測」になる。
