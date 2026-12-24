// Domain: native-foundation
#pragma once
// String#localeCompare (引数なし) の写し。ASCII だけの組は Node (ICU の root 照合) と同じ順になる
// (tests/support/test_collate.cpp の正解は Node で作った)。ASCII 以外の文字は、どの英字よりも後ろへ
// 符号順に並べる。Node の順は動かす機械の言語の設定でも変わるので、そこは合わせない。
//   台帳の番号・時刻・Anatomia の anchor・ファイル名を並べるためのもので、文章の照合には使わない
#include <string_view>

namespace augur {

int locale_compare(std::string_view left, std::string_view right);

struct LocaleLess {
    bool operator()(std::string_view left, std::string_view right) const {
        return locale_compare(left, right) < 0;
    }
};

} // namespace augur
