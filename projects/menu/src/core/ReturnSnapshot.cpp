#include "ReturnSnapshot.hpp"

#include "core/ChunkedIo.hpp"
#include "core/DebugLog.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <zlib.h>

namespace switchu::return_snapshot {
namespace {

constexpr const char* kPath = "sdmc:/config/SwitchU/return_snapshot.bin";
constexpr std::uint32_t kMagic = 0x53525553; // "SURS"
constexpr std::uint32_t kVersion = 4;
constexpr std::size_t kMaxBytes = 8u * 1024u * 1024u;
constexpr std::size_t kMaxEntryBytes = 2u * 1024u * 1024u;
constexpr std::uint32_t kMaxEntries = 512;
constexpr std::size_t kWriteChunkBytes = 256u * 1024u;
constexpr int kWriteGapMs = 20;

struct FileHeader {
    std::uint32_t magic = kMagic;
    std::uint32_t version = kVersion;
    std::uint32_t count = 0;
    std::uint32_t reserved = 0;
};

struct EntryHeader {
    std::uint64_t stamp = 0;
    std::uint32_t keySize = 0;
    std::uint32_t dataSize = 0;
    std::uint32_t rawSize = 0; // Nonzero when the data is zlib-compressed.
    std::uint32_t reserved = 0;
};

struct Entry {
    std::uint64_t stamp = 0;
    std::shared_ptr<const Blob> data;
    // zlib form read from disk, reused when the snapshot is rewritten.
    std::shared_ptr<const Blob> packed;
};

struct DirListing {
    bool ok = false;
    std::unordered_map<std::string, std::uint64_t> files;
};

std::string lowerName(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return s;
}

struct State {
    std::mutex dirMutex;
    std::unordered_map<std::string, DirListing> dirs;
    std::mutex mutex;
    std::map<std::string, Entry> loaded;
    std::map<std::string, Entry> recorded;
    std::map<std::string, Entry> pending;
    std::size_t recordedBytes = 0;
    int hits = 0;
    bool invalidated = false;
    std::vector<std::string> diskKeys;
    bool diskKnown = false;
    std::uint32_t generation = 0;
};

State& state() {
    static State* s = new State();
    return *s;
}

std::atomic<bool> g_active{false};
std::atomic<bool> g_cancelSave{false};

void readFile(std::map<std::string, Entry>& out) {
    std::ifstream in(kPath, std::ios::binary | std::ios::ate);
    if (!in)
        return;
    const std::streamoff size = in.tellg();
    if (size < static_cast<std::streamoff>(sizeof(FileHeader))
        || size > static_cast<std::streamoff>(kMaxBytes + 1024 * 1024))
        return;
    in.seekg(0);
    FileHeader header;
    in.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!in || header.magic != kMagic || header.version != kVersion || header.count > kMaxEntries)
        return;
    Blob bytes(static_cast<std::size_t>(size) - sizeof(header));
    if (bytes.empty() || !switchu::io::readChunked(in, bytes.data(), bytes.size()))
        return;
    std::size_t offset = 0;
    std::size_t total = 0;
    std::map<std::string, Entry> parsed;
    for (std::uint32_t i = 0; i < header.count; ++i) {
        EntryHeader e;
        if (bytes.size() - offset < sizeof(e))
            return;
        std::memcpy(&e, bytes.data() + offset, sizeof(e));
        offset += sizeof(e);
        if (e.keySize == 0 || e.keySize > 1024 || e.dataSize == 0 || e.dataSize > kMaxEntryBytes
            || e.rawSize > kMaxEntryBytes
            || bytes.size() - offset < static_cast<std::size_t>(e.keySize) + e.dataSize)
            return;
        total += e.rawSize ? e.rawSize : e.dataSize;
        if (total > kMaxBytes)
            return;
        std::string key(reinterpret_cast<const char*>(bytes.data() + offset), e.keySize);
        offset += e.keySize;
        Entry entry;
        entry.stamp = e.stamp;
        if (e.rawSize) {
            auto raw = std::make_shared<Blob>(e.rawSize);
            uLongf rawSize = e.rawSize;
            if (uncompress(raw->data(), &rawSize, bytes.data() + offset, e.dataSize) != Z_OK
                || rawSize != e.rawSize)
                return;
            entry.data = std::move(raw);
            entry.packed = std::make_shared<const Blob>(bytes.begin() + offset,
                                                        bytes.begin() + offset + e.dataSize);
        } else {
            entry.data = std::make_shared<const Blob>(bytes.begin() + offset,
                                                      bytes.begin() + offset + e.dataSize);
        }
        offset += e.dataSize;
        parsed[std::move(key)] = std::move(entry);
    }
    out = std::move(parsed);
}

void record(State& s, const std::string& key, std::uint64_t stamp, std::shared_ptr<const Blob> data,
            std::shared_ptr<const Blob> packed = {}) {
    const std::size_t n = data->size();
    if (n == 0 || n > kMaxEntryBytes || key.empty() || key.size() > 1024)
        return;
    auto it = s.recorded.find(key);
    if (it != s.recorded.end()) {
        s.recordedBytes -= it->second.data->size();
        s.recorded.erase(it);
    }
    if (s.recorded.size() >= kMaxEntries || s.recordedBytes + n > kMaxBytes)
        return;
    s.recordedBytes += n;
    s.recorded[key] = Entry{stamp, std::move(data), std::move(packed)};
}

} // namespace

