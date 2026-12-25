// Domain: service-runtime
#include "app/chain_channel.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace augur {

namespace {

class StandardChannel final : public ChainChannel {
public:
    std::optional<std::string> read() override {
        std::array<char, 65536> buffer;
        {
            const std::scoped_lock lock(mutex_);
            if (stopping_) return std::nullopt;
            // CancelSynchronousIo が THREAD_TERMINATE の権利を求める
            reader_ = OpenThread(THREAD_TERMINATE, FALSE, GetCurrentThreadId());
            reading_ = true;
        }
        DWORD count = 0;
        const BOOL ok = ReadFile(GetStdHandle(STD_INPUT_HANDLE), buffer.data(),
                                 static_cast<DWORD>(buffer.size()), &count, nullptr);
        {
            const std::scoped_lock lock(mutex_);
            reading_ = false;
            if (reader_ != nullptr) CloseHandle(reader_);
            reader_ = nullptr;
        }
        returned_.notify_all();
        if (!ok || count == 0) return std::nullopt;
        return std::string(buffer.data(), count);
    }

    // 印を立ててから ReadFile に入るまでの間は取消が効かないので、戻るまで繰り返す
    void stop_reading() override {
        std::unique_lock lock(mutex_);
        stopping_ = true;
        while (reading_) {
            if (reader_ != nullptr) CancelSynchronousIo(reader_);
            returned_.wait_for(lock, std::chrono::milliseconds(10));
        }
    }

    bool write(std::string_view bytes) override {
        const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        while (!bytes.empty()) {
            const auto part = static_cast<DWORD>((std::min)(bytes.size(), std::size_t{1} << 20));
            DWORD count = 0;
            if (!WriteFile(out, bytes.data(), part, &count, nullptr)) return false;
            bytes.remove_prefix(count);
        }
        return true;
    }

private:
    std::mutex mutex_;
    std::condition_variable returned_;
    HANDLE reader_ = nullptr;
    bool reading_ = false, stopping_ = false;
};

} // namespace

std::unique_ptr<ChainChannel> open_standard_channel() {
    return std::make_unique<StandardChannel>();
}

} // namespace augur
