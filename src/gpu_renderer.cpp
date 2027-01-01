#include "gpu_renderer.h"
#include "shaders.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace motive {

namespace {

struct alignas(16) CoverFillCBData {
    float srcW, srcH, dstW, dstH;
    float hasCover;
    float fbInnerR, fbInnerG, fbInnerB;
    float fbOuterR, fbOuterG, fbOuterB;
    float pad0;
};

struct alignas(16) BlurCBData {
    float dx, dy, pad0, pad1;
};

struct alignas(16) RadialCBData {
    float strength, centerX, centerY, pad;
};

struct alignas(16) FrameCBData {
    float resX, resY, timeSec, bass;
    float rms, rotRad, spectrumGain, chromaticAmt;
    float specR, specG, specB, specA;
    float accR, accG, accB, accA;
    float bgInR, bgInG, bgInB, bgInA;
    float bgOutR, bgOutG, bgOutB, bgOutA;
    float covX0, covY0, covX1, covY1;
    float pAx, pAy, pAz, pAw; // hasBgImage, startAngleRad, circleRadius, barCount
    float pBx, pBy, pBz, pBw; // particleDensity, bloomStrength, flareStrength, 0
    float pCx, pCy, pCz, pCw; // bgDarken, beatZoomStrength, templateId, flagsBitmask
    float deepR, deepG, deepB, deepA; // coverDeepBg.rgb, hasSharpArt
    float pDx, pDy, pDz, pDw; // titlesGlowStrength, filmNoiseAmt, 0, 0
};

struct alignas(16) SpectrumCBData {
    float bins[AudioAnalysis::kMaxBins]; // 160 floats = float4[40]
};

bool compileShader(const char* source, const char* target, ComPtr<ID3DBlob>& outBlob, std::wstring& outError) {
    ComPtr<ID3DBlob> err;
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
    HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr,
                            "main", target, flags, 0, outBlob.put(), err.put());
    if (FAILED(hr)) {
        std::string msg = "Shader compile failed";
        if (err && err->GetBufferPointer()) {
            msg = std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize());
        }
        outError = L"HLSL 编译失败 (" + utf8ToWide(target) + L"): " + utf8ToWide(msg);
        return false;
    }
    return true;
}

void pickBestDxgiAdapter(ComPtr<IDXGIAdapter1>& outAdapter, std::wstring& outName) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.put())))) {
        return;
    }
    SIZE_T bestMem = 0;
    ComPtr<IDXGIAdapter1> best;
    std::wstring bestName;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> ad;
        if (factory->EnumAdapters1(i, ad.put()) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc{};
        ad->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        // Prefer discrete NVIDIA/AMD GPU with largest dedicated video memory
        SIZE_T score = desc.DedicatedVideoMemory;
        if (desc.VendorId == 0x10DE) score += (1ULL << 36); // Slight preference for NVIDIA RTX
        if (score > bestMem) {
            bestMem = score;
            best = ad;
            bestName = desc.Description;
        }
    }
    if (best) {
        outAdapter = best;
        outName = bestName;
    }
}

Float3 computeVibrantAccent(const std::vector<uint8_t>& bgra, int w, int h) {
    double rSum = 0, gSum = 0, bSum = 0, wSum = 0;
    int step = std::max(1, (w * h) / 4096);
    for (int i = 0; i < w * h; i += step) {
        float b = bgra[i * 4 + 0] / 255.0f;
        float g = bgra[i * 4 + 1] / 255.0f;
        float r = bgra[i * 4 + 2] / 255.0f;
        float mx = std::max({r, g, b});
        float mn = std::min({r, g, b});
        float sat = (mx > 1e-4f) ? (mx - mn) / mx : 0.0f;
        float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        float weight = sat * sat * (0.3f + 0.7f * std::sin(std::clamp(lum, 0.0f, 1.0f) * 3.14159f));
        if (weight > 0.02f) {
            rSum += r * weight;
            gSum += g * weight;
            bSum += b * weight;
            wSum += weight;
        }
    }
    if (wSum < 1e-3) return {0.28f, 0.76f, 1.0f};
    float r = static_cast<float>(rSum / wSum);
    float g = static_cast<float>(gSum / wSum);
    float b = static_cast<float>(bSum / wSum);
    float mx = std::max({r, g, b, 0.01f});
    // Boost to vibrant neon brightness
    r = std::clamp(r / mx * 0.95f + 0.08f, 0.0f, 1.0f);
    g = std::clamp(g / mx * 0.95f + 0.08f, 0.0f, 1.0f);
    b = std::clamp(b / mx * 0.95f + 0.08f, 0.0f, 1.0f);
    return {r, g, b};
}

Float3 computeDeepAmbientBg(const std::vector<uint8_t>& bgra, int w, int h) {
    double rSum = 0, gSum = 0, bSum = 0, wSum = 0;
    int step = std::max(1, (w * h) / 4096);
    for (int i = 0; i < w * h; i += step) {
        float b = bgra[i * 4 + 0] / 255.0f;
        float g = bgra[i * 4 + 1] / 255.0f;
        float r = bgra[i * 4 + 2] / 255.0f;
        float mx = std::max({r, g, b});
        float mn = std::min({r, g, b});
        float sat = (mx > 1e-4f) ? (mx - mn) / mx : 0.0f;
        float wt = 0.25f + sat * 1.4f;
        rSum += r * wt;
        gSum += g * wt;
        bSum += b * wt;
        wSum += wt;
    }
    if (wSum < 1e-3) return {0.06f, 0.14f, 0.24f};
    float r = static_cast<float>(rSum / wSum);
    float g = static_cast<float>(gSum / wSum);
    float b = static_cast<float>(bSum / wSum);
    // Normalize into rich deep velvet tone matching NetEase / Apple Music dark glass (~18-28% brightness)
    float mx = std::max({r, g, b, 0.01f});
    float targetPeak = 0.26f;
    float scale = targetPeak / mx;
    return {
        std::clamp(r * scale * 0.85f + 0.02f, 0.02f, 0.30f),
        std::clamp(g * scale * 0.88f + 0.03f, 0.03f, 0.32f),
        std::clamp(b * scale * 0.92f + 0.05f, 0.05f, 0.36f)
    };
}

} // namespace

GpuRenderer::~GpuRenderer() {
    if (d2dCtx_) d2dCtx_->SetTarget(nullptr);
    hudD2dTarget_.reset();
    d2dCoverBitmap_.reset();
    roundCapStroke_.reset();
    fmtArtist_.reset();
    fmtTitle_.reset();
    fmtTime_.reset();
    fmtLyricMain_.reset();
    fmtLyricSub_.reset();
    fmtSplitTitle_.reset();
    fmtSplitMeta_.reset();
    fmtScrollActive_.reset();
    fmtScrollActiveSub_.reset();
    fmtScrollInactive_.reset();
    fmtScrollInactiveSub_.reset();
    fmtMiniTitle_.reset();
    fmtMiniArtist_.reset();
    d2dCtx_.reset();
    d2dDevice_.reset();
    d2dFactory_.reset();
    dwriteFactory_.reset();
    wicFactory_.reset();
    if (ctx_) {
        ctx_->ClearState();
        ctx_->Flush();
    }
}

bool GpuRenderer::init(int width, int height, HWND previewHwnd, std::wstring& outError) {
    width_ = std::max(64, width & ~1);
    height_ = std::max(64, height & ~1);
    previewHwnd_ = previewHwnd;

    if (!createDeviceAndShaders(previewHwnd, outError)) return false;
    if (!createRenderTargets(outError)) return false;
    RenderConfig defCfg;
    if (!createTextFormats(defCfg)) {
        outError = L"DirectWrite 字体初始化失败。";
        return false;
    }

    // Build initial gradient background
    rebuildBackground(getColorPreset(ColorPresetId::Ice), 1.0f);
    return true;
}

bool GpuRenderer::createDeviceAndShaders(HWND previewHwnd, std::wstring& outError) {
    ComPtr<IDXGIAdapter1> adapter;
    pickBestDxgiAdapter(adapter, adapterName_);

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL gotLevel{};

    HRESULT hr = D3D11CreateDevice(
        adapter.get(),
        adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        levels, 2,
        D3D11_SDK_VERSION,
        device_.put(),
        &gotLevel,
        ctx_.put());

    if (FAILED(hr)) {
        // Fallback to default hardware device
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                               levels, 2, D3D11_SDK_VERSION, device_.put(), &gotLevel, ctx_.put());
    }
    if (FAILED(hr)) {
        outError = L"初始化 Direct3D 11 设备失败。";
        return false;
    }

    if (previewHwnd) {
        ComPtr<IDXGIDevice> dxgiDev;
        device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDev.put()));
        ComPtr<IDXGIAdapter> ad;
        dxgiDev->GetAdapter(ad.put());
        ComPtr<IDXGIFactory> factory;
        ad->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(factory.put()));

        DXGI_SWAP_CHAIN_DESC scd{};
        scd.BufferCount = 2;
        scd.BufferDesc.Width = width_;
        scd.BufferDesc.Height = height_;
        scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.OutputWindow = previewHwnd;
        scd.SampleDesc.Count = 1;
        scd.Windowed = TRUE;
        scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        hr = factory->CreateSwapChain(device_.get(), &scd, swapChain_.put());
        if (FAILED(hr)) {
            outError = L"创建预览窗口 DXGI SwapChain 失败。";
            return false;
        }
    }

    // Direct2D 1.1 + DirectWrite + WIC
    D2D1_FACTORY_OPTIONS opts{};
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                           reinterpret_cast<void**>(d2dFactory_.put()));
    if (FAILED(hr)) {
        outError = L"初始化 Direct2D 工厂失败。";
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDev;
    device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDev.put()));
    hr = d2dFactory_->CreateDevice(dxgiDev.get(), d2dDevice_.put());
    if (FAILED(hr)) {
        outError = L"初始化 Direct2D 设备失败。";
        return false;
    }
    hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, d2dCtx_.put());
    if (FAILED(hr)) {
        outError = L"创建 Direct2D DeviceContext 失败。";
        return false;
    }
    d2dCtx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    D2D1_STROKE_STYLE_PROPERTIES ssp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
    d2dFactory_->CreateStrokeStyle(&ssp, nullptr, 0, roundCapStroke_.put());

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(dwriteFactory_.put()));
    if (FAILED(hr)) {
        outError = L"初始化 DirectWrite 失败。";
        return false;
    }

    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          __uuidof(IWICImagingFactory), reinterpret_cast<void**>(wicFactory_.put()));
    if (FAILED(hr)) {
        outError = L"初始化 WIC 图像解码器失败。";
        return false;
    }

    // Compile shaders
    auto makeVS = [&](const char* src, ComPtr<ID3D11VertexShader>& dst) -> bool {
        ComPtr<ID3DBlob> blob;
        if (!compileShader(src, "vs_5_0", blob, outError)) return false;
        return SUCCEEDED(device_->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, dst.put()));
    };
    auto makePS = [&](const char* src, ComPtr<ID3D11PixelShader>& dst) -> bool {
        ComPtr<ID3DBlob> blob;
        if (!compileShader(src, "ps_5_0", blob, outError)) return false;
        return SUCCEEDED(device_->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, dst.put()));
    };

    if (!makeVS(kVsFullscreen, vsFullscreen_)) return false;
    if (!makeVS(kVsCircularSpikesGeo, vsCircularSpikesGeo_)) return false;
    if (!makeVS(kVsPureCapsuleBars, vsPureCapsuleBars_)) return false;
    if (!makeVS(kVsLinearSpikesGeo, vsLinearSpikesGeo_)) return false;
    if (!makeVS(kVsParticles3D, vsParticles3D_)) return false;
    if (!makePS(kPsBgFill, psBgFill_)) return false;
    if (!makePS(kPsBlur, psBlur_)) return false;
    if (!makePS(kPsBloomThreshold, psBloomThreshold_)) return false;
    if (!makePS(kPsBackground, psBackground_)) return false;
    if (!makePS(kPsSplitAndDiscBg, psSplitAndDiscBg_)) return false;
    if (!makePS(kPsCircularSpikesGeo, psCircularSpikesGeo_)) return false;
    if (!makePS(kPsPureCapsuleBars, psPureCapsuleBars_)) return false;
    if (!makePS(kPsParticles3D, psParticles3D_)) return false;
    if (!makePS(kPsRadialBlur, psRadialBlur_)) return false;
    if (!makePS(kPsComposite, psComposite_)) return false;
    if (!makePS(kPsRgbToY, psRgbToY_)) return false;
    if (!makePS(kPsRgbToUV, psRgbToUV_)) return false;

    // Samplers
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    device_->CreateSamplerState(&sd, linClampSamp_.put());

    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    device_->CreateSamplerState(&sd, pointClampSamp_.put());

    // Additive blend state for stacking spikes + particles
    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device_->CreateBlendState(&bd, additiveBlend_.put());

    // Alpha blend state for clean non-overblown pure capsule bars
    D3D11_BLEND_DESC abd{};
    abd.RenderTarget[0].BlendEnable = TRUE;
    abd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    abd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    abd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    abd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    abd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    abd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    abd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device_->CreateBlendState(&abd, alphaBlend_.put());

    // Rasterizer
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    device_->CreateRasterizerState(&rd, noCullRast_.put());

    // Constant buffers
    auto makeCB = [&](UINT byteSize, ComPtr<ID3D11Buffer>& buf) {
        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = (byteSize + 15) & ~15;
        cbd.Usage = D3D11_USAGE_DEFAULT;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        device_->CreateBuffer(&cbd, nullptr, buf.put());
    };
    makeCB(sizeof(FrameCBData), cbFrame_);
    makeCB(sizeof(SpectrumCBData), cbSpectrum_);
    makeCB(sizeof(BlurCBData), cbBlur_);
    makeCB(sizeof(CoverFillCBData), cbCoverFill_);
    makeCB(sizeof(RadialCBData), cbRadial_);

    return true;
}

