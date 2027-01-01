#pragma once
#include <nxui/core/Types.hpp>
#include <nxui/core/DisplayOrientation.hpp>
#include <nxui/core/GpuDevice.hpp>
#ifdef NXUI_BACKEND_DEKO3D
#include <deko3d.hpp>
#endif
#include <cstdint>
#include <vector>
#include <string>

namespace nxui {

class Texture;
class Font;

struct Vertex2D {
    float x, y;         // Position
    float u, v;         // Texture coordinate
    float r, g, b, a;   // Color (premultiplied alpha)
    float sx, sy;       // Position relative to rounded-shape centre
    float hx, hy;       // Rounded-shape half extent
    float rad;          // Corner radius; zero disables the mask
    float thick;        // Stroke width; zero fills the shape
};
static_assert(sizeof(Vertex2D) == 56);

struct VsUniforms {
    float projection[16];   // Ortho matrix (top-left origin)
};

struct FsUniforms {
    int32_t useTexture;
    float   param1;
    float   param2;
    float   param3;
    float   extra[4 * 4 * 3];
};

// Shader program IDs
enum class ShaderProgram {
    Basic,
    Backdrop,
    BlurH,
    BlurV,
    Wave,
    LiquidGlass,
    Gradient,
    Count
};

struct LiquidGlassSettings {
    float refractionIntensity = 0.08f;
    float blurIntensity = 0.65f;
    float noiseIntensity = 0.0f;

    float glowIntensity = 0.22f;
    float saturation = 0.96f;
    float opacityMultiplier = 0.28f;
    float roughness = 0.015f;

    float animSpeed = 0.0f;
    float time = 0.0f;
    float powerFactor = 6.0f;
    float fPower = 1.0f;

    float refA = 0.7f;
    float refB = 2.3f;
    float refC = 5.2f;
    float refD = 6.9f;

    float glowWeight = 0.14f;
    float glowBias = -0.02f;
    float glowEdge0 = 0.12f;
    float glowEdge1 = -0.08f;

    Color tintBoost {1.f, 1.f, 1.f, 0.8f};
};

// Renderer
class Renderer {
public:
    explicit Renderer(GpuDevice& gpu);
    ~Renderer();

    /// Set the base directory for compiled shader (.dksh) files.
    /// Must be called BEFORE initialize(). Default: "romfs:/shaders/"
    static void setShaderBasePath(const std::string& path) { s_shaderBasePath = path; }
    static const std::string& shaderBasePath() { return s_shaderBasePath; }

    bool initialize();

    // Frame scope
    void beginFrame();
    void endFrame();

    // 2D drawing
    void drawRect(const Rect& r, const Color& c);
    void drawRectOutline(const Rect& r, const Color& c, float thickness = 1.f);
    void drawRoundedRect(const Rect& r, const Color& c, float radius);
    void drawRoundedRectOutline(const Rect& r, const Color& c, float radius, float thickness = 1.f);
    void drawFrostedInset(const Rect& r, const Color& tint, const Color& border,
                          const Color& highlight, float radius, float opacity = 1.f);
    void drawCircle(const Vec2& center, float radius, const Color& c, int segments = 32);
    void drawTriangle(const Vec2& p1, const Vec2& p2, const Vec2& p3, const Color& c);
    void drawLine(const Vec2& from, const Vec2& to, const Color& c, float thickness = 1.f);
    void drawGradientRect(const Rect& r, const Color& top, const Color& bottom);
    void drawTexture(const Texture* tex, const Rect& dest, const Color& tint = Color::white());
    void drawTextureSub(const Texture* tex, const Rect& src, const Rect& dest, const Color& tint = Color::white());
    /// Draw a FB-space capture so it covers the physical screen under the
    /// current layout projection (leave splash / folder backdrop). `scale`
    /// punches around the FB centre (1 = exact cover).
    void drawTextureFramebufferCover(const Texture* tex, const Color& tint = Color::white(),
                                     float scale = 1.f);
    void drawTextureRounded(const Texture* tex, const Rect& dest, float radius, const Color& tint = Color::white());
    void drawTextureSubRounded(const Texture* tex, const Rect& src, const Rect& dest,
                               float radius, const Color& tint = Color::white());
    /// Mix textured draws toward luma. 0 keeps color; 1 is fully gray.
    /// Flushes the current batch so later draws can restore color.
    void setTextureGrayscale(float amount);
    void drawText(const std::string& text, const Vec2& pos, Font* font, const Color& color, float scale = 1.f);

    /// GPU→CPU readback of the last presented framebuffer. See GpuDevice.
    bool downloadFramebufferRgba(std::vector<uint8_t>& outRgba,
                                 int& outW, int& outH,
                                 bool halfRes = true);

    // Post-processing
    void captureToOffscreen(bool reuseIfValid = false);
    void copyOffscreen(int srcTarget, int dstTarget);
    void drawOffscreen(int target, const Rect& dest, const Color& tint = Color::white());
    void drawOffscreenFramebufferCover(int target, const Color& tint = Color::white(),
                                       float scale = 1.f);
    void drawOffscreenRounded(int target, const Rect& dest, float radius,
                              const Color& tint = Color::white());
    void drawLiquidGlass(int target, const Rect& panelRect, float radius,
                         const Color& tint, float opacity = 1.f,
                         float shade = 0.f);
    void applyBlur(float radius = 1.0f, int passes = 2);
    void applyWave(float time, float amplitude, float frequency);

    // Switch shader program (flushes current batch)
    void useShader(ShaderProgram prog);

    // Push custom FS uniforms (flushes current batch)
    void pushFsUniforms(const FsUniforms& fs);

    // Scissor/clip stack
    void pushClipRect(const Rect& r);
    void popClipRect();

