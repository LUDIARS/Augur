// Domain: native-foundation
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/test/check.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {
struct Folder {
    std::string path = augur::from_path(std::filesystem::temp_directory_path() /
                                        ("augur-files-" + augur::run_id(augur::now())));
    Folder() { std::filesystem::create_directories(augur::to_path(path)); }
    ~Folder() { std::filesystem::remove_all(augur::to_path(path)); }
};
} // namespace

LAPILLI_TEST("失敗の文は Node の fs と同じ") {
    const Folder folder;
    const std::string missing = augur::resolve_path(folder.path, "無い.json");
    LAPILLI_CHECK_EQ(augur::read_text(missing).error().message,
                     "ENOENT: no such file or directory, open '" + missing + "'");
    LAPILLI_CHECK_EQ(augur::read_text(folder.path).error().message,
                     std::string("EISDIR: illegal operation on a directory, read"));
}

LAPILLI_TEST("パスは node:path の resolve と同じに畳む") {
    // Windows では、作業フォルダのドライブが付き、区切りが \\ になる
    const auto here = [](const char* path) {
        return augur::from_path(std::filesystem::absolute(path).make_preferred());
    };
    LAPILLI_CHECK_EQ(augur::resolve_path("/a/b", "../c/./d/"), here("/a/c/d"));
    LAPILLI_CHECK_EQ(augur::resolve_path("/a/b", "/x"), here("/x"));
    LAPILLI_CHECK_EQ(augur::resolve_path("/a/b", ""), here("/a/b"));
    LAPILLI_CHECK_EQ(augur::resolve_path("/a", "../../.."), here("/"));
}

LAPILLI_TEST("置き換えて書き、一時ファイルを残さない") {
    const Folder folder;
    const std::string file = folder.path + "/a.txt";
    LAPILLI_CHECK(static_cast<bool>(augur::replace_text(file, "1")));
    LAPILLI_CHECK(static_cast<bool>(augur::replace_text(file, "2 値")));
    LAPILLI_CHECK_EQ(augur::read_text(file).value(), std::string("2 値"));
    LAPILLI_CHECK_EQ(
        std::distance(std::filesystem::directory_iterator(augur::to_path(folder.path)), {}),
        std::ptrdiff_t{1});
}

LAPILLI_TEST("lock は 1 人だけが持ち、放せば消え、古い残りは消す") {
    const Folder folder;
    const std::string path = folder.path + "/x.lock";
    const auto take = [&] {
        return augur::ExclusiveLock::acquire(path, std::chrono::milliseconds(50),
                                             augur::failed("busy"));
    };
    {
        const auto held = take();
        LAPILLI_CHECK(static_cast<bool>(held));
        LAPILLI_CHECK_EQ(take().error().message, std::string("busy"));
    }
    LAPILLI_CHECK(!augur::file_exists(path));
    LAPILLI_CHECK(static_cast<bool>(augur::write_text(path, "")));
    std::filesystem::last_write_time(
        augur::to_path(path),
        std::filesystem::file_time_type::clock::now() - std::chrono::seconds(31));
    LAPILLI_CHECK(static_cast<bool>(take()));

    std::atomic<int> inside{0}, overlaps{0}, done{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 6; ++i)
        threads.emplace_back([&] {
            const auto lock = augur::ExclusiveLock::acquire(path, std::chrono::seconds(20),
                                                            augur::failed("busy"));
            if (!lock) return;
            if (++inside != 1) ++overlaps;
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            --inside;
            ++done;
        });
    for (std::thread& thread : threads) thread.join();
    LAPILLI_CHECK_EQ(done.load(), 6);
    LAPILLI_CHECK_EQ(overlaps.load(), 0);
}
