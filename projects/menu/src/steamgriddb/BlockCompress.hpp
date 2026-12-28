#pragma once

#include <cstdint>
#include <vector>

namespace steamgriddb::artwork {

enum class BlockFormat : std::uint8_t {
    None = 0,
    Bc1 = 1,
    Bc7 = 2,
};

struct CompressedImage {
    BlockFormat format = BlockFormat::None;
    int width = 0;   // logical pixels
    int height = 0;
    int gpuWidth = 0;  // padded to 4
    int gpuHeight = 0;
    std::vector<std::uint8_t> blocks;
};

bool rgbaHasTransparency(const std::uint8_t* rgba, int width, int height);

// Soak quality pass: HOME faces use BC7 mode 6 (4x vs RGBA).
// BC1 remains in the encoder for a later opaque/quality tradeoff.
CompressedImage compressRgba(const std::uint8_t* rgba, int width, int height);

} // namespace steamgriddb::artwork
