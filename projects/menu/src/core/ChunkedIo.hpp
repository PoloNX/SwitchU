#pragma once

#include <algorithm>
#include <cstddef>
#include <istream>
#include <ostream>

// Chunked SD transfers keep any one worker from holding a session for the
// whole length of a multi-megabyte file. The menu opens 3 fs sessions
// (__nx_fs_num_sessions in main.cpp, matching the libnx default); chunks
// still help when all three are busy.
namespace switchu::io {

constexpr std::size_t kChunkBytes = 128 * 1024;

inline bool writeChunked(std::ostream& out, const void* data, std::size_t size) {
    const char* p = static_cast<const char*>(data);
    while (size > 0 && out) {
        const std::size_t n = std::min(size, kChunkBytes);
        out.write(p, static_cast<std::streamsize>(n));
        p += n;
        size -= n;
    }
    return static_cast<bool>(out);
}

inline bool readChunked(std::istream& in, void* data, std::size_t size) {
    char* p = static_cast<char*>(data);
    while (size > 0 && in) {
        const std::size_t n = std::min(size, kChunkBytes);
        in.read(p, static_cast<std::streamsize>(n));
        p += n;
        size -= n;
    }
    return static_cast<bool>(in);
}

} // namespace switchu::io
