#pragma once

namespace motive {

// Fullscreen triangle vertex shader (SV_VertexID 0..2)
inline constexpr const char* kVsFullscreen = R"HLSL(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}
)HLSL";

// Background image aspect-fill copy shader (crops cleanly to fill 16:9, or AE dark radial ramp if empty)
inline constexpr const char* kPsBgFill = R"HLSL(
Texture2D srcTex : register(t0);
SamplerState linSamp : register(s0);

cbuffer CoverFillCB : register(b0) {
    float2 srcSize;
    float2 dstSize;
    float hasBgImage;
    float3 fallbackInner;
    float3 fallbackOuter;
    float pad0;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    if (hasBgImage < 0.5) {
        float2 p = (uv - 0.5) * float2(dstSize.x / max(dstSize.y, 1.0), 1.0);
        float d = saturate(length(p) * 1.15);
        float3 c = lerp(fallbackInner, fallbackOuter, smoothstep(0.0, 1.0, d));
        return float4(c, 1.0);
    }
    float srcAspect = srcSize.x / max(srcSize.y, 1.0);
    float dstAspect = dstSize.x / max(dstSize.y, 1.0);
    float2 scale = float2(1.0, 1.0);
    if (srcAspect > dstAspect) {
        scale.x = dstAspect / srcAspect;
    } else {
        scale.y = srcAspect / dstAspect;
    }
    float2 sampleUv = (uv - 0.5) * scale + 0.5;
    float4 col = srcTex.Sample(linSamp, sampleUv);
    return float4(col.rgb, 1.0);
}
)HLSL";

// Separable 9-tap Gaussian blur shader
inline constexpr const char* kPsBlur = R"HLSL(
Texture2D srcTex : register(t0);
SamplerState linSamp : register(s0);

cbuffer BlurCB : register(b0) {
    float2 texelDir;
    float2 pad;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    static const float w[5] = { 0.22702703, 0.19459459, 0.12162162, 0.05405405, 0.01621622 };
    float4 sum = srcTex.Sample(linSamp, uv) * w[0];
    [unroll]
    for (int i = 1; i < 5; ++i) {
        float2 off = texelDir * float(i);
        sum += srcTex.Sample(linSamp, uv + off) * w[i];
        sum += srcTex.Sample(linSamp, uv - off) * w[i];
    }
    return sum;
}
)HLSL";

// Bright-pass threshold + gamma boost for authentic AE ADBE Glo2 (Threshold = 30%, Gamma = 0.5..0.85)
inline constexpr const char* kPsBloomThreshold = R"HLSL(
Texture2D srcTex : register(t0);
SamplerState linSamp : register(s0);

cbuffer BlurCB : register(b0) {
    float2 params; // x=threshold (0.28), y=gamma (0.72)
    float2 pad;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float4 c = srcTex.Sample(linSamp, uv);
    float lum = max(c.r, max(c.g, c.b));
    float knee = smoothstep(params.x * 0.5, params.x * 1.5, lum);
    float3 boosted = pow(max(c.rgb, 0.0), params.y) * knee;
    return float4(boosted, c.a * knee);
}
)HLSL";

// Pass 1A: AE Background (Main Comp [5]: Gaussian Blur 2 = 20px, Opacity = 60% over dark BG Ramp!)
inline constexpr const char* kPsBackground = R"HLSL(
Texture2D bgBlurTex : register(t0);
SamplerState linSamp : register(s0);

cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA; // x=hasBgImage, y=startAngleRad, z=circleRadius, w=barCount
    float4 paramsB; // x=particleDensity, y=bloomStrength, z=flareStrength, w=0
    float4 paramsC; // x=bgDarken, y=beatZoomStrength, z=templateId, w=flags
    float4 coverDeepBg; // rgb=deep bg, a=hasSharpArt
    float4 paramsD; // x=titlesGlowStrength, y=filmNoiseAmt, z=0, w=0
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float aspect = resolution.x / max(resolution.y, 1.0);
    float hasBg = paramsA.x;
    float bgDarken = paramsC.x;
    float beatZoom = paramsC.y;

    // AE Visual [12]: Radial Ramp (BG Ramp Inner -> BG Ramp Outer, Scale 200%)
    float2 p = (uv - 0.5) * float2(aspect, 1.0);
    float dist = length(p);
    float rampT = saturate(dist * 0.96);
    float3 rampCol = lerp(bgInner.rgb, bgOuter.rgb, smoothstep(0.0, 1.0, rampT));

    if (hasBg > 0.5) {
        // AE Main Comp [5]: Opacity = 60% (controlled by bgDarken: default 0.38 -> 62% opacity!)
        float zoom = 1.015 + (bass * 0.018 + 0.004 * sin(timeSec * 0.55)) * beatZoom;
        float2 bgUv = (uv - 0.5) / zoom + 0.5;
        float3 img = bgBlurTex.Sample(linSamp, bgUv).rgb;
        float vig = 1.0 - smoothstep(0.45, 1.42, dist) * 0.22;
        float bgOpac = saturate(1.0 - bgDarken);
        // Subtle composite over AE dark radial ramp (exact Main Comp Visual[12] + 5.Background @ 60%!)
        float3 bg = lerp(rampCol * 0.45, img * vig, bgOpac) + rampCol * 0.26;
        return float4(bg, 1.0);
    }

    // Pure AE dark mood radial ramp (matches AE preview MP4)
    float3 pureBg = rampCol * (1.05 + bass * 0.18 * beatZoom) * (1.0 - bgDarken * 0.35);
    return float4(pureBg, 1.0);
}
)HLSL";

// Pass 1B: Template 2 ("CoverLyricsBars") & Template 3 ("CircularPureBars") Immersive Background
inline constexpr const char* kPsSplitAndDiscBg = R"HLSL(
Texture2D bgBlurTex  : register(t0);
Texture2D sharpArtTex: register(t1);
SamplerState linSamp : register(s0);

cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm; // xy=sharpArtSize
    float4 paramsA;
    float4 paramsB;
    float4 paramsC; // x=bgDarken, y=beatZoomStrength, z=templateId (1=Split, 2=Disc)
    float4 coverDeepBg; // rgb = deep cover-matched tone, a = hasSharpArt
    float4 paramsD;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float aspect = resolution.x / max(resolution.y, 1.0);
    float bgDarken = paramsC.x;
    float beatZoom = paramsC.y;
    float tmpl = paramsC.z;

    float bgZ = 1.0 + (bass * 0.016 + 0.003 * sin(timeSec * 0.5)) * beatZoom;
    float2 ambUv = (uv - 0.5) / bgZ + 0.5;
    float3 blurAmb = bgBlurTex.Sample(linSamp, ambUv).rgb;
    float3 deepTone = coverDeepBg.rgb;
    float2 p = (uv - 0.5) * float2(aspect, 1.0);
    float vig = 1.0 - smoothstep(0.35, 1.35, length(p)) * 0.28;
    float3 ambientBg = lerp(deepTone * (0.95 + 0.18 * (1.0 - uv.y)), blurAmb * 0.55 + deepTone * 0.58, 0.34) * vig;

    float bokehGlow = exp(-length((uv - float2(0.76, 0.38)) * float2(aspect, 1.0)) * 2.2) * (0.06 + bass * 0.05);
    ambientBg += spectrumColor.rgb * bokehGlow;

    if (tmpl > 1.5 && tmpl < 2.5) {
        float3 discBg = (paramsA.x > 0.5) ? lerp(deepTone * 0.92, blurAmb * 0.42 + deepTone * 0.65, 0.42) : ambientBg;
        discBg *= max(0.25, 1.0 - bgDarken * 0.55) * vig;
        float dDisc = length((uv - float2(0.285, 0.49)) * float2(aspect, 1.0));
        discBg += spectrumColor.rgb * exp(-dDisc * 3.8) * (0.10 + bass * 0.10 * (0.6 + 0.5 * beatZoom));
        float bottomBar = smoothstep(0.895, 0.925, uv.y);
        discBg = lerp(discBg, discBg * 0.55 + float3(0.02, 0.03, 0.05), bottomBar * 0.65);
        return float4(discBg, 1.0);
    }

    float3 outCol = ambientBg;
    if (coverDeepBg.a > 0.5) {
        float srcAspect = coverRectNorm.x / max(coverRectNorm.y, 1.0);
        float panelW = 0.56;
        float panelAspect = (panelW * resolution.x) / max(resolution.y, 1.0);

        float zoom = 1.02 + (bass * 0.014 + 0.004 * sin(timeSec * 0.45)) * beatZoom;
        float2 localUv = float2((uv.x - 0.275) / panelW, uv.y - 0.5) / zoom;
        float2 artScale = float2(1.0, 1.0);
        if (srcAspect > panelAspect) {
            artScale.x = panelAspect / srcAspect;
        } else {
            artScale.y = srcAspect / panelAspect;
        }
        float2 artUv = localUv * artScale + 0.5;
        float3 sharpArt = sharpArtTex.Sample(linSamp, saturate(artUv)).rgb;
        sharpArt *= max(0.35, 1.0 - bgDarken * 0.35);

        float rightFade = smoothstep(0.31, 0.54, uv.x);
        float bottomVeil = smoothstep(0.76, 0.96, uv.y) * 0.46;
        outCol = lerp(sharpArt, ambientBg, rightFade);
        outCol = lerp(outCol, deepTone * 0.62, bottomVeil * (1.0 - rightFade * 0.55));
    }

    float topVeil = (1.0 - smoothstep(0.0, 0.14, uv.y)) * 0.18;
    float botStrip = smoothstep(0.915, 0.935, uv.y) * 0.52;
    outCol = lerp(outCol, deepTone * 0.35, topVeil);
    outCol = lerp(outCol, deepTone * 0.38 + float3(0.015, 0.02, 0.035), botStrip);
    return float4(outCol, 1.0);
}
)HLSL";

// Pass 2B-1: Template 1 — AUTHENTIC AE Circular Spikes (3 exact Spectrum Shape layers: Outer Analog -1.9EV, Inner Analog -1.9EV, Digital Spokes -2.3EV!)
inline constexpr const char* kVsCircularSpikesGeo = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA; // x=hasBg, y=startAngleRad, z=circleRadius, w=barCount
    float4 paramsB;
    float4 paramsC; // w=flags bit0=showBaseRingThroughSpikes
    float4 coverDeepBg;
    float4 paramsD;
};

cbuffer SpectrumCB : register(b1) {
    float4 bins[40];
};

struct VSOut {
    float4 pos    : SV_Position;
    float2 local  : TEXCOORD0;
    float  mode   : TEXCOORD1; // 0=body, 1=digitalSpoke(-2.3EV), 2=outerAnalog(-1.9EV), 3=innerAnalog(-1.9EV), 4=quietRing
    float  amp    : TEXCOORD2;
    float  segLen : TEXCOORD3;
    float  halfW  : TEXCOORD4;
};

static const float TWO_PI = 6.28318530718;

float getBin(int idx, int numBins) {
    int m = idx % numBins;
    if (m < 0) m += numBins;
    float4 v = bins[m >> 2];
    int c = m & 3;
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
    return v.w;
}

void getBandPoints(int idx, int numBins, float baseR, float maxH, out float2 pBase, out float2 pOut, out float2 pIn, out float hVal) {
    // Counter-clockwise sweep starting at 1:35 o'clock (exact AE Circle Start Angle = 50 deg!)
    float theta = paramsA.y + rotRad - (float(idx) / float(numBins)) * TWO_PI;
    float2 dir = float2(cos(theta), sin(theta));
    float b = getBin(idx, numBins);
    hVal = min(0.220, b * maxH);
    pBase = dir * baseR;
    pOut  = dir * (baseR + hVal);
    pIn   = dir * max(0.036, baseR - hVal * 0.94);
}

