// Domain: service-runtime
#pragma once
// まだ C++ に無いコマンドを Node 版 (bin/augur-node.mjs)
// にそのまま渡す。標準入出力も終了コードも、そのまま引き継ぐ。
#include "app/command.hpp"

#include <string>
#include <vector>

namespace augur {

// POSIX では今のプロセスを置き換えるので、うまくいけば戻らない。
// AUGUR_NO_HANDOVER があれば渡さずに誤りにする (突き合わせで、Node
// 版どうしを比べて一致したことにしないため)
Expected<int> hand_over(const std::string& name, const std::vector<std::string>& argv,
                        const Io& io);

} // namespace augur
