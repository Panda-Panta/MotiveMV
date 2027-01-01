#include "preset_store.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace motive {

namespace {

std::wstring getExeDirectory() {
    wchar_t buf[MAX_PATH * 4] = {};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0) return L".";
    return fs::path(buf).parent_path().wstring();
}

std::string formatHexRgb(const Float3& c) {
    int r = std::clamp(static_cast<int>(std::lround(c.r * 255.0f)), 0, 255);
    int g = std::clamp(static_cast<int>(std::lround(c.g * 255.0f)), 0, 255);
    int b = std::clamp(static_cast<int>(std::lround(c.b * 255.0f)), 0, 255);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", r, g, b);
    return buf;
}

bool parseHexRgb(const std::string& s, Float3& out) {
    std::string t = s;
    if (!t.empty() && t[0] == '#') t.erase(t.begin());
    if (t.size() != 6) return false;
    try {
        unsigned int val = std::stoul(t, nullptr, 16);
        out.r = ((val >> 16) & 0xFF) / 255.0f;
        out.g = ((val >> 8) & 0xFF) / 255.0f;
        out.b = (val & 0xFF) / 255.0f;
        return true;
    } catch (...) {
        return false;
    }
}

std::string trimAscii(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}

std::string fmtFloat(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4f", v);
    return buf;
}

void writeTemplateFields(std::ostringstream& oss, const RenderConfig& cfg, bool includeTemplateId) {
    if (includeTemplateId) {
        oss << "templateId=" << static_cast<int>(cfg.templateId) << "\n";
    }
    oss << "preset=" << static_cast<int>(cfg.preset) << "\n";
    oss << "customColor=" << formatHexRgb(cfg.customColor) << "\n";
    oss << "lyricsPos=" << static_cast<int>(cfg.lyricsPos) << "\n";

    oss << "barCount=" << cfg.barCount << "\n";
    oss << "startFreqHz=" << fmtFloat(cfg.startFreqHz) << "\n";
    oss << "endFreqHz=" << fmtFloat(cfg.endFreqHz) << "\n";
    oss << "spectrumGain=" << fmtFloat(cfg.spectrumGain) << "\n";
    oss << "smoothing=" << fmtFloat(cfg.smoothing) << "\n";
    oss << "circleRadius=" << fmtFloat(cfg.circleRadius) << "\n";
    oss << "circleStartAngleDeg=" << fmtFloat(cfg.circleStartAngleDeg) << "\n";
    oss << "rotationSpeedDeg=" << fmtFloat(cfg.rotationSpeedDeg) << "\n";
    oss << "particleDensity=" << fmtFloat(cfg.particleDensity) << "\n";
    oss << "bloomStrength=" << fmtFloat(cfg.bloomStrength) << "\n";
    oss << "chromaticStrength=" << fmtFloat(cfg.chromaticStrength) << "\n";
    oss << "flareStrength=" << fmtFloat(cfg.flareStrength) << "\n";
    oss << "bgBlurStrength=" << fmtFloat(cfg.bgBlurStrength) << "\n";
    oss << "bgDarken=" << fmtFloat(cfg.bgDarken) << "\n";
    oss << "beatZoomStrength=" << fmtFloat(cfg.beatZoomStrength) << "\n";
    oss << "beatBlurEnabled=" << (cfg.beatBlurEnabled ? 1 : 0) << "\n";
    oss << "beatBlurStrength=" << fmtFloat(cfg.beatBlurStrength) << "\n";

    oss << "showCoverArt=" << (cfg.showCoverArt ? 1 : 0) << "\n";
    oss << "showTitles=" << (cfg.showTitles ? 1 : 0) << "\n";
    oss << "showProgressBar=" << (cfg.showProgressBar ? 1 : 0) << "\n";
    oss << "showTime=" << (cfg.showTime ? 1 : 0) << "\n";
    oss << "showRadialRays=" << (cfg.showRadialRays ? 1 : 0) << "\n";
    oss << "showBaseRingThroughSpikes=" << (cfg.showBaseRingThroughSpikes ? 1 : 0) << "\n";
    oss << "enableFilmNoise=" << (cfg.enableFilmNoise ? 1 : 0) << "\n";

    oss << "fontFamily=" << wideToUtf8(cfg.fontFamily) << "\n";
    oss << "fontWeight=" << cfg.fontWeight << "\n";
    oss << "lyricsFontFamily=" << wideToUtf8(cfg.lyricsFontFamily) << "\n";
    oss << "lyricsFontWeight=" << cfg.lyricsFontWeight << "\n";
    oss << "lyricsTransitionEnabled=" << (cfg.lyricsTransitionEnabled ? 1 : 0) << "\n";
    oss << "lyricsTransitionStyle=" << static_cast<int>(cfg.lyricsTransitionStyle) << "\n";
    oss << "titleFontSize=" << fmtFloat(cfg.titleFontSize) << "\n";
    oss << "artistFontSize=" << fmtFloat(cfg.artistFontSize) << "\n";
    oss << "lyricsFontSize=" << fmtFloat(cfg.lyricsFontSize) << "\n";
    oss << "timeFontSize=" << fmtFloat(cfg.timeFontSize) << "\n";
    oss << "coverArtScalePct=" << fmtFloat(cfg.coverArtScalePct) << "\n";
    oss << "progressBarThick=" << fmtFloat(cfg.progressBarThick) << "\n";
    oss << "titlesGlowStrength=" << fmtFloat(cfg.titlesGlowStrength) << "\n";
    oss << "playheadRingStrength=" << fmtFloat(cfg.playheadRingStrength) << "\n";
    oss << "playheadTrailStrength=" << fmtFloat(cfg.playheadTrailStrength) << "\n";
    oss << "textColorMode=" << cfg.textColorMode << "\n";
    oss << "customTextColor=" << formatHexRgb(cfg.customTextColor) << "\n";
    oss << "playheadColorMode=" << cfg.playheadColorMode << "\n";
    oss << "customPlayheadColor=" << formatHexRgb(cfg.customPlayheadColor) << "\n";
}

