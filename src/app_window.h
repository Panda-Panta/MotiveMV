#pragma once

#include "audio_player.h"
#include "gpu_renderer.h"
#include "lyrics.h"
#include "preset_store.h"
#include "types.h"
#include "video_exporter.h"

#include <windows.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace motive {

class AppWindow {
public:
    AppWindow() = default;
    ~AppWindow();

    bool create(HINSTANCE hInstance, int nCmdShow);
    int runMessageLoop();

private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void createControls();
    void layoutControls(int clientW, int clientH);
    void paintBackgroundAndCards(HDC hdc, int clientW, int clientH);
    void switchRightTab(int tabIdx);
    void applyControlVisibility(bool doHide, bool doShow);
    void refreshControlVisibility();
    void relayoutCurrentClient();
    bool isSliderApplicable(int idx, VisualTemplateId tmpl) const;
    bool isStyleSliderApplicable(int idx, VisualTemplateId tmpl) const;
    bool isLyricsTransitionApplicable(VisualTemplateId tmpl) const;
    bool isCheckboxApplicable(HWND chk, VisualTemplateId tmpl) const;
    HWND toggleHwndFromIndex(int toggleIdx) const;
    void rebuildLyricsPosCombo(VisualTemplateId tmpl, LyricsPosition desiredPos);
    void refreshUserPresetsCombo(const std::wstring& selectName = L"");
    void onSaveUserPreset();
    void onLoadSelectedUserPreset();
    void onDeleteUserPreset();

    void pushBasicSettingsToUi();
    void pushConfigToParamControls();
    void pullParamControlsToConfig();
    void updateParamValueLabels();
    void autoSaveSettings();

    void triggerAsyncAudioAnalysis();
    void triggerAsyncAudioDecode();

    void onSelectAudioFile();
    void loadAudioFile(const std::wstring& path);
    void onSelectCoverFile();
    void onClearCoverFile();
    void onSelectBackgroundFile();
    void onSyncBackgroundToCover();
    void onClearBackgroundFile();
    void onImportLyricsFile();
    void onClearLyrics();
    void onSelectOutputFile();
    void onPickCustomColor();
    void onPickTextColor();
    void onPickPlayheadColor();
    void onResetTemplateDefaults();
    void populateSystemFonts();
    void onStartOrCancelExport();
    void onOpenOutputFolder();
    void onPlayOutputVideo();
    void onTogglePreviewPlay();
    void onTogglePreviewMute();
    void onMetadataEdited();
    void onSettingsChanged(bool templateChanged = false, bool formatChanged = false, bool fpsChanged = false);
    void syncUiToConfig();
    bool parseFpsEdit(bool normalizeUi);
    bool parseBitrateEdit(bool normalizeUi);
    void renderPreviewFrame();
    void updateStatusText(const std::wstring& text);
    void setControlsEnabledForExport(bool exporting);
    void applyDefaultOutputPath();

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND hwndPreview_ = nullptr;

    // Spatial studio cards & focus outline tracking
    RECT rcCardPreview_{};
    RECT rcCardExport_{};
    RECT rcCardRight_{};
    std::vector<HWND> framedEdits_;

    // Fonts & modern dark theme brushes
    HFONT fontNormal_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontMono_ = nullptr;
    HBRUSH brCanvas_ = nullptr;
    HBRUSH brCard_ = nullptr;
    HBRUSH brEdit_ = nullptr;
    HBRUSH brLocked_ = nullptr;
    HBRUSH brListBg_ = nullptr;

    // Left Column Controls: Preview Monitor + Audio Transport Bar
    HWND btnPlayPause_ = nullptr;
    HWND sliderTime_ = nullptr;
    HWND lblPreviewTime_ = nullptr;
    HWND btnMute_ = nullptr;
    HWND sliderVolume_ = nullptr;
    HWND lblVolumeVal_ = nullptr;

    // Left Column Controls: Basic Export Settings (clean labels, zero parentheses)
    HWND lblTemplate_ = nullptr, cmbTemplate_ = nullptr;
    HWND lblContainer_ = nullptr, cmbContainer_ = nullptr;
    HWND lblPreset_ = nullptr, cmbPreset_ = nullptr, btnPickColor_ = nullptr;
    HWND lblLyricsPos_ = nullptr, cmbLyricsPos_ = nullptr;
    HWND lblRes_ = nullptr, cmbRes_ = nullptr;
    HWND lblFps_ = nullptr, edtFps_ = nullptr;
    HWND lblEncoder_ = nullptr, cmbEncoder_ = nullptr;
    HWND lblBitrate_ = nullptr, edtBitrate_ = nullptr;

    HWND lblOutput_ = nullptr, edtOutput_ = nullptr, btnBrowseOutput_ = nullptr;
    HWND btnExport_ = nullptr, btnOpenFolder_ = nullptr, btnPlayVideo_ = nullptr;
    HWND progressBar_ = nullptr;
    HWND lblStatus_ = nullptr;

