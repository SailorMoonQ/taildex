// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// scratch_dir.h - a directory of a test's own, removed when the test ends.
//
// A test that touches the filesystem makes one of these first and writes
// nowhere else.
//
#include <stdlib.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace taildex::testing {

class ScratchDir {
 public:
    ScratchDir() {
        std::string pattern = (std::filesystem::temp_directory_path() / "taildex-test-XXXXXX").string();
        if (::mkdtemp(pattern.data()) == nullptr) throw std::runtime_error("mkdtemp failed");

        path_ = pattern;
    }

    ~ScratchDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;

    // The path of `name` inside the directory.
    [[nodiscard]] std::string PathOf(std::string_view name) const { return (path_ / name).string(); }

    // Make or overwrite `name` with `bytes`.
    void Write(std::string_view name, std::string_view bytes) const {
        std::ofstream file(path_ / name, std::ios::binary | std::ios::trunc);
        file << bytes;
    }

    // Add `bytes` to the end of `name`.
    void Append(std::string_view name, std::string_view bytes) const {
        std::ofstream file(path_ / name, std::ios::binary | std::ios::app);
        file << bytes;
    }

 private:
    std::filesystem::path path_;
};

}  // namespace taildex::testing