VSOut main(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    VSOut o;
    float aspect = resolution.x / max(resolution.y, 1.0);
    float px = 1.0 / max(resolution.y, 1.0);

    int numBins = max(16, int(paramsA.w + 0.5));
    int layer = int(iid / numBins); // 0..4
    int i0 = int(iid % numBins);
    int i1 = (i0 + 1) % numBins;

    // AE Spectrum - Null beat pulsation scale
    float baseR = paramsA.z * (1.0 + (bass - 0.35) * 0.025 * paramsC.y);
    float maxH  = 0.168 * spectrumGain;

    float2 b0, out0, in0; float h0;
    float2 b1, out1, in1; float h1;
    getBandPoints(i0, numBins, baseR, maxH, b0, out0, in0, h0);
    getBandPoints(i1, numBins, baseR, maxH, b1, out1, in1, h1);

    o.mode = float(layer);

    if (layer == 0) {
        static const uint idxMap[6] = { 0, 1, 2, 0, 2, 3 };
        uint cIdx = idxMap[vid];
        float2 world;
        if (cIdx == 0)      { world = in0;  o.local = float2(0.0, -1.0); o.amp = h0 / max(maxH, 1e-4); }
        else if (cIdx == 1) { world = out0; o.local = float2(0.0,  1.0); o.amp = h0 / max(maxH, 1e-4); }
        else if (cIdx == 2) { world = out1; o.local = float2(1.0,  1.0); o.amp = h1 / max(maxH, 1e-4); }
        else                { world = in1;  o.local = float2(1.0, -1.0); o.amp = h1 / max(maxH, 1e-4); }
        o.segLen = 10.0; o.halfW = 1.0;
        o.pos = float4(world.x / aspect * 2.0, -world.y * 2.0, 0.0, 1.0);
        return o;
    }

    float2 A, B;
    float widthPx;
    float ampVal;
    if (layer == 1) {
        A = in0; B = out0; widthPx = 1.45; ampVal = h0 / max(maxH, 1e-4);
    } else if (layer == 2) {
        A = out0; B = out1; widthPx = 2.05; ampVal = max(h0, h1) / max(maxH, 1e-4);
    } else if (layer == 3) {
        A = in0; B = in1; widthPx = 1.85; ampVal = max(h0, h1) / max(maxH, 1e-4);
    } else {
        A = b0; B = b1; widthPx = 2.15; ampVal = max(h0, h1) / max(maxH, 1e-4);
    }

    float2 delta = B - A;
    float len = length(delta);
    float2 dir = (len > 1e-6) ? (delta / len) : float2(1.0, 0.0);
    float2 perp = float2(-dir.y, dir.x);
    float padW = widthPx * px;
    float2 corners[4] = {
        A - dir * padW - perp * padW,
        B + dir * padW - perp * padW,
        B + dir * padW + perp * padW,
        A - dir * padW + perp * padW
    };
    float lenPx = len / px;
    float2 uvs[4] = {
        float2(-widthPx, -widthPx),
        float2(lenPx + widthPx, -widthPx),
        float2(lenPx + widthPx,  widthPx),
        float2(-widthPx,  widthPx)
    };
    static const uint qIdx[6] = { 0, 1, 2, 0, 2, 3 };
    uint ci = qIdx[vid];
    float2 world = corners[ci];
    o.pos = float4(world.x / aspect * 2.0, -world.y * 2.0, 0.0, 1.0);
    o.local = uvs[ci];
    o.amp = ampVal;
    o.segLen = lenPx;
    o.halfW = widthPx;
    return o;
}
)HLSL";

inline constexpr const char* kPsCircularSpikesGeo = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA;
    float4 paramsB;
    float4 paramsC; // w=flags bit0: showBaseRingThroughSpikes
    float4 coverDeepBg;
    float4 paramsD;
};

struct PSIn {
    float4 pos    : SV_Position;
    float2 local  : TEXCOORD0;
    float  mode   : TEXCOORD1;
    float  amp    : TEXCOORD2;
    float  segLen : TEXCOORD3;
    float  halfW  : TEXCOORD4;
};

float4 main(PSIn i) : SV_Target {
    // AE Visual [7] beat-reactive Exposure: linear(aud, 0, audMax, 0, +1.0 EV) -> 1.0..1.45x
    float beatExp = 0.88 + bass * 0.42;

    if (i.mode < 0.5) {
        float vis = smoothstep(0.025, 0.16, i.amp);
        if (vis <= 0.001) discard;
        float edgeBias = pow(abs(i.local.y), 1.6);
        float alpha = vis * (0.045 + 0.095 * edgeBias) * saturate(0.65 + i.amp * 0.50);
        float3 col = lerp(spectrumColor.rgb, accentColor.rgb, edgeBias * 0.40) * beatExp;
        return float4(col * alpha, alpha);
    }

    float clampedX = clamp(i.local.x, 0.0, max(i.segLen, 0.0));
    float dPx = length(float2(i.local.x - clampedX, i.local.y));

    if (i.mode < 1.5) {
        // Spectrum Shape [4]: Digital radial bars at -2.3 EV relative to Analog Lines (-1.9 EV)
        float vis = smoothstep(0.025, 0.12, i.amp);
        if (vis <= 0.001) discard;
        float core = smoothstep(1.05, 0.18, dPx);
        float glow = exp(-dPx * 1.45) * 0.22;
        float3 col = lerp(spectrumColor.rgb, float3(1.0, 1.0, 1.0), 0.30 * core) * (core * 0.52 + glow) * vis * beatExp;
        return float4(col, saturate((core + glow) * vis));
    }

    if (i.mode < 2.5) {
        // Spectrum Shape [2]: Outer Analog Lines (-1.9 EV + Visual[7] 15px glow)
        float core = smoothstep(1.22, 0.22, dPx);
        float halo = exp(-dPx * 1.05) * 0.36;
        float boost = (0.78 + saturate(i.amp) * 0.32) * beatExp;
        float3 col = lerp(spectrumColor.rgb, float3(1.0, 1.0, 1.0), 0.46 * core) * (core * 0.86 + halo) * boost;
        return float4(col, saturate(core + halo));
    }

    if (i.mode < 3.5) {
        // Spectrum Shape [3]: Inner Analog Lines (-1.9 EV)
        float vis = smoothstep(0.015, 0.08, i.amp);
        float core = smoothstep(1.15, 0.20, dPx);
        float halo = exp(-dPx * 1.12) * 0.30;
        float boost = (0.72 + saturate(i.amp) * 0.30) * (0.35 + 0.65 * vis) * beatExp;
        float3 col = lerp(spectrumColor.rgb, float3(1.0, 1.0, 1.0), 0.40 * core) * (core * 0.80 + halo) * boost;
        return float4(col, saturate((core + halo) * boost));
    }

    // Quiet ring when amp == 0 (disappears inside active spikes like authentic AE)
    bool forceRing = (int(paramsC.w + 0.5) & 1) != 0;
    float quietFade = forceRing ? 1.0 : (1.0 - smoothstep(0.015, 0.075, i.amp));
    if (quietFade <= 0.002) discard;
    float core = smoothstep(1.28, 0.24, dPx);
    float halo = exp(-dPx * 0.95) * 0.32;
    float boost = 0.72 * quietFade * beatExp;
    float3 col = lerp(spectrumColor.rgb, float3(1.0, 1.0, 1.0), 0.38 * core) * (core * 0.78 + halo) * boost;
    return float4(col, saturate((core + halo) * boost));
}
)HLSL";

// Pass 2B-2: Pure Rounded Capsule Bars (Template 2 Bottom Cylinders & Template 3 Disc Ring — ZERO top connecting line!)
inline constexpr const char* kVsPureCapsuleBars = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA;
    float4 paramsB;
    float4 paramsC; // z=templateId (1=Bottom Vertical Cylinders, 2=Left Disc Ring Capsules)
    float4 coverDeepBg;
    float4 paramsD;
};

cbuffer SpectrumCB : register(b1) {
    float4 bins[40];
};

