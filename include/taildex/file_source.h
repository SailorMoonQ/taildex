// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// file_source.h - a log file on disk, by path.
//
// The stream is whatever file the path names NOW. A log is rotated by renaming
// it away and making a new file under the old name; a descriptor held on the
// old file would go on reading a file nobody writes to any more. So every
// Stat() asks the path which file it is, and a different one is a new
// incarnation.
//
// Only a regular file is a log. A directory, a FIFO or a device under the
// path is unreadable, and is never opened to find that out.
//
#include <sys/types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "taildex/source.h"

namespace taildex {

class FileSource final : public Source {
 public:
    // Nothing is opened here: a path with no file yet is an ordinary thing to
    // be given, and Stat() says absent until there is one.
    explicit FileSource(std::string path);
    ~FileSource() override;

    [[nodiscard]] SourceState Stat() override;
    [[nodiscard]] Chunk Read(std::uint64_t offset, std::size_t max) override;

 private:
    void Close();
    // Empty when `path_` is open afterwards, otherwise why it is not.
    [[nodiscard]] std::string Open();
    void ReleaseIdleBuffer();

    std::string path_;
    int fd_ = -1;
    // Which file `fd_` is, to tell when the path has come to name another.
    dev_t device_ = 0;
    ino_t inode_ = 0;
    std::uint64_t incarnation_ = 0;
    // What Read() hands out points into one of these. The large one is only
    // held while long reads are being made.
    std::array<char, 256> small_buffer_{};
    std::string buffer_;
    std::size_t largest_read_since_stat_ = 0;
};

}  // namespace taildex