bool applyKeyValueToConfig(const std::string& k, const std::string& v, RenderConfig& cfg) {
    try {
        if (k == "templateId") {
            cfg.templateId = static_cast<VisualTemplateId>(std::clamp(std::stoi(v), 0, 3));
        } else if (k == "preset") {
            cfg.preset = static_cast<ColorPresetId>(std::clamp(std::stoi(v), 0, 7));
        } else if (k == "customColor") {
            parseHexRgb(v, cfg.customColor);
        } else if (k == "lyricsPos") {
            cfg.lyricsPos = static_cast<LyricsPosition>(std::clamp(std::stoi(v), 0, 2));
        } else if (k == "barCount") {
            cfg.barCount = std::clamp(std::stoi(v), 32, 160);
        } else if (k == "startFreqHz") {
            cfg.startFreqHz = std::clamp(std::stof(v), 20.0f, 300.0f);
        } else if (k == "endFreqHz") {
            cfg.endFreqHz = std::clamp(std::stof(v), 600.0f, 12000.0f);
        } else if (k == "spectrumGain") {
            cfg.spectrumGain = std::clamp(std::stof(v), 0.30f, 2.40f);
        } else if (k == "smoothing") {
            cfg.smoothing = std::clamp(std::stof(v), 0.0f, 1.0f);
        } else if (k == "circleRadius") {
            cfg.circleRadius = std::clamp(std::stof(v), 0.18f, 0.38f);
        } else if (k == "circleStartAngleDeg") {
            cfg.circleStartAngleDeg = std::clamp(std::stof(v), 0.0f, 360.0f);
        } else if (k == "rotationSpeedDeg") {
            cfg.rotationSpeedDeg = std::clamp(std::stof(v), -30.0f, 30.0f);
        } else if (k == "particleDensity") {
            cfg.particleDensity = std::clamp(std::stof(v), 0.0f, 2.0f);
        } else if (k == "bloomStrength") {
            cfg.bloomStrength = std::clamp(std::stof(v), 0.0f, 2.0f);
        } else if (k == "chromaticStrength") {
            cfg.chromaticStrength = std::clamp(std::stof(v), 0.0f, 3.0f);
        } else if (k == "flareStrength") {
            cfg.flareStrength = std::clamp(std::stof(v), 0.0f, 1.5f);
        } else if (k == "bgBlurStrength") {
            cfg.bgBlurStrength = std::clamp(std::stof(v), 0.0f, 2.5f);
        } else if (k == "bgDarken") {
            cfg.bgDarken = std::clamp(std::stof(v), 0.0f, 0.85f);
        } else if (k == "beatZoomStrength") {
            cfg.beatZoomStrength = std::clamp(std::stof(v), 0.0f, 2.0f);
        } else if (k == "beatBlurEnabled") {
            cfg.beatBlurEnabled = (std::stoi(v) != 0);
        } else if (k == "beatBlurStrength") {
            cfg.beatBlurStrength = std::clamp(std::stof(v), 0.0f, 2.0f);
        } else if (k == "showCoverArt") {
            cfg.showCoverArt = (std::stoi(v) != 0);
        } else if (k == "showTitles") {
            cfg.showTitles = (std::stoi(v) != 0);
        } else if (k == "showProgressBar") {
            cfg.showProgressBar = (std::stoi(v) != 0);
        } else if (k == "showTime") {
            cfg.showTime = (std::stoi(v) != 0);
        } else if (k == "showRadialRays") {
            cfg.showRadialRays = (std::stoi(v) != 0);
        } else if (k == "showBaseRingThroughSpikes") {
            cfg.showBaseRingThroughSpikes = (std::stoi(v) != 0);
        } else if (k == "enableFilmNoise") {
            cfg.enableFilmNoise = (std::stoi(v) != 0);
        } else if (k == "fontFamily" && !v.empty()) {
            cfg.fontFamily = utf8ToWide(v);
        } else if (k == "fontWeight") {
            cfg.fontWeight = std::clamp(std::stoi(v), 100, 900);
        } else if (k == "lyricsFontFamily" && !v.empty()) {
            cfg.lyricsFontFamily = utf8ToWide(v);
        } else if (k == "lyricsFontWeight") {
            cfg.lyricsFontWeight = std::clamp(std::stoi(v), 100, 900);
        } else if (k == "lyricsTransitionEnabled") {
            cfg.lyricsTransitionEnabled = (std::stoi(v) != 0);
        } else if (k == "lyricsTransitionStyle") {
            cfg.lyricsTransitionStyle = static_cast<LyricsTransitionStyle>(std::clamp(std::stoi(v), 0, 0));
        } else if (k == "titleFontSize") {
            cfg.titleFontSize = std::clamp(std::stof(v), 24.0f, 80.0f);
        } else if (k == "artistFontSize") {
            cfg.artistFontSize = std::clamp(std::stof(v), 14.0f, 48.0f);
        } else if (k == "lyricsFontSize") {
            cfg.lyricsFontSize = std::clamp(std::stof(v), 18.0f, 56.0f);
        } else if (k == "timeFontSize") {
            cfg.timeFontSize = std::clamp(std::stof(v), 18.0f, 54.0f);
        } else if (k == "coverArtScalePct") {
            cfg.coverArtScalePct = std::clamp(std::stof(v), 20.0f, 100.0f);
        } else if (k == "progressBarThick") {
            cfg.progressBarThick = std::clamp(std::stof(v), 1.0f, 6.0f);
        } else if (k == "titlesGlowStrength") {
            cfg.titlesGlowStrength = std::clamp(std::stof(v), 0.0f, 2.0f);
        } else if (k == "playheadRingStrength") {
            cfg.playheadRingStrength = std::clamp(std::stof(v), 0.0f, 2.0f);
        } else if (k == "playheadTrailStrength") {
            cfg.playheadTrailStrength = std::clamp(std::stof(v), 0.0f, 2.0f);
        } else if (k == "playheadFxStrength") {
            float fx = std::clamp(std::stof(v), 0.0f, 2.0f);
            cfg.playheadRingStrength = fx;
            cfg.playheadTrailStrength = fx;
        } else if (k == "textColorMode") {
            cfg.textColorMode = std::clamp(std::stoi(v), 0, 2);
        } else if (k == "customTextColor") {
            parseHexRgb(v, cfg.customTextColor);
        } else if (k == "playheadColorMode") {
            cfg.playheadColorMode = std::clamp(std::stoi(v), 0, 2);
        } else if (k == "customPlayheadColor") {
            parseHexRgb(v, cfg.customPlayheadColor);
        } else if (k == "container") {
            cfg.container = (std::stoi(v) == 1) ? OutputContainer::Mp4Compat : OutputContainer::MkvLossless;
        } else if (k == "width") {
            cfg.width = std::clamp(std::stoi(v), 640, 7680);
        } else if (k == "height") {
            cfg.height = std::clamp(std::stoi(v), 360, 4320);
        } else if (k == "fps") {
            cfg.fps = std::clamp(std::stoi(v), 1, 240);
        } else if (k == "encoder") {
            cfg.encoder = static_cast<EncoderPreference>(std::clamp(std::stoi(v), 0, 5));
        } else if (k == "bitrateMbps") {
            cfg.bitrateMbps = std::clamp(std::stof(v), 1.0f, 500.0f);
        } else if (k == "previewVolume") {
            cfg.previewVolume = std::clamp(std::stof(v), 0.0f, 1.0f);
        } else if (k == "previewMuted") {
            cfg.previewMuted = (std::stoi(v) != 0);
        } else {
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool writeTextFile(const fs::path& p, const std::string& data, std::wstring& outError) {
    std::error_code ec;
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        outError = L"无法写入文件: " + p.wstring();
        return false;
    }
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!ofs.good()) {
        outError = L"写入文件失败。";
        return false;
    }
    return true;
}

} // namespace

