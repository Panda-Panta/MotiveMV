#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace motive {

inline constexpr const wchar_t* kAppName    = L"Motive MV Studio";
inline constexpr const wchar_t* kAppVersion = L"v1.2.1";
inline constexpr const wchar_t* kAppTitle   = L"Motive MV Studio v1.2.1";

struct Float3 {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
};

struct ColorPreset {
    std::wstring name;
    Float3 spectrumColor;   // AE "Spectrum Color"
    Float3 accentColor;     // Secondary highlight / flare accent
    Float3 bgRampInner;     // AE "BG Ramp Inner Color"
    Float3 bgRampOuter;     // AE "BG Ramp Outer Color"
    Float3 titlesColor;     // AE "Titles Color"
    Float3 progressColor;   // AE "Progress Bar Color"
    float chromaticShift;   // AE "Chromatic Aberration" (e.g. 1.4 for Ice)
};

enum class VisualTemplateId : int {
    CircularSpikes = 0,   // AE Audio Spectrum 01: Circular Spikes + BG Blocks + 3D Triangles
    CoverLyricsBars = 1,  // Split Cover Background + Right Smooth Scrolling Lyrics + Bottom Pure Cylinders (no top line)
    CircularPureBars = 2, // Circular Pure Rounded Bars (no connecting top line) + 3D Particles
    LinearSpikes = 3      // AE Horizontal Mirrored Spikes Waveform + 3D Particles
};

enum class OutputContainer : int {
    MkvLossless = 0, // .mkv with -c:a copy (perfect lossless FLAC / WAV / OPUS / MP3 support!)
    Mp4Compat = 1    // .mp4 with -movflags +faststart (AAC 320k or copy MP3/AAC)
};

enum class ColorPresetId : int {
    Ice = 0,
    Water = 1,
    Fire = 2,
    Gold = 3,
    Magic = 4,
    Silver = 5,
    AutoCover = 6,
    Custom = 7
};

enum class LyricsPosition : int {
    TopCenter = 0,
    BottomCenter = 1,
    Hidden = 2
};

enum class LyricsTransitionStyle : int {
    Fade = 0
};

enum class EncoderPreference : int {
    AutoGpu = 0,
    NvencH264 = 1,
    NvencHevc = 2,
    Qsv = 3,
    Amf = 4,
    CpuX264 = 5
};

struct TrackMetadata {
    std::wstring audioPath;
    std::wstring title;             // Editable
    std::wstring artist;            // Editable
    std::wstring album;             // Editable (optional subtitle for CoverLyricsBars header)
    std::wstring coverPath;         // Editable (square cover art / left art in split template)
    std::wstring backgroundPath;    // Editable (full-screen blurred background; independent from cover)
    std::wstring lyricsText;        // Editable (LRC or plain text)
    double durationSec = 0.0;       // LOCKED: strictly read from audio file
    int sampleRate = 44100;
    int channels = 2;
    std::wstring audioCodecName;    // e.g. L"flac", L"mp3", L"aac", L"pcm_s16le", L"opus"
    bool coverIsTempFile = false;
    std::wstring extractedCoverPath;// Temp file extracted from audio tags (owned for cleanup)
};

struct RenderConfig {
    // Output & encoding
    int width = 1920;
    int height = 1080;
    int fps = 60;              // Custom FPS (1..240)
    float bitrateMbps = 14.0f; // Custom bitrate in Mbps (1.0..500.0)
    OutputContainer container = OutputContainer::MkvLossless;
    EncoderPreference encoder = EncoderPreference::AutoGpu;
    std::wstring outputPath;

    // Template & color theme
    VisualTemplateId templateId = VisualTemplateId::CircularSpikes;
    ColorPresetId preset = ColorPresetId::Ice;
    Float3 customColor{0.22f, 0.72f, 1.00f};
    LyricsPosition lyricsPos = LyricsPosition::TopCenter;

    // Rich editable AE / Visualizer parameters
    int barCount = 100;             // 32..160 (Audio Bars Number)
    float startFreqHz = 20.0f;      // 20..300 Hz (AE default = 20 Hz)
    float endFreqHz = 1100.0f;      // 600..12000 Hz (AE default = 1000 Hz -> ~10.8 Hz per band = 1 exact FFT bin!)
    float spectrumGain = 1.0f;      // 0.3..2.5 (Audio Bars Max Height multiplier)
    float smoothing = 0.25f;        // 0.0..1.0 (Snappy AE-like response)

