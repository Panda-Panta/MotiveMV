#include "app_window.h"
#include "audio_metadata.h"
#include "preset_store.h"
#include "types.h"
#include "video_exporter.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

void attachParentConsoleIfPresent() {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD ftype = (hOut && hOut != INVALID_HANDLE_VALUE) ? GetFileType(hOut) : FILE_TYPE_UNKNOWN;
    if (ftype == FILE_TYPE_UNKNOWN) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* fp = nullptr;
            freopen_s(&fp, "CONOUT$", "w", stdout);
            freopen_s(&fp, "CONOUT$", "w", stderr);
        }
    }
}

std::wstring toLowerW(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

bool parseHexColor(const std::wstring& hex, motive::Float3& out) {
    std::wstring s = hex;
    if (!s.empty() && s[0] == L'#') s = s.substr(1);
    if (s.size() != 6) return false;
    try {
        unsigned int v = std::stoul(s, nullptr, 16);
        out.r = ((v >> 16) & 0xFF) / 255.0f;
        out.g = ((v >> 8) & 0xFF) / 255.0f;
        out.b = (v & 0xFF) / 255.0f;
        return true;
    } catch (...) {
        return false;
    }
}

int runCliMode(const std::vector<std::wstring>& args) {
    attachParentConsoleIfPresent();
    SetConsoleOutputCP(CP_UTF8);

    std::wstring inputAudio;
    std::wstring outputVideo;
    std::wstring overrideTitle;
    std::wstring overrideArtist;
    std::wstring overrideAlbum;
    std::wstring overrideCover;
    std::wstring overrideBg;
    std::wstring overrideLyricsFile;
    bool hasTitleOverride = false;
    bool hasArtistOverride = false;
    bool hasAlbumOverride = false;
    bool hasCoverOverride = false;
    bool hasBgOverride = false;

    motive::RenderConfig cfg;
    std::wstring savePresetTarget;

    // First pass: detect --template and --load-preset so base defaults/presets apply before individual CLI overrides
    for (size_t i = 1; i + 1 < args.size(); ++i) {
        if (args[i] == L"--template" || args[i] == L"-t") {
            std::wstring t = toLowerW(args[i + 1]);
            if (t == L"cover-bars" || t == L"split" || t == L"lyrics") {
                motive::applyTemplateDefaults(cfg, motive::VisualTemplateId::CoverLyricsBars);
            } else if (t == L"disc-bars" || t == L"disc" || t == L"circle-bars") {
                motive::applyTemplateDefaults(cfg, motive::VisualTemplateId::CircularPureBars);
            } else if (t == L"linear" || t == L"linear-spikes") {
                motive::applyTemplateDefaults(cfg, motive::VisualTemplateId::LinearSpikes);
            } else {
                motive::applyTemplateDefaults(cfg, motive::VisualTemplateId::CircularSpikes);
            }
        }
    }
    for (size_t i = 1; i + 1 < args.size(); ++i) {
        if (args[i] == L"--load-preset") {
            std::wstring target = args[i + 1];
            std::wstring pErr;
            bool ok = false;
            if (fs::exists(fs::path(target))) {
                ok = motive::loadPresetFromFile(target, cfg, pErr);
            } else {
                ok = motive::loadUserPreset(target, cfg, pErr);
            }
            if (!ok) {
                fprintf(stderr, "[Motive MV Studio] Failed to load preset '%s': %s\n",
                        motive::wideToUtf8(target).c_str(), motive::wideToUtf8(pErr).c_str());
                return 1;
            }
            printf("[Motive MV Studio] Loaded preset: %s\n", motive::wideToUtf8(target).c_str());
        }
    }

    for (size_t i = 1; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        auto nextVal = [&]() -> std::wstring {
            return (i + 1 < args.size()) ? args[++i] : L"";
        };

        if (a == L"--version" || a == L"-v") {
            printf("Motive MV Studio v1.2.1\n");
            return 0;
        } else if (a == L"--help" || a == L"-h") {
            printf("Motive MV Studio v1.2.1 - Ultra-Fast GPU Music Visualizer Generator (Direct3D 11 + NVENC)\n"
                   "Usage:\n"
                   "  \"Motive MV Studio.exe\"                (Launch desktop GUI)\n"
                   "  \"Motive MV Studio.exe\" --input <audio> [options]\n\n"
                   "Input / Output:\n"
                   "  --input <path>        Input audio file (flac/mp3/wav/m4a/ogg/opus/...)\n"
                   "  --output <path>       Output .mkv/.mp4 path (default: <appDir>\\outputs\\<name>_MV.mkv)\n"
                   "  --format mkv|mp4      Default container if --output omitted (default: mkv)\n"
                   "  --template <name>     spikes|cover-bars|disc-bars|linear (default: spikes)\n"
                   "  --title / --artist / --album <text>\n"
                   "  --cover <path|none>   Bottom-left / disc / left split artwork\n"
                   "  --background <path|none> (alias: --bg) Independent blurred background\n"
                   "  --lyrics-file <path>  Override lyrics from .lrc/.txt\n\n"
                   "Visual Parameters:\n"
                   "  --preset <name>       ice|water|fire|gold|magic|silver|auto\n"
                   "  --color <#RRGGBB>     Custom primary accent color\n"
                   "  --lyrics-pos <pos>    top|bottom|hidden\n"
                   "  --bars <32..160>      Spectrum bar/band count\n"
                   "  --start-freq <Hz>     Spectrum start frequency\n"
                   "  --end-freq <Hz>       Spectrum end frequency\n"
                   "  --gain <0.3..2.5>     Spectrum height multiplier\n"
                   "  --smoothing <0..1>    Temporal smoothing\n"
                   "  --radius <0.18..0.38> Circle radius ratio\n"
                   "  --start-angle <deg>   Circle start angle\n"
                   "  --rot-speed <deg/s>   Circle/disc rotation speed\n"
                   "  --particles <0..2>    3D triangles & dust density\n"
                   "  --bloom <0..2>        Glow/bloom intensity\n"
                   "  --chromatic <0..3>    Visual RGB chromatic aberration\n"
                   "  --flare <0..1.5>      Bottom optical flare strength (all templates)\n"
                   "  --bg-blur <0..2.5>    Background blur intensity\n"
                   "  --bg-darken <0..0.85> Background darken veil\n"
                   "  --beat-zoom <0..2>    Beat breathing zoom intensity\n"
                   "  --beat-blur <0..2>    Beat-reactive extra background blur (0=off)\n"
                   "  --load-preset <name|path> Load saved parameter preset (.ini)\n"
                   "  --save-preset <name|path> Save current parameters as preset (.ini)\n"
                   "  --font <name>         Title/Artist font family (e.g. 'Segoe UI', 'Microsoft YaHei UI')\n"
                   "  --font-weight <n>     Title/Artist font weight: 300|400|600|700\n"
                   "  --lyrics-font <name>  Lyrics independent font family\n"
                   "  --lyrics-font-weight <n> Lyrics font weight: 300|400|600|700\n"
                   "  --lyrics-transition <off|fade> Single-line lyrics transition (spikes/linear)\n"
                   "  --title-size <px>     Title font size @ 1080p (default: 48)\n"
                   "  --artist-size <px>    Artist font size @ 1080p (default: 27)\n"
                   "  --lyric-size <px>     Lyrics font size @ 1080p (default: 34)\n"
                   "  --time-size <px>      Time font size @ 1080p (default: 34)\n"
                   "  --cover-size <pct>    Cover art size %% (20..100, AE default: 50)\n"
                   "  --bar-thickness <px>  Progress bar thickness (default: 2.6)\n"
                   "  --titles-glow <0..2>  AE Titles Glow 1 intensity (default: 1.0)\n"
                   "  --playhead-ring <0..2> Progress playhead glowing outer ring (default: 1.0)\n"
                   "  --playhead-trail <0..2> Progress playhead meteor trail (default: 1.0)\n"
                   "  --playhead-color <#RGB> Custom progress playhead ring/trail hex color\n"
                   "  --text-color <#RGB>   Custom HUD/Lyrics hex text color\n"
                   "  --no-noise            Disable AE 2%% anti-banding film noise\n"
                   "  --width / --height / --fps <1..240> / --bitrate <1..500 Mbps> / --encoder auto|nvenc|hevc|qsv|amf|cpu\n"
                   "  --version             Show application name and version\n");
            return 0;
        } else if (a == L"--input" || a == L"-i") {
            inputAudio = nextVal();
        } else if (a == L"--output" || a == L"-o") {
            outputVideo = nextVal();
        } else if (a == L"--template" || a == L"-t") {
            (void)nextVal(); // already applied
        } else if (a == L"--format") {
            std::wstring f = toLowerW(nextVal());
            cfg.container = (f == L"mp4") ? motive::OutputContainer::Mp4Compat : motive::OutputContainer::MkvLossless;
        } else if (a == L"--title") {
            overrideTitle = nextVal(); hasTitleOverride = true;
        } else if (a == L"--artist") {
            overrideArtist = nextVal(); hasArtistOverride = true;
        } else if (a == L"--album") {
            overrideAlbum = nextVal(); hasAlbumOverride = true;
        } else if (a == L"--cover") {
            overrideCover = nextVal(); hasCoverOverride = true;
        } else if (a == L"--background" || a == L"--bg") {
            overrideBg = nextVal(); hasBgOverride = true;
        } else if (a == L"--lyrics-file") {
            overrideLyricsFile = nextVal();
        } else if (a == L"--preset") {
            std::wstring p = toLowerW(nextVal());
            if (p == L"water") cfg.preset = motive::ColorPresetId::Water;
            else if (p == L"fire") cfg.preset = motive::ColorPresetId::Fire;
            else if (p == L"gold") cfg.preset = motive::ColorPresetId::Gold;
            else if (p == L"magic") cfg.preset = motive::ColorPresetId::Magic;
            else if (p == L"silver") cfg.preset = motive::ColorPresetId::Silver;
            else if (p == L"auto") cfg.preset = motive::ColorPresetId::AutoCover;
            else cfg.preset = motive::ColorPresetId::Ice;
        } else if (a == L"--color") {
            if (parseHexColor(nextVal(), cfg.customColor)) {
                cfg.preset = motive::ColorPresetId::Custom;
            }
        } else if (a == L"--lyrics-pos") {
            std::wstring lp = toLowerW(nextVal());
            if (lp == L"bottom") cfg.lyricsPos = motive::LyricsPosition::BottomCenter;
            else if (lp == L"hidden" || lp == L"none") cfg.lyricsPos = motive::LyricsPosition::Hidden;
            else cfg.lyricsPos = motive::LyricsPosition::TopCenter;
        } else if (a == L"--bars") {
            cfg.barCount = std::clamp(std::stoi(nextVal()), 16, 160);
        } else if (a == L"--start-freq") {
            cfg.startFreqHz = std::stof(nextVal());
        } else if (a == L"--end-freq") {
            cfg.endFreqHz = std::stof(nextVal());
        } else if (a == L"--gain") {
            cfg.spectrumGain = std::stof(nextVal());
        } else if (a == L"--smoothing") {
            cfg.smoothing = std::stof(nextVal());
        } else if (a == L"--radius") {
            cfg.circleRadius = std::stof(nextVal());
        } else if (a == L"--start-angle") {
            cfg.circleStartAngleDeg = std::stof(nextVal());
        } else if (a == L"--rot-speed") {
            cfg.rotationSpeedDeg = std::stof(nextVal());
        } else if (a == L"--particles") {
            cfg.particleDensity = std::stof(nextVal());
        } else if (a == L"--bloom") {
            cfg.bloomStrength = std::stof(nextVal());
        } else if (a == L"--chromatic") {
            cfg.chromaticStrength = std::stof(nextVal());
        } else if (a == L"--flare") {
            cfg.flareStrength = std::stof(nextVal());
        } else if (a == L"--load-preset") {
            (void)nextVal(); // already applied
        } else if (a == L"--save-preset") {
            savePresetTarget = nextVal();
        } else if (a == L"--bg-blur") {
            cfg.bgBlurStrength = std::stof(nextVal());
        } else if (a == L"--bg-darken") {
            cfg.bgDarken = std::stof(nextVal());
        } else if (a == L"--beat-zoom") {
            cfg.beatZoomStrength = std::clamp(std::stof(nextVal()), 0.0f, 2.0f);
        } else if (a == L"--beat-blur") {
            float bb = std::clamp(std::stof(nextVal()), 0.0f, 2.0f);
            cfg.beatBlurEnabled = (bb > 0.005f);
            if (bb > 0.005f) cfg.beatBlurStrength = bb;
        } else if (a == L"--font") {
            cfg.fontFamily = nextVal();
        } else if (a == L"--font-weight") {
            cfg.fontWeight = std::stoi(nextVal());
        } else if (a == L"--lyrics-font") {
            cfg.lyricsFontFamily = nextVal();
        } else if (a == L"--lyrics-font-weight") {
            cfg.lyricsFontWeight = std::stoi(nextVal());
        } else if (a == L"--lyrics-transition") {
            std::wstring lt = toLowerW(nextVal());
            if (lt == L"off" || lt == L"none" || lt == L"hard" || lt == L"cut" || lt == L"0") {
                cfg.lyricsTransitionEnabled = false;
            } else {
                cfg.lyricsTransitionEnabled = true;
                cfg.lyricsTransitionStyle = motive::LyricsTransitionStyle::Fade;
            }
        } else if (a == L"--title-size") {
            cfg.titleFontSize = std::stof(nextVal());
        } else if (a == L"--artist-size") {
            cfg.artistFontSize = std::stof(nextVal());
        } else if (a == L"--lyric-size") {
            cfg.lyricsFontSize = std::stof(nextVal());
        } else if (a == L"--time-size") {
            cfg.timeFontSize = std::stof(nextVal());
        } else if (a == L"--cover-size") {
            cfg.coverArtScalePct = std::stof(nextVal());
        } else if (a == L"--bar-thickness") {
            cfg.progressBarThick = std::stof(nextVal());
        } else if (a == L"--titles-glow") {
            cfg.titlesGlowStrength = std::stof(nextVal());
        } else if (a == L"--playhead-ring") {
            cfg.playheadRingStrength = std::clamp(std::stof(nextVal()), 0.0f, 2.0f);
        } else if (a == L"--playhead-trail") {
            cfg.playheadTrailStrength = std::clamp(std::stof(nextVal()), 0.0f, 2.0f);
        } else if (a == L"--playhead-fx") {
            float fx = std::clamp(std::stof(nextVal()), 0.0f, 2.0f);
            cfg.playheadRingStrength = fx;
            cfg.playheadTrailStrength = fx;
        } else if (a == L"--playhead-color") {
            if (parseHexColor(nextVal(), cfg.customPlayheadColor)) cfg.playheadColorMode = 2;
        } else if (a == L"--text-color") {
            if (parseHexColor(nextVal(), cfg.customTextColor)) cfg.textColorMode = 2;
        } else if (a == L"--no-noise") {
            cfg.enableFilmNoise = false;
        } else if (a == L"--width") {
            cfg.width = std::stoi(nextVal());
        } else if (a == L"--height") {
            cfg.height = std::stoi(nextVal());
        } else if (a == L"--fps") {
            cfg.fps = std::clamp(std::stoi(nextVal()), 1, 240);
        } else if (a == L"--bitrate") {
            cfg.bitrateMbps = std::clamp(std::stof(nextVal()), 1.0f, 500.0f);
        } else if (a == L"--encoder") {
            std::wstring e = toLowerW(nextVal());
            if (e == L"hevc" || e == L"h265" || e == L"hevc_nvenc") cfg.encoder = motive::EncoderPreference::NvencHevc;
            else if (e == L"nvenc" || e == L"h264_nvenc") cfg.encoder = motive::EncoderPreference::NvencH264;
            else if (e == L"qsv") cfg.encoder = motive::EncoderPreference::Qsv;
            else if (e == L"amf") cfg.encoder = motive::EncoderPreference::Amf;
            else if (e == L"cpu" || e == L"x264") cfg.encoder = motive::EncoderPreference::CpuX264;
            else cfg.encoder = motive::EncoderPreference::AutoGpu;
        }
    }

    if (!savePresetTarget.empty()) {
        std::wstring pErr;
        bool ok = (savePresetTarget.find(L'\\') != std::wstring::npos ||
                   savePresetTarget.find(L'/') != std::wstring::npos ||
                   toLowerW(fs::path(savePresetTarget).extension().wstring()) == L".ini")
                      ? motive::savePresetToFile(savePresetTarget, cfg, pErr)
                      : motive::saveUserPreset(savePresetTarget, cfg, pErr);
        if (!ok) {
            fprintf(stderr, "[Motive MV Studio] Failed to save preset: %s\n", motive::wideToUtf8(pErr).c_str());
            return 1;
        }
        printf("[Motive MV Studio] Saved preset: %s\n", motive::wideToUtf8(savePresetTarget).c_str());
        if (inputAudio.empty()) return 0;
    }

    if (inputAudio.empty()) {
        fprintf(stderr, "[Motive MV Studio] Error: --input <audio> is required in CLI mode.\n");
        return 1;
    }

    motive::TrackMetadata meta;
    std::wstring err;
    if (!motive::loadTrackMetadata(inputAudio, meta, err)) {
        fprintf(stderr, "[Motive MV Studio] Failed to load metadata: %s\n", motive::wideToUtf8(err).c_str());
        return 1;
    }

    if (hasTitleOverride) meta.title = overrideTitle;
    if (hasArtistOverride) meta.artist = overrideArtist;
    if (hasAlbumOverride) meta.album = overrideAlbum;
    if (hasCoverOverride) {
        meta.coverPath = (toLowerW(overrideCover) == L"none") ? L"" : overrideCover;
    }
    if (hasBgOverride) {
        meta.backgroundPath = (toLowerW(overrideBg) == L"none") ? L"" : overrideBg;
    }
    if (!overrideLyricsFile.empty()) {
        std::wstring lrc;
        if (motive::readTextFileAutoEncoding(overrideLyricsFile, lrc)) {
            meta.lyricsText = lrc;
        }
    }

    if (outputVideo.empty()) {
        fs::path p(inputAudio);
        std::wstring ext = (cfg.container == motive::OutputContainer::MkvLossless) ? L"_MV.mkv" : L"_MV.mp4";
        outputVideo = (fs::path(motive::getDefaultOutputsDirectory()) / (p.stem().wstring() + ext)).wstring();
    } else {
        std::wstring ext = toLowerW(fs::path(outputVideo).extension().wstring());
        if (ext == L".mp4") cfg.container = motive::OutputContainer::Mp4Compat;
        else if (ext == L".mkv") cfg.container = motive::OutputContainer::MkvLossless;
    }
    cfg.outputPath = outputVideo;

    printf("[Motive MV Studio] Input      : %s (%s)\n",
           motive::wideToUtf8(meta.audioPath).c_str(),
           motive::wideToUtf8(meta.audioCodecName).c_str());
    printf("[Motive MV Studio] Title      : %s\n", motive::wideToUtf8(meta.title).c_str());
    printf("[Motive MV Studio] Artist     : %s\n", motive::wideToUtf8(meta.artist).c_str());
    printf("[Motive MV Studio] Duration   : %.2fs (LOCKED)\n", meta.durationSec);
    printf("[Motive MV Studio] Cover Art  : %s\n", meta.coverPath.empty() ? "(none)" : motive::wideToUtf8(meta.coverPath).c_str());
    printf("[Motive MV Studio] Background : %s\n", meta.backgroundPath.empty() ? "(AE dark ramp)" : motive::wideToUtf8(meta.backgroundPath).c_str());
    printf("[Motive MV Studio] Lyrics     : %zu chars\n", meta.lyricsText.size());
    printf("[Motive MV Studio] Target     : %dx%d @ %d FPS, %.1f Mbps -> %s\n",
           cfg.width, cfg.height, cfg.fps, cfg.bitrateMbps, motive::wideToUtf8(cfg.outputPath).c_str());
    fflush(stdout);

    std::atomic<bool> cancel{false};
    int lastPct = -1;
    motive::ExportResult res = motive::exportMusicVideo(
        meta, cfg, nullptr, cancel,
        [&](const motive::ExportProgress& p) {
            int pct = static_cast<int>(p.progress01 * 100.0);
            if (pct != lastPct && (pct % 10 == 0 || pct == 100)) {
                lastPct = pct;
                printf("[Motive MV Studio] %3d%% | %s | frame %d/%d | %.1f FPS\n",
                       pct, motive::wideToUtf8(p.stage).c_str(), p.currentFrame, p.totalFrames, p.currentFps);
                fflush(stdout);
            }
        });

    motive::cleanupTempCover(meta);

    if (!res.success) {
        fprintf(stderr, "[Motive MV Studio] Export FAILED: %s\n", motive::wideToUtf8(res.errorMessage).c_str());
        return 1;
    }

    printf("[Motive MV Studio] SUCCESS!\n");
    printf("[Motive MV Studio] GPU      : %s\n", motive::wideToUtf8(res.gpuUsed).c_str());
    printf("[Motive MV Studio] Encoder  : %s\n", motive::wideToUtf8(res.encoderUsed).c_str());
    printf("[Motive MV Studio] Frames   : %d\n", res.totalFrames);
    printf("[Motive MV Studio] Elapsed  : %.2f s\n", res.elapsedSec);
    printf("[Motive MV Studio] Avg Speed: %.1f FPS (%.2fx realtime)\n", res.averageFps, res.realtimeSpeedup);
    fflush(stdout);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    if (argv) {
        for (int i = 0; i < argc; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
    }

    if (args.size() > 1 && (args[1].rfind(L"-", 0) == 0)) {
        int rc = runCliMode(args);
        CoUninitialize();
        return rc;
    }

    int rc = 0;
    {
        motive::AppWindow app;
        if (!app.create(hInstance, nCmdShow)) {
            rc = 1;
        } else {
            rc = app.runMessageLoop();
        }
    }
    CoUninitialize();
    return rc;
}