bool GpuRenderer::makeRT(int w, int h, DXGI_FORMAT fmt, RT& out) {
    out = RT{};
    out.w = std::max(1, w);
    out.h = std::max(1, h);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = out.w;
    td.Height = out.h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    if (FAILED(device_->CreateTexture2D(&td, nullptr, out.tex.put()))) return false;
    if (FAILED(device_->CreateRenderTargetView(out.tex.get(), nullptr, out.rtv.put()))) return false;
    if (FAILED(device_->CreateShaderResourceView(out.tex.get(), nullptr, out.srv.put()))) return false;
    return true;
}

bool GpuRenderer::createRenderTargets(std::wstring& outError) {
    backBufferRtv_.reset();
    hudD2dTarget_.reset();
    if (d2dCtx_) d2dCtx_->SetTarget(nullptr);

    if (swapChain_) {
        swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_UNKNOWN, 0);
        ComPtr<ID3D11Texture2D> bb;
        if (FAILED(swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(bb.put())))) {
            outError = L"获取 SwapChain BackBuffer 失败。";
            return false;
        }
        if (FAILED(device_->CreateRenderTargetView(bb.get(), nullptr, backBufferRtv_.put()))) {
            outError = L"创建 BackBuffer RTV 失败。";
            return false;
        }
    }

    int halfW = std::max(2, width_ / 2);
    int halfH = std::max(2, height_ / 2);
    int qtrW = std::max(2, width_ / 4);
    int qtrH = std::max(2, height_ / 4);

    bool ok = true;
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, bgBlurA_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, bgBlurB_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, bgBlurDeepA_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, bgBlurDeepB_);
    ok &= makeRT(width_, height_, DXGI_FORMAT_R16G16B16A16_FLOAT, bgScene_);
    ok &= makeRT(width_, height_, DXGI_FORMAT_R16G16B16A16_FLOAT, visScene_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, tightGlowA_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, tightGlowB_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, radialHalf_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, bloomHalfA_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, bloomHalfB_);
    ok &= makeRT(qtrW, qtrH, DXGI_FORMAT_R16G16B16A16_FLOAT, bloomQtrA_);
    ok &= makeRT(qtrW, qtrH, DXGI_FORMAT_R16G16B16A16_FLOAT, bloomQtrB_);
    ok &= makeRT(width_, height_, DXGI_FORMAT_B8G8R8A8_UNORM, hudTex_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, hudHalfA_);
    ok &= makeRT(halfW, halfH, DXGI_FORMAT_R16G16B16A16_FLOAT, hudHalfB_);
    ok &= makeRT(qtrW, qtrH, DXGI_FORMAT_R16G16B16A16_FLOAT, hudQtrA_);
    ok &= makeRT(qtrW, qtrH, DXGI_FORMAT_R16G16B16A16_FLOAT, hudQtrB_);
    ok &= makeRT(width_, height_, DXGI_FORMAT_B8G8R8A8_UNORM, finalTex_);

    // Wrap hudTex_ as Direct2D render target
    if (ok) {
        ComPtr<IDXGISurface> surf;
        hudTex_.tex->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void**>(surf.put()));
        D2D1_BITMAP_PROPERTIES1 bp{};
        bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        bp.dpiX = 96.0f;
        bp.dpiY = 96.0f;
        bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        if (FAILED(d2dCtx_->CreateBitmapFromDxgiSurface(surf.get(), &bp, hudD2dTarget_.put()))) {
            ok = false;
        }
    }

    // Export NV12 textures + 3-slot staging ring buffer (only needed for offscreen export)
    if (ok && !previewHwnd_) {
        ok &= makeRT(width_, height_, DXGI_FORMAT_R8_UNORM, nv12Y_);
        ok &= makeRT(width_ / 2, height_ / 2, DXGI_FORMAT_R8G8_UNORM, nv12UV_);
        for (int i = 0; i < kRingSlots && ok; ++i) {
            D3D11_TEXTURE2D_DESC sd{};
            sd.Width = width_;
            sd.Height = height_;
            sd.MipLevels = 1;
            sd.ArraySize = 1;
            sd.Format = DXGI_FORMAT_R8_UNORM;
            sd.SampleDesc.Count = 1;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ok &= SUCCEEDED(device_->CreateTexture2D(&sd, nullptr, stagingY_[i].put()));

            sd.Width = width_ / 2;
            sd.Height = height_ / 2;
            sd.Format = DXGI_FORMAT_R8G8_UNORM;
            ok &= SUCCEEDED(device_->CreateTexture2D(&sd, nullptr, stagingUV_[i].put()));
        }
    }

    if (!ok) {
        outError = L"创建 GPU 渲染目标纹理失败。";
        return false;
    }
    return true;
}

bool GpuRenderer::createTextFormats(const RenderConfig& cfg) {
    float s = static_cast<float>(height_) / 1080.0f;
    std::wstring titleFamily = cfg.fontFamily.empty() ? L"Microsoft YaHei UI" : cfg.fontFamily;
    std::wstring lyricFamily = cfg.lyricsFontFamily.empty() ? titleFamily : cfg.lyricsFontFamily;

    auto mapWeights = [](int w, DWRITE_FONT_WEIGHT& baseOut, DWRITE_FONT_WEIGHT& boldOut) {
        baseOut = DWRITE_FONT_WEIGHT_NORMAL;
        boldOut = DWRITE_FONT_WEIGHT_SEMI_BOLD;
        if (w <= 300) {
            baseOut = DWRITE_FONT_WEIGHT_LIGHT;
            boldOut = DWRITE_FONT_WEIGHT_NORMAL;
        } else if (w >= 700) {
            baseOut = DWRITE_FONT_WEIGHT_SEMI_BOLD;
            boldOut = DWRITE_FONT_WEIGHT_BOLD;
        } else if (w >= 600) {
            baseOut = DWRITE_FONT_WEIGHT_MEDIUM;
            boldOut = DWRITE_FONT_WEIGHT_BOLD;
        }
    };

    DWRITE_FONT_WEIGHT titleBaseW{}, titleBoldW{};
    DWRITE_FONT_WEIGHT lyricBaseW{}, lyricBoldW{};
    mapWeights(cfg.fontWeight, titleBaseW, titleBoldW);
    mapWeights(cfg.lyricsFontWeight, lyricBaseW, lyricBoldW);

    float titlePx  = std::clamp(cfg.titleFontSize, 16.0f, 110.0f);
    float artistPx = std::clamp(cfg.artistFontSize, 12.0f, 72.0f);
    float lyricPx  = std::clamp(cfg.lyricsFontSize, 14.0f, 80.0f);
    float timePx   = std::clamp(cfg.timeFontSize, 14.0f, 72.0f);

    auto mk = [&](const std::wstring& fam, float px, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT align, bool wrap, ComPtr<IDWriteTextFormat>& dst) {
        dst.reset();
        if (FAILED(dwriteFactory_->CreateTextFormat(
                fam.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                px * s, L"zh-CN", dst.put()))) {
            return false;
        }
        dst->SetTextAlignment(align);
        dst->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };

    bool ok = true;
    ok &= mk(titleFamily, artistPx,                 titleBaseW, DWRITE_TEXT_ALIGNMENT_LEADING,  false, fmtArtist_);
    ok &= mk(titleFamily, titlePx,                  titleBaseW, DWRITE_TEXT_ALIGNMENT_LEADING,  false, fmtTitle_);
    ok &= mk(titleFamily, timePx,                   titleBaseW, DWRITE_TEXT_ALIGNMENT_TRAILING, false, fmtTime_);
    ok &= mk(lyricFamily, lyricPx,                  lyricBoldW, DWRITE_TEXT_ALIGNMENT_CENTER,   true,  fmtLyricMain_);
    ok &= mk(lyricFamily, lyricPx * 0.68f,          lyricBaseW, DWRITE_TEXT_ALIGNMENT_CENTER,   true,  fmtLyricSub_);

    // Split Lyrics & Disc Player typography scales smoothly with user's chosen sizes & independent fonts!
    ok &= mk(titleFamily, titlePx * 0.78f,          titleBoldW, DWRITE_TEXT_ALIGNMENT_LEADING,  false, fmtSplitTitle_);
    ok &= mk(titleFamily, artistPx * 0.72f,         titleBaseW, DWRITE_TEXT_ALIGNMENT_LEADING,  false, fmtSplitMeta_);
    ok &= mk(lyricFamily, lyricPx * 0.92f,          lyricBoldW, DWRITE_TEXT_ALIGNMENT_LEADING,  true,  fmtScrollActive_);
    ok &= mk(lyricFamily, lyricPx * 0.76f,          lyricBoldW, DWRITE_TEXT_ALIGNMENT_LEADING,  true,  fmtScrollActiveSub_);
    ok &= mk(lyricFamily, lyricPx * 0.76f,          lyricBaseW, DWRITE_TEXT_ALIGNMENT_LEADING,  true,  fmtScrollInactive_);
    ok &= mk(lyricFamily, lyricPx * 0.64f,          lyricBaseW, DWRITE_TEXT_ALIGNMENT_LEADING,  true,  fmtScrollInactiveSub_);
    ok &= mk(titleFamily, std::clamp(artistPx * 0.76f, 15.0f, 30.0f), titleBoldW, DWRITE_TEXT_ALIGNMENT_LEADING, false, fmtMiniTitle_);
    ok &= mk(titleFamily, std::clamp(artistPx * 0.60f, 13.0f, 24.0f), titleBaseW, DWRITE_TEXT_ALIGNMENT_LEADING, false, fmtMiniArtist_);

    cachedFontFamily_ = titleFamily;
    cachedFontWeight_ = cfg.fontWeight;
    cachedLyricsFontFamily_ = lyricFamily;
    cachedLyricsFontWeight_ = cfg.lyricsFontWeight;
    cachedTitlePx_ = titlePx;
    cachedArtistPx_ = artistPx;
    cachedLyricsPx_ = lyricPx;
    cachedTimePx_ = timePx;
    cachedLinesPtr_ = nullptr; // Invalidate wrapped lyric height cache
    return ok;
}

void GpuRenderer::ensureTextFormats(const RenderConfig& cfg) {
    std::wstring fam = cfg.fontFamily.empty() ? L"Microsoft YaHei UI" : cfg.fontFamily;
    std::wstring lyrFam = cfg.lyricsFontFamily.empty() ? fam : cfg.lyricsFontFamily;
    if (fam != cachedFontFamily_ ||
        cfg.fontWeight != cachedFontWeight_ ||
        lyrFam != cachedLyricsFontFamily_ ||
        cfg.lyricsFontWeight != cachedLyricsFontWeight_ ||
        std::abs(cfg.titleFontSize - cachedTitlePx_) > 0.2f ||
        std::abs(cfg.artistFontSize - cachedArtistPx_) > 0.2f ||
        std::abs(cfg.lyricsFontSize - cachedLyricsPx_) > 0.2f ||
        std::abs(cfg.timeFontSize - cachedTimePx_) > 0.2f) {
        createTextFormats(cfg);
    }
}

bool GpuRenderer::resize(int width, int height, std::wstring& outError) {
    width = std::max(64, width & ~1);
    height = std::max(64, height & ~1);
    if (width == width_ && height == height_) return true;
    width_ = width;
    height_ = height;
    if (!createRenderTargets(outError)) return false;
    cachedTitlePx_ = -1.0f; // Force rebuild on next frame with new scale
    rebuildBackground(getColorPreset(ColorPresetId::Ice, autoAccent_), lastBlurStrength_);
    return true;
}

