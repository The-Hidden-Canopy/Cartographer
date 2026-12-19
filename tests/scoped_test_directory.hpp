#pragma once

#include <filesystem>
#include <stdexcept>
#include <utility>

// Own only a directory created by this test, including on exception paths.
class ScopedTestDirectory final {
public:
    explicit ScopedTestDirectory(std::filesystem::path path) : path_(std::move(path)) {
        if (!std::filesystem::create_directories(path_)) {
            throw std::runtime_error("test temporary directory already exists");
        }
    }

    ScopedTestDirectory(const ScopedTestDirectory&) = delete;
    ScopedTestDirectory& operator=(const ScopedTestDirectory&) = delete;

    ~ScopedTestDirectory() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(path_, ignored);
        }
    }

    void cleanup() {
        std::filesystem::remove_all(path_);
        if (std::filesystem::exists(path_)) {
            throw std::runtime_error("test temporary directory could not be removed");
        }
        path_.clear();
    }

private:
    std::filesystem::path path_;
};
