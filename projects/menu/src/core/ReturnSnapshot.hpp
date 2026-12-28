#pragma once

#include <cstdint>
#include <string>
#include <vector>

// One file holding the art HOME needed on its last return. The next return
// reads it in a single pass and serves those entries from RAM. Callers still
// validate each entry against its source, and a miss falls back to the
// normal load path.
namespace switchu::return_snapshot {

using Blob = std::vector<std::uint8_t>;

// Read the snapshot ahead of time on a worker.
void prefetch();
// Adopt the finished prefetch and start recording what this return uses.
void begin();
bool active();

bool get(const std::string& key, std::uint64_t stamp, Blob& out);
void put(const std::string& key, std::uint64_t stamp, const Blob& data);

// Stop recording and release RAM. Returns true when the recorded set differs
// from the one on disk; save() then writes it.
bool finish();
// True while finish() has left a rewrite waiting for save().
bool savePending();
void save();
// Abandon a waiting or running save, e.g. when the menu is exiting.
void cancelSave();
// Drop entries whose key starts with prefix and discard the file on disk.
void invalidate(const std::string& prefix);
// Same as invalidate, but only when this session has read or written the snapshot.
void invalidateKnown(const std::string& prefix);

// Decoded RGBA for a UI image file, stamped with the file size.
struct Rgba {
    int w = 0;
    int h = 0;
    std::uint32_t flags = 0;
    float value = 0.f;
    Blob pixels;
    Blob extra;
};
void forgetDirs();
// File size from one listing per directory while active. 0 when missing.
std::uint64_t fileStamp(const std::string& path);
// Fingerprint of a directory's source files while active. 0 when unavailable.
std::uint64_t dirStamp(const std::string& dir);
bool getRgba(const std::string& key, std::uint64_t stamp, Rgba& out);
void putRgba(const std::string& key, std::uint64_t stamp, const Rgba& in);

} // namespace switchu::return_snapshot
