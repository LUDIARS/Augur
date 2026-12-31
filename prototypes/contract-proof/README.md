# augur prove の試作

設計は [spec/plan/2026-12-31-contract-proof.md](../../spec/plan/2026-12-31-contract-proof.md)。本番のコードからは使わない。段 2 で `native/src/proof/` に移して、ここは消す。

clang 18 以上、Z3、nlohmann/json 3.11.3、Lorica が要る。Linux (x86-64) だけで確かめた。

```sh
pip install z3-solver   # libz3 とヘッダが入る
export LORICA=/path/to/Lorica Z3=$(python3 -c 'import z3, os; print(os.path.dirname(z3.__file__))')
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DZ3_ROOT=$Z3 -DJSON_INCLUDE=/path/to/json/single_include
cmake --build build
export LD_LIBRARY_PATH=$Z3/lib
F="-std=c++23 -I$LORICA/include -Iinclude"
./build/prove --scope game --cache .cache sample/combat.cpp -- $F
python3 tests/fuzz.py 11 60 /tmp/fz ./build/prove $F   # 全入力との突き合わせ (g++ が要る)
```

終了コード: 0 は全部証明済み、1 はそれ以外、2 は動かせなかった。

`tests/observe_parity.cpp` は、Augur の `templates/contract-runtime/contract-runtime.hpp` を
`augur/contract_runtime.hpp` の名前で見える所に置いて組み立てる。引数 `old` と `new` の記録を比べる。
