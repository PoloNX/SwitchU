#include "FaceUpload.hpp"

#include "core/DebugLog.hpp"

#include <nxui/core/ImageDecode.hpp>

#include <cstdlib>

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
    int w = 0;
    int h = 0;
    std::uint8_t* data = nxui::image::decodeFile(path.c_str(), maxSide, w, h);
    if (!data)
        return false;
    const bool ok = uploadRgbaBc7(texture, gpu, ren, data, w, h, kind, id);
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