namespace {
std::map<std::string, Entry> g_prefetched;
}

void prefetch() {
    const auto started = std::chrono::steady_clock::now();
    readFile(g_prefetched);
    DebugLog::log("[return] snapshot prefetch %ldms",
                  static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - started).count()));
}

void begin() {
    std::size_t bytes = 0;
    for (const auto& [key, entry] : g_prefetched)
        bytes += entry.data->size();
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.loaded.swap(g_prefetched);
    g_prefetched.clear();
    s.diskKeys.clear();
    for (const auto& [key, entry] : s.loaded)
        s.diskKeys.push_back(key);
    s.diskKnown = true;
    s.recorded.clear();
    s.recordedBytes = 0;
    s.hits = 0;
    s.invalidated = false;
    g_active.store(true);
    DebugLog::log("[return] snapshot read entries=%zu kb=%zu", s.loaded.size(), bytes / 1024);
}
bool active() {
    return g_active.load(std::memory_order_relaxed);
}

bool get(const std::string& key, std::uint64_t stamp, Blob& out) {
    if (!active())
        return false;
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    auto it = s.loaded.find(key);
    if (it == s.loaded.end() || it->second.stamp != stamp)
        return false;
    out = *it->second.data;
    ++s.hits;
    record(s, key, stamp, it->second.data, it->second.packed);
    return true;
}

void put(const std::string& key, std::uint64_t stamp, const Blob& data) {
    if (!active())
        return;
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (g_active.load())
        record(s, key, stamp, std::make_shared<const Blob>(data));
}

void forgetDirs() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.dirMutex);
    s.dirs.clear();
}

bool finish() {
    forgetDirs();
    State& s = state();
    std::map<std::string, Entry> released, unused;
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!g_active.exchange(false))
        return false;
    // Background loads land in a slightly different order each return, so only
    // rewrite when something changed or several entries are new.
    bool changed = s.invalidated || s.loaded.empty();
    if (!changed) {
        int added = 0;
        std::size_t addedBytes = 0;
        for (const auto& [key, entry] : s.recorded) {
            auto it = s.loaded.find(key);
            if (it == s.loaded.end()) {
                ++added;
                addedBytes += entry.data->size();
            } else if (it->second.stamp != entry.stamp
                       || it->second.data->size() != entry.data->size()) {
                changed = true;
                break;
            }
        }
        if (added > 6 || addedBytes > 512u * 1024u || s.loaded.size() > s.recorded.size() + 12)
            changed = true;
    }
    DebugLog::log("[return] snapshot done hits=%d recorded=%zu kb=%zu rewrite=%d",
                  s.hits, s.recorded.size(), s.recordedBytes / 1024, changed ? 1 : 0);
    released.swap(s.loaded);
    if (changed && !s.recorded.empty())
        s.pending = std::move(s.recorded);
    unused.swap(s.recorded);
    s.recordedBytes = 0;
    return !s.pending.empty();
}

bool savePending() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return !s.pending.empty();
}

void cancelSave() {
    g_cancelSave.store(true);
    std::map<std::string, Entry> dropped;
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    dropped.swap(s.pending);
}

namespace {
// Write in large direct pieces and leave gaps so music and icon reads get through.
bool writePaced(const std::string& path, const Blob& bytes) {
#ifdef SWITCHU_MENU
    FsFileSystem* fs = nullptr;
    char translated[FS_MAX_PATH] = {};
    if (fsdevTranslatePath(path.c_str(), &fs, translated) != 0 || !fs)
        return false;
    fsFsDeleteFile(fs, translated);
    if (R_FAILED(fsFsCreateFile(fs, translated, static_cast<s64>(bytes.size()), 0)))
        return false;
    FsFile file;
    if (R_FAILED(fsFsOpenFile(fs, translated, FsOpenMode_Write, &file)))
        return false;
    bool ok = true;
    for (std::size_t offset = 0; offset < bytes.size(); offset += kWriteChunkBytes) {
        if (g_cancelSave.load()) {
            ok = false;
            break;
        }
        const std::size_t n = std::min(kWriteChunkBytes, bytes.size() - offset);
        if (R_FAILED(fsFileWrite(&file, static_cast<s64>(offset), bytes.data() + offset, n,
                                 FsWriteOption_None))) {
            ok = false;
            break;
        }
        if (offset + n < bytes.size())
            std::this_thread::sleep_for(std::chrono::milliseconds(kWriteGapMs));
    }
    fsFileClose(&file);
    return ok;
#else
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    switchu::io::writeChunked(out, bytes.data(), bytes.size());
    out.close();
    return static_cast<bool>(out);
#endif
}
} // namespace

