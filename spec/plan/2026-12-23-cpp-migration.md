---
title: Augur の C++ 移行計画
type: plan
service: augur
domain: service-runtime
status: in-progress
tags:
  - cpp-migration
updated: 2026-12-23
---

# Augur の C++ 移行計画

Augur の TypeScript を C++ に置き換える。
PR は GitHub の作業用の枝 `feat/cpp-native` へ出す。main へは、CI が全部合格したものを入れる（2026-12-24 決定）。
段0〜4 は 2026-12-24 に終わった。段5 からは、頼まれてから進める。
範囲は [棚卸し](2026-12-23-cpp-migration-inventory.md)、保つものは [外から見える約束](2026-12-23-cpp-migration-contracts.md)。

## 0. 決まったこと・決める点

### 決まったこと

- 今の Node 版は、置き換えが終わるまで残す。
- TS の削除、Revisor の呼び先の切り替え、運用機の操作は、この計画では行わない。それぞれ別に頼まれてから行う。
- 下の D1 から D4 と、部品（nlohmann_json 3.11.3、Boost 1.87.0、SQLite 3.47.2）の追加（2026-12-23 決定）。
- D5 は**未確認**。推し案のまま進める。

| # | 決めたこと | 内容 | 採らなかった案 |
|---|---|---|---|
| D1 | TS/JS への契約の差し込み | **移さない。TS の契約が残る間だけ、C++ 版が裏で Node 版を呼ぶ** | C++ に移す: Node を早く外せるが、TS のリポが無くなれば捨てるコードを約1,000行増やし、構文解析の差も埋める |
| D2 | HTTP（`augur serve`） | **移さない** | 移す: 公開リポに呼び出しが無い機能を保守し続ける |
| D3 | 5つのログ規則 | **移さない** | 移す: 使われた跡の無い機能に構文解析が要る |
| D4 | 切り替え方 | **入口 `bin/augur.mjs` を残し、コマンドごとに C++ へ切り替える** | 一度に切り替える: 戻すときも全部戻す |
| D5（未確認） | 見つけた不具合 | **まず今と同じ動きに合わせ、直すのは別の PR** | 移行と同時に直す: 出力の違いが、移植の誤りか修正か見分けにくい |


## 1. 目標

- 全部のコマンドが、同じ入力に同じ出力と終了コードを返す。
- Node 版と C++ 版が同じ台帳・同じ実行記録を同時に読み書きしても壊れない。
- いつでも Node 版に1行で戻せる。

目標にしないもの: 新しい機能、計画の規則の変更、配布する契約の実行時（hpp・ts・mjs）の変更。

## 2. 構成

置き場所は `native/`（Praeforma・Anatomia・Excubitor と同じ）。実行ファイルは `augur`（Windows は `augur.exe`）1つ。

```
native/
  CMakeLists.txt  CMakePresets.json  README.md
  cmake/          依存の固定、LudiarsCxxBaseline.cmake の写し
  src/
    app/          入口、コマンドの表、Node 版への引き渡し
    support/      JS と同じ並び・時刻・番号、入力の検査、ファイルの排他と置き換え
    config/       設定、手元のリポ、テスト設定
    model/        台帳・実行記録・計画の形（schema/ と tests/types.ts）
    anatomia/     Anatomia の CLI を呼ぶ所
    planning/     engine・catalog・plan・review-plan
    ledger/       台帳・実行・記録・束ね・報告・退役・bus・runners・flag・evidence・実行計画（exec-plan・ingest・seal）
    authoring/    tests plan・author・register・latency
    contracts/    契約の点検・集計・実行時の同期、C++ への差し込み
    mcp/          stdio の JSON-RPC
  tests/          ctest。src と同じ分け方
  parity/         Node 版との突き合わせ（道具と入力）
```

向きは `app → mcp → authoring → ledger → contracts → anatomia → model・config → support`。`planning` は `support` だけに乗る。

部をまたぐ呼び出しは、土台で先に決めたヘッダだけを通す: `anatomia/anatomia.hpp`、`ledger/registry.hpp`、`ledger/run_store.hpp`、`ledger/run.hpp`、`contracts/summary.hpp`、`app/command.hpp`。

台帳・実行記録・計画は、型ごとの構造体に写さず、schema を通した JSON のまま持つ。schema を通ると、キーが定義の順に並び、知らない項目は誤りになるので、そのまま書けば Node 版と同じバイト列になる。