static bool decodeImageWicPBGRA(
    IWICImagingFactory* wic,
    const std::wstring& imagePath,
    std::vector<uint8_t>& outPixels,
    UINT& outW,
    UINT& outH) {
    outPixels.clear();
    outW = outH = 0;
    if (!wic || imagePath.empty()) return false;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(wic->CreateDecoderFromFilename(
            imagePath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, decoder.put()))) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.put()))) return false;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(conv.put()))) return false;
    if (FAILED(conv->Initialize(frame.get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return false;
    }
    conv->GetSize(&outW, &outH);
    if (outW == 0 || outH == 0) return false;
    outPixels.resize(static_cast<size_t>(outW) * outH * 4);
    if (FAILED(conv->CopyPixels(nullptr, outW * 4, static_cast<UINT>(outPixels.size()), outPixels.data()))) {
        outPixels.clear();
        return false;
    }
    return true;
}

bool GpuRenderer::setCoverImage(const std::wstring& imagePath) {
    d2dCoverBitmap_.reset();
    coverTex_.reset();
    coverSrv_.reset();
    hasCover_ = false;
    coverSrcW_ = 1;
    coverSrcH_ = 1;

    std::vector<uint8_t> pixels;
    UINT w = 0, h = 0;
    if (decodeImageWicPBGRA(wicFactory_.get(), imagePath, pixels, w, h)) {
        coverSrcW_ = static_cast<int>(w);
        coverSrcH_ = static_cast<int>(h);
        autoAccent_ = computeVibrantAccent(pixels, coverSrcW_, coverSrcH_);
        coverDeepBg_ = computeDeepAmbientBg(pixels, coverSrcW_, coverSrcH_);

        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA initData{pixels.data(), w * 4, 0};
        if (SUCCEEDED(device_->CreateTexture2D(&td, &initData, coverTex_.put()))) {
            device_->CreateShaderResourceView(coverTex_.get(), nullptr, coverSrv_.put());
        }

        D2D1_BITMAP_PROPERTIES props{};
        props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
        props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        props.dpiX = 96.0f;
        props.dpiY = 96.0f;
        if (SUCCEEDED(d2dCtx_->CreateBitmap(D2D1::SizeU(w, h), pixels.data(), w * 4, &props, d2dCoverBitmap_.put()))) {
            hasCover_ = true;
        }
    }
    return hasCover_;
}

bool GpuRenderer::setBackgroundImage(const std::wstring& imagePath, const ColorPreset& fallbackTheme) {
    bgSrcTex_.reset();
    bgSrcSrv_.reset();
    hasBgImage_ = false;
    bgSrcW_ = 1;
    bgSrcH_ = 1;

    std::vector<uint8_t> pixels;
    UINT w = 0, h = 0;
    if (decodeImageWicPBGRA(wicFactory_.get(), imagePath, pixels, w, h)) {
        bgSrcW_ = static_cast<int>(w);
        bgSrcH_ = static_cast<int>(h);
        if (!hasCover_) {
            autoAccent_ = computeVibrantAccent(pixels, bgSrcW_, bgSrcH_);
            coverDeepBg_ = computeDeepAmbientBg(pixels, bgSrcW_, bgSrcH_);
        }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        D3D11_SUBRESOURCE_DATA initData{};
        initData.pSysMem = pixels.data();
        initData.SysMemPitch = w * 4;

        if (SUCCEEDED(device_->CreateTexture2D(&td, &initData, bgSrcTex_.put())) &&
            SUCCEEDED(device_->CreateShaderResourceView(bgSrcTex_.get(), nullptr, bgSrcSrv_.put()))) {
            hasBgImage_ = true;
        }
    }

    rebuildBackground(fallbackTheme, lastBlurStrength_);
    return hasBgImage_;
}

void GpuRenderer::runBlurPass(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, int w, int h, float dx, float dy) {
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
    ctx_->RSSetViewports(1, &vp);
    ctx_->OMSetRenderTargets(1, &dst, nullptr);
    ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

    BlurCBData cb{dx / static_cast<float>(w), dy / static_cast<float>(h), 0.0f, 0.0f};
    ctx_->UpdateSubresource(cbBlur_.get(), 0, nullptr, &cb, 0, 0);

    ID3D11Buffer* cbs[] = { cbBlur_.get() };
    ID3D11SamplerState* samps[] = { linClampSamp_.get() };
    ctx_->VSSetShader(vsFullscreen_.get(), nullptr, 0);
    ctx_->PSSetShader(psBlur_.get(), nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 1, cbs);
    ctx_->PSSetSamplers(0, 1, samps);
    ctx_->PSSetShaderResources(0, 1, &src);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->Draw(3, 0);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx_->PSSetShaderResources(0, 1, &nullSrv);
}

void GpuRenderer::rebuildBackground(const ColorPreset& theme, float blurStrength) {
    lastBlurStrength_ = std::clamp(blurStrength, 0.0f, 2.5f);
    if (!ctx_ || !bgBlurA_.rtv) return;

    ctx_->RSSetState(noCullRast_.get());
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(bgBlurB_.w), static_cast<float>(bgBlurB_.h), 0, 1};
    ctx_->RSSetViewports(1, &vp);
    ID3D11RenderTargetView* rtv = bgBlurB_.rtv.get();
    ctx_->OMSetRenderTargets(1, &rtv, nullptr);
    ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

    CoverFillCBData cb{};
    cb.srcW = static_cast<float>(bgSrcW_);
    cb.srcH = static_cast<float>(bgSrcH_);
    cb.dstW = static_cast<float>(width_);
    cb.dstH = static_cast<float>(height_);
    cb.hasCover = hasBgImage_ ? 1.0f : 0.0f;
    cb.fbInnerR = theme.bgRampInner.r;
    cb.fbInnerG = theme.bgRampInner.g;
    cb.fbInnerB = theme.bgRampInner.b;
    cb.fbOuterR = theme.bgRampOuter.r;
    cb.fbOuterG = theme.bgRampOuter.g;
    cb.fbOuterB = theme.bgRampOuter.b;
    ctx_->UpdateSubresource(cbCoverFill_.get(), 0, nullptr, &cb, 0, 0);

    ID3D11Buffer* cbs[] = { cbCoverFill_.get() };
    ID3D11SamplerState* samps[] = { linClampSamp_.get() };
    ID3D11ShaderResourceView* srv = bgSrcSrv_.get();
    ctx_->VSSetShader(vsFullscreen_.get(), nullptr, 0);
    ctx_->PSSetShader(psBgFill_.get(), nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 1, cbs);
    ctx_->PSSetSamplers(0, 1, samps);
    ctx_->PSSetShaderResources(0, 1, &srv);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->Draw(3, 0);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx_->PSSetShaderResources(0, 1, &nullSrv);

    // Crisp gentle AE Gaussian Blur 2 at half-res (matches anime lineart visibility in D:\Videos!)
    if (hasBgImage_ && lastBlurStrength_ > 0.04f) {
        float radii[2] = {1.15f, 2.05f};
        for (float r : radii) {
            float rad = r * lastBlurStrength_;
            runBlurPass(bgBlurB_.srv.get(), bgBlurA_.rtv.get(), bgBlurA_.w, bgBlurA_.h, rad, 0.0f);
            runBlurPass(bgBlurA_.srv.get(), bgBlurB_.rtv.get(), bgBlurB_.w, bgBlurB_.h, 0.0f, rad);
        }
    }
}