    float circleRadius = 0.284f;    // 0.18..0.38 (normalized height)
    float circleStartAngleDeg = 318.0f; // 1:35 o'clock matching real D:\Videos AE renders!
    float rotationSpeedDeg = 0.0f;  // AE template default = 0 deg/s (user can adjust -30..+30!)

    float particleDensity = 1.0f;   // 0.0..2.0 (triangles & dust amount/brightness)
    float bloomStrength = 1.0f;     // 0.0..2.0 (AE 50px + 200px global glow multiplier)
    float chromaticStrength = 1.0f; // 0.0..3.0 (AE Visual RGB scale multiplier)
    float flareStrength = 1.0f;     // 0.0..1.5 (AE Optical Flares Brightness — works on ALL templates!)
    float bgBlurStrength = 1.0f;    // 0.0..2.5 (AE Gaussian Blur 2 = 20px at 1.0)
    float bgDarken = 0.38f;         // 0.0..0.85 (AE 5. Background Opacity = 60% -> ~38-40% dim!)
    float beatZoomStrength = 0.70f; // 0.0..2.0 (AE Camera/Circle beat pulsation)
    bool beatBlurEnabled = false;   // Whether beat breathing zoom deepens background blur
    float beatBlurStrength = 0.80f; // 0.0..2.0 (Amplitude of beat-reactive extra background blur)

    // Component toggles
    bool showCoverArt = true;
    bool showTitles = true;
    bool showProgressBar = true;
    bool showTime = true;
    bool showRadialRays = true;
    bool showBaseRingThroughSpikes = false; // False matches authentic AE (no center ring bisecting spikes)
    bool enableFilmNoise = true;            // Matches AE Controls [8]: ADBE Noise 2.0% anti-banding grain!

    // Rich Typography & HUD Layout Parameters (all live-editable!)
    std::wstring fontFamily = L"Microsoft YaHei UI";       // Title / Artist / Time font family
    int fontWeight = 400;                                  // 300=Light, 400=Regular, 600=SemiBold, 700=Bold
    std::wstring lyricsFontFamily = L"Microsoft YaHei UI"; // Lyrics independent font family
    int lyricsFontWeight = 400;                            // 300=Light, 400=Regular, 600=SemiBold, 700=Bold
    bool lyricsTransitionEnabled = true;                   // Templates 0 & 3: false=HardCut, true=style
    LyricsTransitionStyle lyricsTransitionStyle = LyricsTransitionStyle::Fade;
    float titleFontSize = 48.0f;    // 24..80 px @ 1080p
    float artistFontSize = 27.0f;   // 14..48 px @ 1080p
    float lyricsFontSize = 34.0f;   // 18..56 px @ 1080p (Split Lyrics uses this for active line too!)
    float timeFontSize = 34.0f;     // 18..54 px @ 1080p
    float coverArtScalePct = 50.0f; // 20..100% (AE exact: 400 * scale / 100 -> 50% = 200x200 px!)
    float progressBarThick = 2.6f;     // 1.0..6.0 px @ 1080p
    float titlesGlowStrength = 1.0f;   // 0.0..2.0 (AE Titles - Glow 1: 36px @ 20% opacity)
    float playheadRingStrength = 1.0f; // 0.0..2.0 (Progress playhead glowing outer ring opacity/intensity)
    float playheadTrailStrength = 1.0f;// 0.0..2.0 (Progress playhead shooting-star meteor trail opacity/intensity)
    int textColorMode = 0;             // 0=Follow Preset (AE Titles Color), 1=Pure White, 2=Custom RGB
    Float3 customTextColor{1.0f, 1.0f, 1.0f};
    int playheadColorMode = 0;      // 0=Follow Preset (Progress Color), 1=Pure White, 2=Custom RGB
    Float3 customPlayheadColor{0.42f, 0.88f, 1.0f};

    // Preview audio playback settings (auto-saved)
    float previewVolume = 0.80f;    // 0.0..1.0
    bool previewMuted = false;
};

struct LyricLine {
    double startTime = 0.0;
    double endTime = 0.0;
    std::wstring primary;
    std::wstring secondary; // Optional bilingual / translation line at same timestamp
};

struct ActiveLyricState {
    std::wstring primary;
    std::wstring secondary;
    std::wstring nextLine;
    float opacity = 0.0f;
    float slideOffset = 0.0f;
};

struct ScrollLyricsState {
    const std::vector<LyricLine>* allLines = nullptr;
    int activeIndex = -1;       // Exact current active line index
    double smoothScrollIdx = 0.0; // Smoothly eased floating-point scroll position for silky transitions
    float activeHighlight = 1.0f; // 0..1 active pulse
};

