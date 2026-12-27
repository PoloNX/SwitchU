#pragma once
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Types.hpp>
#include <algorithm>

/// Small trophy built from primitives, so it follows the theme colors at any size.
inline const nxui::Color kTrophyGold{0.98f, 0.76f, 0.18f, 1.f};

inline void drawTrophy(nxui::Renderer& ren, const nxui::Rect& box, const nxui::Color& color) {
    const auto part = [&](float x, float y, float w, float h) {
        return nxui::Rect{box.x + box.width * x, box.y + box.height * y,
                          box.width * w, box.height * h};
    };
    // Handles behind the cup, then cup, stem and base.
    ren.drawRoundedRectOutline(part(0.06f, 0.16f, 0.88f, 0.34f), color,
                               box.width * 0.17f, std::max(1.f, box.width * 0.08f));
    ren.drawRoundedRect(part(0.24f, 0.08f, 0.52f, 0.54f), color, box.width * 0.20f);
    ren.drawRect(part(0.24f, 0.08f, 0.52f, 0.24f), color);
    ren.drawRect(part(0.44f, 0.60f, 0.12f, 0.20f), color);
    ren.drawRoundedRect(part(0.27f, 0.78f, 0.46f, 0.14f), color, box.width * 0.05f);
}

/// Postage stamp in the same style: a frame with perforated edges and a dot inside.
inline void drawStamp(nxui::Renderer& ren, const nxui::Rect& box, const nxui::Color& color) {
    const auto part = [&](float x, float y, float w, float h) {
        return nxui::Rect{box.x + box.width * x, box.y + box.height * y,
                          box.width * w, box.height * h};
    };
    ren.drawRoundedRectOutline(part(0.14f, 0.12f, 0.72f, 0.76f), color,
                               box.width * 0.04f, std::max(1.f, box.width * 0.10f));
    for (int i = 0; i < 4; ++i) {
        const float step = 0.17f + 0.19f * static_cast<float>(i);
        ren.drawRect(part(step, 0.04f, 0.09f, 0.10f), color);
        ren.drawRect(part(step, 0.86f, 0.09f, 0.10f), color);
        ren.drawRect(part(0.06f, step - 0.01f, 0.10f, 0.09f), color);
        ren.drawRect(part(0.84f, step - 0.01f, 0.10f, 0.09f), color);
    }
    ren.drawRoundedRect(part(0.35f, 0.35f, 0.30f, 0.30f), color, box.width * 0.15f);
}