void GpuRenderer::drawHudOverlay(
    const TrackMetadata& meta,
    const RenderConfig& cfg,
    const FrameParams& fp,
    const ColorPreset& theme) {

    if (!d2dCtx_ || !hudD2dTarget_) return;

    float W = static_cast<float>(width_);
    float H = static_cast<float>(height_);
    float s = H / 1080.0f;

    d2dCtx_->SetTarget(hudD2dTarget_.get());
    d2dCtx_->BeginDraw();
    d2dCtx_->Clear(D2D1::ColorF(0, 0, 0, 0));

    // Exact AE Main Comp geometry (1920x1080):
    // Progress Bar: (60, 1020) -> (1860, 1020)
    // Cover Art: Bottom-Left anchor (59, 996) (+28px when progress bar hidden!), size = 400 * coverArtScalePct / 100 (50% = 200x200)
    float marginX = 59.0f * s;
    float barY = 1020.0f * s;
    float coverSize = (400.0f * std::clamp(cfg.coverArtScalePct, 15.0f, 100.0f) / 100.0f) * s;
    float coverX = marginX;
    float bottomAnchorY = (cfg.showProgressBar ? 996.0f : 1024.0f) * s;
    float coverY = bottomAnchorY - coverSize;

    // Resolve text color (0=Follow Preset AE Titles Color, 1=Pure White, 2=Custom RGB)
    Float3 txtCol = theme.titlesColor;
    if (cfg.textColorMode == 1) txtCol = {1.0f, 1.0f, 1.0f};
    else if (cfg.textColorMode == 2) txtCol = cfg.customTextColor;

    // 1. Cover Art (exact AE crisp square at bottom-left, no heavy mud shadow!)
    bool coverVisible = cfg.showCoverArt && d2dCoverBitmap_;
    if (coverVisible) {
        D2D1_SIZE_F bmpSize = d2dCoverBitmap_->GetSize();
        float side = std::min(bmpSize.width, bmpSize.height);
        float sx = (bmpSize.width - side) * 0.5f;
        float sy = (bmpSize.height - side) * 0.5f;
        D2D1_RECT_F srcRect = D2D1::RectF(sx, sy, sx + side, sy + side);
        D2D1_RECT_F dstRect = D2D1::RectF(coverX, coverY, coverX + coverSize, coverY + coverSize);
        d2dCtx_->DrawBitmap(d2dCoverBitmap_.get(), &dstRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRect);
    }

    // 2. Artist Name & Track Title (exact AE Titles comp expression: px = 59 + coverSize + 25)
    ComPtr<ID2D1SolidColorBrush> mainTxtBrush;
    ComPtr<ID2D1SolidColorBrush> artistBrush;
    ComPtr<ID2D1SolidColorBrush> shadowTextBrush;
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(txtCol.r, txtCol.g, txtCol.b, 0.98f), mainTxtBrush.put());
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(txtCol.r, txtCol.g, txtCol.b, 0.90f), artistBrush.put());
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.36f), shadowTextBrush.put());

    float titleH = std::clamp(cfg.titleFontSize, 16.0f, 110.0f) * s;
    float artistH = std::clamp(cfg.artistFontSize, 12.0f, 72.0f) * s;
    float timeH = std::clamp(cfg.timeFontSize, 14.0f, 72.0f) * s;

    if (cfg.showTitles) {
        float textX = coverVisible ? (coverX + coverSize + 26.0f * s) : marginX;
        float textMaxW = W - textX - 185.0f * s;

        if (!meta.title.empty()) {
            D2D1_RECT_F titleRect = D2D1::RectF(textX, bottomAnchorY - titleH * 1.18f, textX + textMaxW, bottomAnchorY + 12.0f * s);
            D2D1_RECT_F titleShadow = D2D1::RectF(titleRect.left + 1.5f * s, titleRect.top + 1.5f * s,
                                                  titleRect.right + 1.5f * s, titleRect.bottom + 1.5f * s);
            d2dCtx_->DrawText(meta.title.c_str(), static_cast<UINT32>(meta.title.size()),
                              fmtTitle_.get(), &titleShadow, shadowTextBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            d2dCtx_->DrawText(meta.title.c_str(), static_cast<UINT32>(meta.title.size()),
                              fmtTitle_.get(), &titleRect, mainTxtBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        if (!meta.artist.empty()) {
            float artBottom = bottomAnchorY - titleH * 1.16f - 4.0f * s;
            D2D1_RECT_F artRect = D2D1::RectF(textX, artBottom - artistH * 1.25f, textX + textMaxW, artBottom + 6.0f * s);
            D2D1_RECT_F artShadow = D2D1::RectF(artRect.left + 1.2f * s, artRect.top + 1.2f * s,
                                                artRect.right + 1.2f * s, artRect.bottom + 1.2f * s);
            d2dCtx_->DrawText(meta.artist.c_str(), static_cast<UINT32>(meta.artist.size()),
                              fmtArtist_.get(), &artShadow, shadowTextBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            d2dCtx_->DrawText(meta.artist.c_str(), static_cast<UINT32>(meta.artist.size()),
                              fmtArtist_.get(), &artRect, artistBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // 3. Time Display (exact AE bottom-right MM:SS aligned with bottomAnchorY)
    if (cfg.showTime) {
        std::wstring timeStr = formatTimeMMSS(fp.timeSec);
        D2D1_RECT_F timeRect = D2D1::RectF(W - marginX - 280.0f * s, bottomAnchorY - timeH * 1.25f,
                                           W - marginX, bottomAnchorY + 10.0f * s);
        D2D1_RECT_F timeShadow = D2D1::RectF(timeRect.left + 1.2f * s, timeRect.top + 1.2f * s,
                                             timeRect.right + 1.2f * s, timeRect.bottom + 1.2f * s);
        d2dCtx_->DrawText(timeStr.c_str(), static_cast<UINT32>(timeStr.size()),
                          fmtTime_.get(), &timeShadow, shadowTextBrush.get());
        d2dCtx_->DrawText(timeStr.c_str(), static_cast<UINT32>(timeStr.size()),
                          fmtTime_.get(), &timeRect, mainTxtBrush.get());
    }

    // 4. Progress Bar + Playhead 1 & Playhead 2 (exact AE: 60..1860 @ y=1020, 50% track + 100% laser + 30% glow dot!)
    if (cfg.showProgressBar) {
        float x0 = 60.0f * s;
        float x1 = W - 60.0f * s;
        float thick = std::clamp(cfg.progressBarThick, 1.0f, 8.0f) * s;
        float progress = (fp.durationSec > 1e-4) ? static_cast<float>(std::clamp(fp.timeSec / fp.durationSec, 0.0, 1.0)) : 0.0f;
        float px = x0 + (x1 - x0) * progress;

        // Track line (AE Progress Bar [3]: Opacity = 50%)
        ComPtr<ID2D1SolidColorBrush> trackBrush;
        d2dCtx_->CreateSolidColorBrush(
            D2D1::ColorF(theme.progressColor.r, theme.progressColor.g, theme.progressColor.b, 0.44f), trackBrush.put());
        d2dCtx_->DrawLine(D2D1::Point2F(x0, barY), D2D1::Point2F(x1, barY), trackBrush.get(), thick * 0.92f);

        // Filled laser line (AE Progress Bar [2]: soft outer glow + crisp core)
        ComPtr<ID2D1SolidColorBrush> glowLineBrush;
        d2dCtx_->CreateSolidColorBrush(
            D2D1::ColorF(theme.progressColor.r, theme.progressColor.g, theme.progressColor.b, 0.36f), glowLineBrush.put());
        d2dCtx_->DrawLine(D2D1::Point2F(x0, barY), D2D1::Point2F(px, barY), glowLineBrush.get(), thick * 2.4f);

        ComPtr<ID2D1SolidColorBrush> activeBrush;
        d2dCtx_->CreateSolidColorBrush(
            D2D1::ColorF(std::min(1.0f, theme.progressColor.r + 0.25f),
                         std::min(1.0f, theme.progressColor.g + 0.25f),
                         std::min(1.0f, theme.progressColor.b + 0.25f), 0.98f),
            activeBrush.put());
        d2dCtx_->DrawLine(D2D1::Point2F(x0, barY), D2D1::Point2F(px, barY), activeBrush.get(), thick);

        // Playhead: customizable glowing outer ring + shooting-star meteor trail
        drawPlayheadFx(x0, px, barY, thick, s, fp.timeSec, cfg, theme, txtCol);
    }

    // 5. Lyrics Overlay (TopCenter or BottomCenter with FULL auto-wrap & dynamic multi-line height!)
    if (cfg.lyricsPos != LyricsPosition::Hidden && fp.lyric.opacity > 0.01f && !fp.lyric.primary.empty()) {
        float a = fp.lyric.opacity;
        float slidePx = fp.lyric.slideOffset * 18.0f * s;
        float lyLeft = (cfg.lyricsPos == LyricsPosition::TopCenter) ? (110.0f * s) : (520.0f * s);
        float lyRight = (cfg.lyricsPos == LyricsPosition::TopCenter) ? (W - 110.0f * s) : (W - 220.0f * s);
        float lyMaxW = std::max(120.0f * s, lyRight - lyLeft);

        ComPtr<IDWriteTextLayout> mainLayout;
        dwriteFactory_->CreateTextLayout(
            fp.lyric.primary.c_str(), static_cast<UINT32>(fp.lyric.primary.size()),
            fmtLyricMain_.get(), lyMaxW, 380.0f * s, mainLayout.put());
        DWRITE_TEXT_METRICS mMain{};
        if (mainLayout) mainLayout->GetMetrics(&mMain);
        float mainH = std::max(24.0f * s, std::ceil(mMain.height));

        ComPtr<IDWriteTextLayout> subLayout;
        float subH = 0.0f;
        if (!fp.lyric.secondary.empty()) {
            dwriteFactory_->CreateTextLayout(
                fp.lyric.secondary.c_str(), static_cast<UINT32>(fp.lyric.secondary.size()),
                fmtLyricSub_.get(), lyMaxW, 260.0f * s, subLayout.put());
            DWRITE_TEXT_METRICS mSub{};
            if (subLayout) subLayout->GetMetrics(&mSub);
            subH = std::max(18.0f * s, std::ceil(mSub.height));
        }

        float gapSub = subLayout ? (6.0f * s) : 0.0f;
        float totalH = mainH + gapSub + subH;
        float lyY = (cfg.lyricsPos == LyricsPosition::TopCenter)
                        ? (44.0f * s)
                        : std::min(905.0f * s, (cfg.showProgressBar ? 992.0f : 1036.0f) * s - totalH);
        lyY += slidePx;

        ComPtr<ID2D1SolidColorBrush> lyMainBrush;
        ComPtr<ID2D1SolidColorBrush> lySubBrush;
        ComPtr<ID2D1SolidColorBrush> lyShadowBrush;
        d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(txtCol.r, txtCol.g, txtCol.b, 0.96f * a), lyMainBrush.put());
        d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(txtCol.r * 0.92f, txtCol.g * 0.95f, txtCol.b, 0.80f * a), lySubBrush.put());
        d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.50f * a), lyShadowBrush.put());

        if (mainLayout) {
            d2dCtx_->DrawTextLayout(D2D1::Point2F(lyLeft + 2.0f * s, lyY + 2.0f * s), mainLayout.get(), lyShadowBrush.get());
            d2dCtx_->DrawTextLayout(D2D1::Point2F(lyLeft, lyY), mainLayout.get(), lyMainBrush.get());
        }
        if (subLayout) {
            float subY = lyY + mainH + gapSub;
            d2dCtx_->DrawTextLayout(D2D1::Point2F(lyLeft + 1.5f * s, subY + 1.5f * s), subLayout.get(), lyShadowBrush.get());
            d2dCtx_->DrawTextLayout(D2D1::Point2F(lyLeft, subY), subLayout.get(), lySubBrush.get());
        }
    }

    d2dCtx_->EndDraw();
    d2dCtx_->SetTarget(nullptr);
}

void GpuRenderer::drawSplitLyricsHud(
    const TrackMetadata& meta,
    const RenderConfig& cfg,
    const FrameParams& fp,
    const ColorPreset& theme) {

    if (!d2dCtx_ || !hudD2dTarget_) return;

    float W = static_cast<float>(width_);
    float H = static_cast<float>(height_);
    float s = H / 1080.0f;
    bool isDiscMode = (cfg.templateId == VisualTemplateId::CircularPureBars);

    d2dCtx_->SetTarget(hudD2dTarget_.get());
    d2dCtx_->BeginDraw();
    d2dCtx_->Clear(D2D1::ColorF(0, 0, 0, 0));

    Float3 txtCol = (cfg.textColorMode == 2) ? cfg.customTextColor : Float3{1.0f, 1.0f, 1.0f};
    if (cfg.textColorMode == 0) txtCol = theme.titlesColor;

    ComPtr<ID2D1SolidColorBrush> whiteBrush;
    ComPtr<ID2D1SolidColorBrush> metaBrush;
    ComPtr<ID2D1SolidColorBrush> shadowBrush;
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(txtCol.r, txtCol.g, txtCol.b, 0.98f), whiteBrush.put());
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(txtCol.r * 0.78f, txtCol.g * 0.85f, txtCol.b * 0.95f, 0.72f), metaBrush.put());
    d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.42f), shadowBrush.put());

    // Template 3 (Disc Mode): Draw crisp rotating circular album cover inside the radial capsule ring!
    if (isDiscMode && cfg.showCoverArt && d2dCoverBitmap_) {
        float cx = W * 0.285f;
        float cy = H * 0.49f;
        float discR = H * (cfg.circleRadius * 0.72f);

        // Soft drop shadow behind circular cover disc
        ComPtr<ID2D1SolidColorBrush> discShad;
        d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.35f), discShad.put());
        d2dCtx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 6.0f * s), discR + 4.0f * s, discR + 4.0f * s), discShad.get());

        // Circular clipping geometry
        ComPtr<ID2D1EllipseGeometry> clipGeo;
        d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), discR, discR), clipGeo.put());
        ComPtr<ID2D1Layer> layer;
        d2dCtx_->CreateLayer(layer.put());
        d2dCtx_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.get()), layer.get());

        // Gentle vinyl rotation
        float angleDeg = static_cast<float>(fp.timeSec * cfg.rotationSpeedDeg);
        d2dCtx_->SetTransform(D2D1::Matrix3x2F::Rotation(angleDeg, D2D1::Point2F(cx, cy)));

        D2D1_SIZE_F bmpSize = d2dCoverBitmap_->GetSize();
        float side = std::min(bmpSize.width, bmpSize.height);
        float sx = (bmpSize.width - side) * 0.5f;
        float sy = (bmpSize.height - side) * 0.5f;
        D2D1_RECT_F srcRect = D2D1::RectF(sx, sy, sx + side, sy + side);
        D2D1_RECT_F dstRect = D2D1::RectF(cx - discR, cy - discR, cx + discR, cy + discR);
        d2dCtx_->DrawBitmap(d2dCoverBitmap_.get(), &dstRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &srcRect);

        d2dCtx_->SetTransform(D2D1::Matrix3x2F::Identity());
        d2dCtx_->PopLayer();

        // Subtle crisp circular border rim
        ComPtr<ID2D1SolidColorBrush> rimBrush;
        d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.22f), rimBrush.put());
        d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), discR, discR), rimBrush.get(), 2.0f * s);
    }

    // === Right Panel Header (x = 52% .. 95%) ===
    float rightX = W * 0.520f;
    float rightW = W * 0.435f;

    if (cfg.showTitles) {
        if (!meta.title.empty()) {
            D2D1_RECT_F tRect = D2D1::RectF(rightX, 92.0f * s, rightX + rightW, 146.0f * s);
            D2D1_RECT_F tShad = D2D1::RectF(tRect.left + 2.0f * s, tRect.top + 2.0f * s, tRect.right + 2.0f * s, tRect.bottom + 2.0f * s);
            d2dCtx_->DrawText(meta.title.c_str(), static_cast<UINT32>(meta.title.size()), fmtSplitTitle_.get(), &tShad, shadowBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            d2dCtx_->DrawText(meta.title.c_str(), static_cast<UINT32>(meta.title.size()), fmtSplitTitle_.get(), &tRect, whiteBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        std::wstring metaLine;
        if (!meta.album.empty()) metaLine += L"专辑: " + meta.album + L"    ";
        if (!meta.artist.empty()) metaLine += L"歌手: " + meta.artist;
        if (!metaLine.empty()) {
            D2D1_RECT_F mRect = D2D1::RectF(rightX, 148.0f * s, rightX + rightW, 184.0f * s);
            d2dCtx_->DrawText(metaLine.c_str(), static_cast<UINT32>(metaLine.size()), fmtSplitMeta_.get(), &mRect, metaBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }

    // === Right Panel Multi-Line Smooth Scrolling Lyrics (y = 19.5% .. 82%, FULL Auto-Wrap with Cached Real Heights!) ===
    if (cfg.lyricsPos != LyricsPosition::Hidden && fp.scrollLyrics.allLines && !fp.scrollLyrics.allLines->empty()) {
        const auto& lines = *fp.scrollLyrics.allLines;
        int n = static_cast<int>(lines.size());
        float clipTop = H * 0.195f;
        float clipBot = H * 0.820f;
        float focusY  = H * 0.455f;

        float lyrScale = std::clamp(cfg.lyricsFontSize / 34.0f, 0.65f, 1.85f);
        auto measureTextH = [&](const std::wstring& txt, IDWriteTextFormat* fmt) -> float {
            if (txt.empty() || !fmt) return 0.0f;
            ComPtr<IDWriteTextLayout> lay;
            if (FAILED(dwriteFactory_->CreateTextLayout(txt.c_str(), static_cast<UINT32>(txt.size()), fmt, rightW, 1200.0f * s, lay.put()))) {
                return 36.0f * s * lyrScale;
            }
            DWRITE_TEXT_METRICS m{};
            lay->GetMetrics(&m);
            return std::max(20.0f * s, std::ceil(m.height));
        };

        // Rebuild cached wrapped height table only when lyrics/width/font change (zero overhead at 300+ FPS!)
        if (cachedLinesPtr_ != fp.scrollLyrics.allLines ||
            cachedLinesCount_ != lines.size() ||
            std::abs(cachedLayoutWidth_ - rightW) > 0.5f ||
            std::abs(cachedLayoutFontKey_ - cfg.lyricsFontSize) > 0.1f ||
            cachedLayoutFamily_ != cachedLyricsFontFamily_ ||
            cachedLayoutWeight_ != cachedLyricsFontWeight_) {
            cachedLineMetrics_.resize(n);
            for (int i = 0; i < n; ++i) {
                cachedLineMetrics_[i].hInactiveMain = measureTextH(lines[i].primary, fmtScrollInactive_.get());
                cachedLineMetrics_[i].hInactiveSub  = measureTextH(lines[i].secondary, fmtScrollInactiveSub_.get());
                cachedLineMetrics_[i].hActiveMain   = measureTextH(lines[i].primary, fmtScrollActive_.get());
                cachedLineMetrics_[i].hActiveSub    = measureTextH(lines[i].secondary, fmtScrollActiveSub_.get());
            }
            cachedLinesPtr_ = fp.scrollLyrics.allLines;
            cachedLinesCount_ = lines.size();
            cachedLayoutWidth_ = rightW;
            cachedLayoutFontKey_ = cfg.lyricsFontSize;
            cachedLayoutFamily_ = cachedLyricsFontFamily_;
            cachedLayoutWeight_ = cachedLyricsFontWeight_;
        }

        float gapSub = 6.0f * s * lyrScale;
        float gapBetween = 22.0f * s * lyrScale;
        std::vector<float> blockH(n, 56.0f * s * lyrScale);
        std::vector<float> cumY(n + 1, 0.0f);
        for (int i = 0; i < n; ++i) {
            bool isActive = (i == fp.scrollLyrics.activeIndex);
            const auto& bm = cachedLineMetrics_[i];
            float h1 = isActive ? bm.hActiveMain : bm.hInactiveMain;
            float h2 = isActive ? bm.hActiveSub  : bm.hInactiveSub;
            blockH[i] = h1 + (h2 > 0.5f ? (gapSub + h2) : 0.0f) + gapBetween;
            cumY[i + 1] = cumY[i] + blockH[i];
        }

        // Interpolate smooth continuous scroll Y target from smoothScrollIdx
        double fIdx = std::clamp(fp.scrollLyrics.smoothScrollIdx, 0.0, static_cast<double>(std::max(0, n - 1)));
        int lo = static_cast<int>(std::floor(fIdx));
        int hi = std::min(n - 1, lo + 1);
        double frac = fIdx - lo;
        float loCenter = cumY[lo] + (blockH[lo] - gapBetween) * 0.5f;
        float hiCenter = cumY[hi] + (blockH[hi] - gapBetween) * 0.5f;
        float scrollCenterY = static_cast<float>(loCenter + (hiCenter - loCenter) * frac);

        d2dCtx_->PushAxisAlignedClip(D2D1::RectF(rightX - 10.0f * s, clipTop, rightX + rightW + 20.0f * s, clipBot), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        for (int i = 0; i < n; ++i) {
            float yTop = focusY + (cumY[i] - scrollCenterY);
            float yBot = yTop + blockH[i];
            if (yBot < clipTop - 40.0f * s || yTop > clipBot + 40.0f * s) continue;

            bool isActive = (i == fp.scrollLyrics.activeIndex);
            float distFromFocus = std::abs(static_cast<float>(i) - static_cast<float>(fIdx));
            float activeBlend = std::clamp(1.0f - distFromFocus, 0.0f, 1.0f);

            float alphaMain = isActive ? (0.85f + 0.15f * fp.scrollLyrics.activeHighlight)
                                       : std::clamp(0.46f - distFromFocus * 0.06f, 0.16f, 0.46f);
            float alphaSub  = isActive ? (0.80f + 0.16f * fp.scrollLyrics.activeHighlight)
                                       : (alphaMain * 0.85f);

            ComPtr<ID2D1SolidColorBrush> mainBr;
            ComPtr<ID2D1SolidColorBrush> subBr;
            float mixB = 0.86f + 0.14f * activeBlend;
            d2dCtx_->CreateSolidColorBrush(
                D2D1::ColorF(txtCol.r * mixB, txtCol.g * mixB, txtCol.b * mixB, alphaMain),
                mainBr.put());
            d2dCtx_->CreateSolidColorBrush(
                D2D1::ColorF(txtCol.r * (mixB * 0.94f), txtCol.g * (mixB * 0.96f), txtCol.b * mixB, alphaSub),
                subBr.put());

            IDWriteTextFormat* fMain = isActive ? fmtScrollActive_.get() : fmtScrollInactive_.get();
            IDWriteTextFormat* fSub  = isActive ? fmtScrollActiveSub_.get() : fmtScrollInactiveSub_.get();
            const auto& bm = cachedLineMetrics_[i];
            float h1 = isActive ? bm.hActiveMain : bm.hInactiveMain;

            if (!lines[i].primary.empty()) {
                ComPtr<IDWriteTextLayout> lay1;
                if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                        lines[i].primary.c_str(), static_cast<UINT32>(lines[i].primary.size()),
                        fMain, rightW, 1200.0f * s, lay1.put()))) {
                    if (isActive) {
                        d2dCtx_->DrawTextLayout(D2D1::Point2F(rightX + 1.5f * s, yTop + 1.5f * s), lay1.get(), shadowBrush.get());
                    }
                    d2dCtx_->DrawTextLayout(D2D1::Point2F(rightX, yTop), lay1.get(), mainBr.get());
                }
            }

            if (!lines[i].secondary.empty()) {
                ComPtr<IDWriteTextLayout> lay2;
                if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                        lines[i].secondary.c_str(), static_cast<UINT32>(lines[i].secondary.size()),
                        fSub, rightW, 1200.0f * s, lay2.put()))) {
                    d2dCtx_->DrawTextLayout(D2D1::Point2F(rightX, yTop + h1 + gapSub), lay2.get(), subBr.get());
                }
            }
        }

        d2dCtx_->PopAxisAlignedClip();
    } else if (cfg.lyricsPos != LyricsPosition::Hidden) {
        D2D1_RECT_F emptyR = D2D1::RectF(rightX, H * 0.45f, rightX + rightW, H * 0.52f);
        d2dCtx_->DrawText(L"纯音乐，请欣赏", 7, fmtScrollInactive_.get(), &emptyR, metaBrush.get());
    }

    // === Sleek Minimal Bottom Progress Bar & Mini Track Info (y = 92% .. 99%) ===
    if (cfg.showProgressBar) {
        float barY = H * 0.926f;
        float x0 = 42.0f * s;
        float x1 = W - 42.0f * s;
        float progress = (fp.durationSec > 1e-4) ? static_cast<float>(std::clamp(fp.timeSec / fp.durationSec, 0.0, 1.0)) : 0.0f;
        float px = x0 + (x1 - x0) * progress;
        float thick = std::clamp(cfg.progressBarThick, 1.0f, 6.0f) * s;

        ComPtr<ID2D1SolidColorBrush> trackBr;
        ComPtr<ID2D1SolidColorBrush> fillBr;
        d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f), trackBr.put());
        d2dCtx_->CreateSolidColorBrush(D2D1::ColorF(theme.progressColor.r, theme.progressColor.g, theme.progressColor.b, 0.92f), fillBr.put());
        d2dCtx_->DrawLine(D2D1::Point2F(x0, barY), D2D1::Point2F(x1, barY), trackBr.get(), std::max(1.2f * s, thick * 0.85f));
        d2dCtx_->DrawLine(D2D1::Point2F(x0, barY), D2D1::Point2F(px, barY), fillBr.get(), thick);
        drawPlayheadFx(x0, px, barY, thick, s, fp.timeSec, cfg, theme, txtCol);
    }

    // Bottom-left mini title/artist & bottom-right time
    if (cfg.showTitles) {
        float infoY = H * 0.938f;
        if (!meta.title.empty()) {
            D2D1_RECT_F mt = D2D1::RectF(42.0f * s, infoY, W * 0.55f, infoY + 28.0f * s);
            d2dCtx_->DrawText(meta.title.c_str(), static_cast<UINT32>(meta.title.size()), fmtMiniTitle_.get(), &mt, whiteBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (!meta.artist.empty()) {
            D2D1_RECT_F ma = D2D1::RectF(42.0f * s, infoY + 26.0f * s, W * 0.55f, infoY + 52.0f * s);
            d2dCtx_->DrawText(meta.artist.c_str(), static_cast<UINT32>(meta.artist.size()), fmtMiniArtist_.get(), &ma, metaBrush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }
    if (cfg.showTime) {
        std::wstring tStr = formatTimeMMSS(fp.timeSec) + L" / " + formatTimeMMSS(fp.durationSec);
        D2D1_RECT_F tr = D2D1::RectF(W - 260.0f * s, H * 0.942f, W - 42.0f * s, H * 0.985f);
        d2dCtx_->DrawText(tStr.c_str(), static_cast<UINT32>(tStr.size()), fmtTime_.get(), &tr, metaBrush.get());
    }

    d2dCtx_->EndDraw();
    d2dCtx_->SetTarget(nullptr);
}

void GpuRenderer::drawPlayheadFx(
    float x0, float px, float barY, float thick, float s, double timeSec,
    const RenderConfig& cfg, const ColorPreset& theme, const Float3& coreCol) {

    auto mixWhite = [](const Float3& c, float t) -> Float3 {
        return {
            c.r + (1.0f - c.r) * t,
            c.g + (1.0f - c.g) * t,
            c.b + (1.0f - c.b) * t
        };
    };
    auto hash01 = [](uint32_t x) -> float {
        x ^= x >> 16;
        x *= 0x7feb352dU;
        x ^= x >> 15;
        x *= 0x846ca68bU;
        x ^= x >> 16;
        return static_cast<float>(x & 0x00FFFFFFU) / 16777215.0f;
    };

    float ringAmt = std::clamp(cfg.playheadRingStrength, 0.0f, 2.0f);
    float trailAmt = std::clamp(cfg.playheadTrailStrength, 0.0f, 2.0f);
    // Pure opacity scaling in [0, 1] (zero dark backing, so low values simply fade softly!),
    // with extra radiance/reach boost above 1.0 up to 2.0.
    float ringOpac = std::clamp(ringAmt, 0.0f, 1.0f);
    float ringBoost = std::max(0.0f, ringAmt - 1.0f);
    float trailOpac = std::clamp(trailAmt, 0.0f, 1.0f);
    float trailBoost = std::max(0.0f, trailAmt - 1.0f);

    Float3 fxCol{
        theme.progressColor.r * 0.55f + theme.spectrumColor.r * 0.45f,
        theme.progressColor.g * 0.55f + theme.spectrumColor.g * 0.45f,
        theme.progressColor.b * 0.55f + theme.spectrumColor.b * 0.45f
    };
    if (cfg.playheadColorMode == 1) {
        fxCol = {1.0f, 1.0f, 1.0f};
    } else if (cfg.playheadColorMode == 2) {
        fxCol = cfg.customPlayheadColor;
    }

    float dotR = std::clamp(thick * 2.05f, 5.8f * s, 10.5f * s);
    float ringR = dotR + std::max(3.8f * s, thick * 0.95f);

    // Helper: fill a streamlined concave-tapered meteor cone from needle point tipX to rounded head at headX
    auto fillMeteorCone = [&](float tipX, float headX, float headHalfH, ID2D1Brush* brush) {
        if (!brush || headX - tipX <= 1.0f || headHalfH <= 0.3f) return;
        ComPtr<ID2D1PathGeometry> geo;
        if (FAILED(d2dFactory_->CreatePathGeometry(geo.put()))) return;
        ComPtr<ID2D1GeometrySink> sink;
        if (FAILED(geo->Open(sink.put()))) return;

        float ctrlX = tipX + (headX - tipX) * 0.66f;
        sink->BeginFigure(D2D1::Point2F(tipX, barY), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(ctrlX, barY - headHalfH * 0.24f),
            D2D1::Point2F(headX, barY - headHalfH)));
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(headX, barY + headHalfH),
            D2D1::SizeF(headHalfH * 0.65f, headHalfH),
            0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE,
            D2D1_ARC_SIZE_SMALL));
        sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(
            D2D1::Point2F(ctrlX, barY + headHalfH * 0.24f),
            D2D1::Point2F(tipX, barY)));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        if (SUCCEEDED(sink->Close())) {
            d2dCtx_->FillGeometry(geo.get(), brush);
        }
    };

    // 1. Shooting-Star Meteor Tail (controlled independently by playheadTrailStrength)
    if (trailAmt > 0.005f && px > x0 + 2.0f * s) {
        float maxTrail = (230.0f + 95.0f * trailBoost) * s;
        float trailLen = std::min(px - x0, maxTrail);
        float trailX0 = px - trailLen;

        // 1A. Outer wide atmospheric meteor plume cone
        {
            float outerHalfH = std::clamp(dotR * (1.28f + 0.22f * trailBoost), 7.5f * s, 13.5f * s);
            Float3 headTint = mixWhite(fxCol, 0.25f);
            D2D1_GRADIENT_STOP stops[4] = {
                {0.00f, D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, 0.0f)},
                {0.35f, D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, std::min(0.28f, (0.14f + 0.10f * trailBoost) * trailOpac))},
                {0.78f, D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, std::min(0.58f, (0.34f + 0.18f * trailBoost) * trailOpac))},
                {1.00f, D2D1::ColorF(headTint.r, headTint.g, headTint.b, std::min(0.78f, (0.52f + 0.22f * trailBoost) * trailOpac))}
            };
            ComPtr<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(d2dCtx_->CreateGradientStopCollection(stops, 4, coll.put()))) {
                ComPtr<ID2D1LinearGradientBrush> br;
                if (SUCCEEDED(d2dCtx_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(trailX0, barY), D2D1::Point2F(px + outerHalfH * 0.5f, barY)),
                        coll.get(), br.put()))) {
                    fillMeteorCone(trailX0, px, outerHalfH, br.get());
                }
            }
        }

        // 1B. Mid vivid colored meteor body cone
        {
            float midTipX = px - trailLen * 0.84f;
            float midHalfH = std::clamp(dotR * (0.70f + 0.12f * trailBoost), 4.2f * s, 8.2f * s);
            Float3 midCol = mixWhite(fxCol, 0.36f);
            Float3 headCol = mixWhite(fxCol, 0.68f);
            D2D1_GRADIENT_STOP stops[3] = {
                {0.00f, D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, 0.0f)},
                {0.58f, D2D1::ColorF(midCol.r, midCol.g, midCol.b, std::min(0.78f, (0.52f + 0.22f * trailBoost) * trailOpac))},
                {1.00f, D2D1::ColorF(headCol.r, headCol.g, headCol.b, std::min(0.95f, (0.82f + 0.13f * trailBoost) * trailOpac))}
            };
            ComPtr<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(d2dCtx_->CreateGradientStopCollection(stops, 3, coll.put()))) {
                ComPtr<ID2D1LinearGradientBrush> br;
                if (SUCCEEDED(d2dCtx_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(midTipX, barY), D2D1::Point2F(px + midHalfH * 0.5f, barY)),
                        coll.get(), br.put()))) {
                    fillMeteorCone(midTipX, px, midHalfH, br.get());
                }
            }
        }

        // 1C. Inner incandescent white-hot meteor spear core
        {
            float coreTipX = px - trailLen * 0.56f;
            float coreHalfH = std::clamp(dotR * 0.34f, 2.0f * s, 4.2f * s);
            Float3 hotCol = mixWhite(fxCol, 0.86f);
            D2D1_GRADIENT_STOP stops[3] = {
                {0.00f, D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, 0.0f)},
                {0.52f, D2D1::ColorF(hotCol.r, hotCol.g, hotCol.b, std::min(0.90f, (0.64f + 0.22f * trailBoost) * trailOpac))},
                {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, std::min(1.0f, (0.94f + 0.06f * trailBoost) * trailOpac))}
            };
            ComPtr<ID2D1GradientStopCollection> coll;
            if (SUCCEEDED(d2dCtx_->CreateGradientStopCollection(stops, 3, coll.put()))) {
                ComPtr<ID2D1LinearGradientBrush> br;
                if (SUCCEEDED(d2dCtx_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(coreTipX, barY), D2D1::Point2F(px + coreHalfH * 0.5f, barY)),
                        coll.get(), br.put()))) {
                    fillMeteorCone(coreTipX, px, coreHalfH, br.get());
                }
            }
        }

        // 1D. Drifting stardust sparks & tiny trailing embers shedding off the meteor wake
        int numSparks = 16;
        float wakeSpreadY = std::clamp(dotR * 1.45f, 8.5f * s, 14.5f * s);
        for (int k = 0; k < numSparks; ++k) {
            uint32_t seed = static_cast<uint32_t>(k * 97 + 13);
            float r0 = hash01(seed + 1);
            float r1 = hash01(seed + 2);
            float r2 = hash01(seed + 3);
            float r3 = hash01(seed + 4);

            double speed = 0.55 + r1 * 0.85;
            double rawAge = r0 + timeSec * speed;
            float age = static_cast<float>(rawAge - std::floor(rawAge));

            float distBack = trailLen * (0.05f + 0.94f * std::pow(age, 0.85f));
            float sx = px - distBack;
            if (sx < x0 + 1.0f * s) continue;

            float side = (r2 > 0.5f ? 1.0f : -1.0f) * (0.25f + 0.75f * hash01(seed + 5));
            float sy = barY + side * wakeSpreadY * (0.18f + 0.82f * age);

            float fadeIn = std::clamp(age / 0.12f, 0.0f, 1.0f);
            float fadeOut = std::pow(std::max(0.0f, 1.0f - age), 1.35f);
            float twinkle = 0.72f + 0.28f * std::sin(static_cast<float>(timeSec) * (7.0f + r3 * 9.0f) + r0 * 6.28318f);
            float alpha = std::min(1.0f, fadeIn * fadeOut * twinkle * (0.85f + 0.35f * trailBoost) * trailOpac);
            if (alpha <= 0.015f) continue;

            float sr = (1.3f + 2.0f * r3) * s * (1.0f - 0.55f * age);
            Float3 spCol = mixWhite(fxCol, 0.45f + 0.45f * (1.0f - age));
            ComPtr<ID2D1SolidColorBrush> spBr;
            if (SUCCEEDED(d2dCtx_->CreateSolidColorBrush(
                    D2D1::ColorF(spCol.r, spCol.g, spCol.b, alpha), spBr.put()))) {
                if (k % 3 == 0 && sr > 1.2f * s) {
                    float streakLen = sr * (2.6f + 1.4f * (1.0f - age));
                    float ex0 = std::max(x0, sx - streakLen);
                    d2dCtx_->DrawLine(D2D1::Point2F(ex0, sy), D2D1::Point2F(sx, sy),
                                      spBr.get(), sr * 0.95f, roundCapStroke_.get());
                } else {
                    d2dCtx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), sr, sr), spBr.get());
                }
            }
        }
    }

    // 2. Ambient radial halo glow around meteor head (scales softly with active ring/trail, zero black)
    float haloAmt = std::max(ringAmt, trailAmt * 0.75f);
    if (haloAmt > 0.005f) {
        float haloOpac = std::clamp(haloAmt, 0.0f, 1.0f);
        float haloBoost = std::max(0.0f, haloAmt - 1.0f);
        float haloR = dotR * (2.75f + 0.70f * haloBoost);
        Float3 haloCenter = mixWhite(fxCol, 0.38f);
        D2D1_GRADIENT_STOP haloStops[3] = {
            {0.00f, D2D1::ColorF(haloCenter.r, haloCenter.g, haloCenter.b, std::min(0.86f, (0.58f + 0.24f * haloBoost) * haloOpac))},
            {0.42f, D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, std::min(0.46f, (0.28f + 0.16f * haloBoost) * haloOpac))},
            {1.00f, D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, 0.0f)}
        };
        ComPtr<ID2D1GradientStopCollection> haloColl;
        if (SUCCEEDED(d2dCtx_->CreateGradientStopCollection(haloStops, 3, haloColl.put()))) {
            ComPtr<ID2D1RadialGradientBrush> haloBr;
            if (SUCCEEDED(d2dCtx_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(px, barY), D2D1::Point2F(0, 0), haloR, haloR),
                    haloColl.get(), haloBr.put()))) {
                d2dCtx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, barY), haloR, haloR), haloBr.get());
            }
        }
    }

    // 3. Glowing outer ring (controlled independently by playheadRingStrength; pure opacity scaling)
    if (ringAmt > 0.005f) {
        ComPtr<ID2D1SolidColorBrush> ringBloomBr;
        if (SUCCEEDED(d2dCtx_->CreateSolidColorBrush(
                D2D1::ColorF(fxCol.r, fxCol.g, fxCol.b, std::min(0.76f, (0.46f + 0.26f * ringBoost) * ringOpac)), ringBloomBr.put()))) {
            float bloomW = std::max(4.6f * s, thick * 1.4f);
            d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px, barY), ringR, ringR), ringBloomBr.get(), bloomW);
        }

        Float3 ringHi = mixWhite(fxCol, 0.30f);
        ComPtr<ID2D1SolidColorBrush> ringCoreBr;
        if (SUCCEEDED(d2dCtx_->CreateSolidColorBrush(
                D2D1::ColorF(ringHi.r, ringHi.g, ringHi.b, std::min(1.0f, (0.88f + 0.12f * ringBoost) * ringOpac)), ringCoreBr.put()))) {
            float crispW = std::max(2.1f * s, thick * 0.60f);
            d2dCtx_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(px, barY), ringR, ringR), ringCoreBr.get(), crispW);
        }
    }

    // 4. Sleek 4-point star glint on meteor head (tied primarily to meteor trail, subtle hint with ring)
    float glintAmt = std::max(trailAmt, ringAmt * 0.40f);
    if (glintAmt > 0.005f) {
        float glintOpac = std::clamp(glintAmt, 0.0f, 1.0f);
        float glintBoost = std::max(0.0f, glintAmt - 1.0f);
        float starH = ringR * (1.85f + 0.35f * glintBoost);
        float starV = ringR * (1.15f + 0.20f * glintBoost);
        float pinch = dotR * 0.28f;
        ComPtr<ID2D1PathGeometry> starGeo;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(starGeo.put()))) {
            ComPtr<ID2D1GeometrySink> ss;
            if (SUCCEEDED(starGeo->Open(ss.put()))) {
                ss->BeginFigure(D2D1::Point2F(px + starH, barY), D2D1_FIGURE_BEGIN_FILLED);
                ss->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(px + pinch, barY + pinch), D2D1::Point2F(px, barY + starV)));
                ss->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(px - pinch, barY + pinch), D2D1::Point2F(px - starH, barY)));
                ss->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(px - pinch, barY - pinch), D2D1::Point2F(px, barY - starV)));
                ss->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(px + pinch, barY - pinch), D2D1::Point2F(px + starH, barY)));
                ss->EndFigure(D2D1_FIGURE_END_CLOSED);
                if (SUCCEEDED(ss->Close())) {
                    Float3 glintCol = mixWhite(fxCol, 0.78f);
                    ComPtr<ID2D1SolidColorBrush> glintBr;
                    if (SUCCEEDED(d2dCtx_->CreateSolidColorBrush(
                            D2D1::ColorF(glintCol.r, glintCol.g, glintCol.b, std::min(0.82f, (0.52f + 0.25f * glintBoost) * glintOpac)),
                            glintBr.put()))) {
                        d2dCtx_->FillGeometry(starGeo.get(), glintBr.get());
                    }
                }
            }
        }
    }

    // 5. Crisp luminous inner playhead core dot (smoothly blends from coreCol at 0% to fxCol-tinted white)
    float coreMix = std::max(ringOpac, trailOpac);
    Float3 fxInnerCol = mixWhite(fxCol, 0.74f);
    Float3 innerCol{
        coreCol.r + (fxInnerCol.r - coreCol.r) * coreMix,
        coreCol.g + (fxInnerCol.g - coreCol.g) * coreMix,
        coreCol.b + (fxInnerCol.b - coreCol.b) * coreMix
    };
    ComPtr<ID2D1SolidColorBrush> dotBr;
    if (SUCCEEDED(d2dCtx_->CreateSolidColorBrush(
            D2D1::ColorF(innerCol.r, innerCol.g, innerCol.b, 0.99f), dotBr.put()))) {
        d2dCtx_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(px, barY), dotR, dotR), dotBr.get());
    }
}

