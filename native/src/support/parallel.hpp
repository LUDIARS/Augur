// Domain: native-foundation
#pragma once
// 同じ形の仕事を、決まった数まで並べて行う。
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <functional>
#include <thread>
#include <vector>

namespace augur {

// work(0) から work(count - 1) までを、width 個まで並べて呼び、全部が終わるまで待つ。
// 偽を返したら、残りは始めない
inline void in_parallel(std::size_t count, std::size_t width,
                        const std::function<bool(std::size_t)>& work) {
    std::atomic<std::size_t> cursor = 0;
    std::atomic<bool> stopped = false;
    std::vector<std::jthread> workers;
    for (std::size_t i = 0; i < std::min(width, count); ++i)
        workers.emplace_back([&] {
            for (std::size_t at = cursor++; at < count && !stopped; at = cursor++)
                if (!work(at)) stopped = true;
        });
}

} // namespace augur
