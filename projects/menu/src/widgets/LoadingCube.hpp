#pragma once

#include <nxui/core/Types.hpp>

namespace nxui {
class Renderer;
}

namespace switchu::ui {

// Shared GameCube-ish tumble used by Theme Shop catalog + Settings tab load.
void drawLoadingCube(nxui::Renderer& ren,
                     const nxui::Vec2& center,
                     float size,
                     float time,
                     const nxui::Color& color,
                     float opacity);

} // namespace switchu::ui
