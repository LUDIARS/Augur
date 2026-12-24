// Domain: contract-observation
#pragma once
// 使い捨てのリポ。終わったら消える
#include "support/files.hpp"
#include "support/ids.hpp"

#include "lapilli/test/check.hpp"

#include <filesystem>
#include <string>

struct ProjectFolder {
    std::string path = augur::from_path(std::filesystem::temp_directory_path() /
                                        ("augur-contracts-" + augur::run_id(augur::now())));
    ProjectFolder() { std::filesystem::create_directories(augur::to_path(path)); }
    ProjectFolder(const ProjectFolder&) = delete;
    ProjectFolder& operator=(const ProjectFolder&) = delete;
    ~ProjectFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(augur::to_path(path), ignored);
    }
    void write(const std::string& name, const std::string& text) const {
        const std::filesystem::path file = augur::to_path(path + "/" + name);
        std::filesystem::create_directories(file.parent_path());
        LAPILLI_CHECK(static_cast<bool>(augur::write_text(augur::from_path(file), text)));
    }
    [[nodiscard]] std::string read(const std::string& name) const {
        return augur::read_text(path + "/" + name).value();
    }
};
