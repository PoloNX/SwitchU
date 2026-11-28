#include "LoadingCube.hpp"

#include <nxui/core/Renderer.hpp>

#include <algorithm>
#include <cmath>

namespace switchu::ui {
namespace {

void drawLoadingCubePose(nxui::Renderer& ren,
                         const nxui::Vec2& center,
                         float size,
                         float yaw,
                         float pitch,
                         float roll,
                         const nxui::Color& color,
                         float opacity,
                         float lineScale) {
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float cr = std::cos(roll), sr = std::sin(roll);
    const float s = size * 0.40f;

    nxui::Vec2 projected[8];
    float depth[8];
    int nearest = 0;
    for (int i = 0; i < 8; ++i) {
        float x = (i & 1) ? 1.f : -1.f;
        float y = (i & 2) ? 1.f : -1.f;
        float z = (i & 4) ? 1.f : -1.f;
        float x0 = x * cr - y * sr;
        float y0 = x * sr + y * cr;
        float y1 = y0 * cp - z * sp;
        float z1 = y0 * sp + z * cp;
        float x2 = x0 * cy + z1 * sy;
        float z2 = -x0 * sy + z1 * cy;
        depth[i] = z2;
        if (z2 > depth[nearest])
            nearest = i;
        projected[i] = {
            center.x + (x2 - z2) * s * 0.72f,
            center.y + (y1 * 0.92f + (x2 + z2) * 0.38f) * s * 0.72f
        };
    }

    struct Edge { int a; int b; float z; };
    Edge edges[12] = {
        {0, 1, 0}, {1, 3, 0}, {3, 2, 0}, {2, 0, 0},
        {4, 5, 0}, {5, 7, 0}, {7, 6, 0}, {6, 4, 0},
        {0, 4, 0}, {1, 5, 0}, {2, 6, 0}, {3, 7, 0},
    };
    for (auto& e : edges)
        e.z = 0.5f * (depth[e.a] + depth[e.b]);
    std::sort(edges, edges + 12, [](const Edge& lhs, const Edge& rhs) {
        return lhs.z < rhs.z;
    });

    const float zMin = edges[0].z;
    const float zMax = edges[11].z;
    const float zSpan = std::max(0.001f, zMax - zMin);

    for (const auto& e : edges) {
        const nxui::Vec2& a = projected[e.a];
        const nxui::Vec2& b = projected[e.b];
        const float t = (e.z - zMin) / zSpan;
        const bool touchesNear = (e.a == nearest || e.b == nearest);
        const float edgeAlpha = (0.28f + 0.72f * t) * opacity * (touchesNear ? 1.f : 0.82f);
        const float thick = (touchesNear ? 2.85f : 2.2f) * lineScale;
        ren.drawLine(a, b, nxui::Color(0.f, 0.f, 0.f, 0.20f * edgeAlpha), thick + 1.6f);
        ren.drawLine(a, b, color.withAlpha(edgeAlpha), thick);
    }

    if (opacity > 0.15f) {
        ren.drawCircle(projected[nearest], 2.6f * lineScale,
                       color.withAlpha(0.55f * opacity), 12);
    }
}

} // namespace

void drawLoadingCube(nxui::Renderer& ren,
                     const nxui::Vec2& center,
                     float size,
                     float time,
                     const nxui::Color& color,
                     float opacity) {
    const float breathe = 0.5f + 0.5f * std::sin(time * 2.65f);
    const float eased = breathe * breathe * (3.f - 2.f * breathe);
    const float pulse = 0.78f + 0.42f * eased;

    const float yaw = time * 1.35f;
    const float pitch = 0.55f + time * 0.92f;
    const float roll = time * 0.62f;

    drawLoadingCubePose(ren, center, size * pulse * 0.96f,
                        yaw - 0.22f, pitch - 0.16f, roll - 0.12f,
                        color, opacity * 0.20f, 0.85f);
    drawLoadingCubePose(ren, center, size * pulse * 0.98f,
                        yaw - 0.10f, pitch - 0.07f, roll - 0.05f,
                        color, opacity * 0.38f, 0.92f);
    drawLoadingCubePose(ren, center, size * pulse,
                        yaw, pitch, roll,
                        color, opacity, 1.f);
}

} // namespace switchu::ui