void GpuRenderer::renderFrame(
    const TrackMetadata& meta,
    const RenderConfig& cfg,
    const FrameParams& fp,
    bool presentToWindow) {

    if (!ctx_) return;

    ensureTextFormats(cfg);
    ColorPreset theme = getColorPreset(cfg.preset, autoAccent_, cfg.customColor);
    if (std::abs(cfg.bgBlurStrength - lastBlurStrength_) > 0.02f) {
        rebuildBackground(theme, cfg.bgBlurStrength);
    }

    float W = static_cast<float>(width_);
    float H = static_cast<float>(height_);
    float s = H / 1080.0f;
    float marginX = 59.0f * s;
    float coverSize = (400.0f * std::clamp(cfg.coverArtScalePct, 15.0f, 100.0f) / 100.0f) * s;
    float bottomAnchorY = (cfg.showProgressBar ? 996.0f : 1024.0f) * s;
    float coverY = bottomAnchorY - coverSize;
    bool coverVisible = cfg.showCoverArt && d2dCoverBitmap_;

    int activeBars = std::clamp(cfg.barCount, 16, AudioAnalysis::kMaxBins);
    bool isSplitOrDisc = (cfg.templateId == VisualTemplateId::CoverLyricsBars ||
                          cfg.templateId == VisualTemplateId::CircularPureBars);

    ID3D11ShaderResourceView* sharpArtSrv = coverSrv_ ? coverSrv_.get() : bgSrcSrv_.get();
    float sharpArtW = coverSrv_ ? static_cast<float>(coverSrcW_) : static_cast<float>(bgSrcW_);
    float sharpArtH = coverSrv_ ? static_cast<float>(coverSrcH_) : static_cast<float>(bgSrcH_);

    // Upload per-frame constant buffers
    FrameCBData fcb{};
    fcb.resX = W;
    fcb.resY = H;
    fcb.timeSec = static_cast<float>(fp.timeSec);
    fcb.bass = fp.bass;
    fcb.rms = fp.rms;
    fcb.rotRad = static_cast<float>(fp.timeSec * cfg.rotationSpeedDeg * (3.14159265359 / 180.0));
    fcb.spectrumGain = cfg.spectrumGain;
    fcb.chromaticAmt = theme.chromaticShift * cfg.chromaticStrength;
    fcb.specR = theme.spectrumColor.r; fcb.specG = theme.spectrumColor.g; fcb.specB = theme.spectrumColor.b; fcb.specA = 1.0f;
    fcb.accR = theme.accentColor.r;    fcb.accG = theme.accentColor.g;    fcb.accB = theme.accentColor.b;    fcb.accA = 1.0f;
    fcb.bgInR = theme.bgRampInner.r;   fcb.bgInG = theme.bgRampInner.g;   fcb.bgInB = theme.bgRampInner.b;   fcb.bgInA = 1.0f;
    fcb.bgOutR = theme.bgRampOuter.r;  fcb.bgOutG = theme.bgRampOuter.g;  fcb.bgOutB = theme.bgRampOuter.b;  fcb.bgOutA = 1.0f;
    if (isSplitOrDisc) {
        fcb.covX0 = sharpArtW;
        fcb.covY0 = sharpArtH;
        fcb.covX1 = 0.0f;
        fcb.covY1 = 0.0f;
    } else if (coverVisible) {
        fcb.covX0 = (marginX - 3.0f * s) / W;
        fcb.covY0 = (coverY - 3.0f * s) / H;
        fcb.covX1 = (marginX + coverSize + 3.0f * s) / W;
        fcb.covY1 = (coverY + coverSize + 3.0f * s) / H;
    } else {
        fcb.covX0 = fcb.covY0 = fcb.covX1 = fcb.covY1 = -1.0f;
    }
    fcb.pAx = hasBgImage_ ? 1.0f : 0.0f;
    fcb.pAy = static_cast<float>(cfg.circleStartAngleDeg * (3.14159265359 / 180.0));
    fcb.pAz = std::clamp(cfg.circleRadius, 0.16f, 0.40f);
    fcb.pAw = static_cast<float>(activeBars);

    fcb.pBx = std::clamp(cfg.particleDensity, 0.0f, 2.0f);
    fcb.pBy = std::clamp(cfg.bloomStrength, 0.0f, 2.0f);
    fcb.pBz = std::clamp(cfg.flareStrength, 0.0f, 1.5f);
    fcb.pBw = 0.0f;

    bool allowRadialRays = cfg.showRadialRays && (cfg.templateId != VisualTemplateId::CoverLyricsBars);
    fcb.pCx = std::clamp(cfg.bgDarken, 0.0f, 0.85f);
    fcb.pCy = std::clamp(cfg.beatZoomStrength, 0.0f, 2.0f);
    fcb.pCz = static_cast<float>(static_cast<int>(cfg.templateId));
    int flags = (cfg.showBaseRingThroughSpikes ? 1 : 0) |
                (allowRadialRays ? 2 : 0) |
                (cfg.enableFilmNoise ? 4 : 0);
    fcb.pCw = static_cast<float>(flags);

    Float3 deepBg = (hasCover_ || hasBgImage_) ? coverDeepBg_ : theme.bgRampInner;
    if (cfg.preset != ColorPresetId::AutoCover && cfg.preset != ColorPresetId::Ice) {
        deepBg = {
            deepBg.r * 0.55f + theme.bgRampInner.r * 0.45f,
            deepBg.g * 0.55f + theme.bgRampInner.g * 0.45f,
            deepBg.b * 0.55f + theme.bgRampInner.b * 0.45f
        };
    }
    fcb.deepR = deepBg.r;
    fcb.deepG = deepBg.g;
    fcb.deepB = deepBg.b;
    fcb.deepA = (sharpArtSrv != nullptr && cfg.showCoverArt) ? 1.0f : 0.0f;
    fcb.pDx = std::clamp(cfg.titlesGlowStrength, 0.0f, 2.0f);
    fcb.pDy = cfg.enableFilmNoise ? 0.02f : 0.0f;
    float beatExtraBlur = 0.0f;
    if (cfg.beatBlurEnabled && cfg.beatBlurStrength > 0.005f && cfg.beatZoomStrength > 0.005f && hasBgImage_) {
        float zoomScale = std::clamp(0.45f + 0.55f * cfg.beatZoomStrength, 0.0f, 1.55f);
        float impulse = std::pow(std::clamp(fp.bass, 0.0f, 1.25f), 1.15f);
        beatExtraBlur = std::clamp(impulse * cfg.beatBlurStrength * zoomScale, 0.0f, 2.5f);
    }
    ctx_->UpdateSubresource(cbFrame_.get(), 0, nullptr, &fcb, 0, 0);

    SpectrumCBData scb{};
    if (fp.bins) {
        int srcCount = std::clamp(fp.numBins, 1, AudioAnalysis::kMaxBins);
        if (srcCount == activeBars) {
            std::memcpy(scb.bins, fp.bins, sizeof(float) * activeBars);
        } else {
            // Smooth linear resampling if user changed barCount in GUI before FFT refresh finishes
            for (int i = 0; i < activeBars; ++i) {
                float u = (static_cast<float>(i) / static_cast<float>(std::max(1, activeBars - 1))) * (srcCount - 1);
                int i0 = static_cast<int>(u);
                int i1 = std::min(srcCount - 1, i0 + 1);
                float f = u - i0;
                scb.bins[i] = fp.bins[i0] * (1.0f - f) + fp.bins[i1] * f;
            }
        }
    }
    ctx_->UpdateSubresource(cbSpectrum_.get(), 0, nullptr, &scb, 0, 0);

    ctx_->RSSetState(noCullRast_.get());
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    ID3D11Buffer* frameCbs[] = { cbFrame_.get(), cbSpectrum_.get() };
    ID3D11SamplerState* linSamps[] = { linClampSamp_.get() };
    D3D11_VIEWPORT fullVp{0, 0, W, H, 0, 1};
    D3D11_VIEWPORT halfVp{0, 0, static_cast<float>(radialHalf_.w), static_cast<float>(radialHalf_.h), 0, 1};
    const float clearZero[4] = {0, 0, 0, 0};

    // === Pass 1: Background (with optional true optical beat-reactive Gaussian blur deepening) ===
    {
        ID3D11ShaderResourceView* activeBgBlurSrv = bgBlurB_.srv.get();
        if (beatExtraBlur > 0.01f && bgBlurDeepA_.rtv && bgBlurDeepB_.rtv) {
            float radii[3] = {
                std::min(1.65f, beatExtraBlur * 1.15f),
                beatExtraBlur * 2.15f,
                beatExtraBlur * 3.50f
            };
            ID3D11ShaderResourceView* src = bgBlurB_.srv.get();
            for (float rad : radii) {
                if (rad <= 0.01f) continue;
                runBlurPass(src, bgBlurDeepA_.rtv.get(), bgBlurDeepA_.w, bgBlurDeepA_.h, rad, 0.0f);
                runBlurPass(bgBlurDeepA_.srv.get(), bgBlurDeepB_.rtv.get(), bgBlurDeepB_.w, bgBlurDeepB_.h, 0.0f, rad);
                src = bgBlurDeepB_.srv.get();
            }
            activeBgBlurSrv = bgBlurDeepB_.srv.get();
        }

        ctx_->RSSetViewports(1, &fullVp);
        ID3D11RenderTargetView* rtv = bgScene_.rtv.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        ctx_->VSSetShader(vsFullscreen_.get(), nullptr, 0);
        ctx_->PSSetConstantBuffers(0, 1, frameCbs);
        ctx_->PSSetSamplers(0, 1, linSamps);
        if (isSplitOrDisc) {
            ctx_->PSSetShader(psSplitAndDiscBg_.get(), nullptr, 0);
            ID3D11ShaderResourceView* srvs[2] = { activeBgBlurSrv, sharpArtSrv };
            ctx_->PSSetShaderResources(0, 2, srvs);
            ctx_->Draw(3, 0);
            ID3D11ShaderResourceView* nulls[2] = {};
            ctx_->PSSetShaderResources(0, 2, nulls);
        } else {
            ctx_->PSSetShader(psBackground_.get(), nullptr, 0);
            ctx_->PSSetShaderResources(0, 1, &activeBgBlurSrv);
            ctx_->Draw(3, 0);
            ID3D11ShaderResourceView* nullSrv = nullptr;
            ctx_->PSSetShaderResources(0, 1, &nullSrv);
        }
    }

    // === Pass 2: Audio Spectrum Geometry + 3D Particles ===
    {
        ctx_->ClearRenderTargetView(visScene_.rtv.get(), clearZero);
        ctx_->RSSetViewports(1, &fullVp);
        ID3D11RenderTargetView* rtv = visScene_.rtv.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);

        if (cfg.templateId == VisualTemplateId::CircularSpikes) {
            ctx_->OMSetBlendState(additiveBlend_.get(), nullptr, 0xFFFFFFFF);
            ctx_->VSSetShader(vsCircularSpikesGeo_.get(), nullptr, 0);
            ctx_->VSSetConstantBuffers(0, 2, frameCbs);
            ctx_->PSSetShader(psCircularSpikesGeo_.get(), nullptr, 0);
            ctx_->PSSetConstantBuffers(0, 1, frameCbs);
            ctx_->DrawInstanced(6, static_cast<UINT>(activeBars * 5), 0, 0);
        } else if (cfg.templateId == VisualTemplateId::LinearSpikes) {
            ctx_->OMSetBlendState(additiveBlend_.get(), nullptr, 0xFFFFFFFF);
            ctx_->VSSetShader(vsLinearSpikesGeo_.get(), nullptr, 0);
            ctx_->VSSetConstantBuffers(0, 2, frameCbs);
            ctx_->PSSetShader(psCircularSpikesGeo_.get(), nullptr, 0);
            ctx_->PSSetConstantBuffers(0, 1, frameCbs);
            ctx_->DrawInstanced(6, static_cast<UINT>(activeBars * 4), 0, 0);
        } else {
            // Templates 2 & 3: Pure Rounded Cylinder/Capsule Bars (ZERO connecting line between tops!)
            ctx_->OMSetBlendState(alphaBlend_.get(), nullptr, 0xFFFFFFFF);
            ctx_->VSSetShader(vsPureCapsuleBars_.get(), nullptr, 0);
            ctx_->VSSetConstantBuffers(0, 2, frameCbs);
            ctx_->PSSetShader(psPureCapsuleBars_.get(), nullptr, 0);
            ctx_->PSSetConstantBuffers(0, 1, frameCbs);
            ctx_->DrawInstanced(6, static_cast<UINT>(activeBars), 0, 0);
        }

        // Particles pass (scaled cleanly by particleDensity)
        if (cfg.particleDensity > 0.01f) {
            ctx_->OMSetBlendState(additiveBlend_.get(), nullptr, 0xFFFFFFFF);
            ctx_->VSSetShader(vsParticles3D_.get(), nullptr, 0);
            ctx_->VSSetConstantBuffers(0, 2, frameCbs);
            ctx_->PSSetShader(psParticles3D_.get(), nullptr, 0);
            ctx_->PSSetConstantBuffers(0, 1, frameCbs);
            UINT instCount = static_cast<UINT>(std::clamp(static_cast<int>(std::round(280.0f * std::min(1.5f, cfg.particleDensity))), 40, 360));
            if (cfg.templateId == VisualTemplateId::CoverLyricsBars) instCount = std::min<UINT>(instCount, 90);
            ctx_->DrawInstanced(6, instCount, 0, 0);
        }
    }

    // === Pass 3A: AE Visual [6] & [9] 12px Tight Fast Blur Duplicate + Gamma 0.5 ===
    {
        ctx_->RSSetViewports(1, &halfVp);
        ID3D11RenderTargetView* rtv = tightGlowA_.rtv.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        BlurCBData thCb{0.24f, 0.72f, 0.0f, 0.0f};
        ctx_->UpdateSubresource(cbBlur_.get(), 0, nullptr, &thCb, 0, 0);
        ID3D11Buffer* cbs[] = { cbBlur_.get() };
        ID3D11ShaderResourceView* srv = visScene_.srv.get();
        ctx_->VSSetShader(vsFullscreen_.get(), nullptr, 0);
        ctx_->PSSetShader(psBloomThreshold_.get(), nullptr, 0);
        ctx_->PSSetConstantBuffers(0, 1, cbs);
        ctx_->PSSetSamplers(0, 1, linSamps);
        ctx_->PSSetShaderResources(0, 1, &srv);
        ctx_->Draw(3, 0);
        ID3D11ShaderResourceView* nullSrv = nullptr;
        ctx_->PSSetShaderResources(0, 1, &nullSrv);
    }
    // Smooth 2-stage 12px Fast Blur (tight pre-filter + smooth pass -> zero stepping)
    runBlurPass(tightGlowA_.srv.get(), tightGlowB_.rtv.get(), tightGlowB_.w, tightGlowB_.h, 1.25f, 0.0f);
    runBlurPass(tightGlowB_.srv.get(), tightGlowA_.rtv.get(), tightGlowA_.w, tightGlowA_.h, 0.0f, 1.25f);
    runBlurPass(tightGlowA_.srv.get(), tightGlowB_.rtv.get(), tightGlowB_.w, tightGlowB_.h, 2.0f, 0.0f);
    runBlurPass(tightGlowB_.srv.get(), tightGlowA_.rtv.get(), tightGlowA_.w, tightGlowA_.h, 0.0f, 2.0f);

    // === Pass 3B: AE Visual [5] Beat-Triggered CC Radial Blur ===
    if (allowRadialRays) {
        ctx_->RSSetViewports(1, &halfVp);
        ID3D11RenderTargetView* rtv = radialHalf_.rtv.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

        float beatPulse = std::max(0.0f, fp.bass - 0.58f) * 0.22f * cfg.beatZoomStrength;
        float rCx = (cfg.templateId == VisualTemplateId::CircularPureBars) ? 0.285f : 0.5f;
        float rCy = (cfg.templateId == VisualTemplateId::CircularPureBars) ? 0.490f : 0.5f;
        RadialCBData rcb{0.11f + fp.bass * 0.07f + beatPulse, rCx, rCy, 0.0f};
        ctx_->UpdateSubresource(cbRadial_.get(), 0, nullptr, &rcb, 0, 0);
        ID3D11Buffer* cbs[] = { cbRadial_.get() };
        ID3D11ShaderResourceView* srv = tightGlowA_.srv.get();
        ctx_->VSSetShader(vsFullscreen_.get(), nullptr, 0);
        ctx_->PSSetShader(psRadialBlur_.get(), nullptr, 0);
        ctx_->PSSetConstantBuffers(0, 1, cbs);
        ctx_->PSSetSamplers(0, 1, linSamps);
        ctx_->PSSetShaderResources(0, 1, &srv);
        ctx_->Draw(3, 0);
        ID3D11ShaderResourceView* nullSrv = nullptr;
        ctx_->PSSetShaderResources(0, 1, &nullSrv);
    }

    // === Pass 3C: AE Visual [4] 2-Tier Global HDR Glow (50px + 200px Quarter-Res Wide Aura) ===
    runBlurPass(tightGlowA_.srv.get(), bloomHalfA_.rtv.get(), bloomHalfA_.w, bloomHalfA_.h, 2.8f, 0.0f);
    runBlurPass(bloomHalfA_.srv.get(), bloomHalfB_.rtv.get(), bloomHalfB_.w, bloomHalfB_.h, 0.0f, 2.8f);
    runBlurPass(bloomHalfB_.srv.get(), bloomHalfA_.rtv.get(), bloomHalfA_.w, bloomHalfA_.h, 3.8f, 0.0f);
    runBlurPass(bloomHalfA_.srv.get(), bloomHalfB_.rtv.get(), bloomHalfB_.w, bloomHalfB_.h, 0.0f, 3.8f);

    runBlurPass(bloomHalfB_.srv.get(), bloomQtrA_.rtv.get(), bloomQtrA_.w, bloomQtrA_.h, 3.2f, 0.0f);
    runBlurPass(bloomQtrA_.srv.get(), bloomQtrB_.rtv.get(), bloomQtrB_.w, bloomQtrB_.h, 0.0f, 3.2f);
    runBlurPass(bloomQtrB_.srv.get(), bloomQtrA_.rtv.get(), bloomQtrA_.w, bloomQtrA_.h, 6.0f, 0.0f);
    runBlurPass(bloomQtrA_.srv.get(), bloomQtrB_.rtv.get(), bloomQtrB_.w, bloomQtrB_.h, 0.0f, 6.0f);

    // === Pass 4: Direct2D / DirectWrite HUD Overlay + True Multi-Scale Silky Optical HUD Glow (ZERO mosaic!) ===
    if (isSplitOrDisc) {
        drawSplitLyricsHud(meta, cfg, fp, theme);
    } else {
        drawHudOverlay(meta, cfg, fp, theme);
    }
    // Stage 1: Anti-aliased Nyquist-safe pre-filter (step 0.85 -> 1.7px @ 1080p, never skips letter strokes!)
    runBlurPass(hudTex_.srv.get(), hudHalfA_.rtv.get(), hudHalfA_.w, hudHalfA_.h, 0.85f, 0.0f);
    runBlurPass(hudHalfA_.srv.get(), hudHalfB_.rtv.get(), hudHalfB_.w, hudHalfB_.h, 0.0f, 0.85f);
    // Stage 2: Smooth inner optical halo at half-res (step 1.65 on already-filtered buffer)
    runBlurPass(hudHalfB_.srv.get(), hudHalfA_.rtv.get(), hudHalfA_.w, hudHalfA_.h, 1.65f, 0.0f);
    runBlurPass(hudHalfA_.srv.get(), hudHalfB_.rtv.get(), hudHalfB_.w, hudHalfB_.h, 0.0f, 1.65f);
    // Stage 3: Smooth wide 36px optical bloom at quarter-res (2 progressive passes, zero checkerboard!)
    runBlurPass(hudHalfB_.srv.get(), hudQtrA_.rtv.get(), hudQtrA_.w, hudQtrA_.h, 1.35f, 0.0f);
    runBlurPass(hudQtrA_.srv.get(), hudQtrB_.rtv.get(), hudQtrB_.w, hudQtrB_.h, 0.0f, 1.35f);
    runBlurPass(hudQtrB_.srv.get(), hudQtrA_.rtv.get(), hudQtrA_.w, hudQtrA_.h, 2.35f, 0.0f);
    runBlurPass(hudQtrA_.srv.get(), hudQtrB_.rtv.get(), hudQtrB_.w, hudQtrB_.h, 0.0f, 2.35f);

    // === Pass 5: Final Forensic AE Composite ===
    {
        ctx_->RSSetViewports(1, &fullVp);
        ID3D11RenderTargetView* rtv = (presentToWindow && backBufferRtv_) ? backBufferRtv_.get() : finalTex_.rtv.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

        ID3D11ShaderResourceView* srvs[9] = {
            bgScene_.srv.get(),
            hudQtrB_.srv.get(),
            visScene_.srv.get(),
            tightGlowA_.srv.get(),
            radialHalf_.srv.get(),
            bloomHalfB_.srv.get(),
            bloomQtrB_.srv.get(),
            hudTex_.srv.get(),
            hudHalfB_.srv.get()
        };
        ctx_->VSSetShader(vsFullscreen_.get(), nullptr, 0);
        ctx_->PSSetShader(psComposite_.get(), nullptr, 0);
        ctx_->PSSetConstantBuffers(0, 1, frameCbs);
        ctx_->PSSetSamplers(0, 1, linSamps);
        ctx_->PSSetShaderResources(0, 9, srvs);
        ctx_->Draw(3, 0);

        ID3D11ShaderResourceView* nullSrvs[9] = {};
        ctx_->PSSetShaderResources(0, 9, nullSrvs);
    }

    if (presentToWindow && swapChain_) {
        swapChain_->Present(0, 0);
    }
}