struct AudioAnalysis {
    static constexpr int kMaxBins = 160;
    int numBins = 100;
    int fps = 60;
    int totalFrames = 0;
    double durationSec = 0.0;
    float startFreqHz = 24.0f;
    float endFreqHz = 1800.0f;
    float smoothing = 0.45f;
    bool logScale = false; // True for pure bars / musical log distribution, false for AE quasi-linear spikes

    // Flat array: totalFrames * kMaxBins (only first numBins populated)
    std::vector<float> spectrum;
    std::vector<float> bassEnergy;
    std::vector<float> rmsEnergy;

    const float* frameBins(int frameIdx) const {
        if (totalFrames <= 0) return nullptr;
        if (frameIdx < 0) frameIdx = 0;
        if (frameIdx >= totalFrames) frameIdx = totalFrames - 1;
        return spectrum.data() + static_cast<size_t>(frameIdx) * kMaxBins;
    }

    float frameBass(int frameIdx) const {
        if (totalFrames <= 0) return 0.0f;
        if (frameIdx < 0) frameIdx = 0;
        if (frameIdx >= totalFrames) frameIdx = totalFrames - 1;
        return bassEnergy[frameIdx];
    }

    float frameRms(int frameIdx) const {
        if (totalFrames <= 0) return 0.0f;
        if (frameIdx < 0) frameIdx = 0;
        if (frameIdx >= totalFrames) frameIdx = totalFrames - 1;
        return rmsEnergy[frameIdx];
    }
};

inline void applyTemplateDefaults(RenderConfig& cfg, VisualTemplateId tmpl) {
    cfg.templateId = tmpl;
    switch (tmpl) {
        case VisualTemplateId::CircularSpikes:
            cfg.barCount = 100;
            cfg.startFreqHz = 20.0f;
            cfg.endFreqHz = 1100.0f;
            cfg.spectrumGain = 1.0f;
            cfg.smoothing = 0.25f;
            cfg.circleRadius = 0.284f;
            cfg.circleStartAngleDeg = 318.0f;
            cfg.rotationSpeedDeg = 0.0f;
            cfg.particleDensity = 1.0f;
            cfg.bloomStrength = 1.0f;
            cfg.chromaticStrength = 1.0f;
            cfg.flareStrength = 1.0f;
            cfg.bgBlurStrength = 1.0f;
            cfg.bgDarken = 0.38f;
            cfg.beatZoomStrength = 0.70f;
            cfg.showRadialRays = true;
            cfg.showBaseRingThroughSpikes = false;
            break;
        case VisualTemplateId::CoverLyricsBars:
            cfg.barCount = 72;
            cfg.startFreqHz = 32.0f;
            cfg.endFreqHz = 7500.0f;
            cfg.spectrumGain = 1.05f;
            cfg.smoothing = 0.55f;
            cfg.particleDensity = 0.45f;
            cfg.bloomStrength = 0.65f;
            cfg.chromaticStrength = 0.0f;
            cfg.flareStrength = 0.25f;
            cfg.bgBlurStrength = 1.15f;
            cfg.bgDarken = 0.18f;
            cfg.beatZoomStrength = 0.45f;
            cfg.showRadialRays = false;
            break;
        case VisualTemplateId::CircularPureBars:
            cfg.barCount = 84;
            cfg.startFreqHz = 30.0f;
            cfg.endFreqHz = 6000.0f;
            cfg.spectrumGain = 1.05f;
            cfg.smoothing = 0.50f;
            cfg.circleRadius = 0.275f;
            cfg.circleStartAngleDeg = 0.0f;
            cfg.rotationSpeedDeg = 5.0f;
            cfg.particleDensity = 0.90f;
            cfg.bloomStrength = 0.90f;
            cfg.chromaticStrength = 0.85f;
            cfg.flareStrength = 0.55f;
            cfg.bgBlurStrength = 1.0f;
            cfg.bgDarken = 0.24f;
            cfg.beatZoomStrength = 0.90f;
            cfg.showRadialRays = true;
            break;
        case VisualTemplateId::LinearSpikes:
            cfg.barCount = 112;
            cfg.startFreqHz = 28.0f;
            cfg.endFreqHz = 4500.0f;
            cfg.spectrumGain = 1.05f;
            cfg.smoothing = 0.42f;
            cfg.particleDensity = 1.0f;
            cfg.bloomStrength = 1.0f;
            cfg.chromaticStrength = 1.0f;
            cfg.flareStrength = 0.85f;
            cfg.bgBlurStrength = 1.0f;
            cfg.bgDarken = 0.28f;
            cfg.beatZoomStrength = 0.85f;
            cfg.showRadialRays = true;
            break;
    }
}