struct VSOut {
    float4 pos    : SV_Position;
    float2 local  : TEXCOORD0;
    float  segLen : TEXCOORD1;
    float  radius : TEXCOORD2;
    float  amp    : TEXCOORD3;
    float  barT   : TEXCOORD4;
};

static const float TWO_PI = 6.28318530718;

float getBin(int idx, int numBins) {
    int m = idx % numBins;
    if (m < 0) m += numBins;
    float4 v = bins[m >> 2];
    int c = m & 3;
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
    return v.w;
}

VSOut main(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    VSOut o;
    float aspect = resolution.x / max(resolution.y, 1.0);
    float px = 1.0 / max(resolution.y, 1.0);
    int numBins = max(16, int(paramsA.w + 0.5));
    int i = int(iid % numBins);
    float b = getBin(i, numBins);
    float tmpl = paramsC.z;

    float2 A, B;
    float capRadiusPx;

    if (tmpl < 1.5) {
        float t = (float(i) + 0.5) / float(numBins);
        float xNorm = lerp(0.038, 0.962, t);
        float xWorld = (xNorm - 0.5) * aspect;
        float yBase = 0.415;
        float maxH = 0.145 * spectrumGain;
        float h = min(0.24, b * maxH);

        float totalSpanPx = (0.962 - 0.038) * resolution.x;
        float pitchPx = totalSpanPx / float(numBins);
        capRadiusPx = clamp(pitchPx * 0.27, 2.0, 9.5);

        A = float2(xWorld, yBase);
        B = float2(xWorld, yBase - h);
        o.barT = t;
    } else {
        float t = float(i) / float(numBins);
        float theta = paramsA.y + rotRad + t * TWO_PI;
        float2 dir = float2(cos(theta), sin(theta));
        float2 discCenter = float2((0.285 - 0.5) * aspect, 0.49 - 0.5);
        float discR = paramsA.z * 0.72;
        float ringR = discR + 0.016;
        float maxH = 0.088 * spectrumGain;
        float h = min(0.145, b * maxH);

        float circPx = TWO_PI * ringR * resolution.y;
        float pitchPx = circPx / float(numBins);
        capRadiusPx = clamp(pitchPx * 0.24, 1.6, 5.5);

        A = discCenter + dir * ringR;
        B = discCenter + dir * (ringR + h);
        o.barT = t;
    }

    float2 delta = B - A;
    float len = length(delta);
    float2 dir = (len > 1e-6) ? (delta / len) : float2(0.0, -1.0);
    float2 perp = float2(-dir.y, dir.x);

    float padPx = capRadiusPx + 2.5;
    float padW = padPx * px;
    float2 corners[4] = {
        A - dir * padW - perp * padW,
        B + dir * padW - perp * padW,
        B + dir * padW + perp * padW,
        A - dir * padW + perp * padW
    };
    float lenPx = len / px;
    float2 uvs[4] = {
        float2(-padPx, -padPx),
        float2(lenPx + padPx, -padPx),
        float2(lenPx + padPx,  padPx),
        float2(-padPx,  padPx)
    };
    static const uint qIdx[6] = { 0, 1, 2, 0, 2, 3 };
    uint ci = qIdx[vid];
    float2 world = corners[ci];
    o.pos = float4(world.x / aspect * 2.0, -world.y * 2.0, 0.0, 1.0);
    o.local = uvs[ci];
    o.segLen = lenPx;
    o.radius = capRadiusPx;
    o.amp = saturate(b);
    return o;
}
)HLSL";

inline constexpr const char* kPsPureCapsuleBars = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA;
    float4 paramsB;
    float4 paramsC;
    float4 coverDeepBg;
    float4 paramsD;
};

struct PSIn {
    float4 pos    : SV_Position;
    float2 local  : TEXCOORD0;
    float  segLen : TEXCOORD1;
    float  radius : TEXCOORD2;
    float  amp    : TEXCOORD3;
    float  barT   : TEXCOORD4;
};

float4 main(PSIn i) : SV_Target {
    float clampedX = clamp(i.local.x, 0.0, max(i.segLen, 0.0));
    float dPx = length(float2(i.local.x - clampedX, i.local.y)) - i.radius;

    float mask = smoothstep(1.0, -0.6, dPx);
    float outerGlow = exp(-max(dPx, 0.0) * 0.45) * 0.28 * (0.45 + 0.55 * i.amp);
    if (mask <= 0.001 && outerGlow <= 0.002) discard;

    float across = saturate(abs(i.local.y) / max(i.radius, 0.5));
    float cylShade = 0.80 + 0.28 * sqrt(max(0.0, 1.0 - across * across));
    float alongT = saturate(i.local.x / max(i.segLen, 1.0));

    float3 baseCol = lerp(spectrumColor.rgb, accentColor.rgb, alongT * 0.65 + 0.15 * sin(i.barT * 3.14159));
    float3 capWhite = lerp(baseCol, float3(1.0, 1.0, 1.0), 0.32 + 0.26 * alongT * i.amp);
    float3 col = capWhite * cylShade * mask * (0.85 + 0.28 * i.amp) + baseCol * outerGlow;
    return float4(col, saturate(mask * 0.92 + outerGlow));
}
)HLSL";

// Pass 2B-3: Template 4 — AE Horizontal Mirrored Spikes Waveform
inline constexpr const char* kVsLinearSpikesGeo = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA;
    float4 paramsB;
    float4 paramsC;
    float4 coverDeepBg;
    float4 paramsD;
};

cbuffer SpectrumCB : register(b1) {
    float4 bins[40];
};

struct VSOut {
    float4 pos    : SV_Position;
    float2 local  : TEXCOORD0;
    float  mode   : TEXCOORD1;
    float  amp    : TEXCOORD2;
    float  segLen : TEXCOORD3;
    float  halfW  : TEXCOORD4;
};

float getBin(int idx, int numBins) {
    int m = clamp(idx, 0, numBins - 1);
    float4 v = bins[m >> 2];
    int c = m & 3;
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
    return v.w;
}

