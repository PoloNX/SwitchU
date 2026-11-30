#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>

namespace nxui::gif {

struct Info {
    int width = 0;
    int height = 0;
    int frameCount = 0;
};

// Parse GIF blocks only — no pixel decode. Rejects malformed input.
bool probe(const std::uint8_t* data, std::size_t size, Info& out);

// Stream frames via callback. Peak memory ≈ 3 full RGBA canvases.
// onFrame(rgba, w, h, delayMs, index) — return false to stop early.
bool decode(const std::uint8_t* data, std::size_t size,
            const std::function<bool(const std::uint8_t*, int, int, int, int)>& onFrame);

} // namespace nxui::gif