inline ColorPreset makeCustomTheme(Float3 c, const std::wstring& name) {
    Float3 acc{
        std::min(1.0f, c.r * 1.18f + 0.16f),
        std::min(1.0f, c.g * 1.18f + 0.16f),
        std::min(1.0f, c.b * 1.18f + 0.16f)
    };
    Float3 inner{c.r * 0.24f, c.g * 0.24f, c.b * 0.24f};
    Float3 outer{c.r * 0.09f, c.g * 0.09f, c.b * 0.09f};
    Float3 titles{
        std::min(1.0f, c.r * 0.15f + 0.86f),
        std::min(1.0f, c.g * 0.15f + 0.86f),
        std::min(1.0f, c.b * 0.15f + 0.86f)
    };
    Float3 prog{
        std::min(1.0f, c.r * 0.55f + 0.45f),
        std::min(1.0f, c.g * 0.55f + 0.45f),
        std::min(1.0f, c.b * 0.55f + 0.45f)
    };
    return {name, c, acc, inner, outer, titles, prog, 1.4f};
}

// Exact official RGB tables extracted directly from AE COMP "Controls" layers [2]..[7]!
inline ColorPreset getColorPreset(
    ColorPresetId id,
    Float3 autoCoverAccent = {106.0f/255.0f, 215.0f/255.0f, 1.0f},
    Float3 customColor = {106.0f/255.0f, 215.0f/255.0f, 1.0f}) {
    auto rgb = [](float r, float g, float b) -> Float3 { return {r / 255.0f, g / 255.0f, b / 255.0f}; };
    switch (id) {
        case ColorPresetId::Ice: // AE Controls [2]: Ice
            return {L"冰蓝 (Ice · AE原版)",
                    rgb(106, 215, 255), rgb(165, 236, 255),
                    rgb(48, 44, 56), rgb(29, 18, 33),
                    rgb(229, 250, 255), rgb(180, 236, 255), 1.4f};
        case ColorPresetId::Water: // AE Controls [4]: Water / Emerald Cyan
            return {L"碧水 (Water · AE原版)",
                    rgb(124, 255, 210), rgb(176, 255, 230),
                    rgb(13, 41, 13), rgb(6, 25, 52),
                    rgb(171, 255, 226), rgb(140, 255, 220), 1.4f};
        case ColorPresetId::Fire: // AE Controls [3]: Fire
            return {L"烈焰 (Fire · AE原版)",
                    rgb(255, 185, 128), rgb(255, 215, 165),
                    rgb(67, 13, 13), rgb(0, 3, 28),
                    rgb(232, 230, 255), rgb(255, 180, 120), 0.6f};
        case ColorPresetId::Gold: // AE Controls [6]: Gold
            return {L"流金 (Gold · AE原版)",
                    rgb(243, 246, 160), rgb(255, 252, 205),
                    rgb(58, 36, 17), rgb(18, 0, 0),
                    rgb(253, 255, 196), rgb(246, 232, 160), 1.0f};
        case ColorPresetId::Magic: // AE Controls [5]: Magic
            return {L"幻紫 (Magic · AE原版)",
                    rgb(133, 160, 245), rgb(185, 198, 255),
                    rgb(64, 43, 60), rgb(28, 0, 18),
                    rgb(230, 235, 255), rgb(175, 195, 255), 1.0f};
        case ColorPresetId::Silver: // AE Controls [7]: Silver
            return {L"银白 (Silver · AE原版)",
                    rgb(154, 203, 215), rgb(218, 242, 250),
                    rgb(64, 64, 64), rgb(26, 26, 26),
                    rgb(230, 248, 255), rgb(205, 232, 242), 1.0f};
        case ColorPresetId::AutoCover:
            return makeCustomTheme(autoCoverAccent, L"封面自适应 (Auto)");
        case ColorPresetId::Custom:
            return makeCustomTheme(customColor, L"自定义主色 (Custom)");
    }
    return getColorPreset(ColorPresetId::Ice);
}

std::wstring formatTimeMMSS(double seconds);
std::wstring formatTimeDetailed(double seconds);
std::string wideToUtf8(const std::wstring& w);
std::wstring utf8ToWide(const std::string& s);

} // namespace motive
