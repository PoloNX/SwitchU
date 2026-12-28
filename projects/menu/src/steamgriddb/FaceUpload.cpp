#include "FaceUpload.hpp"

#include "ArtworkCache.hpp"
#include "core/DebugLog.hpp"

#include <nxui/core/ImageDecode.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace steamgriddb::artwork {
namespace {

nxui::Texture::BlockFormat toTextureFormat(BlockFormat format) {
    return format == BlockFormat::Bc1
        ? nxui::Texture::BlockFormat::Bc1
        : nxui::Texture::BlockFormat::Bc7;
}

} // namespace

bool uploadCompressedFace(nxui::Texture& texture, nxui::GpuDevice& gpu,
                          nxui::Renderer& ren, const CompressedImage& compressed) {
    if (compressed.blocks.empty() || compressed.gpuWidth <= 0 || compressed.gpuHeight <= 0)
        return false;
    return texture.loadFromCompressed(
        gpu, ren, compressed.blocks.data(), compressed.blocks.size(),
        compressed.gpuWidth, compressed.gpuHeight, toTextureFormat(compressed.format));
}

bool uploadFacePreferCompressed(nxui::Texture& texture, nxui::GpuDevice& gpu,
                                nxui::Renderer& ren, const std::uint8_t* rgba,
                                int w, int h, const CompressedImage& compressed,
                                const char* kind, std::uint64_t id) {
    if (!compressed.blocks.empty()) {
        DebugLog::log("[face-bc] title=0x%016lX kind=%s format=%s %dx%d gpu=%dx%d rgba=%zu bc=%zu",
                      static_cast<unsigned long>(id),
                      kind ? kind : "face",
                      compressed.format == BlockFormat::Bc1 ? "bc1" : "bc7",
                      w, h, compressed.gpuWidth, compressed.gpuHeight,
                      static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u,
                      compressed.blocks.size());
        if (uploadCompressedFace(texture, gpu, ren, compressed))
            return true;
        DebugLog::log("[face-bc] compressed upload failed; falling back to RGBA");
    }
    if (!rgba || w <= 0 || h <= 0)
        return false;
    return texture.loadFromPixels(gpu, ren, rgba, w, h);
}

bool uploadRgbaBc7(nxui::Texture& texture, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                   const std::uint8_t* rgba, int w, int h,
                   const char* kind, std::uint64_t id) {
    if (!rgba || w <= 0 || h <= 0)
        return false;
    auto compressed = compressRgba(rgba, w, h);
    if (!compressed.blocks.empty()) {
        DebugLog::log("[face-bc] title=0x%016lX kind=%s format=%s %dx%d gpu=%dx%d rgba=%zu bc=%zu alpha=%d",
                      static_cast<unsigned long>(id),
                      kind ? kind : "face",
                      compressed.format == BlockFormat::Bc1 ? "bc1" : "bc7",
                      w, h, compressed.gpuWidth, compressed.gpuHeight,
                      static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u,
                      compressed.blocks.size(),
                      rgbaHasTransparency(rgba, w, h) ? 1 : 0);
        if (uploadCompressedFace(texture, gpu, ren, compressed))
            return true;
        DebugLog::log("[face-bc] compressed upload failed; falling back to RGBA");
    }
    return texture.loadFromPixels(gpu, ren, rgba, w, h);
}

bool uploadFileBc7(nxui::Texture& texture, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                   const std::string& path, int maxSide,
                   const char* kind, std::uint64_t id) {
    std::error_code ec;
    const auto sourceSize = std::filesystem::file_size(path, ec);
    // SteamGridDB art keeps a sibling sidecar so artwork changes clear it.
    // Wallpapers and widget images go to the shared cache folder instead of
    // writing next to theme packages or user screenshots.
    const std::string sizeSuffix = "." + std::to_string(maxSide) + ".bc7-cache";
    std::string cachePath;
    if (path.rfind("sdmc:/config/SwitchU/steamgriddb/", 0) == 0) {
        cachePath = path + sizeSuffix;
    } else {
        std::uint64_t key = 14695981039346656037ull;
        for (const char c : path) {
            key ^= static_cast<std::uint8_t>(c);
            key *= 1099511628211ull;
        }
        char hex[17];
        std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(key));
        cachePath = std::string("sdmc:/config/SwitchU/icon_bc7/file-") + hex + sizeSuffix;
    }
    if (!ec && sourceSize > 0) {
        auto cached = loadCompressedFile(cachePath, sourceSize);
        if (!cached.blocks.empty()
            && uploadCompressedFace(texture, gpu, ren, cached))
            return true;
    }
    int w = 0;
    int h = 0;
    std::uint8_t* data = nxui::image::decodeFile(path.c_str(), maxSide, w, h);
    if (!data)
        return false;
    auto compressed = compressRgba(data, w, h);
    if (!compressed.blocks.empty() && !ec && sourceSize > 0)
        persistCompressedFile(cachePath, sourceSize, compressed);
    const bool ok = uploadFacePreferCompressed(
        texture, gpu, ren, data, w, h, compressed, kind, id);
    std::free(data);
    return ok;
}

bool uploadMemoryBc7(nxui::Texture& texture, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                     const std::uint8_t* data, std::size_t dataSize, int maxSide,
                     const char* kind, std::uint64_t id) {
    int w = 0;
    int h = 0;
    std::uint8_t* pixels = nxui::image::decodeMemory(data, dataSize, maxSide, w, h);
    if (!pixels)
        return false;
    const bool ok = uploadRgbaBc7(texture, gpu, ren, pixels, w, h, kind, id);
    std::free(pixels);
    return ok;
}

} // namespace steamgriddb::artwork