void copyTemplateParams(const RenderConfig& src, RenderConfig& dst) {
    dst.templateId               = src.templateId;
    dst.preset                   = src.preset;
    dst.customColor              = src.customColor;
    dst.lyricsPos                = src.lyricsPos;

    dst.barCount                 = src.barCount;
    dst.startFreqHz              = src.startFreqHz;
    dst.endFreqHz                = src.endFreqHz;
    dst.spectrumGain             = src.spectrumGain;
    dst.smoothing                = src.smoothing;
    dst.circleRadius             = src.circleRadius;
    dst.circleStartAngleDeg      = src.circleStartAngleDeg;
    dst.rotationSpeedDeg         = src.rotationSpeedDeg;
    dst.particleDensity          = src.particleDensity;
    dst.bloomStrength            = src.bloomStrength;
    dst.chromaticStrength        = src.chromaticStrength;
    dst.flareStrength            = src.flareStrength;
    dst.bgBlurStrength           = src.bgBlurStrength;
    dst.bgDarken                 = src.bgDarken;
    dst.beatZoomStrength         = src.beatZoomStrength;
    dst.beatBlurEnabled          = src.beatBlurEnabled;
    dst.beatBlurStrength         = src.beatBlurStrength;

    dst.showCoverArt             = src.showCoverArt;
    dst.showTitles               = src.showTitles;
    dst.showProgressBar          = src.showProgressBar;
    dst.showTime                 = src.showTime;
    dst.showRadialRays           = src.showRadialRays;
    dst.showBaseRingThroughSpikes = src.showBaseRingThroughSpikes;
    dst.enableFilmNoise          = src.enableFilmNoise;

    dst.fontFamily               = src.fontFamily;
    dst.fontWeight               = src.fontWeight;
    dst.lyricsFontFamily         = src.lyricsFontFamily;
    dst.lyricsFontWeight         = src.lyricsFontWeight;
    dst.lyricsTransitionEnabled  = src.lyricsTransitionEnabled;
    dst.lyricsTransitionStyle    = src.lyricsTransitionStyle;
    dst.titleFontSize            = src.titleFontSize;
    dst.artistFontSize           = src.artistFontSize;
    dst.lyricsFontSize           = src.lyricsFontSize;
    dst.timeFontSize             = src.timeFontSize;
    dst.coverArtScalePct         = src.coverArtScalePct;
    dst.progressBarThick         = src.progressBarThick;
    dst.titlesGlowStrength       = src.titlesGlowStrength;
    dst.playheadRingStrength     = src.playheadRingStrength;
    dst.playheadTrailStrength    = src.playheadTrailStrength;
    dst.textColorMode            = src.textColorMode;
    dst.customTextColor          = src.customTextColor;
    dst.playheadColorMode        = src.playheadColorMode;
    dst.customPlayheadColor      = src.customPlayheadColor;
}

