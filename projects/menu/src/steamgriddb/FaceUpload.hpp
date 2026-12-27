#pragma once

#include "BlockCompress.hpp"

#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

namespace steamgriddb::artwork {

bool uploadCompressedFace(nxui::Texture& texture, nxui::GpuDevice& gpu,
                          nxui::Renderer& ren, const CompressedImage& compressed);

bool uploadFacePreferCompressed(nxui::Texture& texture, nxui::GpuDevice& gpu,
                                nxui::Renderer& ren, const std::uint8_t* rgba,
                                int w, int h, const CompressedImage& compressed,
                                const char* kind, std::uint64_t id = 0);

// Compress RGBA to BC7, upload, and fall back to uncompressed pixels if needed.
bool uploadRgbaBc7(nxui::Texture& texture, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                   const std::uint8_t* rgba, int w, int h,
                   const char* kind, std::uint64_t id = 0);

bool uploadFileBc7(nxui::Texture& texture, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                   const std::string& path, int maxSide,
                   const char* kind, std::uint64_t id = 0);

bool uploadMemoryBc7(nxui::Texture& texture, nxui::GpuDevice& gpu, nxui::Renderer& ren,
                     const std::uint8_t* data, std::size_t dataSize, int maxSide,
                     const char* kind, std::uint64_t id = 0);

} // namespace steamgriddb::artwork