    // Screen dimensions (framebuffer)
    int width()  const { return m_gpu.width(); }
    int height() const { return m_gpu.height(); }

    // Flip-Grip portrait: draw in logical WxH; projection maps into the FB so
    // nwindow ROT_90/270 presents an upright tall UI. Landscape = identity.
    void setLayoutOrientation(DisplayOrientation orientation,
                              float logicalW = 0.f, float logicalH = 0.f);
    DisplayOrientation layoutOrientation() const { return m_layoutOrientation; }
    float layoutWidth() const {
        return m_layoutW > 0.f ? m_layoutW : static_cast<float>(m_gpu.width());
    }
    float layoutHeight() const {
        return m_layoutH > 0.f ? m_layoutH : static_cast<float>(m_gpu.height());
    }

    // Flush current batch
    void flush();

    LiquidGlassSettings& liquidGlassSettings() { return m_liquidGlassSettings; }
    const LiquidGlassSettings& liquidGlassSettings() const { return m_liquidGlassSettings; }
    void resetLiquidGlassSettings();
    void setLiquidGlassDebugRawBackdrop(bool enabled) { m_liquidGlassDebugRawBackdrop = enabled; }
    bool liquidGlassDebugRawBackdrop() const { return m_liquidGlassDebugRawBackdrop; }

    // Debug
    uint32_t vertexCount() const { return m_vtxCount; }
    void setBoxWireframeEnabled(bool enabled) { m_boxWireframeEnabled = enabled; }
    bool boxWireframeEnabled() const { return m_boxWireframeEnabled; }

    // Texture descriptor management
#ifdef NXUI_BACKEND_DEKO3D
    int registerTexture(const dk::ImageView& view);
    void updateTexture(int slot, const dk::ImageView& view);
    void releaseTextureSlot(int slot);
    void reclaimReleasedTextureSlotsAfterIdle();
#endif
    void bindTexture(int slot);
    void resetTextureSlots();

    GpuDevice& gpu() { return m_gpu; }

    // Offscreen descriptor slots
    int offscreenDescSlot(int target) const { return m_offDescSlot[target]; }

private:
    // Emit geometry helpers
    Vec2  m_shapeCentre {0.f, 0.f};
    Vec2  m_shapeHalf {0.f, 0.f};
    float m_shapeRadius = 0.f;
    float m_shapeThickness = 0.f;

    void beginShape(const Rect& dest, float radius, float thickness = 0.f);
    void endShape();
    void drawRoundedMasked(const Rect& dest, float radius, const Color& color,
                           const Rect& uv, float thickness = 0.f);
    void addVertex(float x, float y, float u, float v, const Color& c);
    void addQuad(float x0, float y0, float x1, float y1,
                 float u0, float v0, float u1, float v1, const Color& c);
    void addQuadGrad(float x0, float y0, float x1, float y1,
                     float u0, float v0, float u1, float v1,
                     const Color& cTop, const Color& cBot);

#ifdef NXUI_BACKEND_DEKO3D
    bool loadShaders();
    void setupSampler();
    void updateProjection();
    void bindRenderTarget(int offscreenIdx);
    void restoreRenderTarget();
#endif

    GpuDevice& m_gpu;

#ifdef NXUI_BACKEND_DEKO3D
    static constexpr int SHADER_COUNT = (int)ShaderProgram::Count;
    dk::Shader m_vertShaders[SHADER_COUNT];
    dk::Shader m_fragShaders[SHADER_COUNT];
    ShaderProgram m_curShader = ShaderProgram::Basic;
#endif

    // Batching state
    Vertex2D*  m_vtxBase   = nullptr;
    uint32_t   m_vtxCount  = 0;
    uint32_t   m_vtxBatchStart = 0;
    int        m_curTexSlot = -1;
    bool       m_texturing  = false;
    float      m_textureGrayscale = 0.f;

    // Clip stack
    std::vector<Rect> m_clipStack;

    // Texture descriptor tracking
    int m_nextDescSlot = 0;
    std::vector<int> m_freeDescSlots;
    struct DeferredDescSlot {
        int slot = -1;
        std::uint64_t reusableFrame = 0;
    };
    std::vector<DeferredDescSlot> m_deferredDescSlots;
    std::uint64_t m_frameSerial = 0;
    static constexpr int WHITE_TEX_SLOT = 0;

    // Offscreen target descriptor slots
    int m_offDescSlot[GpuDevice::NUM_OFFSCREEN] = {};

#ifdef NXUI_BACKEND_DEKO3D
    dk::Image          m_whiteImage;
    dk::UniqueMemBlock m_whiteMemBlock;

    // Track whether any image/sampler descriptor has been written
    // via CPU memcpy since the last GPU-side barrier.  When true,
    // flush() inserts barrier(DkBarrier_None, DkInvalidateFlags_Descriptors)
    // before the next draw call so the GPU re-reads from memory.
    bool m_descDirty = false;
#endif

#ifdef NXUI_BACKEND_SDL2
    // SDL2 backend: textures tracked by slot for binding
    std::vector<SDL_Texture*> m_texSlots;
    SDL_Texture* m_boundTex = nullptr;

    // Vertex buffer (CPU-side for SDL2)
    std::vector<Vertex2D> m_vtxBuf;
#endif

    bool m_boxWireframeEnabled = false;
    bool m_liquidGlassDebugRawBackdrop = false;
    bool m_reusableOffscreenCaptureValid = false;
    LiquidGlassSettings m_liquidGlassSettings;

    DisplayOrientation m_layoutOrientation = DisplayOrientation::Landscape0;
    float m_layoutW = 0.f;
    float m_layoutH = 0.f;
    Rect layoutClipToFramebuffer(const Rect& logical) const;

    static inline std::string s_shaderBasePath = "romfs:/shaders/";
};

} // namespace nxui
