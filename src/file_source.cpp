// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/file_source.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace taildex {
namespace {

// The most one Read() hands out, whatever it is asked for.
constexpr std::size_t kMaxReadBytes = 1024 * 1024;

// A buffer at least this large is given back when a whole round of reads
// asked for no more than a quarter of it.
constexpr std::size_t kBufferWorthReleasingBytes = 16 * 1024;
constexpr std::size_t kIdleFraction = 4;

constexpr std::string_view kNotARegularFile = "not a regular file";

std::string ErrnoText(int error) { return std::strerror(error); }

// A path with nothing under it, as opposed to one that cannot be looked at.
bool MeansNoFile(int error) { return error == ENOENT || error == ENOTDIR; }

SourceState Unreadable(std::uint64_t incarnation, std::string error) {
    SourceState state;
    state.condition = SourceCondition::kUnreadable;
    state.incarnation = incarnation;
    state.error = std::move(error);
    return state;
}

SourceState Absent(std::uint64_t incarnation) {
    SourceState state;
    state.incarnation = incarnation;
    return state;
}

}  // namespace

FileSource::FileSource(std::string path) : path_(std::move(path)) {}

FileSource::~FileSource() { Close(); }

SourceState FileSource::Stat() {
    struct stat named {};
    if (::stat(path_.c_str(), &named) != 0) {
        const int error = errno;
        Close();
        return MeansNoFile(error) ? Absent(incarnation_) : Unreadable(incarnation_, ErrnoText(error));
    }

    // Refused by what the path says it is, without opening it. Opening a
    // FIFO's read end lets a writer that was waiting for a reader through, and
    // closing it again breaks that writer's pipe; a look must not do that to
    // somebody else's FIFO.
    if (!S_ISREG(named.st_mode)) {
        Close();
        return Unreadable(incarnation_, std::string(kNotARegularFile));
    }

    ReleaseIdleBuffer();

    const bool same_file = fd_ >= 0 && named.st_dev == device_ && named.st_ino == inode_;
    if (!same_file) {
        const std::string why_not = Open();
        if (!why_not.empty()) return Unreadable(incarnation_, why_not);
        if (fd_ < 0) return Absent(incarnation_);
    }

    // The size is the open file's, not the path's: between the two calls the
    // path can come to name another file, and it is this one Read() reads.
    struct stat open_file {};
    if (::fstat(fd_, &open_file) != 0) return Unreadable(incarnation_, ErrnoText(errno));

    SourceState state;
    state.condition = SourceCondition::kReadable;
    state.size = static_cast<std::uint64_t>(open_file.st_size);
    state.incarnation = incarnation_;
    return state;
}

Chunk FileSource::Read(std::uint64_t offset, std::size_t max) {
    Chunk chunk;
    if (fd_ < 0) return chunk;

    const std::size_t want = std::min(max, kMaxReadBytes);
    largest_read_since_stat_ = std::max(largest_read_since_stat_, want);

    // A few bytes, as a reader asks for to see whether the stream is still
    // the one it knew, do not need the large buffer and do not make one.
    char* into = small_buffer_.data();
    if (want > small_buffer_.size()) {
        if (buffer_.size() < want) buffer_.resize(want);
        into = buffer_.data();
    }

    ssize_t got = 0;
    do {
        got = ::pread(fd_, into, want, static_cast<off_t>(offset));
    } while (got < 0 && errno == EINTR);

    if (got < 0) {
        chunk.error = ErrnoText(errno);
        return chunk;
    }

    chunk.bytes = std::string_view(into, static_cast<std::size_t>(got));
    return chunk;
}

// A stream is read in long reads once, when it is first indexed, and a little
// at a time ever after. The buffer the long reads needed is not kept for the
// short ones: with many streams open it would be most of what they cost.
void FileSource::ReleaseIdleBuffer() {
    const bool idle = largest_read_since_stat_ <= buffer_.size() / kIdleFraction;
    if (idle && buffer_.size() >= kBufferWorthReleasingBytes) std::string().swap(buffer_);

    largest_read_since_stat_ = 0;
}

void FileSource::Close() {
    if (fd_ < 0) return;

    ::close(fd_);
    fd_ = -1;
}

std::string FileSource::Open() {
    Close();

    // Stat() has seen a regular file under the path, and the path can name
    // something else by now. O_NONBLOCK so that a FIFO there is refused below
    // instead of waiting here for somebody to write to it.
    const int fd = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) {
        // Gone between the stat and the open: no file, which is not an error.
        return MeansNoFile(errno) ? std::string() : ErrnoText(errno);
    }

    struct stat opened {};
    if (::fstat(fd, &opened) != 0) {
        const std::string error = ErrnoText(errno);
        ::close(fd);
        return error;
    }
    if (!S_ISREG(opened.st_mode)) {
        ::close(fd);
        return std::string(kNotARegularFile);
    }

    fd_ = fd;
    device_ = opened.st_dev;
    inode_ = opened.st_ino;
    ++incarnation_;
    return {};
}

}  // namespace taildex
