# Node 版との突き合わせ

`cases/<部>.mjs` の入力を C++ 版で動かし、標準出力・標準エラー・終了コード・書かれたファイルを、Node 版の記録
`golden/<部>.json` と比べる。

```sh
node native/parity/run.mjs --native <augur の実行ファイル> [--unit ledger] [--case text] [--verbose]
node native/parity/run.mjs --node      # 記録が今の Node 版と合っているか、毎回同じになるか
node native/parity/run.mjs --record    # 記録を作り直す (Node 版を直したとき、事例を足したとき)
```

- 事例ごとに使い捨てのリポとデータの場所を作る (`lib/sandbox.mjs`)。Anatomia・Claude・vitest・Revisor は身代わり。
- 毎回変わるもの (場所、今の時刻、実行と計画の番号、かかった時間) だけを `lib/normalize.mjs` が置き換える。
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
