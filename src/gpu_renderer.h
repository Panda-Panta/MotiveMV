#pragma once

#include "lyrics.h"
#include "types.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wincodec.h>
#include <windows.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace motive {

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr& o) : ptr_(o.ptr_) { if (ptr_) ptr_->AddRef(); }
    ComPtr& operator=(const ComPtr& o) {
        if (this != &o) {
            reset();
            ptr_ = o.ptr_;
            if (ptr_) ptr_->AddRef();
        }
        return *this;
    }
    ComPtr(ComPtr&& o) noexcept : ptr_(o.ptr_) { o.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& o) noexcept {
        if (this != &o) {
            reset();
            ptr_ = o.ptr_;
            o.ptr_ = nullptr;
        }
        return *this;
    }
    void reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }
    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    T** put() { reset(); return &ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

struct FrameParams {
    double timeSec = 0.0;
    double durationSec = 1.0;
    const float* bins = nullptr; // up to AudioAnalysis::kMaxBins floats
    int numBins = 100;
    float bass = 0.0f;
    float rms = 0.0f;
    ActiveLyricState lyric;
    ScrollLyricsState scrollLyrics;
};

class GpuRenderer {
public:
    static constexpr int kRingSlots = 3;

    GpuRenderer() = default;
    ~GpuRenderer();

    // Initialize D3D11 + Direct2D/DirectWrite + HLSL shaders.
    // Pass previewHwnd != nullptr for interactive preview window, or nullptr for offscreen headless export.
    bool init(int width, int height, HWND previewHwnd, std::wstring& outError);

    // Resize internal render targets (and swapchain if preview mode).
    bool resize(int width, int height, std::wstring& outError);

    // Load bottom-left square cover art image (independent from background image!).
    bool setCoverImage(const std::wstring& imagePath);

    // Load full-screen blurred background image (or empty for pure AE dark radial ramp) and precompute blur.
    bool setBackgroundImage(const std::wstring& imagePath, const ColorPreset& fallbackTheme);

    // Re-blur background (e.g. when blur slider or fallback color theme changes without bg image).
    void rebuildBackground(const ColorPreset& theme, float blurStrength);

    // Render one complete frame into finalTex_ (and present to preview swapchain if enabled).
    void renderFrame(
        const TrackMetadata& meta,
        const RenderConfig& cfg,
        const FrameParams& fp,
        bool presentToWindow);

    // Export fast-path: convert finalTex_ -> NV12 on GPU and enqueue async staging copy into slot.
    void enqueueNv12Readback(int slot);

    // Map previously enqueued staging slot and copy tightly packed NV12 plane bytes into outBuf.
    // Returns W * H * 3 / 2 bytes written.
    bool readNv12Slot(int slot, std::vector<uint8_t>& outBuf);

    Float3 autoCoverAccent() const { return autoAccent_; }
    std::wstring adapterName() const { return adapterName_; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    bool createDeviceAndShaders(HWND previewHwnd, std::wstring& outError);
    bool createRenderTargets(std::wstring& outError);
    bool createTextFormats(const RenderConfig& cfg);
    void ensureTextFormats(const RenderConfig& cfg);
    void drawHudOverlay(const TrackMetadata& meta, const RenderConfig& cfg, const FrameParams& fp, const ColorPreset& theme);
    void drawSplitLyricsHud(const TrackMetadata& meta, const RenderConfig& cfg, const FrameParams& fp, const ColorPreset& theme);
    void drawPlayheadFx(float x0, float px, float barY, float thick, float s, double timeSec, const RenderConfig& cfg, const ColorPreset& theme, const Float3& coreCol);
    void runBlurPass(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, int w, int h, float dx, float dy);

    int width_ = 1920;
    int height_ = 1080;
    HWND previewHwnd_ = nullptr;
    bool hasCover_ = false;
    bool hasBgImage_ = false;
    Float3 autoAccent_{106.0f/255.0f, 215.0f/255.0f, 1.0f};
    Float3 coverDeepBg_{0.06f, 0.13f, 0.24f};
    std::wstring adapterName_;
    int coverSrcW_ = 1;
    int coverSrcH_ = 1;
    int bgSrcW_ = 1;
    int bgSrcH_ = 1;
    float lastBlurStrength_ = 1.0f;

    // Cached typography signature so font/size changes rebuild DirectWrite formats instantly (0 cost when unchanged!)
    std::wstring cachedFontFamily_;
    int cachedFontWeight_ = 0;
    std::wstring cachedLyricsFontFamily_;
    int cachedLyricsFontWeight_ = 0;
    float cachedTitlePx_ = 0.0f;
    float cachedArtistPx_ = 0.0f;
    float cachedLyricsPx_ = 0.0f;
    float cachedTimePx_ = 0.0f;

    // D3D11 core
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<IDXGISwapChain> swapChain_;
    ComPtr<ID3D11RenderTargetView> backBufferRtv_;

    // Direct2D / DirectWrite / WIC
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> d2dCtx_;
    ComPtr<IDWriteFactory> dwriteFactory_;
    ComPtr<IWICImagingFactory> wicFactory_;

    ComPtr<IDWriteTextFormat> fmtArtist_;
    ComPtr<IDWriteTextFormat> fmtTitle_;
    ComPtr<IDWriteTextFormat> fmtTime_;
    ComPtr<IDWriteTextFormat> fmtLyricMain_;
    ComPtr<IDWriteTextFormat> fmtLyricSub_;
    ComPtr<IDWriteTextFormat> fmtSplitTitle_;
    ComPtr<IDWriteTextFormat> fmtSplitMeta_;
    ComPtr<IDWriteTextFormat> fmtScrollActive_;
    ComPtr<IDWriteTextFormat> fmtScrollActiveSub_;
    ComPtr<IDWriteTextFormat> fmtScrollInactive_;
    ComPtr<IDWriteTextFormat> fmtScrollInactiveSub_;
    ComPtr<IDWriteTextFormat> fmtMiniTitle_;
    ComPtr<IDWriteTextFormat> fmtMiniArtist_;
    ComPtr<ID2D1Bitmap> d2dCoverBitmap_;
    ComPtr<ID2D1StrokeStyle> roundCapStroke_;

    // Shaders & pipeline states
    ComPtr<ID3D11VertexShader> vsFullscreen_;
    ComPtr<ID3D11VertexShader> vsCircularSpikesGeo_;
    ComPtr<ID3D11VertexShader> vsPureCapsuleBars_;
    ComPtr<ID3D11VertexShader> vsLinearSpikesGeo_;
    ComPtr<ID3D11VertexShader> vsParticles3D_;
    ComPtr<ID3D11PixelShader> psBgFill_;
    ComPtr<ID3D11PixelShader> psBlur_;
    ComPtr<ID3D11PixelShader> psBloomThreshold_;
    ComPtr<ID3D11PixelShader> psBackground_;
    ComPtr<ID3D11PixelShader> psSplitAndDiscBg_;
    ComPtr<ID3D11PixelShader> psCircularSpikesGeo_;
    ComPtr<ID3D11PixelShader> psPureCapsuleBars_;
    ComPtr<ID3D11PixelShader> psParticles3D_;
    ComPtr<ID3D11PixelShader> psRadialBlur_;
    ComPtr<ID3D11PixelShader> psComposite_;
    ComPtr<ID3D11PixelShader> psRgbToY_;
    ComPtr<ID3D11PixelShader> psRgbToUV_;

    ComPtr<ID3D11SamplerState> linClampSamp_;
    ComPtr<ID3D11SamplerState> pointClampSamp_;
    ComPtr<ID3D11BlendState> additiveBlend_;
    ComPtr<ID3D11BlendState> alphaBlend_;
    ComPtr<ID3D11RasterizerState> noCullRast_;

    // Constant buffers
    ComPtr<ID3D11Buffer> cbFrame_;
    ComPtr<ID3D11Buffer> cbSpectrum_;
    ComPtr<ID3D11Buffer> cbBlur_;
    ComPtr<ID3D11Buffer> cbCoverFill_;
    ComPtr<ID3D11Buffer> cbRadial_;

    // Independent Cover Texture (for Split Cover left panel) & Background Source Texture
    ComPtr<ID3D11Texture2D> coverTex_;
    ComPtr<ID3D11ShaderResourceView> coverSrv_;
    ComPtr<ID3D11Texture2D> bgSrcTex_;
    ComPtr<ID3D11ShaderResourceView> bgSrcSrv_;

    struct RT {
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<ID3D11ShaderResourceView> srv;
        int w = 0;
        int h = 0;
    };

    bool makeRT(int w, int h, DXGI_FORMAT fmt, RT& out);

    RT bgBlurA_;      // Half-res background blur ping-pong
    RT bgBlurB_;      // Final precomputed blurred background
    RT bgBlurDeepA_;  // Quarter-res deep beat-reactive background blur ping-pong
    RT bgBlurDeepB_;  // Final precomputed deep beat-reactive blurred background
    RT bgScene_;      // Full-res HDR background
    RT visScene_;     // Full-res HDR circular spikes + 3D triangles + dust
    RT tightGlowA_;   // Half-res AE Visual [6]/[9] 12px Fast Blur duplicate ping-pong
    RT tightGlowB_;   // Half-res 12px Fast Blur result
    RT radialHalf_;   // Half-res AE Visual [5] CC Radial Blur pulsation
    RT bloomHalfA_;   // Half-res AE Visual [4] Glow 1 (50px) ping-pong
    RT bloomHalfB_;   // Half-res 50px bloom result
    RT bloomQtrA_;    // Quarter-res AE Visual [4] Glow 2 (200px wide aura) ping-pong
    RT bloomQtrB_;    // Quarter-res 200px wide bloom result
    RT hudTex_;       // Full-res BGRA8 D2D HUD overlay
    ComPtr<ID2D1Bitmap1> hudD2dTarget_;
    RT hudHalfA_;     // Half-res silky tight HUD optical glow ping-pong
    RT hudHalfB_;     // Half-res tight HUD optical glow result
    RT hudQtrA_;      // Quarter-res silky wide 36px HUD optical bloom ping-pong (zero mosaic!)
    RT hudQtrB_;      // Quarter-res wide HUD optical bloom result
    RT finalTex_;     // Full-res BGRA8 final composited frame

    // Cached wrapped lyric block measurements for high-FPS split scrolling lyrics
    const std::vector<LyricLine>* cachedLinesPtr_ = nullptr;
    size_t cachedLinesCount_ = 0;
    float cachedLayoutWidth_ = 0.0f;
    float cachedLayoutFontKey_ = 0.0f;
    std::wstring cachedLayoutFamily_;
    int cachedLayoutWeight_ = 0;
    struct LyricBlockMetric {
        float hInactiveMain = 0.0f;
        float hInactiveSub = 0.0f;
        float hActiveMain = 0.0f;
        float hActiveSub = 0.0f;
    };
    std::vector<LyricBlockMetric> cachedLineMetrics_;

    // NV12 GPU output + 3-slot async staging ring buffer (export mode)
    RT nv12Y_;
    RT nv12UV_;
    std::array<ComPtr<ID3D11Texture2D>, kRingSlots> stagingY_;
    std::array<ComPtr<ID3D11Texture2D>, kRingSlots> stagingUV_;
};

} // namespace motive