VSOut main(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    VSOut o;
    float aspect = resolution.x / max(resolution.y, 1.0);
    float px = 1.0 / max(resolution.y, 1.0);
    int numBins = max(16, int(paramsA.w + 0.5));
    int layer = int(iid / numBins);
    int i0 = int(iid % numBins);
    int i1 = min(numBins - 1, i0 + 1);

    float maxH = 0.24 * spectrumGain;
    float x0 = lerp(-0.46 * aspect, 0.46 * aspect, float(i0) / float(max(1, numBins - 1)));
    float x1 = lerp(-0.46 * aspect, 0.46 * aspect, float(i1) / float(max(1, numBins - 1)));
    float h0 = min(0.36, getBin(i0, numBins) * maxH);
    float h1 = min(0.36, getBin(i1, numBins) * maxH);

    float2 top0 = float2(x0, -h0), bot0 = float2(x0, h0);
    float2 top1 = float2(x1, -h1), bot1 = float2(x1, h1);
    o.mode = float(layer);

    if (layer == 0) {
        static const uint idxMap[6] = { 0, 1, 2, 0, 2, 3 };
        uint cIdx = idxMap[vid];
        float2 world;
        if (cIdx == 0)      { world = bot0; o.local = float2(0.0, -1.0); o.amp = h0 / max(maxH, 1e-4); }
        else if (cIdx == 1) { world = top0; o.local = float2(0.0,  1.0); o.amp = h0 / max(maxH, 1e-4); }
        else if (cIdx == 2) { world = top1; o.local = float2(1.0,  1.0); o.amp = h1 / max(maxH, 1e-4); }
        else                { world = bot1; o.local = float2(1.0, -1.0); o.amp = h1 / max(maxH, 1e-4); }
        o.segLen = 10.0; o.halfW = 1.0;
        o.pos = float4(world.x / aspect * 2.0, -world.y * 2.0, 0.0, 1.0);
        return o;
    }

    float2 A, B;
    float widthPx;
    float ampVal;
    if (layer == 1) { A = bot0; B = top0; widthPx = 1.50; ampVal = h0 / max(maxH, 1e-4); }
    else if (layer == 2) { A = top0; B = top1; widthPx = 2.15; ampVal = max(h0, h1) / max(maxH, 1e-4); }
    else { A = bot0; B = bot1; widthPx = 2.15; ampVal = max(h0, h1) / max(maxH, 1e-4); }

    float2 delta = B - A;
    float len = length(delta);
    float2 dir = (len > 1e-6) ? (delta / len) : float2(1.0, 0.0);
    float2 perp = float2(-dir.y, dir.x);
    float padW = widthPx * px;
    float2 corners[4] = {
        A - dir * padW - perp * padW,
        B + dir * padW - perp * padW,
        B + dir * padW + perp * padW,
        A - dir * padW + perp * padW
    };
    float lenPx = len / px;
    float2 uvs[4] = {
        float2(-widthPx, -widthPx),
        float2(lenPx + widthPx, -widthPx),
        float2(lenPx + widthPx,  widthPx),
        float2(-widthPx,  widthPx)
    };
    static const uint qIdx[6] = { 0, 1, 2, 0, 2, 3 };
    uint ci = qIdx[vid];
    float2 world = corners[ci];
    o.pos = float4(world.x / aspect * 2.0, -world.y * 2.0, 0.0, 1.0);
    o.local = uvs[ci];
    o.amp = ampVal;
    o.segLen = lenPx;
    o.halfW = widthPx;
    return o;
}
)HLSL";

// Pass 2C: AE "Particle Polygons" (Longevity 9s, Birth 0.1->Death 0.5, Find Edges Invert Blend=20%, AudSpect 97% Radial Matte) + "Particle Dust" (Faded Sphere 50% Opacity)
inline constexpr const char* kVsParticles3D = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA;
    float4 paramsB; // x=particleDensity
    float4 paramsC; // z=templateId
    float4 coverDeepBg;
    float4 paramsD;
};

cbuffer SpectrumCB : register(b1) {
    float4 bins[40];
};

struct VSOut {
    float4 pos   : SV_Position;
    float2 p0    : TEXCOORD0;
    float2 p1    : TEXCOORD1;
    float2 p2    : TEXCOORD2;
    float2 local : TEXCOORD3;
    float4 info  : TEXCOORD4;
};

static const float TWO_PI = 6.28318530718;

float hash11(float p) {
    p = frac(p * 0.1031);
    p *= p + 33.33;
    p *= p + p;
    return frac(p);
}

float getBin(int idx, int numBins) {
    int m = idx % numBins;
    if (m < 0) m += numBins;
    float4 v = bins[m >> 2];
    int c = m & 3;
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
    return v.w;
}

float sampleAudioTrackMatte(float theta, int numBins) {
    float rel = paramsA.y + rotRad - theta;
    float u = frac(rel / TWO_PI) * float(numBins);
    int c = int(floor(u)) % numBins;
    // Matches AE Particle Polygons [0]: AudSpect (0.6*MaxH, 2x Scale) + CC Radial Fast Blur 97% + Pro Levels 0.94!
    float acc = 0.0;
    acc += getBin(c - 3, numBins) * 0.08;
    acc += getBin(c - 2, numBins) * 0.14;
    acc += getBin(c - 1, numBins) * 0.18;
    acc += getBin(c,     numBins) * 0.22;
    acc += getBin(c + 1, numBins) * 0.18;
    acc += getBin(c + 2, numBins) * 0.14;
    acc += getBin(c + 3, numBins) * 0.08;
    return saturate(pow(acc * 1.45, 0.94));
}

float3 rot3D(float3 v, float ax, float ay, float az) {
    float cx = cos(ax), sx = sin(ax);
    float cy = cos(ay), sy = sin(ay);
    float cz = cos(az), sz = sin(az);
    v = float3(v.x, v.y * cx - v.z * sx, v.y * sx + v.z * cx);
    v = float3(v.x * cy + v.z * sy, v.y, -v.x * sy + v.z * cy);
    v = float3(v.x * cz - v.y * sz, v.x * sz + v.y * cz, v.z);
    return v;
}