void save() {
    State& s = state();
    std::map<std::string, Entry> entries;
    std::uint32_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        entries.swap(s.pending);
        generation = s.generation;
        if (!entries.empty()) {
            s.diskKeys.clear();
            for (const auto& [key, entry] : entries)
                s.diskKeys.push_back(key);
        }
    }
    if (entries.empty())
        return;
    const auto started = std::chrono::steady_clock::now();
    Blob bytes;
    std::size_t bound = sizeof(FileHeader);
    for (const auto& [key, entry] : entries)
        bound += sizeof(EntryHeader) + key.size() + (entry.packed ? entry.packed->size() : entry.data->size());
    bytes.reserve(bound);
    auto append = [&](const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        bytes.insert(bytes.end(), b, b + n);
    };
    FileHeader header;
    header.count = static_cast<std::uint32_t>(entries.size());
    append(&header, sizeof(header));
    Blob packed;
    for (const auto& [key, entry] : entries) {
        if (g_cancelSave.load())
            return;
        const Blob& raw = *entry.data;
        EntryHeader e;
        e.stamp = entry.stamp;
        e.keySize = static_cast<std::uint32_t>(key.size());
        e.dataSize = static_cast<std::uint32_t>(raw.size());
        const Blob* body = &raw;
        // GPU blocks barely shrink, so only compress raw pixels.
        const bool gpuBlocks = key.size() > 10 && key.compare(key.size() - 10, 10, ".bc7-cache") == 0;
        if (entry.packed) {
            e.rawSize = static_cast<std::uint32_t>(raw.size());
            e.dataSize = static_cast<std::uint32_t>(entry.packed->size());
            body = entry.packed.get();
        } else if (!gpuBlocks && raw.size() > 4096) {
            uLongf packedSize = compressBound(static_cast<uLong>(raw.size()));
            packed.resize(packedSize);
            if (compress2(packed.data(), &packedSize, raw.data(), static_cast<uLong>(raw.size()),
                          Z_BEST_SPEED) == Z_OK && packedSize < raw.size()) {
                packed.resize(packedSize);
                e.rawSize = static_cast<std::uint32_t>(raw.size());
                e.dataSize = static_cast<std::uint32_t>(packedSize);
                body = &packed;
            }
        }
        append(&e, sizeof(e));
        append(key.data(), key.size());
        append(body->data(), body->size());
    }
    entries.clear();

    const std::string tmp = std::string(kPath) + ".tmp";
    std::error_code ec;
    if (!writePaced(tmp, bytes)) {
        std::filesystem::remove(tmp, ec);
        return;
    }
    std::lock_guard<std::mutex> lock(s.mutex);
    if (generation != s.generation) {
        std::filesystem::remove(tmp, ec);
        return;
    }
    std::filesystem::remove(kPath, ec);
    ec.clear();
    std::filesystem::rename(tmp, kPath, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return;
    }
    DebugLog::log("[return] snapshot saved kb=%zu in %ldms", bytes.size() / 1024,
                  static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - started).count()));
}

void invalidate(const std::string& prefix) {
    forgetDirs();
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    bool hit = false;
    for (auto* map : {&s.loaded, &s.recorded, &s.pending}) {
        for (auto it = map->begin(); it != map->end();) {
            if (it->first.compare(0, prefix.size(), prefix) == 0) {
                if (map == &s.recorded)
                    s.recordedBytes -= it->second.data->size();
                it = map->erase(it);
                hit = true;
            } else {
                ++it;
            }
        }
    }
    if (hit)
        s.invalidated = true;
    const bool onDisk = !s.diskKnown || std::any_of(s.diskKeys.begin(), s.diskKeys.end(),
        [&](const std::string& key) { return key.compare(0, prefix.size(), prefix) == 0; });
    if (onDisk) {
        std::error_code ec;
        std::filesystem::remove(kPath, ec);
        ++s.generation;
        s.diskKeys.clear();
        s.diskKnown = true;
        s.invalidated = true;
    }
}

void invalidateKnown(const std::string& prefix) {
    {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.diskKnown)
            return;
    }
    invalidate(prefix);
}

namespace {
struct RgbaHeader {
    std::int32_t w = 0;
    std::int32_t h = 0;
    std::uint32_t flags = 0;
    float value = 0.f;
    std::uint32_t extraSize = 0;
};
} // namespace

