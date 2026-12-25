// Domain: service-runtime
#include "app/chain_channel.hpp"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <csignal>
#include <stdexcept>

namespace augur {

namespace {

// 書いている間だけ、このスレッドの SIGPIPE を止める。無視に替えると、起動した試験が引き継ぐ
class PipeSignalGuard {
public:
    PipeSignalGuard() {
        sigemptyset(&pipe_);
        sigaddset(&pipe_, SIGPIPE);
        sigset_t pending;
        sigemptyset(&pending);
        sigpending(&pending);
        already_pending_ = sigismember(&pending, SIGPIPE) == 1;
        pthread_sigmask(SIG_BLOCK, &pipe_, &before_);
    }
    PipeSignalGuard(const PipeSignalGuard&) = delete;
    PipeSignalGuard& operator=(const PipeSignalGuard&) = delete;
    ~PipeSignalGuard() {
        sigset_t pending;
        sigemptyset(&pending);
        sigpending(&pending);
        int taken = 0;
        if (!already_pending_ && sigismember(&pending, SIGPIPE) == 1) sigwait(&pipe_, &taken);
        pthread_sigmask(SIG_SETMASK, &before_, nullptr);
    }

private:
    sigset_t pipe_{}, before_{};
    bool already_pending_ = false;
};

class StandardChannel final : public ChainChannel {
public:
    StandardChannel() {
        if (pipe(wake_.data()) != 0) throw std::runtime_error("cannot open a pipe");
        // 起動した試験に引き継がせない
        for (const int end : wake_) fcntl(end, F_SETFD, FD_CLOEXEC);
    }
    StandardChannel(const StandardChannel&) = delete;
    StandardChannel& operator=(const StandardChannel&) = delete;
    ~StandardChannel() override {
        for (const int end : wake_) close(end);
    }

    std::optional<std::string> read() override {
        std::array<pollfd, 2> waits{pollfd{STDIN_FILENO, POLLIN, 0}, pollfd{wake_[0], POLLIN, 0}};
        std::array<char, 65536> buffer;
        while (true) {
            if (poll(waits.data(), waits.size(), -1) < 0) {
                if (errno == EINTR) continue;
                return std::nullopt;
            }
            if (waits[1].revents != 0) return std::nullopt;
            const ssize_t count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
            if (count > 0) return std::string(buffer.data(), static_cast<std::size_t>(count));
            if (count == 0 || (errno != EINTR && errno != EAGAIN)) return std::nullopt;
        }
    }

    // 印は読まずに残すので、後から来た read もすぐ戻る
    void stop_reading() override {
        while (::write(wake_[1], "", 1) < 0 && errno == EINTR) {}
    }

    bool write(std::string_view bytes) override {
        const PipeSignalGuard guard;
        while (!bytes.empty()) {
            const ssize_t count = ::write(STDOUT_FILENO, bytes.data(), bytes.size());
            if (count >= 0) {
                bytes.remove_prefix(static_cast<std::size_t>(count));
            } else if (errno == EAGAIN) {
                pollfd wait{STDOUT_FILENO, POLLOUT, 0};
                poll(&wait, 1, -1);
            } else if (errno != EINTR) {
                return false;
            }
        }
        return true;
    }

private:
    std::array<int, 2> wake_{-1, -1};
};

} // namespace

std::unique_ptr<ChainChannel> open_standard_channel() {
    return std::make_unique<StandardChannel>();
}

} // namespace augur