### 使う部品

| 部品 | 版 | 用途 |
|---|---|---|
| Lapilli native | `33c28e7` | JSON、UTF-16 の長さと切り出し、子プロセス、sha、Claude CLI の起動、HTTP クライアント |
| Lorica | `8ca65b8` | ハードニング、入力の上限（Lapilli の固定と同じ） |
| nlohmann_json | 3.11.3 | Lapilli の JSON。Lapilli が固定 |
| Boost | 1.87.0 | Lapilli の通信部分だけ。Lapilli が固定 |
| OpenSSL | 3 | sha、HTTPS |
| Portus | `4484da0` | 途中の状態を返す入口 (`augur chain`) のチェーンの部品だけ。Lorica は Lapilli が持ってきたものを使う |
| SQLite | 3.47.2 | 実行記録。Excubitor と同じ固定。Lapilli の `cpp/sqlite` を上に載せる。配布元 sqlite.org に届かないビルド機では `-DAUGUR_SYSTEM_SQLITE=ON` で OS のものを使う（クラウドがそう） |
| tree-sitter | 本体 0.25.10、C++ 文法 0.20.5 | C++ への契約の差し込み。Anatomia と同じ固定で、今の wasm 版とも同じ版 |

HTTP サーバは D2 で移さないなら要らない。D2 を「移す」にしたら Lapilli の HTTP サーバを使う（部品は増えない）。ICU・正規表現の部品・YAML の部品は入れない。

`lib/lapilli` の固定を `f4aa7d5` から `33c28e7` へ上げた。TS 側が読む `packages/one-shot` は両者で同じ中身。

### JS と同じ結果にするための決めごと

| 点 | やり方 |
|---|---|
| `localeCompare`（29か所） | ASCII だけの小さな順序表を持つ。Node 22 と300万組を比べて不一致0件だった。素のバイト順とは、同じ種類の文字列で約3%食い違うので代わりにできない。ASCII 以外を含む組は符号順にし、その場合があれば比較の道具が知らせる |
| 引数なしの `sort()` | UTF-16 の順（Lapilli `JsLess`） |
| JSON の出力 | キーは定義の順。zod を通した後の順を各型の書き出しで固定する |
| zod の検査と誤り文 | Praeforma の写しを `support/zod` に置き、足りない分だけ足した。検査の順と文面は zod 3.25 と同じ |
| `JSON.parse` の誤り文 | V8 の文を位置まで合わせる。無作為に作った6万件で Node 22 と不一致0件 |
| 文字数の上限 | 2000・4000・8000 は UTF-16 の数で切る |
| 正規表現 | 使わない。約100か所はどれも固定の形なので、手書きの判定にする |
| tree-sitter の入力 | UTF-16LE で渡す。位置を TS 版と同じ数え方にする |

### 失敗の扱い

AIFormat の C++ 規約に従う。失敗しうる公開関数は `Expected<T, E>` を返す。clang 18 と libstdc++ 13 の組に `std::expected` が無いので、Anatomia と同じ小さな型を置く。終了コードへの変換は `app/` の1か所だけで行う。

### 同時に使うもの

- **台帳:** 同じ名前の lock ファイルを「新規作成できた側が持つ」方法で取り、待ち2秒・古いとみなす30秒も同じにする。書くときは一時ファイルから置き換える。
- **実行記録:** 同じ表、WAL、待ち30秒。Revisor はドメインごとに同時に起動するので、Node 版と C++ 版が混ざった同時書き込みを試験に入れる。
- **子プロセス:** 時間切れでは孫まで止める（Lapilli。Windows は Job Object）。
- **設定:** `augur.config.json` は未知の項目を誤りにするので、C++ 用の設定を足さない。

## 3. 入口と切り替え

```
呼び出し側 → node bin/augur.mjs（薄い入口）
                ├ bin/native.json に載っているコマンド → augur（C++）
                │        └ TS/JS の契約があるリポの contracts・inject・tests report → Node 版
                └ それ以外 → bin/augur-node.mjs（今の中身）
```