void GpuRenderer::enqueueNv12Readback(int slot) {
    if (!ctx_ || !nv12Y_.rtv || !nv12UV_.rtv) return;
    slot = ((slot % kRingSlots) + kRingSlots) % kRingSlots;

    ID3D11ShaderResourceView* src = finalTex_.srv.get();
    ID3D11SamplerState* ptSamps[] = { pointClampSamp_.get() };
    ID3D11SamplerState* linSamps[] = { linClampSamp_.get() };

    ctx_->VSSetShader(vsFullscreen_.get(), nullptr, 0);
    ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);

    // Y plane
    {
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(nv12Y_.w), static_cast<float>(nv12Y_.h), 0, 1};
        ctx_->RSSetViewports(1, &vp);
        ID3D11RenderTargetView* rtv = nv12Y_.rtv.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ctx_->PSSetShader(psRgbToY_.get(), nullptr, 0);
        ctx_->PSSetSamplers(0, 1, ptSamps);
        ctx_->PSSetShaderResources(0, 1, &src);
        ctx_->Draw(3, 0);
    }

    // UV plane
    {
        D3D11_VIEWPORT vp{0, 0, static_cast<float>(nv12UV_.w), static_cast<float>(nv12UV_.h), 0, 1};
        ctx_->RSSetViewports(1, &vp);
        ID3D11RenderTargetView* rtv = nv12UV_.rtv.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        ctx_->PSSetShader(psRgbToUV_.get(), nullptr, 0);
        ctx_->PSSetSamplers(0, 1, linSamps);
        ctx_->PSSetShaderResources(0, 1, &src);
        ctx_->Draw(3, 0);
    }

    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx_->PSSetShaderResources(0, 1, &nullSrv);
    ID3D11RenderTargetView* nullRtv = nullptr;
    ctx_->OMSetRenderTargets(1, &nullRtv, nullptr);

    // Queue asynchronous GPU -> CPU staging copy
    ctx_->CopyResource(stagingY_[slot].get(), nv12Y_.tex.get());
    ctx_->CopyResource(stagingUV_[slot].get(), nv12UV_.tex.get());
}

