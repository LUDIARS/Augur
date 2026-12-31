// Domain: contract-proof
#pragma once
// 契約ファイルに書く「値の出どころ」。augur prove が読み、呼び出し側のコードと突き合わせる。
// 実行時には何もしない。

namespace augur {

enum class origin {
    input,    // 外から来る。どんな値もありうる。PRE で仮定せず、境界で調べて拒否する
    nullable, // null がありうる。使う前に調べる
    derived,  // 呼び出し側のコードから範囲が分かる。PRE に書き、呼び出し側が示す
};

struct value_note {
    const char* name;
    origin from;
};

} // namespace augur