VSOut main(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    VSOut o;
    static const float2 corners[6] = {
        float2(-1.0, -1.0), float2( 1.0, -1.0), float2(-1.0,  1.0),
        float2(-1.0,  1.0), float2( 1.0, -1.0), float2( 1.0,  1.0)
    };
    float2 c = corners[vid];
    float aspect = resolution.x / max(resolution.y, 1.0);
    int numBins = max(16, int(paramsA.w + 0.5));
    float tmpl = paramsC.z;
    float density = paramsB.x;

    float id = float(iid);
    float r1 = hash11(id * 1.13 + 0.7);
    float r2 = hash11(id * 2.71 + 1.9);
    float r3 = hash11(id * 4.37 + 3.1);
    float r4 = hash11(id * 7.19 + 5.3);
    float r5 = hash11(id * 9.41 + 2.3);

    bool isDust = (iid >= 150) || (tmpl > 0.5 && tmpl < 1.5);
    // AE exact Longevity: Polygons = 9.0s (speed ~0.111), Dust = 6.0s (speed ~0.166)
    float lifeSpeed = isDust ? (0.11 + r2 * 0.11) : (0.085 + r2 * 0.055);
    float age = frac(r1 + timeSec * lifeSpeed);

    float2 center;
    float audioMask = bass;
    float radialAtten = 1.0;

    if (tmpl > 0.5 && tmpl < 1.5) {
        float x = (r3 - 0.5) * aspect * 1.05 + sin(timeSec * 0.35 + id) * 0.03;
        float y = lerp(0.46, -0.48, age);
        center = float2(x, y);
        radialAtten = 0.65;
    } else if (tmpl > 2.5) {
        float x = (r3 - 0.5) * aspect * 0.96;
        float yDir = (r5 > 0.5) ? 1.0 : -1.0;
        float y = yDir * lerp(0.02, 0.42 + r4 * 0.08, pow(age, 0.80));
        center = float2(x, y);
        int bIdx = int(saturate(r3) * float(numBins - 1));
        audioMask = saturate(getBin(bIdx, numBins) * 1.4);
        radialAtten = 1.0 - smoothstep(0.28, 0.48, abs(y)) * 0.5;
    } else {
        float2 origin = (tmpl > 1.5) ? float2((0.285 - 0.5) * aspect, -0.01) : float2(0.0, 0.0);
        float ringR = (tmpl > 1.5) ? (paramsA.z * 0.75) : paramsA.z;
        float angle = r3 * TWO_PI + timeSec * (isDust ? 0.04 : 0.022) * (r4 > 0.5 ? 1.0 : -1.0);
        float startR = isDust ? (ringR * 0.55) : (ringR * 0.80);
        float endR   = isDust ? (ringR * 2.05 + r4 * 0.30) : (ringR * 1.58 + r4 * 0.16);
        float radius = lerp(startR, endR, pow(age, 0.82)) + bass * 0.012;
        center = origin + float2(cos(angle), sin(angle)) * radius;
        audioMask = sampleAudioTrackMatte(angle, numBins);
        // Dust dual mask (500px outer, 200px inner); Polygons matte falloff
        radialAtten = isDust
            ? (smoothstep(ringR * 0.50, ringR * 0.95, radius) * (1.0 - smoothstep(ringR * 1.45, ringR * 2.25, radius)))
            : (1.0 - smoothstep(ringR * 1.15, ringR * 1.88, radius) * 0.52);
    }

    // AE Birth Size 0.1 -> Death Size 0.5 (Size Variation 0.4) for Polygons; 0.0 -> 0.3 for Dust
    float baseSize = isDust ? (0.0026 + r4 * 0.0034) : (0.015 + r4 * 0.026);
    float sizeCurve = isDust
        ? (smoothstep(0.0, 0.18, age) * lerp(0.35, 1.05, age))
        : (smoothstep(0.0, 0.18, age) * lerp(0.30, 1.25, age));
    float size = baseSize * sizeCurve * (1.0 + bass * 0.10);

    float2 world = center + c * size;
    o.pos = float4(world.x / aspect * 2.0, -world.y * 2.0, 0.0, 1.0);
    o.local = c;

    float3 v0 = float3(0.0, -0.84 - 0.14 * r5, 0.0);
    float3 v1 = float3(-0.78 - 0.16 * r1, 0.62 + 0.12 * r2, 0.0);
    float3 v2 = float3(0.68 + 0.22 * r4, 0.54 - 0.16 * r3, 0.0);

    float ax = r1 * TWO_PI + timeSec * (0.60 + r2 * 0.95) * (r5 > 0.5 ? 1.0 : -1.0);
    float ay = r3 * TWO_PI + timeSec * (0.50 + r4 * 1.05) * (r2 > 0.5 ? 1.0 : -1.0);
    float az = r5 * TWO_PI + timeSec * (0.40 + r1 * 0.70);

    float3 rv0 = rot3D(v0, ax, ay, az);
    float3 rv1 = rot3D(v1, ax, ay, az);
    float3 rv2 = rot3D(v2, ax, ay, az);

    o.p0 = rv0.xy / (2.6 - rv0.z * 0.55) * 2.4;
    o.p1 = rv1.xy / (2.6 - rv1.z * 0.55) * 2.4;
    o.p2 = rv2.xy / (2.6 - rv2.z * 0.55) * 2.4;

    float fade = smoothstep(0.0, 0.15, age) * (1.0 - smoothstep(0.60, 1.0, age));
    // Dust Opacity = 0.5 (Visual[8] Exp+2), Polygons tracked by AudSpect radial matte!
    float alpha = fade * radialAtten * saturate(density) *
                  (isDust ? (0.48 + bass * 0.35) : (0.28 + audioMask * 0.92 + bass * 0.16));

    o.info = float4(isDust ? 1.0 : 0.0, alpha, r4, audioMask);
    return o;
}
)HLSL";

inline constexpr const char* kPsParticles3D = R"HLSL(
cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA;
    float4 paramsB;
    float4 paramsC;
    float4 coverDeepBg;
    float4 paramsD;
};

struct PSIn {
    float4 pos   : SV_Position;
    float2 p0    : TEXCOORD0;
    float2 p1    : TEXCOORD1;
    float2 p2    : TEXCOORD2;
    float2 local : TEXCOORD3;
    float4 info  : TEXCOORD4;
};

float distToSeg(float2 p, float2 a, float2 b) {
    float2 pa = p - a, ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6));
    return length(pa - ba * h);
}

float cross2(float2 a, float2 b) { return a.x * b.y - a.y * b.x; }

float4 main(PSIn i) : SV_Target {
    if (i.info.y <= 0.002) discard;
    if (i.info.x > 0.5) {
        // AE Particle Dust: Faded Sphere tinted by Spectrum Color (50% Opacity)
        float d = length(i.local);
        float glow = exp(-d * d * 8.0);
        float3 col = lerp(spectrumColor.rgb, accentColor.rgb, i.info.z) * glow * i.info.y * 0.78;
        return float4(col, glow * i.info.y);
    }

    float2 p = i.local;
    float d0 = distToSeg(p, i.p0, i.p1);
    float d1 = distToSeg(p, i.p1, i.p2);
    float d2 = distToSeg(p, i.p2, i.p0);
    float dEdge = min(d0, min(d1, d2));

    float c0 = cross2(i.p1 - i.p0, p - i.p0);
    float c1 = cross2(i.p2 - i.p1, p - i.p1);
    float c2 = cross2(i.p0 - i.p2, p - i.p2);
    bool insideBool = ((c0 >= 0.0 && c1 >= 0.0 && c2 >= 0.0) || (c0 <= 0.0 && c1 <= 0.0 && c2 <= 0.0));
    float inside = insideBool ? 1.0 : 0.0;

    // AE Exact: Find Edges (Invert=1, Blend with Original=20%) -> 80% crisp neon edge + 20% tinted interior!
    float edge = smoothstep(0.088, 0.015, dEdge);
    float softHalo = exp(-dEdge * 10.5) * 0.24;
    float facetGrad = saturate(0.5 + dot(p, float2(0.5, -0.7)));
    float fill = inside * (0.16 + 0.14 * facetGrad);

    float3 baseCol = lerp(spectrumColor.rgb, accentColor.rgb, i.info.z * 0.35 + i.info.w * 0.30);
    float3 edgeCol = lerp(baseCol, float3(1.0, 1.0, 1.0), 0.38 + 0.24 * i.info.w);

    float3 col = (edgeCol * edge * 0.85 + baseCol * (fill + softHalo)) * i.info.y * 0.88;
    float a = saturate((edge * 0.8 + fill) * i.info.y);
    return float4(col, a);
}
)HLSL";