std::wstring getPresetsDirectory() {
    return (fs::path(getExeDirectory()) / L"presets").wstring();
}

std::wstring getDefaultOutputsDirectory() {
    fs::path dir = fs::path(getExeDirectory()) / L"outputs";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.wstring();
}

std::wstring getAutoSettingsPath() {
    return (fs::path(getExeDirectory()) / L"settings.ini").wstring();
}

std::wstring sanitizePresetName(const std::wstring& rawName) {
    std::wstring s = rawName;
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'.')) s.pop_back();
    for (wchar_t& ch : s) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') {
            ch = L'_';
        }
    }
    return s;
}

std::vector<std::wstring> listUserPresets() {
    std::vector<std::wstring> names;
    fs::path dir(getPresetsDirectory());
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return names;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        fs::path p = entry.path();
        std::wstring ext = p.extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (ext == L".ini") {
            names.push_back(p.stem().wstring());
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool savePresetToFile(const std::wstring& filePath, const RenderConfig& cfg, std::wstring& outError) {
    std::ostringstream oss;
    oss << "# Motive MV Studio Parameter Preset\n";
    oss << "version=4\n";
    writeTemplateFields(oss, cfg, true);
    return writeTextFile(fs::path(filePath), oss.str(), outError);
}

bool loadPresetFromFile(const std::wstring& filePath, RenderConfig& cfg, std::wstring& outError) {
    std::ifstream ifs(fs::path(filePath), std::ios::binary);
    if (!ifs.is_open()) {
        outError = L"找不到配置文件: " + filePath;
        return false;
    }

    std::string line;
    bool loadedAny = false;
    bool seenLyricsFont = false;
    bool seenLyricsWeight = false;
    while (std::getline(ifs, line)) {
        if (line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        std::string trimmed = trimAscii(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';' || trimmed[0] == '[') continue;
        size_t eq = trimmed.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trimAscii(trimmed.substr(0, eq));
        std::string v = trimAscii(trimmed.substr(eq + 1));
        if (k == "lyricsFontFamily") seenLyricsFont = true;
        if (k == "lyricsFontWeight") seenLyricsWeight = true;
        if (applyKeyValueToConfig(k, v, cfg)) loadedAny = true;
    }

    if (!loadedAny) {
        outError = L"配置文件内容无效或为空。";
        return false;
    }
    if (!seenLyricsFont) cfg.lyricsFontFamily = cfg.fontFamily;
    if (!seenLyricsWeight) cfg.lyricsFontWeight = cfg.fontWeight;
    return true;
}

bool saveUserPreset(const std::wstring& name, const RenderConfig& cfg, std::wstring& outError) {
    std::wstring clean = sanitizePresetName(name);
    if (clean.empty()) {
        outError = L"预设名称不能为空。";
        return false;
    }
    fs::path p = fs::path(getPresetsDirectory()) / (clean + L".ini");
    return savePresetToFile(p.wstring(), cfg, outError);
}

bool loadUserPreset(const std::wstring& name, RenderConfig& cfg, std::wstring& outError) {
    std::wstring clean = sanitizePresetName(name);
    if (clean.empty()) {
        outError = L"预设名称为空。";
        return false;
    }
    fs::path p = fs::path(getPresetsDirectory()) / (clean + L".ini");
    return loadPresetFromFile(p.wstring(), cfg, outError);
}

bool deleteUserPreset(const std::wstring& name, std::wstring& outError) {
    std::wstring clean = sanitizePresetName(name);
    if (clean.empty()) {
        outError = L"预设名称为空。";
        return false;
    }
    fs::path p = fs::path(getPresetsDirectory()) / (clean + L".ini");
    std::error_code ec;
    if (!fs::remove(p, ec)) {
        outError = L"删除预设失败: " + clean;
        return false;
    }
    return true;
}

bool saveAutoSettings(const AppAutoSettings& st) {
    std::ostringstream oss;
    oss << "# Motive MV Studio Auto-Saved Settings (Per-Template Profiles)\n";
    oss << "[general]\n";
    oss << "version=4\n";
    oss << "activeTemplate=" << static_cast<int>(st.activeTemplate) << "\n";
    oss << "container=" << static_cast<int>(st.container) << "\n";
    oss << "width=" << st.width << "\n";
    oss << "height=" << st.height << "\n";
    oss << "fps=" << std::clamp(st.fps, 1, 240) << "\n";
    oss << "encoder=" << static_cast<int>(st.encoder) << "\n";
    oss << "bitrateMbps=" << fmtFloat(std::clamp(st.bitrateMbps, 1.0f, 500.0f)) << "\n";
    oss << "previewVolume=" << fmtFloat(st.previewVolume) << "\n";
    oss << "previewMuted=" << (st.previewMuted ? 1 : 0) << "\n";

    for (int i = 0; i < 4; ++i) {
        oss << "\n[template_" << i << "]\n";
        RenderConfig slot = st.perTemplate[i];
        slot.templateId = static_cast<VisualTemplateId>(i);
        writeTemplateFields(oss, slot, false);
    }

    std::wstring err;
    return writeTextFile(fs::path(getAutoSettingsPath()), oss.str(), err);
}

bool loadAutoSettings(AppAutoSettings& st) {
    std::wstring path = getAutoSettingsPath();
    std::error_code ec;
    if (!fs::exists(fs::path(path), ec)) return false;

    std::ifstream ifs(fs::path(path), std::ios::binary);
    if (!ifs.is_open()) return false;

    std::string line;
    std::string section; // empty = legacy flat settings.ini (v3)
    RenderConfig legacyCfg;
    bool hasSections = false;
    bool loadedAny = false;
    bool seenLyricsFont[4] = {};
    bool seenLyricsWeight[4] = {};
    bool seenLegacyLyricsFont = false;
    bool seenLegacyLyricsWeight = false;

    while (std::getline(ifs, line)) {
        if (line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        std::string trimmed = trimAscii(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') continue;

        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = trimAscii(trimmed.substr(1, trimmed.size() - 2));
            hasSections = true;
            continue;
        }

        size_t eq = trimmed.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trimAscii(trimmed.substr(0, eq));
        std::string v = trimAscii(trimmed.substr(eq + 1));

        if (!hasSections) {
            // Backwards-compatible migration from flat v3 settings.ini
            if (k == "lyricsFontFamily") seenLegacyLyricsFont = true;
            if (k == "lyricsFontWeight") seenLegacyLyricsWeight = true;
            if (applyKeyValueToConfig(k, v, legacyCfg)) loadedAny = true;
            continue;
        }

        if (section == "general") {
            try {
                if (k == "activeTemplate") {
                    st.activeTemplate = static_cast<VisualTemplateId>(std::clamp(std::stoi(v), 0, 3));
                    loadedAny = true;
                } else if (k == "container") {
                    st.container = (std::stoi(v) == 1) ? OutputContainer::Mp4Compat : OutputContainer::MkvLossless;
                    loadedAny = true;
                } else if (k == "width") {
                    st.width = std::clamp(std::stoi(v), 640, 7680);
                    loadedAny = true;
                } else if (k == "height") {
                    st.height = std::clamp(std::stoi(v), 360, 4320);
                    loadedAny = true;
                } else if (k == "fps") {
                    st.fps = std::clamp(std::stoi(v), 1, 240);
                    loadedAny = true;
                } else if (k == "encoder") {
                    st.encoder = static_cast<EncoderPreference>(std::clamp(std::stoi(v), 0, 5));
                    loadedAny = true;
                } else if (k == "bitrateMbps") {
                    st.bitrateMbps = std::clamp(std::stof(v), 1.0f, 500.0f);
                    loadedAny = true;
                } else if (k == "previewVolume") {
                    st.previewVolume = std::clamp(std::stof(v), 0.0f, 1.0f);
                    loadedAny = true;
                } else if (k == "previewMuted") {
                    st.previewMuted = (std::stoi(v) != 0);
                    loadedAny = true;
                }
            } catch (...) {
            }
        } else if (section.rfind("template_", 0) == 0 && section.size() == 10) {
            int idx = section[9] - '0';
            if (idx >= 0 && idx < 4) {
                if (k == "lyricsFontFamily") seenLyricsFont[idx] = true;
                if (k == "lyricsFontWeight") seenLyricsWeight[idx] = true;
                if (applyKeyValueToConfig(k, v, st.perTemplate[idx])) {
                    st.perTemplate[idx].templateId = static_cast<VisualTemplateId>(idx);
                    loadedAny = true;
                }
            }
        }
    }

    if (hasSections) {
        for (int i = 0; i < 4; ++i) {
            if (!seenLyricsFont[i]) st.perTemplate[i].lyricsFontFamily = st.perTemplate[i].fontFamily;
            if (!seenLyricsWeight[i]) st.perTemplate[i].lyricsFontWeight = st.perTemplate[i].fontWeight;
        }
    }

    if (!hasSections && loadedAny) {
        if (!seenLegacyLyricsFont) legacyCfg.lyricsFontFamily = legacyCfg.fontFamily;
        if (!seenLegacyLyricsWeight) legacyCfg.lyricsFontWeight = legacyCfg.fontWeight;
        st.activeTemplate = legacyCfg.templateId;
        st.container = legacyCfg.container;
        st.width = legacyCfg.width;
        st.height = legacyCfg.height;
        st.fps = legacyCfg.fps;
        st.encoder = legacyCfg.encoder;
        st.bitrateMbps = legacyCfg.bitrateMbps;
        st.previewVolume = legacyCfg.previewVolume;
        st.previewMuted = legacyCfg.previewMuted;
        int idx = std::clamp(static_cast<int>(legacyCfg.templateId), 0, 3);
        copyTemplateParams(legacyCfg, st.perTemplate[idx]);
    }
    return loadedAny;
}

} // namespace motive