#ifdef SWITCHU_MENU
namespace {
// Caller holds s.dirMutex.
const DirListing* listDir(State& s, const std::string& dir) {
    if (dir.compare(0, 6, "sdmc:/") != 0 || dir.size() >= FS_MAX_PATH)
        return nullptr;
    auto it = s.dirs.find(dir);
    if (it == s.dirs.end()) {
        DirListing listing;
        FsFileSystem* fs = nullptr;
        char translated[FS_MAX_PATH] = {};
        FsDir handle;
        if (fsdevTranslatePath(dir.c_str(), &fs, translated) == 0 && fs) {
            const Result rc = fsFsOpenDirectory(fs, translated, FsDirOpenMode_ReadFiles, &handle);
            if (R_SUCCEEDED(rc)) {
                std::vector<FsDirectoryEntry> buf(32);
                listing.ok = true;
                for (;;) {
                    s64 count = 0;
                    if (R_FAILED(fsDirRead(&handle, &count, buf.size(), buf.data()))) {
                        listing.ok = false;
                        break;
                    }
                    if (count <= 0)
                        break;
                    for (s64 i = 0; i < count; ++i)
                        listing.files[lowerName(buf[i].name)] = static_cast<std::uint64_t>(buf[i].file_size);
                }
                fsDirClose(&handle);
            } else if (R_VALUE(rc) == 0x202) { // Path not found.
                listing.ok = true;
            }
        }
        it = s.dirs.emplace(dir, std::move(listing)).first;
    }
    return it->second.ok ? &it->second : nullptr;
}
} // namespace
#endif

std::uint64_t dirStamp(const std::string& dir) {
#ifdef SWITCHU_MENU
    if (!active())
        return 0;
    State& s = state();
    std::lock_guard<std::mutex> lock(s.dirMutex);
    const DirListing* listing = listDir(s, dir);
    if (!listing)
        return 0;
    std::uint64_t total = 0x9E3779B97F4A7C15ull;
    for (const auto& [name, size] : listing->files) {
        if (name.size() > 6 && name.compare(name.size() - 6, 6, "-cache") == 0)
            continue;
        if (name.size() > 4 && name.compare(name.size() - 4, 4, ".tmp") == 0)
            continue;
        std::uint64_t h = 1469598103934665603ull;
        for (char c : name)
            h = (h ^ static_cast<std::uint8_t>(c)) * 1099511628211ull;
        h = (h ^ size) * 1099511628211ull;
        total += h;
    }
    return total ? total : 1;
#else
    (void)dir;
    return 0;
#endif
}

std::uint64_t fileStamp(const std::string& path) {
#ifdef SWITCHU_MENU
    const auto slash = path.rfind('/');
    if (active() && slash != std::string::npos) {
        State& s = state();
        std::lock_guard<std::mutex> lock(s.dirMutex);
        if (const DirListing* listing = listDir(s, path.substr(0, slash))) {
            auto f = listing->files.find(lowerName(path.substr(slash + 1)));
            return f == listing->files.end() ? 0 : f->second;
        }
    }
#endif
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    return ec ? 0 : static_cast<std::uint64_t>(size);
}

bool getRgba(const std::string& key, std::uint64_t stamp, Rgba& out) {
    Blob blob;
    if (stamp == 0 || !get(key, stamp, blob) || blob.size() < sizeof(RgbaHeader))
        return false;
    RgbaHeader h;
    std::memcpy(&h, blob.data(), sizeof(h));
    if (h.w <= 0 || h.h <= 0 || h.w > 2048 || h.h > 2048)
        return false;
    const std::size_t pixelBytes = static_cast<std::size_t>(h.w) * h.h * 4u;
    if (blob.size() != sizeof(h) + pixelBytes + h.extraSize)
        return false;
    out.w = h.w;
    out.h = h.h;
    out.flags = h.flags;
    out.value = h.value;
    const auto start = blob.begin() + sizeof(h);
    out.pixels.assign(start, start + pixelBytes);
    out.extra.assign(start + pixelBytes, blob.end());
    return true;
}

void putRgba(const std::string& key, std::uint64_t stamp, const Rgba& in) {
    if (stamp == 0 || !active() || in.w <= 0 || in.h <= 0
        || in.pixels.size() != static_cast<std::size_t>(in.w) * in.h * 4u)
        return;
    RgbaHeader h;
    h.w = in.w;
    h.h = in.h;
    h.flags = in.flags;
    h.value = in.value;
    h.extraSize = static_cast<std::uint32_t>(in.extra.size());
    Blob blob(sizeof(h));
    std::memcpy(blob.data(), &h, sizeof(h));
    blob.insert(blob.end(), in.pixels.begin(), in.pixels.end());
    blob.insert(blob.end(), in.extra.begin(), in.extra.end());
    put(key, stamp, blob);
}

} // namespace switchu::return_snapshot