// Pass 3B: AE Visual [5] Beat-triggered CC Radial Blur (God Rays & Camera Pulsation)
inline constexpr const char* kPsRadialBlur = R"HLSL(
Texture2D srcTex : register(t0);
SamplerState linSamp : register(s0);

cbuffer RadialCB : register(b0) {
    float strength;
    float2 center;
    float pad;
};

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 dir = uv - center;
    float4 acc = float4(0.0, 0.0, 0.0, 0.0);
    float wSum = 0.0;
    const int kSamples = 14;
    [unroll]
    for (int i = 0; i < kSamples; ++i) {
        float t = float(i) / float(kSamples - 1);
        float scale = 1.0 - t * strength;
        float w = (1.0 - t * 0.62);
        acc += srcTex.Sample(linSamp, center + dir * scale) * w;
        wSum += w;
    }
    return acc / wSum;
}
)HLSL";

// Pass 5: FULL FORENSIC AE COMPOSITE!
// - Visual[12] BG + Visual[6..10] Spikes/Polygons/Dust + 12px Tight Halo + 50px Mid Glow + 200px Wide HDR Aura
// - Visual[4] Beat Exposure (-0.5..0) & Gamma (0.75..1.0)
// - Visual[2..3] Optical Flares Main + Rainbow Bokeh (works on ALL 4 templates, 150% core-clamped curve!)
// - Visual RGB Exact Radial Scale Chromatic Aberration (R: +0.0058*s, G: +0.0029*s, B: 0)
// - Main Comp [2..3] True Multi-Scale Silky Optical HUD Glow (half-res inner + quarter-res wide, ZERO mosaic!)
// - Controls [8] ADBE Noise = 2.0% Anti-Banding Film Grain!
inline constexpr const char* kPsComposite = R"HLSL(
Texture2D bgTex        : register(t0);
Texture2D hudGlowWide  : register(t1); // Quarter-res silky 36px optical HUD glow (ZERO mosaic!)
Texture2D visTex       : register(t2);
Texture2D tightGlowTex : register(t3); // AE Visual [6] & [9]: 12px Fast Blur duplicate halo!
Texture2D radialTex    : register(t4); // AE Visual [5]: CC Radial Blur pulsation!
Texture2D bloomMidTex  : register(t5); // AE Visual [4] Glow 1: 50px @ 0.15
Texture2D bloomWideTex : register(t6); // AE Visual [4] Glow 2: 200px @ 0.30 wide aura!
Texture2D hudTex       : register(t7);
Texture2D hudGlowInner : register(t8); // Half-res tight optical HUD glow
SamplerState linSamp   : register(s0);

cbuffer FrameCB : register(b0) {
    float2 resolution; float timeSec; float bass;
    float rms; float rotRad; float spectrumGain; float chromaticAmt;
    float4 spectrumColor;
    float4 accentColor;
    float4 bgInner;
    float4 bgOuter;
    float4 coverRectNorm;
    float4 paramsA; // x=hasBgImage
    float4 paramsB; // y=bloomStrength, z=flareStrength
    float4 paramsC; // z=templateId, w=flags (bit1=showRadialRays, bit2=enableFilmNoise)
    float4 coverDeepBg;
    float4 paramsD; // x=titlesGlowStrength, y=filmNoiseAmt
};

float3 softClip(float3 x) {
    return x / (1.0 + x * 0.24);
}

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