    // Right Column Persistent User Preset Bar + 3 Tabs
    HWND lblUserPreset_ = nullptr;
    HWND cmbUserPreset_ = nullptr;
    HWND btnSavePreset_ = nullptr;
    HWND btnDeletePreset_ = nullptr;
    std::vector<std::wstring> userPresetNames_;

    int activeTab_ = 0;
    HWND btnTabMedia_ = nullptr;
    HWND btnTabParams_ = nullptr;
    HWND btnTabStyle_ = nullptr;
    std::vector<HWND> tab0Controls_;
    std::vector<HWND> tab1Controls_;
    std::vector<HWND> tab2Controls_;

    // Tab 0: Media Metadata & Lyrics
    HWND lblAudio_ = nullptr, edtAudio_ = nullptr, btnBrowseAudio_ = nullptr;
    HWND lblDuration_ = nullptr, edtDurationLocked_ = nullptr;
    HWND lblTitle_ = nullptr, edtTitle_ = nullptr;
    HWND lblArtist_ = nullptr, edtArtist_ = nullptr;
    HWND lblAlbum_ = nullptr, edtAlbum_ = nullptr;
    HWND lblCover_ = nullptr, edtCover_ = nullptr, btnBrowseCover_ = nullptr, btnClearCover_ = nullptr;
    HWND lblBg_ = nullptr, edtBg_ = nullptr, btnBrowseBg_ = nullptr, btnSyncBg_ = nullptr, btnClearBg_ = nullptr;
    HWND lblLyrics_ = nullptr, edtLyrics_ = nullptr, btnImportLyrics_ = nullptr, btnClearLyrics_ = nullptr;

    // Tab 1: 16 Live Visual FX Sliders + Beat Blur Toggle + Actions
    static constexpr int kNumSliders = 16;
    static constexpr int kNumStyleSliders = 9;
    struct ParamSlider {
        HWND lblName = nullptr;
        HWND lblVal = nullptr;
        HWND track = nullptr;
    };
    std::array<ParamSlider, kNumSliders> paramSliders_{};
    HWND chkBeatBlur_ = nullptr;
    HWND btnApplyFft_ = nullptr;
    HWND btnResetDefaults_ = nullptr;

    // Tab 2: Typography (Title/Artist & Lyrics Separate Fonts/Weights), Text/Playhead Color,
    // 9 Size/FX Sliders, Lyrics Transition Switch/Style & 7 Modern Toggle Switches
    HWND lblFontFamily_ = nullptr, cmbFontFamily_ = nullptr;
    HWND lblFontWeight_ = nullptr, cmbFontWeight_ = nullptr;
    HWND lblLyricsFontFamily_ = nullptr, cmbLyricsFontFamily_ = nullptr;
    HWND lblLyricsFontWeight_ = nullptr, cmbLyricsFontWeight_ = nullptr;
    HWND lblTextColorMode_ = nullptr, cmbTextColorMode_ = nullptr, btnPickTextColor_ = nullptr;
    HWND lblPlayheadColorMode_ = nullptr, cmbPlayheadColorMode_ = nullptr, btnPickPlayheadColor_ = nullptr;
    std::array<ParamSlider, kNumStyleSliders> styleSliders_{};
    HWND chkLyricsTransition_ = nullptr;
    HWND lblLyricsTransitionStyle_ = nullptr, cmbLyricsTransitionStyle_ = nullptr;
    HWND chkShowCover_ = nullptr;
    HWND chkShowTitles_ = nullptr;
    HWND chkShowProgress_ = nullptr;
    HWND chkShowTime_ = nullptr;
    HWND chkShowRays_ = nullptr;
    HWND chkBaseRing_ = nullptr;
    HWND chkFilmNoise_ = nullptr;

    // State
    TrackMetadata meta_;
    AppAutoSettings autoSettings_;
    RenderConfig cfg_;
    LyricsTimeline lyrics_;
    std::unique_ptr<GpuRenderer> previewRenderer_;

    // Preview synchronized audio playback
    AudioPlayer audioPlayer_;
    std::mutex decodedPcmMutex_;
    std::vector<int16_t> pendingPcm_;
    double pendingPcmDur_ = 0.0;
    std::atomic<uint64_t> audioDecodeGen_{0};
    std::thread audioDecodeThread_;

    std::mutex analysisMutex_;
    AudioAnalysis analysis_;
    bool analysisReady_ = false;
    std::atomic<uint64_t> analysisGen_{0};
    std::thread analysisThread_;

    bool isPlayingPreview_ = true;
    double previewTimeSec_ = 0.0;
    ULONGLONG lastTickMs_ = 0;
    int lastAnalyzedFps_ = 60;
    bool updatingControls_ = false;
    bool initialized_ = false;
    std::wstring lastExportedFile_;
    COLORREF customColorsPalette_[16] = {};

    // Export thread state
    std::atomic<bool> isExporting_{false};
    std::atomic<bool> cancelExport_{false};
    std::thread exportThread_;
    std::mutex progressMutex_;
    ExportProgress latestProgress_;
    ExportResult latestResult_;
};

} // namespace motive