- 今の `bin/augur.mjs` の中身を `bin/augur-node.mjs` に移し、`bin/augur.mjs` は振り分けだけにする。
- `bin/native.json` に、C++ で動かすコマンドを並べる。空なら今と同じ。
- C++ の実行ファイルが無ければ、いつも Node 版で動く。
- まだ C++ に無いコマンドを直接 C++ 版に頼んだときは、C++ 版が Node 版にそのまま渡す。
- 環境変数 `AUGUR_ENGINE=node` で、その場だけ全部 Node 版に戻せる。
- C++ 版は Augur のフォルダを `AUGUR_HOME` で受け取る。無ければ実行ファイルの場所から上へ探す。
- **TS/JS の契約が1つでもあるリポ**では、`contracts lint`・`contracts report`・`inject`・`tests report`・`tests flag` をコマンドごと Node 版に渡す。1つの出力を2つの版で分けて作らない。

## 4. 互換の確かめ方

1. **正解データ。** 今ある計画14件と契約の集計1件を、そのまま C++ の試験で使う。
2. **突き合わせ。** `native/parity/` に入力180件と、Node 版の出力の記録を置く。C++ 版で同じ入力を動かし、標準出力・標準エラー・終了コード・書かれたファイルを比べる。記録があるので、TS を消した後も使える。時刻・実行番号・一時フォルダの場所だけを置き換えてから比べる。入力は毎回作り直す小さなリポで、実際のリポは変えない。
3. **行き来。** Node 版が書いた台帳・記録・計画を C++ 版が読み、その逆も読む。差し込みは、一方が差し込んだものをもう一方が点検し、取り外して元のバイトに戻す。
4. **実データ。** 公開リポの台帳と契約を読むだけの操作で比べる。結果はリポに入れない。
5. **許す違い。** 一覧を `native/parity/README.md` に置き、理由を書く。一覧に無い違いは失敗にする。
6. **環境。** clang 18、ASan・UBSan つきでも全試験を通す。Windows（clang-cl）はクラウドでは確かめられない。

## 5. 段階

| 段 | すること | 終わりの条件 | 戻し方 |
|---|---|---|---|
| 0 | Node 版の出力を採る道具と入力 | 同じ入力を2回動かして同じ結果になる | 影響なし |
| 1 | 土台（ビルド、support、config、model、コマンドの表、入口の振り分け） | ctest が通り、突き合わせが動く。まだ全コマンドが Node 版 | `bin/native.json` は空 |
| 2 | 並列の移植（4つ） | 担当のコマンドの突き合わせがすべて一致 | 枝の中だけ |
| 3 | つなぎ込み（MCP、混在の同時書き込み、実データ） | 全コマンドが一致。サニタイザも通る | 枝の中だけ |
| 4 | main へのマージ | CI（Linux・Windows・Node 版の試験）がすべて合格 | 取り消し |
| 5 | Windows で確認し、コマンドごとに切り替え（別に頼まれてから） | 下の順に1つずつ | 1行で戻す |
| 6 | 呼び出し側を実行ファイルの直接呼び出しに変える（別に頼まれてから） | 全員が変わる | 入口は残っている |
| 7 | TS と入口を消す（別に頼まれてから） | TS/JS の契約が0件、台帳の vitest が0件 | 履歴から戻す |

段5の順番は、失敗したときの影響が小さい順にする。

1. `review-plan`（Revisor の既定では使っていない）と `plan`
2. 読むだけの `tests list・show・lint・runs`
3. `contracts` と、C++ だけのリポの `inject`
4. `tests run`（Revisor がいつも通る道）
5. 残りの `tests` と `mcp`

## 6. 残る危険

| 危険 | 備え |
|---|---|
| 運用機の Windows では動かしていない | CI の Windows では、試験と Node 版との突き合わせがすべて一致した。段5の前に運用機でも試験を通す。操作は頼まれてから |
| 運用機で誰が実行ファイルを作るか | Node 版はビルドが要らないので、今は仕組みが無い。段5で決める。Excubitor の毎日の更新に載せるのが候補 |
| 非公開リポの呼び方が見えていない | 入口を残すので、段5までは影響しない。段6の前に、見える環境で検索する |
| Anatomia も移行中 | Anatomia の入口（`bin/anatomia.mjs`）を呼ぶ形を保つ。先方が変わっても Augur 側は1か所で直る |
| 差し込みの番号がずれる | 二重に差し込まれるので、番号の計算は正解データで固定する |