// Authentic AE OpticalFlares_Still_Main + OpticalFlares_Still_Rainbow
// Available in ALL templates!
// Curve guarantee: at 150% (flareAmt=1.5), main source hotspot brightness == 100%,
// while screen-wide glow/brightening stays at full 150%!
float3 evalOpticalFlare(float2 uv, float aspect, float bassVal, float3 specCol, float3 accCol, float flareAmt, float hasBg) {
    if (flareAmt <= 0.005) return float3(0.0, 0.0, 0.0);
    float2 p = (uv - 0.5) * float2(aspect, 1.0);
    float2 fp = p - float2(0.0, 0.495);
    float dCore = length(fp * float2(0.78, 1.30));

    float bgDamp = (hasBg > 0.5) ? 0.86 : 1.08;
    float baseAmp = (0.68 + bassVal * 0.62) * bgDamp;

    // Smooth core curve: 0->0, 1.0->0.82, 1.5->1.00 (exact 100% brightness at 150% slider!)
    float coreScale = flareAmt / (1.0 + 0.5 * pow(saturate(flareAmt / 1.5), 1.6));
    float coreAmp = baseAmp * coreScale;

    // Rest-of-screen brightening stays full flareAmt (1.5x at 150%), while subtracting only the >1.0 excess inside the tiny source hotspot
    float extraOver100 = max(0.0, flareAmt - 1.0);
    float centerHotspot = exp(-dCore * dCore * 20.0);
    float envAmp = baseAmp * (flareAmt - extraOver100 * centerHotspot);
    float wideEnvAmp = baseAmp * flareAmt;

    float core = exp(-dCore * dCore * 42.0) * 0.68 * coreAmp;
    float midGlow = exp(-dCore * 4.6) * 0.38 * envAmp;
    float wideGlow = exp(-dCore * 2.0) * 0.20 * wideEnvAmp;
    float hStreak = exp(-abs(fp.y) * 26.0) * exp(-abs(fp.x) * 2.0) * 0.32 * envAmp;

    // Subtle rainbow/cyan optical bokeh rings (OpticalFlares_Still_Rainbow)
    float dB1 = length(p - float2(-0.03, 0.17));
    float b1 = smoothstep(0.092, 0.072, dB1) * smoothstep(0.035, 0.070, dB1) * 0.065 * wideEnvAmp;
    float dB2 = length(p - float2(0.04, -0.15));
    float b2 = smoothstep(0.058, 0.040, dB2) * 0.048 * wideEnvAmp;
    float3 rainbowTint = lerp(accCol, float3(0.95, 0.65, 1.0), 0.35);

    return lerp(specCol, float3(1.0, 1.0, 1.0), 0.68) * core +
           lerp(accCol, specCol, 0.38) * (midGlow + wideGlow + hStreak) +
           rainbowTint * (b1 + b2);
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float aspect = resolution.x / max(resolution.y, 1.0);
    float3 bg = bgTex.Sample(linSamp, uv).rgb;
    float tmpl = paramsC.z;
    bool splitLayout = (tmpl > 0.5 && tmpl < 2.5);

    // AE Visual RGB: R Scale = 100% + s, G Scale = 100% + 0.5*s, B = 100%
    float caScale = 0.0058 * chromaticAmt;
    float2 uvR = (uv - 0.5) / (1.0 + caScale) + 0.5;
    float2 uvG = (uv - 0.5) / (1.0 + caScale * 0.5) + 0.5;
    float2 uvB = uv;

    float3 vis;
    vis.r = visTex.Sample(linSamp, uvR).r;
    vis.g = visTex.Sample(linSamp, uvG).g;
    vis.b = visTex.Sample(linSamp, uvB).b;

    // AE Visual [6] & [9]: 12px Fast Blur duplicate glow layer
    float3 tightGlow;
    tightGlow.r = tightGlowTex.Sample(linSamp, uvR).r;
    tightGlow.g = tightGlowTex.Sample(linSamp, uvG).g;
    tightGlow.b = tightGlowTex.Sample(linSamp, uvB).b;

    float3 radial = float3(0.0, 0.0, 0.0);
    if ((int(paramsC.w + 0.5) & 2) != 0) {
        radial.r = radialTex.Sample(linSamp, uvR).r;
        radial.g = radialTex.Sample(linSamp, uvG).g;
        radial.b = radialTex.Sample(linSamp, uvB).b;
    }

    // AE Visual [4]: 2-Tier Global HDR Glow (50px @ 0.15 + 200px @ 0.30) + Visual [6]/[9] Gamma=0.5 Color-Rich Halo!
    float3 haloTint = lerp(float3(1.0, 1.0, 1.0), lerp(accentColor.rgb, spectrumColor.rgb, 0.35), 0.62);
    float3 bloom50  = bloomMidTex.Sample(linSamp, uv).rgb * haloTint * 0.42 * paramsB.y;
    float3 bloom200 = bloomWideTex.Sample(linSamp, uv).rgb * haloTint * 0.56 * paramsB.y;

    // Optical Flare available on ALL templates!
    float hasBgOrArt = (paramsA.x > 0.5 || splitLayout) ? 1.0 : 0.0;
    float3 flare = evalOpticalFlare(uv, aspect, bass, spectrumColor.rgb, accentColor.rgb, paramsB.z, hasBgOrArt);

    // Beat-reactive subtle exposure/gamma pulse (AE Visual [4]: Exp -0.5..0.0, Gamma 0.75..1.0)
    float beatLift = 0.88 + bass * 0.24;
    float3 visualFx = (vis * 0.95 + tightGlow * haloTint * (0.58 * paramsB.y) +
                       radial * haloTint * (0.20 + bass * 0.16) * paramsB.y + bloom50 + bloom200) * beatLift + flare;

    float3 scene = saturate(softClip(bg + visualFx));

    // HUD + True Multi-Scale Silky Optical Glow (Half-res tight aura + Quarter-res wide 36px optical bloom -> ZERO mosaic!)
    float4 hud = hudTex.Sample(linSamp, uv);
    float3 hGlowInner = hudGlowInner.Sample(linSamp, uv).rgb;
    float3 hGlowWide  = hudGlowWide.Sample(linSamp, uv).rgb;
    float3 hGlow = hGlowInner * 0.46 + hGlowWide * 0.72;
    float tGlow = paramsD.x;

    if (splitLayout) {
        if (uv.x > 0.49 && uv.y > 0.18 && uv.y < 0.83) {
            float topFade = smoothstep(0.19, 0.275, uv.y);
            float botFade = 1.0 - smoothstep(0.715, 0.815, uv.y);
            float lyrMask = topFade * botFade;
            hud *= lyrMask;
            hGlow *= lyrMask;
        }
        float inDisc = (tmpl > 1.5) ? (1.0 - step(paramsA.z * 0.74, length((uv - float2(0.285, 0.49)) * float2(aspect, 1.0)))) : 0.0;
        float3 glowTint = lerp(float3(1.0, 1.0, 1.0), accentColor.rgb, 0.28);
        scene = saturate(scene + hGlow * glowTint * (1.0 - inDisc) * 0.42 * tGlow);
    } else {
        float inCover = step(coverRectNorm.x, uv.x) * step(uv.x, coverRectNorm.z) *
                        step(coverRectNorm.y, uv.y) * step(uv.y, coverRectNorm.w);
        float3 glowTint = lerp(float3(1.0, 1.0, 1.0), accentColor.rgb, 0.35);
        scene = saturate(scene + hGlow * glowTint * (1.0 - inCover) * 0.56 * tGlow);
    }

    float3 outCol = hud.rgb + scene * (1.0 - hud.a);

    // AE Controls [8]: ADBE Noise = 2.0% subtle temporal anti-banding film grain!
    if ((int(paramsC.w + 0.5) & 4) != 0) {
        float n = (hash12(pos.xy + frac(timeSec * 17.3) * 100.0) - 0.5) * 0.022;
        outCol = saturate(outCol + n);
    }

    return float4(saturate(outCol), 1.0);
}
)HLSL";

// Pass 6A & 6B: GPU RGB -> NV12 (BT.709 video range)
inline constexpr const char* kPsRgbToY = R"HLSL(
Texture2D srcTex : register(t0);
SamplerState ptSamp : register(s0);

float main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float3 rgb = srcTex.Sample(ptSamp, uv).rgb;
    float y = 0.182586 * rgb.r + 0.614231 * rgb.g + 0.062007 * rgb.b + 0.062745;
    return saturate(y);
}
)HLSL";

inline constexpr const char* kPsRgbToUV = R"HLSL(
Texture2D srcTex : register(t0);
SamplerState linSamp : register(s0);

float2 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float3 rgb = srcTex.Sample(linSamp, uv).rgb;
    float u = -0.100644 * rgb.r - 0.338572 * rgb.g + 0.439216 * rgb.b + 0.501961;
    float v =  0.439216 * rgb.r - 0.398942 * rgb.g - 0.040274 * rgb.b + 0.501961;
    return saturate(float2(u, v));
}
)HLSL";

} // namespace motive
