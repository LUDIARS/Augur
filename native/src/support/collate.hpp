#pragma once
// String#localeCompare (引数なし) の写し。ASCII だけの組は Node (ICU の root 照合) と同じ順になる
//(tests/support_collate の正解は Node で作った)。ASCII 以外を含む組は UTF-16 の符号順にする。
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
