#pragma once

#include "types.h"

#include <array>
#include <string>
#include <vector>

namespace motive {

// Full auto-saved application state: shared basic export/audio settings + independent saved profile per template (0..3)
struct AppAutoSettings {
    VisualTemplateId activeTemplate = VisualTemplateId::CircularSpikes;
    std::array<RenderConfig, 4> perTemplate;

    OutputContainer container = OutputContainer::MkvLossless;
    int width = 1920;
    int height = 1080;
    int fps = 60;
    EncoderPreference encoder = EncoderPreference::AutoGpu;
    float bitrateMbps = 14.0f;
    float previewVolume = 0.80f;
    bool previewMuted = false;

    AppAutoSettings() {
        for (int i = 0; i < 4; ++i) {
            auto t = static_cast<VisualTemplateId>(i);
            applyTemplateDefaults(perTemplate[i], t);
            if (t == VisualTemplateId::CoverLyricsBars || t == VisualTemplateId::CircularPureBars) {
                perTemplate[i].preset = ColorPresetId::AutoCover;
            }
        }
    }
};

// Copy per-template visual/FX/color/lyricsPos/typography/layout/toggle parameters (keeps shared output/audio fields intact)
void copyTemplateParams(const RenderConfig& src, RenderConfig& dst);

// Directory storing named user parameter presets (<exeDir>/presets)
std::wstring getPresetsDirectory();

// Default video outputs directory (<exeDir>/outputs); created automatically if missing
std::wstring getDefaultOutputsDirectory();

// List all saved preset names (sorted, without .ini extension)
std::vector<std::wstring> listUserPresets();

// Sanitize a preset display name into a valid Windows file stem
std::wstring sanitizePresetName(const std::wstring& rawName);

// Save / Load / Delete named presets in the user presets directory
bool saveUserPreset(const std::wstring& name, const RenderConfig& cfg, std::wstring& outError);
bool loadUserPreset(const std::wstring& name, RenderConfig& cfg, std::wstring& outError);
bool deleteUserPreset(const std::wstring& name, std::wstring& outError);

// Save / Load preset directly by full file path (for CLI --load-preset / --save-preset or import/export)
bool savePresetToFile(const std::wstring& filePath, const RenderConfig& cfg, std::wstring& outError);
bool loadPresetFromFile(const std::wstring& filePath, RenderConfig& cfg, std::wstring& outError);

// Auto-saved full application settings (<exeDir>/settings.ini): shared basic settings + 4 independent per-template profiles
std::wstring getAutoSettingsPath();
bool saveAutoSettings(const AppAutoSettings& st);
bool loadAutoSettings(AppAutoSettings& st);

} // namespace motive