bool GpuRenderer::readNv12Slot(int slot, std::vector<uint8_t>& outBuf) {
    slot = ((slot % kRingSlots) + kRingSlots) % kRingSlots;
    const size_t yBytes = static_cast<size_t>(width_) * height_;
    const size_t uvBytes = yBytes / 2;
    if (outBuf.size() != yBytes + uvBytes) {
        outBuf.resize(yBytes + uvBytes);
    }

    D3D11_MAPPED_SUBRESOURCE mapY{};
    if (FAILED(ctx_->Map(stagingY_[slot].get(), 0, D3D11_MAP_READ, 0, &mapY))) {
        return false;
    }
    const uint8_t* srcY = static_cast<const uint8_t*>(mapY.pData);
    uint8_t* dstY = outBuf.data();
    if (mapY.RowPitch == static_cast<UINT>(width_)) {
        std::memcpy(dstY, srcY, yBytes);
    } else {
        for (int row = 0; row < height_; ++row) {
            std::memcpy(dstY + static_cast<size_t>(row) * width_,
                        srcY + static_cast<size_t>(row) * mapY.RowPitch, width_);
        }
    }
    ctx_->Unmap(stagingY_[slot].get(), 0);

    D3D11_MAPPED_SUBRESOURCE mapUV{};
    if (FAILED(ctx_->Map(stagingUV_[slot].get(), 0, D3D11_MAP_READ, 0, &mapUV))) {
        return false;
    }
    const uint8_t* srcUV = static_cast<const uint8_t*>(mapUV.pData);
    uint8_t* dstUV = outBuf.data() + yBytes;
    int uvH = height_ / 2;
    int uvRowBytes = width_; // (width/2) * 2 bytes per RG8 pixel
    if (mapUV.RowPitch == static_cast<UINT>(uvRowBytes)) {
        std::memcpy(dstUV, srcUV, uvBytes);
    } else {
        for (int row = 0; row < uvH; ++row) {
            std::memcpy(dstUV + static_cast<size_t>(row) * uvRowBytes,
                        srcUV + static_cast<size_t>(row) * mapUV.RowPitch, uvRowBytes);
        }
    }
    ctx_->Unmap(stagingUV_[slot].get(), 0);
    return true;
}

} // namespace motive
