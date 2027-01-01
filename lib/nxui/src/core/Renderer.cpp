#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Font.hpp>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <fstream>

namespace nxui {

static void ortho(float* m, float w, float h) {
    std::memset(m, 0, 16 * sizeof(float));
    m[ 0] =  2.f / w;
    m[ 5] = -2.f / h;
    m[10] = -1.f;
    m[12] = -1.f;
    m[13] =  1.f;
    m[15] =  1.f;
}

// Logical portrait → FB NDC (nwindow identity). Lays 720x1280 into 1280x720
// with aspect preserved so Flip-Grip / head-tilt sees upright un-squashed UI.
// CW degrees (matches common Switch homebrew): Rot90 → (fbW-ly, lx), Rot270 → (ly, fbH-lx).
static void orthoPortrait(float* m, float fbW, float fbH, bool rot270) {
    std::memset(m, 0, 16 * sizeof(float));
    m[10] = -1.f;
    m[15] =  1.f;
    if (!rot270) {
        // ndc_x = 2*ly/fbW - 1
        // ndc_y = 1 - 2*(fbH-lx)/fbH = 2*lx/fbH - 1
        m[ 4] =  2.f / fbW;
        m[12] = -1.f;
        m[ 1] =  2.f / fbH;
        m[13] = -1.f;
    } else {
        // ndc_x = 2*(fbW-ly)/fbW - 1 = 1 - 2*ly/fbW
        // ndc_y = 1 - 2*lx/fbH
        m[ 4] = -2.f / fbW;
        m[12] =  1.f;
        m[ 1] = -2.f / fbH;
        m[13] =  1.f;
    }
}

Renderer::Renderer(GpuDevice& gpu) : m_gpu(gpu) {
    m_clipStack.reserve(8);
    resetLiquidGlassSettings();
}
Renderer::~Renderer() {}

void Renderer::resetLiquidGlassSettings() {
    m_liquidGlassSettings = LiquidGlassSettings{};
}

bool Renderer::initialize() {
    std::printf("[Renderer] Loading shaders...\n");
    if (!loadShaders()) {
        std::printf("[Renderer] Shader initialization FAILED\n");
        return false;
    }
    std::printf("[Renderer] Setting up sampler...\n");
    setupSampler();

    std::printf("[Renderer] Creating 1x1 white texture...\n");
    {
        dk::ImageLayout layout;
        dk::ImageLayoutMaker{m_gpu.device()}
            .setFlags(0)
            .setFormat(DkImageFormat_RGBA8_Unorm)
            .setDimensions(1, 1)
            .initialize(layout);

        m_whiteMemBlock = m_gpu.allocImageMemory(layout.getSize());
        if (!m_whiteMemBlock) {
            std::printf("[Renderer] FAILED to allocate memory for white texture\n");
            return false;
        }
        m_whiteImage.initialize(layout, m_whiteMemBlock, 0);

        uint32_t white = 0xFFFFFFFF;
        m_gpu.uploadTexture(m_whiteImage, &white, 4, 1, 1);

        dk::ImageView view{m_whiteImage};
        int slot = registerTexture(view);
        std::printf("[Renderer] White texture registered at slot %d\n", slot);
    }

    if (m_gpu.offscreenReady()) {
        for (int i = 0; i < GpuDevice::NUM_OFFSCREEN; ++i) {
            dk::ImageView view{m_gpu.offscreenImage(i)};
            m_offDescSlot[i] = registerTexture(view);
            std::printf("[Renderer] Offscreen %d registered at slot %d\n", i, m_offDescSlot[i]);
        }
    }

    std::printf("[Renderer] Init complete\n");
    return true;
}

bool Renderer::loadShaders() {
    auto loadDksh = [&](dk::Shader& out, const std::string& path) {
        auto tryLoad = [&](const std::string& candidatePath) {
            std::printf("[Renderer] Loading shader: %s\n", candidatePath.c_str());
            std::ifstream f(candidatePath, std::ios::binary | std::ios::ate);
            if (!f.is_open()) {
                std::printf("[Renderer] FAILED to open shader: %s\n", candidatePath.c_str());
                return false;
            }
            const std::streamoff sz = f.tellg();
            f.seekg(0, std::ios::beg);

            if (sz <= 0) {
                std::printf("[Renderer] Invalid shader size for %s\n", candidatePath.c_str());
                return false;
            }

            uint32_t off = m_gpu.codePool().alloc(static_cast<uint32_t>(sz), DK_SHADER_CODE_ALIGNMENT);
            if (off == UINT32_MAX) {
                std::printf("[Renderer] Code pool alloc FAILED for %lld bytes\n", static_cast<long long>(sz));
                return false;
            }

            void* dst = m_gpu.codePool().cpuAddr(off);
            if (!f.read(static_cast<char*>(dst), static_cast<std::streamsize>(sz))) {
                std::printf("[Renderer] Short shader read for %s\n", candidatePath.c_str());
                return false;
            }

            dk::ShaderMaker{m_gpu.codePool().block, off}.initialize(out);
            return true;
        };

        if (tryLoad(path))
            return true;

        static constexpr const char* kRomfsShaderBase = "romfs:/shaders/";
        if (path.rfind(kRomfsShaderBase, 0) == 0)
            return false;

        std::string fileName = path;
        std::size_t slash = fileName.find_last_of('/');
        if (slash != std::string::npos)
            fileName = fileName.substr(slash + 1);

        std::string fallbackPath = std::string(kRomfsShaderBase) + fileName;
        std::printf("[Renderer] Retrying shader from fallback path: %s\n", fallbackPath.c_str());
        return tryLoad(fallbackPath);
    };

    bool ok = true;

    ok = loadDksh(m_vertShaders[(int)ShaderProgram::Basic], s_shaderBasePath + "basic_vsh.dksh") && ok;
    ok = loadDksh(m_fragShaders[(int)ShaderProgram::Basic], s_shaderBasePath + "basic_fsh.dksh") && ok;

    ok = loadDksh(m_vertShaders[(int)ShaderProgram::Backdrop], s_shaderBasePath + "basic_vsh.dksh") && ok;
    ok = loadDksh(m_fragShaders[(int)ShaderProgram::Backdrop], s_shaderBasePath + "backdrop_fsh.dksh") && ok;

    ok = loadDksh(m_vertShaders[(int)ShaderProgram::BlurH], s_shaderBasePath + "blur_pass_vsh.dksh") && ok;
    ok = loadDksh(m_fragShaders[(int)ShaderProgram::BlurH], s_shaderBasePath + "blur_h_fsh.dksh") && ok;

    ok = loadDksh(m_vertShaders[(int)ShaderProgram::BlurV], s_shaderBasePath + "blur_pass_vsh.dksh") && ok;
    ok = loadDksh(m_fragShaders[(int)ShaderProgram::BlurV], s_shaderBasePath + "blur_v_fsh.dksh") && ok;

    ok = loadDksh(m_vertShaders[(int)ShaderProgram::Wave], s_shaderBasePath + "pass_vsh.dksh") && ok;
    ok = loadDksh(m_fragShaders[(int)ShaderProgram::Wave], s_shaderBasePath + "wave_fsh.dksh") && ok;

    ok = loadDksh(m_vertShaders[(int)ShaderProgram::LiquidGlass], s_shaderBasePath + "pass_vsh.dksh") && ok;
    ok = loadDksh(m_fragShaders[(int)ShaderProgram::LiquidGlass], s_shaderBasePath + "liquid_glass_fsh.dksh") && ok;

    ok = loadDksh(m_vertShaders[(int)ShaderProgram::Gradient], s_shaderBasePath + "basic_vsh.dksh") && ok;
    ok = loadDksh(m_fragShaders[(int)ShaderProgram::Gradient], s_shaderBasePath + "gradient_fsh.dksh") && ok;

    return ok;
}

void Renderer::setupSampler() {
    dk::SamplerDescriptor samDesc;
    samDesc.initialize(
        dk::Sampler{}
            .setFilter(DkFilter_Linear, DkFilter_Linear)
            .setWrapMode(DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge, DkWrapMode_ClampToEdge)
    );
    std::memcpy(m_gpu.samDescCpuAddr(), &samDesc, sizeof(samDesc));
}

int Renderer::registerTexture(const dk::ImageView& view) {
    int slot = -1;
    if (!m_freeDescSlots.empty()) {
        slot = m_freeDescSlots.back();
        m_freeDescSlots.pop_back();
    } else if (m_nextDescSlot < GpuDevice::MAX_TEXTURES) {
        slot = m_nextDescSlot++;
    }
    if (slot < 0) {
        std::fprintf(stderr, "[Renderer] texture descriptor overflow: slot=%d max=%d\n",
                     m_nextDescSlot, GpuDevice::MAX_TEXTURES);
        return -1;
    }
    dk::ImageDescriptor desc;
    desc.initialize(view);
    auto* base = static_cast<dk::ImageDescriptor*>(m_gpu.imgDescCpuAddr());
    base[slot] = desc;
    m_descDirty = true;   // GPU descriptor cache must be invalidated before next draw
    return slot;
}

void Renderer::releaseTextureSlot(int slot) {
    int firstDynamic = 1 + (m_gpu.offscreenReady() ? GpuDevice::NUM_OFFSCREEN : 0);
    if (slot < firstDynamic || slot >= GpuDevice::MAX_TEXTURES)
        return;
    // Descriptors may still be referenced by queued frames. Three swapchain
    // turns plus one guard frame keep reuse away from in-flight command lists.
    m_deferredDescSlots.push_back({slot, m_frameSerial + 4});
}

void Renderer::reclaimReleasedTextureSlotsAfterIdle() {
    for (const auto& released : m_deferredDescSlots)
        m_freeDescSlots.push_back(released.slot);
    m_deferredDescSlots.clear();
}

void Renderer::updateTexture(int slot, const dk::ImageView& view) {
    dk::ImageDescriptor desc;
    desc.initialize(view);
    auto* base = static_cast<dk::ImageDescriptor*>(m_gpu.imgDescCpuAddr());
    base[slot] = desc;
    m_descDirty = true;   // GPU descriptor cache must be invalidated before next draw
}

void Renderer::resetTextureSlots() {
    int firstFree = 1;
    if (m_gpu.offscreenReady())
        firstFree = 1 + GpuDevice::NUM_OFFSCREEN;
    m_nextDescSlot = firstFree;
    m_curTexSlot = -1;
    m_freeDescSlots.clear();
    m_deferredDescSlots.clear();

    if (m_gpu.offscreenReady()) {
        for (int i = 0; i < GpuDevice::NUM_OFFSCREEN; ++i) {
            dk::ImageView view{m_gpu.offscreenImage(i)};
            dk::ImageDescriptor d;
            d.initialize(view);
            auto* base = static_cast<dk::ImageDescriptor*>(m_gpu.imgDescCpuAddr());
            base[m_offDescSlot[i]] = d;
        }
    }
}

void Renderer::setTextureGrayscale(float amount) {
    amount = std::clamp(amount, 0.f, 1.f);
    if (amount == m_textureGrayscale)
        return;
    flush();
    m_textureGrayscale = amount;
}

void Renderer::bindTexture(int slot) {
    if (slot != m_curTexSlot) {
        bool newTexturing = (slot >= 0);
        if (newTexturing != m_texturing || slot != m_curTexSlot)
            flush();
        m_curTexSlot = slot;
        m_texturing = newTexturing;
    }
}

void Renderer::useShader(ShaderProgram prog) {
    if (prog == m_curShader) return;
    flush();
    m_curShader = prog;
    int idx = (int)prog;
    auto cmd = m_gpu.cmdBuf();
    cmd.bindShaders(DkStageFlag_GraphicsMask, {&m_vertShaders[idx], &m_fragShaders[idx]});
}

void Renderer::pushFsUniforms(const FsUniforms& fs) {
    flush();
    int slot = m_gpu.slot();
    auto cmd = m_gpu.cmdBuf();
    auto fsUboAddr = m_gpu.nextFsUboGpuAddr(slot);
    cmd.pushConstants(fsUboAddr, GpuDevice::FS_UBO_SIZE, 0, sizeof(fs), &fs);
    cmd.bindUniformBuffer(DkStage_Fragment, 1, fsUboAddr, GpuDevice::FS_UBO_SIZE);
}

void Renderer::beginFrame() {
    ++m_frameSerial;
    for (std::size_t i = 0; i < m_deferredDescSlots.size();) {
        if (m_deferredDescSlots[i].reusableFrame <= m_frameSerial) {
            m_freeDescSlots.push_back(m_deferredDescSlots[i].slot);
            m_deferredDescSlots[i] = m_deferredDescSlots.back();
            m_deferredDescSlots.pop_back();
        } else {
            ++i;
        }
    }
    int slot = m_gpu.slot();
    m_vtxBase  = static_cast<Vertex2D*>(m_gpu.vtxCpuAddr(slot));
    m_vtxCount = 0;
    m_vtxBatchStart = 0;
    m_curTexSlot = -1;
    m_texturing  = false;
    m_textureGrayscale = 0.f;
    m_curShader  = ShaderProgram::Basic;
    m_shapeRadius = 0.f;
    m_shapeThickness = 0.f;
    m_gpu.resetFsUboRing(slot);
    m_clipStack.clear();
    m_reusableOffscreenCaptureValid = false;

    auto cmd = m_gpu.cmdBuf();

    dk::ImageView colorTarget{m_gpu.fbImage(slot)};
    dk::ImageView dsTarget{m_gpu.dsImage()};
    cmd.bindRenderTargets(&colorTarget, &dsTarget);

    cmd.setViewports(0, DkViewport{0.f, 0.f,
        (float)m_gpu.width(), (float)m_gpu.height(), 0.f, 1.f});
    cmd.setScissors(0, DkScissor{0, 0, (uint32_t)m_gpu.width(), (uint32_t)m_gpu.height()});

    cmd.clearColor(0, DkColorMask_RGBA, 0.05f, 0.08f, 0.15f, 1.f);
    cmd.clearDepthStencil(false, 0.f, 0xFF, 0);

    int idx = (int)ShaderProgram::Basic;
    cmd.bindShaders(DkStageFlag_GraphicsMask, {&m_vertShaders[idx], &m_fragShaders[idx]});

    cmd.bindColorState(dk::ColorState{}.setBlendEnable(0, true));
    dk::BlendState blendState;
    blendState.setFactors(DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha,
                          DkBlendFactor_One, DkBlendFactor_InvSrcAlpha);
    DkBlendState rawBlendState = blendState;
    cmd.bindBlendStates(0, rawBlendState);

    cmd.bindDepthStencilState(dk::DepthStencilState{}.setDepthTestEnable(false));
    cmd.bindRasterizerState(dk::RasterizerState{}.setCullMode(DkFace_None));

    static const std::array<DkVtxAttribState, 6> attribs = {{
        DkVtxAttribState{0, 0, offsetof(Vertex2D, x), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        DkVtxAttribState{0, 0, offsetof(Vertex2D, u), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        DkVtxAttribState{0, 0, offsetof(Vertex2D, r), DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0},
        DkVtxAttribState{0, 0, offsetof(Vertex2D, sx), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        DkVtxAttribState{0, 0, offsetof(Vertex2D, hx), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        DkVtxAttribState{0, 0, offsetof(Vertex2D, rad), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
    }};
    static const DkVtxBufferState bufState = {sizeof(Vertex2D), 0};
    cmd.bindVtxAttribState(attribs);
    cmd.bindVtxBufferState(bufState);

    cmd.bindImageDescriptorSet(m_gpu.imgDescGpuAddr(), GpuDevice::MAX_TEXTURES);
    cmd.bindSamplerDescriptorSet(m_gpu.samDescGpuAddr(), GpuDevice::MAX_SAMPLERS);

    // Invalidate the GPU's descriptor cache so it re-reads all descriptors
    // that were updated via CPU memcpy since the last frame.
    cmd.barrier(DkBarrier_None, DkInvalidateFlags_Descriptors);
    m_descDirty = false;

    updateProjection();
}

void Renderer::endFrame() {
    flush();
}

void Renderer::setLayoutOrientation(DisplayOrientation orientation,
                                    float logicalW, float logicalH) {
    m_layoutOrientation = orientation;
    const bool portrait = orientation == DisplayOrientation::Rot90
        || orientation == DisplayOrientation::Rot270;
    if (portrait) {
        m_layoutW = logicalW > 0.f ? logicalW : static_cast<float>(m_gpu.height());
        m_layoutH = logicalH > 0.f ? logicalH : static_cast<float>(m_gpu.width());
    } else {
        m_layoutW = 0.f;
        m_layoutH = 0.f;
    }
}

Rect Renderer::layoutClipToFramebuffer(const Rect& logical) const {
    const float fbW = static_cast<float>(m_gpu.width());
    const float fbH = static_cast<float>(m_gpu.height());
    auto map = [&](float lx, float ly) -> Vec2 {
        switch (m_layoutOrientation) {
            case DisplayOrientation::Rot90:  return {fbW - ly, lx};
            case DisplayOrientation::Rot270: return {ly, fbH - lx};
            case DisplayOrientation::Rot180: return {fbW - lx, fbH - ly};
            case DisplayOrientation::Landscape0:
            default: return {lx, ly};
        }
    };
    if (m_layoutOrientation == DisplayOrientation::Landscape0)
        return logical;
    const Vec2 c0 = map(logical.x, logical.y);
    const Vec2 c1 = map(logical.x + logical.width, logical.y);
    const Vec2 c2 = map(logical.x, logical.y + logical.height);
    const Vec2 c3 = map(logical.x + logical.width, logical.y + logical.height);
    const float minX = std::min(std::min(c0.x, c1.x), std::min(c2.x, c3.x));
    const float maxX = std::max(std::max(c0.x, c1.x), std::max(c2.x, c3.x));
    const float minY = std::min(std::min(c0.y, c1.y), std::min(c2.y, c3.y));
    const float maxY = std::max(std::max(c0.y, c1.y), std::max(c2.y, c3.y));
    return {minX, minY, maxX - minX, maxY - minY};
}

void Renderer::updateProjection() {
    int slot = m_gpu.slot();
    auto* ubo = static_cast<uint8_t*>(m_gpu.vsUboCpuAddr(slot));
    VsUniforms vs;
    const float fbW = static_cast<float>(m_gpu.width());
    const float fbH = static_cast<float>(m_gpu.height());
    if (m_layoutOrientation == DisplayOrientation::Rot90)
        orthoPortrait(vs.projection, fbW, fbH, true);
    else if (m_layoutOrientation == DisplayOrientation::Rot270)
        orthoPortrait(vs.projection, fbW, fbH, false);
    else
        ortho(vs.projection, fbW, fbH);
    std::memcpy(ubo, &vs, sizeof(vs));

    auto cmd = m_gpu.cmdBuf();
    cmd.bindUniformBuffer(DkStage_Vertex, 0, m_gpu.vsUboGpuAddr(slot), GpuDevice::VS_UBO_SIZE);
}

void Renderer::flush() {
    uint32_t batchVerts = m_vtxCount - m_vtxBatchStart;
    if (batchVerts == 0) return;

    auto cmd = m_gpu.cmdBuf();
    int slot = m_gpu.slot();

    // If any image descriptor was written via CPU memcpy since the last
    // barrier, invalidate the GPU's descriptor cache NOW, before the
    // draw call that may reference the updated descriptor.
    if (m_descDirty) {
        cmd.barrier(DkBarrier_None, DkInvalidateFlags_Descriptors);
        m_descDirty = false;
    }

    if (m_curShader == ShaderProgram::Basic) {
        FsUniforms fs = {};
        fs.useTexture = m_texturing ? 1 : 0;
        fs.param1 = m_textureGrayscale;
        auto fsUboAddr = m_gpu.nextFsUboGpuAddr(slot);
        cmd.pushConstants(fsUboAddr, GpuDevice::FS_UBO_SIZE,
                          0, sizeof(int32_t) * 4, &fs);
        cmd.bindUniformBuffer(DkStage_Fragment, 1, fsUboAddr, GpuDevice::FS_UBO_SIZE);
    }

    int texSlot = (m_texturing && m_curTexSlot >= 0) ? m_curTexSlot : WHITE_TEX_SLOT;
    cmd.bindTextures(DkStage_Fragment, 0, dkMakeTextureHandle(texSlot, 0));

    DkGpuAddr vtxAddr = m_gpu.vtxGpuAddr(slot) + m_vtxBatchStart * sizeof(Vertex2D);
    cmd.bindVtxBuffer(0, vtxAddr, batchVerts * sizeof(Vertex2D));

    cmd.draw(DkPrimitive_Triangles, batchVerts, 1, 0, 0);

    m_vtxBatchStart = m_vtxCount;
}

// Render target switching

void Renderer::bindRenderTarget(int offscreenIdx) {
    flush();
    auto cmd = m_gpu.cmdBuf();
    dk::ImageView colorTarget{m_gpu.offscreenImage(offscreenIdx)};
    cmd.bindRenderTargets(&colorTarget);

    constexpr uint32_t offW = GpuDevice::FB_WIDTH / 2;
    constexpr uint32_t offH = GpuDevice::FB_HEIGHT / 2;
    cmd.setViewports(0, DkViewport{0.f, 0.f, (float)offW, (float)offH, 0.f, 1.f});
    cmd.setScissors(0, DkScissor{0, 0, offW, offH});

    int slot = m_gpu.slot();
    VsUniforms vs;
    ortho(vs.projection, (float)offW, (float)offH);
    auto* ubo = static_cast<uint8_t*>(m_gpu.vsUboCpuAddr(slot));
    std::memcpy(ubo, &vs, sizeof(vs));
    cmd.bindUniformBuffer(DkStage_Vertex, 0, m_gpu.vsUboGpuAddr(slot), GpuDevice::VS_UBO_SIZE);
}

void Renderer::restoreRenderTarget() {
    flush();
    auto cmd = m_gpu.cmdBuf();
    int slot = m_gpu.slot();
    dk::ImageView colorTarget{m_gpu.fbImage(slot)};
    dk::ImageView dsTarget{m_gpu.dsImage()};
    cmd.bindRenderTargets(&colorTarget, &dsTarget);

    cmd.setViewports(0, DkViewport{0.f, 0.f,
        (float)m_gpu.width(), (float)m_gpu.height(), 0.f, 1.f});
    if (m_clipStack.empty()) {
        cmd.setScissors(0, DkScissor{0, 0, (uint32_t)m_gpu.width(), (uint32_t)m_gpu.height()});
    } else {
        const Rect fb = layoutClipToFramebuffer(m_clipStack.back());
        cmd.setScissors(0, DkScissor{(uint32_t)std::max(0.f, fb.x), (uint32_t)std::max(0.f, fb.y),
                                     (uint32_t)std::max(0.f, fb.width), (uint32_t)std::max(0.f, fb.height)});
    }

    updateProjection();
}

void Renderer::captureToOffscreen(bool reuseIfValid) {
    if (reuseIfValid && m_reusableOffscreenCaptureValid) {
        return;
    }

    flush();
    auto cmd = m_gpu.cmdBuf();
    int slot = m_gpu.slot();

    // Ensure all current framebuffer writes are visible to the 2D blit engine
    // before we capture the scene behind the glass widget.
    cmd.barrier(DkBarrier_Full, DkInvalidateFlags_Image);

    dk::ImageView src{m_gpu.fbImage(slot)};
    dk::ImageView dst{m_gpu.offscreenImage(0)};
    DkImageRect srcRect{
        0,
        0,
        0,
        (uint32_t)m_gpu.width(),
        (uint32_t)m_gpu.height(),
        1,
    };
    DkImageRect dstRect{
        0,
        0,
        0,
        (uint32_t)m_gpu.width() / 2,
        (uint32_t)m_gpu.height() / 2,
        1,
    };
    cmd.blitImage(src, srcRect, dst, dstRect, 0);

    // Barrier: ensure the blit completes before subsequent reads of offscreen 0
    cmd.barrier(DkBarrier_Full, DkInvalidateFlags_Image);

    m_reusableOffscreenCaptureValid = reuseIfValid;
}

bool Renderer::downloadFramebufferRgba(std::vector<uint8_t>& outRgba,
                                       int& outW, int& outH,
                                       bool halfRes) {
    flush();
    return m_gpu.downloadFramebufferRgba(outRgba, outW, outH, halfRes);
}

void Renderer::copyOffscreen(int srcTarget, int dstTarget) {
    if (!m_gpu.offscreenReady()) return;
    if (srcTarget < 0 || srcTarget >= GpuDevice::NUM_OFFSCREEN) return;
    if (dstTarget < 0 || dstTarget >= GpuDevice::NUM_OFFSCREEN) return;
    if (srcTarget == dstTarget) return;

    flush();

    auto cmd = m_gpu.cmdBuf();
    cmd.barrier(DkBarrier_Full, DkInvalidateFlags_Image);

    dk::ImageView src{m_gpu.offscreenImage(srcTarget)};
    dk::ImageView dst{m_gpu.offscreenImage(dstTarget)};
    DkImageRect rect{
        0,
        0,
        0,
        (uint32_t)m_gpu.width() / 2,
        (uint32_t)m_gpu.height() / 2,
        1,
    };
    cmd.blitImage(src, rect, dst, rect, 0);
    cmd.barrier(DkBarrier_Full, DkInvalidateFlags_Image);
}

void Renderer::drawOffscreen(int target, const Rect& dest, const Color& tint) {
    useShader(ShaderProgram::Backdrop);
    bindTexture(m_offDescSlot[target]);
    addQuad(dest.x, dest.y, dest.right(), dest.bottom(), 0, 0, 1, 1, tint);
    flush();
    useShader(ShaderProgram::Basic);
}

void Renderer::drawOffscreenFramebufferCover(int target, const Color& tint, float scale) {
    if (target < 0 || target >= GpuDevice::NUM_OFFSCREEN) return;
    useShader(ShaderProgram::Backdrop);
    bindTexture(m_offDescSlot[target]);
    const float fbW = static_cast<float>(m_gpu.width());
    const float fbH = static_cast<float>(m_gpu.height());
    const float s = scale > 0.01f ? scale : 1.f;
    auto fbToLogical = [&](float fx, float fy) -> Vec2 {
        switch (m_layoutOrientation) {
            case DisplayOrientation::Rot90:  return {fy, fbW - fx};
            case DisplayOrientation::Rot270: return {fbH - fy, fx};
            case DisplayOrientation::Rot180: return {fbW - fx, fbH - fy};
            case DisplayOrientation::Landscape0:
            default: return {fx, fy};
        }
    };
    const Vec2 fbCorners[4] = {
        {0.f, 0.f}, {fbW, 0.f}, {fbW, fbH}, {0.f, fbH},
    };
    const float uvs[4][2] = {{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}};
    Vec2 logical[4];
    Vec2 center{0.f, 0.f};
    for (int i = 0; i < 4; ++i) {
        logical[i] = fbToLogical(fbCorners[i].x, fbCorners[i].y);
        center.x += logical[i].x * 0.25f;
        center.y += logical[i].y * 0.25f;
    }
    if (std::fabs(s - 1.f) > 0.0001f) {
        for (auto& p : logical) {
            p.x = center.x + (p.x - center.x) * s;
            p.y = center.y + (p.y - center.y) * s;
        }
    }
    addVertex(logical[0].x, logical[0].y, uvs[0][0], uvs[0][1], tint);
    addVertex(logical[1].x, logical[1].y, uvs[1][0], uvs[1][1], tint);
    addVertex(logical[2].x, logical[2].y, uvs[2][0], uvs[2][1], tint);
    addVertex(logical[0].x, logical[0].y, uvs[0][0], uvs[0][1], tint);
    addVertex(logical[2].x, logical[2].y, uvs[2][0], uvs[2][1], tint);
    addVertex(logical[3].x, logical[3].y, uvs[3][0], uvs[3][1], tint);
    flush();
    useShader(ShaderProgram::Basic);
}

void Renderer::drawOffscreenRounded(int target, const Rect& dest, float radius, const Color& tint) {
    if (target < 0 || target >= GpuDevice::NUM_OFFSCREEN) return;
    useShader(ShaderProgram::Backdrop);
    bindTexture(m_offDescSlot[target]);
    // Offscreen captures are FB-sized. In portrait, `dest` is logical — map to
    // the FB AABB before building UVs so we never sample v>1 (that glitched the
    // QS cover-FS frosted card / playlist on Flip-Grip).
    const float fbW = static_cast<float>(m_gpu.width());
    const float fbH = static_cast<float>(m_gpu.height());
    const Rect fbDest = (m_layoutOrientation == DisplayOrientation::Landscape0)
        ? dest : layoutClipToFramebuffer(dest);
    const Rect uv{fbDest.x / fbW, fbDest.y / fbH,
                  fbDest.width / fbW, fbDest.height / fbH};
    if (radius > 0.f) {
        drawRoundedMasked(dest,
                          std::min(radius, std::min(dest.width, dest.height) * 0.5f),
                          tint, uv);
    } else {
        addQuad(dest.x, dest.y, dest.right(), dest.bottom(),
                uv.x, uv.y, uv.right(), uv.bottom(), tint);
    }

    flush();
    useShader(ShaderProgram::Basic);
}

void Renderer::drawLiquidGlass(int target, const Rect& panelRect, float radius,
                               const Color& tint, float opacity, float shade) {
    if (opacity <= 0.01f || target < 0 || target >= GpuDevice::NUM_OFFSCREEN)
        return;
    if (!m_gpu.offscreenReady()) {
        drawFrostedInset(panelRect, tint, Color::white().withAlpha(0.18f),
                         Color::white().withAlpha(0.08f), radius, opacity);
        return;
    }

    useShader(ShaderProgram::LiquidGlass);
    const auto& glass = m_liquidGlassSettings;
    FsUniforms fs{};
    fs.useTexture = 1;
    fs.param1 = glass.refractionIntensity;
    fs.param2 = std::clamp(glass.blurIntensity, 0.f, 2.5f);
    fs.param3 = glass.noiseIntensity;
    fs.extra[0] = glass.glowIntensity;
    fs.extra[1] = glass.saturation;
    fs.extra[2] = glass.opacityMultiplier;
    fs.extra[3] = glass.roughness;
    fs.extra[4] = glass.animSpeed;
    fs.extra[5] = glass.time;
    fs.extra[6] = glass.powerFactor;
    fs.extra[7] = glass.fPower;
    fs.extra[8] = glass.refA;
    fs.extra[9] = glass.refB;
    fs.extra[10] = glass.refC;
    fs.extra[11] = glass.refD;
    fs.extra[12] = glass.glowWeight;
    fs.extra[13] = glass.glowBias;
    fs.extra[14] = glass.glowEdge0;
    fs.extra[15] = glass.glowEdge1;
    fs.extra[16] = tint.r;
    fs.extra[17] = tint.g;
    fs.extra[18] = tint.b;
    fs.extra[19] = tint.a;
    fs.extra[20] = panelRect.x;
    fs.extra[21] = panelRect.y;
    fs.extra[22] = panelRect.width;
    fs.extra[23] = panelRect.height;
    fs.extra[24] = static_cast<float>(m_gpu.width());
    fs.extra[25] = static_cast<float>(m_gpu.height());
    fs.extra[26] = std::clamp(shade, 0.f, 1.f);
    fs.extra[27] = std::max(0.f, radius);
    // layoutInfo.x — must match liquid_glass_fsh.glsl logical→FB map.
    float layoutOrient = 0.f;
    switch (m_layoutOrientation) {
        case DisplayOrientation::Rot90:  layoutOrient = 1.f; break;
        case DisplayOrientation::Rot270: layoutOrient = 2.f; break;
        case DisplayOrientation::Rot180: layoutOrient = 3.f; break;
        case DisplayOrientation::Landscape0:
        default: break;
    }
    fs.extra[28] = layoutOrient;
    fs.extra[29] = 0.f;
    fs.extra[30] = 0.f;
    fs.extra[31] = 0.f;
    pushFsUniforms(fs);
    bindTexture(m_offDescSlot[target]);
    addQuad(panelRect.x, panelRect.y, panelRect.right(), panelRect.bottom(),
            0.f, 0.f, 1.f, 1.f, Color::white().withAlpha(opacity));
    flush();
    useShader(ShaderProgram::Basic);
}

void Renderer::applyBlur(float radius, int passes) {
    if (!m_gpu.offscreenReady()) return;

    constexpr float kMaxSpread = 2.5f;
    constexpr int kMaxPasses = 24;
    if (radius > kMaxSpread && passes > 0) {
        const float widen = radius / kMaxSpread;
        passes = std::min(kMaxPasses,
                          static_cast<int>(std::ceil(passes * widen * widen)));
        radius = kMaxSpread;
    }
    radius = std::max(0.f, radius);
    passes = std::max(0, passes);

    m_reusableOffscreenCaptureValid = false;

    constexpr float offW = (float)(GpuDevice::FB_WIDTH / 2);
    constexpr float offH = (float)(GpuDevice::FB_HEIGHT / 2);

    for (int p = 0; p < passes; ++p) {
        // H blur: off0 -> off1
        bindRenderTarget(1);
        m_gpu.cmdBuf().clearColor(0, DkColorMask_RGBA, 0.f, 0.f, 0.f, 0.f);
        useShader(ShaderProgram::BlurH);
        FsUniforms fs = {};
        fs.useTexture = 1;
        fs.param1 = radius;
        fs.param2 = 1.f / offW;
        fs.param3 = 1.f / offH;
        pushFsUniforms(fs);
        bindTexture(m_offDescSlot[0]);
        addQuad(-1.f, -1.f, 1.f, 1.f, 0, 0, 1, 1, Color::white());
        flush();
        m_gpu.cmdBuf().barrier(DkBarrier_Full, DkInvalidateFlags_Image);

        // V blur: off1 -> off0
        bindRenderTarget(0);
        m_gpu.cmdBuf().clearColor(0, DkColorMask_RGBA, 0.f, 0.f, 0.f, 0.f);
        useShader(ShaderProgram::BlurV);
        pushFsUniforms(fs);
        bindTexture(m_offDescSlot[1]);
        addQuad(-1.f, -1.f, 1.f, 1.f, 0, 0, 1, 1, Color::white());
        flush();
        m_gpu.cmdBuf().barrier(DkBarrier_Full, DkInvalidateFlags_Image);
    }

    restoreRenderTarget();
    useShader(ShaderProgram::Basic);
}

void Renderer::applyWave(float time, float amplitude, float frequency) {
    if (!m_gpu.offscreenReady()) return;

    useShader(ShaderProgram::Wave);
    FsUniforms fs = {};
    fs.useTexture = 1;
    fs.param1 = time;
    fs.param2 = amplitude;
    fs.param3 = frequency;
    pushFsUniforms(fs);

    Rect dest = {0, 0, (float)m_gpu.width(), (float)m_gpu.height()};
    bindTexture(m_offDescSlot[0]);
    addQuad(dest.x, dest.y, dest.right(), dest.bottom(), 0, 0, 1, 1, Color::white());
    flush();

    useShader(ShaderProgram::Basic);
}


// Geometry emission

void Renderer::addVertex(float x, float y, float u, float v, const Color& c) {
    if (m_vtxCount >= GpuDevice::MAX_VERTICES) {
        std::printf("[Renderer] WARN: vertex buffer full (%u)\n", m_vtxCount);
        return;
    }
    auto& vtx  = m_vtxBase[m_vtxCount++];
    vtx.x = x; vtx.y = y;
    vtx.u = u; vtx.v = v;
    vtx.sx = x - m_shapeCentre.x; vtx.sy = y - m_shapeCentre.y;
    vtx.hx = m_shapeHalf.x; vtx.hy = m_shapeHalf.y;
    vtx.rad = m_shapeRadius; vtx.thick = m_shapeThickness;
    vtx.r = c.r; vtx.g = c.g; vtx.b = c.b; vtx.a = c.a;
}

void Renderer::addQuad(float x0, float y0, float x1, float y1,
                        float u0, float v0, float u1, float v1,
                        const Color& c)
{
    if (m_vtxCount + 6 > GpuDevice::MAX_VERTICES) flush();
    addVertex(x0, y0, u0, v0, c);
    addVertex(x1, y0, u1, v0, c);
    addVertex(x1, y1, u1, v1, c);
    addVertex(x0, y0, u0, v0, c);
    addVertex(x1, y1, u1, v1, c);
    addVertex(x0, y1, u0, v1, c);
}

void Renderer::addQuadGrad(float x0, float y0, float x1, float y1,
                            float u0, float v0, float u1, float v1,
                            const Color& cTop, const Color& cBot)
{
    if (m_vtxCount + 6 > GpuDevice::MAX_VERTICES) flush();
    addVertex(x0, y0, u0, v0, cTop);
    addVertex(x1, y0, u1, v0, cTop);
    addVertex(x1, y1, u1, v1, cBot);
    addVertex(x0, y0, u0, v0, cTop);
    addVertex(x1, y1, u1, v1, cBot);
    addVertex(x0, y1, u0, v1, cBot);
}

void Renderer::drawRect(const Rect& r, const Color& c) {
    bindTexture(-1);
    addQuad(r.x, r.y, r.right(), r.bottom(), 0, 0, 1, 1, c);
}

void Renderer::drawRectOutline(const Rect& r, const Color& c, float t) {
    drawRect({r.x, r.y, r.width, t}, c);
    drawRect({r.x, r.bottom() - t, r.width, t}, c);
    drawRect({r.x, r.y + t, t, r.height - 2*t}, c);
    drawRect({r.right()-t, r.y + t, t, r.height - 2*t}, c);
}

void Renderer::drawGradientRect(const Rect& r, const Color& top, const Color& bottom) {
    bindTexture(-1);
    addQuadGrad(r.x, r.y, r.right(), r.bottom(), 0, 0, 1, 1, top, bottom);
}

void Renderer::drawRoundedRect(const Rect& r, const Color& c, float radius) {
    if (radius <= 0.f) { drawRect(r, c); return; }
    bindTexture(-1);
    drawRoundedMasked(r, std::min(radius, std::min(r.width, r.height) * 0.5f),
                      c, Rect{0.f, 0.f, 1.f, 1.f});
}

void Renderer::drawRoundedRectOutline(const Rect& r, const Color& c, float radius, float t) {
    if (radius <= 0.f) { drawRectOutline(r, c, t); return; }
    if (t <= 0.f || r.width <= 0.f || r.height <= 0.f) return;
    const float rad = std::min(radius, std::min(r.width, r.height) * 0.5f);
    bindTexture(-1);
    const float band = t + 2.f;
    if (band * 2.f >= std::min(r.width, r.height)) {
        drawRoundedMasked(r, rad, c, Rect{0.f, 0.f, 1.f, 1.f}, t);
        return;
    }

    beginShape(r, rad, t);
    const float x0 = r.x - 1.f, y0 = r.y - 1.f;
    const float x1 = r.right() + 1.f, y1 = r.bottom() + 1.f;
    const float corner = rad + 1.f;
    const float middleWidth = r.width - 2.f * rad;
    const float middleHeight = r.height - 2.f * rad;
    auto quad = [&](float x, float y, float width, float height) {
        if (width > 0.f && height > 0.f)
            addQuad(x, y, x + width, y + height, 0.f, 0.f, 1.f, 1.f, c);
    };
    quad(x0, y0, corner, corner);
    quad(x1 - corner, y0, corner, corner);
    quad(x0, y1 - corner, corner, corner);
    quad(x1 - corner, y1 - corner, corner, corner);
    quad(r.x + rad, y0, middleWidth, band);
    quad(r.x + rad, y1 - band, middleWidth, band);
    quad(x0, r.y + rad, band, middleHeight);
    quad(x1 - band, r.y + rad, band, middleHeight);
    endShape();
}

void Renderer::drawFrostedInset(const Rect& r, const Color& tint,
                                const Color& border, const Color& highlight,
                                float radius, float opacity) {
    const float alpha = std::clamp(opacity, 0.f, 1.f);
    if (alpha <= 0.01f || r.width <= 0.f || r.height <= 0.f)
        return;

    drawRoundedRect({r.x, r.y + 3.f, r.width, r.height},
                    Color::black().withAlpha(0.12f * alpha), radius);
    drawRoundedRect(r, tint.withAlpha(tint.a * alpha), radius);
    drawRoundedRectOutline(r, border.withAlpha(border.a * alpha), radius, 1.f);
    drawRoundedRectOutline(r.shrunk(1.5f),
                           highlight.withAlpha(highlight.a * alpha),
                           std::max(0.f, radius - 1.5f), 1.f);
    drawRoundedRectOutline(r.shrunk(3.f),
                           Color::black().withAlpha(0.045f * alpha),
                           std::max(0.f, radius - 3.f), 1.f);
}

void Renderer::drawCircle(const Vec2& center, float radius, const Color& c, int segments) {
    (void)segments;
    if (radius <= 0.f) return;
    bindTexture(-1);
    const Rect box{center.x - radius, center.y - radius, radius * 2.f, radius * 2.f};
    drawRoundedMasked(box, radius, c, Rect{0.f, 0.f, 1.f, 1.f});
}

void Renderer::drawTriangle(const Vec2& p1, const Vec2& p2, const Vec2& p3, const Color& c) {
    bindTexture(-1);
    addVertex(p1.x, p1.y, 0, 0, c);
    addVertex(p2.x, p2.y, 0, 0, c);
    addVertex(p3.x, p3.y, 0, 0, c);
}

void Renderer::drawLine(const Vec2& from, const Vec2& to, const Color& c, float thickness) {
    Vec2 d = (to - from).normalized();
    Vec2 n = {-d.y, d.x};
    float ht = thickness * 0.5f;
    Vec2 a = from + n * ht, b = from - n * ht;
    Vec2 cc = to + n * ht,  dd = to - n * ht;
    bindTexture(-1);
    addVertex(a.x, a.y, 0, 0, c);
    addVertex(b.x, b.y, 0, 0, c);
    addVertex(cc.x, cc.y, 0, 0, c);
    addVertex(b.x, b.y, 0, 0, c);
    addVertex(dd.x, dd.y, 0, 0, c);
    addVertex(cc.x, cc.y, 0, 0, c);
}

void Renderer::drawTexture(const Texture* tex, const Rect& dest, const Color& tint) {
    if (!tex) return;
    bindTexture(tex->descriptorSlot());
    addQuad(dest.x, dest.y, dest.right(), dest.bottom(), 0, 0, 1, 1, tint);
}

void Renderer::drawTextureFramebufferCover(const Texture* tex, const Color& tint, float scale) {
    if (!tex) return;
    const float fbW = static_cast<float>(m_gpu.width());
    const float fbH = static_cast<float>(m_gpu.height());
    const float s = scale > 0.01f ? scale : 1.f;
    auto fbToLogical = [&](float fx, float fy) -> Vec2 {
        switch (m_layoutOrientation) {
            case DisplayOrientation::Rot90:  return {fy, fbW - fx};
            case DisplayOrientation::Rot270: return {fbH - fy, fx};
            case DisplayOrientation::Rot180: return {fbW - fx, fbH - fy};
            case DisplayOrientation::Landscape0:
            default: return {fx, fy};
        }
    };
    // FB corners (TL, TR, BR, BL) with matching UVs.
    const Vec2 fbCorners[4] = {
        {0.f, 0.f}, {fbW, 0.f}, {fbW, fbH}, {0.f, fbH},
    };
    const float uvs[4][2] = {{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}};
    Vec2 logical[4];
    Vec2 center{0.f, 0.f};
    for (int i = 0; i < 4; ++i) {
        logical[i] = fbToLogical(fbCorners[i].x, fbCorners[i].y);
        center.x += logical[i].x * 0.25f;
        center.y += logical[i].y * 0.25f;
    }
    if (std::fabs(s - 1.f) > 0.0001f) {
        for (auto& p : logical) {
            p.x = center.x + (p.x - center.x) * s;
            p.y = center.y + (p.y - center.y) * s;
        }
    }
    bindTexture(tex->descriptorSlot());
    // Two triangles: TL-TR-BR, TL-BR-BL
    addVertex(logical[0].x, logical[0].y, uvs[0][0], uvs[0][1], tint);
    addVertex(logical[1].x, logical[1].y, uvs[1][0], uvs[1][1], tint);
    addVertex(logical[2].x, logical[2].y, uvs[2][0], uvs[2][1], tint);
    addVertex(logical[0].x, logical[0].y, uvs[0][0], uvs[0][1], tint);
    addVertex(logical[2].x, logical[2].y, uvs[2][0], uvs[2][1], tint);
    addVertex(logical[3].x, logical[3].y, uvs[3][0], uvs[3][1], tint);
}

void Renderer::drawTextureSub(const Texture* tex, const Rect& src, const Rect& dest, const Color& tint) {
    if (!tex) return;
    float tw = (float)tex->width(), th = (float)tex->height();
    float u0 = src.x / tw, v0 = src.y / th;
    float u1 = src.right() / tw, v1 = src.bottom() / th;
    bindTexture(tex->descriptorSlot());
    addQuad(dest.x, dest.y, dest.right(), dest.bottom(), u0, v0, u1, v1, tint);
}

void Renderer::beginShape(const Rect& dest, float radius, float thickness) {
    m_shapeCentre = {dest.x + dest.width * 0.5f, dest.y + dest.height * 0.5f};
    m_shapeHalf = {dest.width * 0.5f, dest.height * 0.5f};
    m_shapeRadius = radius;
    m_shapeThickness = thickness;
}

void Renderer::endShape() {
    m_shapeRadius = 0.f;
    m_shapeThickness = 0.f;
}

void Renderer::drawRoundedMasked(const Rect& dest, float radius, const Color& color,
                                 const Rect& uv, float thickness) {
    beginShape(dest, radius, thickness);
    addQuad(dest.x, dest.y, dest.right(), dest.bottom(),
            uv.x, uv.y, uv.right(), uv.bottom(), color);
    endShape();
}

void Renderer::drawTextureRounded(const Texture* tex, const Rect& dest, float radius, const Color& tint) {
    if (!tex) { return; }
    if (radius <= 0) { drawTexture(tex, dest, tint); return; }
    bindTexture(tex->descriptorSlot());
    drawRoundedMasked(dest,
                      std::min(radius, std::min(dest.width, dest.height) * 0.5f),
                      tint, Rect{0.f, 0.f, 1.f, 1.f});
}

void Renderer::drawTextureSubRounded(const Texture* tex, const Rect& src,
                                     const Rect& dest, float radius,
                                     const Color& tint) {
    if (!tex) return;
    if (radius <= 0.f) {
        drawTextureSub(tex, src, dest, tint);
        return;
    }
    const float tw = static_cast<float>(tex->width());
    const float th = static_cast<float>(tex->height());
    if (tw <= 0.f || th <= 0.f) return;
    bindTexture(tex->descriptorSlot());
    drawRoundedMasked(dest,
                      std::min(radius, std::min(dest.width, dest.height) * 0.5f),
                      tint,
                      Rect{src.x / tw, src.y / th, src.width / tw, src.height / th});
}

void Renderer::drawText(const std::string& text, const Vec2& pos, Font* font,
                         const Color& color, float scale) {
    if (!font || text.empty()) return;
    font->draw(*this, text, pos, color, scale);
}

void Renderer::pushClipRect(const Rect& r) {
    flush();
    // Stack stays in layout (logical) space; GPU scissor uses FB AABB.
    Rect clip = r;
    if (!m_clipStack.empty()) {
        auto& prev = m_clipStack.back();
        float x0 = std::max(clip.x, prev.x);
        float y0 = std::max(clip.y, prev.y);
        float x1 = std::min(clip.right(), prev.right());
        float y1 = std::min(clip.bottom(), prev.bottom());
        clip = {x0, y0, std::max(0.f, x1 - x0), std::max(0.f, y1 - y0)};
    }
    m_clipStack.push_back(clip);
    const Rect fb = layoutClipToFramebuffer(clip);
    m_gpu.cmdBuf().setScissors(0, DkScissor{
        (uint32_t)std::max(0.f, fb.x), (uint32_t)std::max(0.f, fb.y),
        (uint32_t)std::max(0.f, fb.width), (uint32_t)std::max(0.f, fb.height)});
}

void Renderer::popClipRect() {
    flush();
    if (!m_clipStack.empty()) m_clipStack.pop_back();
    if (m_clipStack.empty()) {
        m_gpu.cmdBuf().setScissors(0, DkScissor{
            0, 0, (uint32_t)m_gpu.width(), (uint32_t)m_gpu.height()});
    } else {
        const Rect fb = layoutClipToFramebuffer(m_clipStack.back());
        m_gpu.cmdBuf().setScissors(0, DkScissor{
            (uint32_t)std::max(0.f, fb.x), (uint32_t)std::max(0.f, fb.y),
            (uint32_t)std::max(0.f, fb.width), (uint32_t)std::max(0.f, fb.height)});
    }
}

} // namespace nxui
