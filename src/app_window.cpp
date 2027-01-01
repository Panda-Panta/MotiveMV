#include "app_window.h"
#include "audio_analyzer.h"
#include "audio_metadata.h"
#include "modern_controls.h"
#include "preset_store.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace motive {

namespace {

constexpr UINT WM_APP_ANALYSIS_DONE   = WM_APP + 1;
constexpr UINT WM_APP_EXPORT_PROGRESS = WM_APP + 2;
constexpr UINT WM_APP_EXPORT_DONE     = WM_APP + 3;
constexpr UINT WM_APP_AUDIO_DECODED   = WM_APP + 4;
constexpr UINT_PTR TIMER_PREVIEW = 1001;

enum CtrlId : int {
    ID_BTN_TAB_MEDIA = 2000,
    ID_BTN_TAB_PARAMS,
    ID_BTN_TAB_STYLE,
    ID_BTN_BROWSE_AUDIO,
    ID_EDT_TITLE,
    ID_EDT_ARTIST,
    ID_EDT_ALBUM,
    ID_BTN_BROWSE_COVER,
    ID_BTN_CLEAR_COVER,
    ID_BTN_BROWSE_BG,
    ID_BTN_SYNC_BG,
    ID_BTN_CLEAR_BG,
    ID_EDT_LYRICS,
    ID_BTN_IMPORT_LYRICS,
    ID_BTN_CLEAR_LYRICS,
    ID_BTN_PLAY_PAUSE,
    ID_SLIDER_TIME,
    ID_BTN_MUTE,
    ID_SLIDER_VOLUME,
    ID_CMB_TEMPLATE,
    ID_CMB_CONTAINER,
    ID_CMB_PRESET,
    ID_BTN_PICK_COLOR,
    ID_CMB_LYRICS_POS,
    ID_CMB_RES,
    ID_EDT_FPS,
    ID_CMB_ENCODER,
    ID_EDT_BITRATE,
    ID_EDT_OUTPUT,
    ID_BTN_BROWSE_OUTPUT,
    ID_BTN_EXPORT,
    ID_BTN_OPEN_FOLDER,
    ID_BTN_PLAY_VIDEO,
    ID_CHK_SHOW_COVER,
    ID_CHK_SHOW_TITLES,
    ID_CHK_SHOW_PROGRESS,
    ID_CHK_SHOW_TIME,
    ID_CHK_SHOW_RAYS,
    ID_CHK_BASE_RING,
    ID_CHK_FILM_NOISE,
    ID_CMB_FONT_FAMILY,
    ID_CMB_FONT_WEIGHT,
    ID_CMB_TEXT_COLOR_MODE,
    ID_BTN_PICK_TEXT_COLOR,
    ID_BTN_APPLY_FFT,
    ID_BTN_RESET_DEFAULTS,
    ID_CMB_USER_PRESET,
    ID_BTN_SAVE_PRESET,
    ID_BTN_DELETE_PRESET,
    ID_CMB_PLAYHEAD_COLOR_MODE,
    ID_BTN_PICK_PLAYHEAD_COLOR,
    ID_CHK_BEAT_BLUR,
    ID_CMB_LYRICS_FONT_FAMILY,
    ID_CMB_LYRICS_FONT_WEIGHT,
    ID_CHK_LYRICS_TRANSITION,
    ID_CMB_LYRICS_TRANSITION_STYLE,
    ID_PARAM_SLIDER_BASE = 2200, // 2200..2215
    ID_STYLE_SLIDER_BASE = 2250  // 2250..2258
};

enum SliderIdx : int {
    SL_BAR_COUNT = 0,
    SL_GAIN,
    SL_START_FREQ,
    SL_END_FREQ,
    SL_SMOOTHING,
    SL_RADIUS,
    SL_START_ANGLE,
    SL_ROT_SPEED,
    SL_PARTICLES,
    SL_BLOOM,
    SL_CHROMATIC,
    SL_FLARE,
    SL_BG_BLUR,
    SL_BG_DARKEN,
    SL_BEAT_ZOOM,
    SL_BEAT_BLUR
};

struct SliderMeta {
    const wchar_t* label;
    int minVal;
    int maxVal;
};

constexpr SliderMeta kSliderDefs[16] = {
    {L"频谱柱/频段数",   32,  160},
    {L"频谱高度灵敏度",  30,  240},
    {L"起始频率 (Hz)",   20,  300},
    {L"截止频率 (Hz)",  600, 12000},
    {L"频谱响应平滑",     0,  100},
    {L"圆环/圆盘半径",   18,   38},
    {L"圆环起始角度",     0,  360},
    {L"旋转速度 (°/s)", -30,   30},
    {L"3D 粒子/微尘",     0,  200},
    {L"辉光 Bloom",       0,  200},
    {L"RGB 色差强度",     0,  300},
    {L"底部光学光晕",     0,  150},
    {L"背景模糊度",       0,  250},
    {L"背景暗化遮罩",     0,   85},
    {L"节拍呼吸缩放",     0,  200},
    {L"节拍模糊加深幅度", 0,  200}
};

enum StyleSliderIdx : int {
    SS_TITLE_SIZE = 0,
    SS_ARTIST_SIZE,
    SS_LYRICS_SIZE,
    SS_TIME_SIZE,
    SS_COVER_SIZE,
    SS_BAR_THICK,
    SS_TITLES_GLOW,
    SS_PLAYHEAD_RING,
    SS_PLAYHEAD_TRAIL
};

constexpr SliderMeta kStyleSliderDefs[9] = {
    {L"标题字号 (px)",     24,  80},
    {L"作者字号 (px)",     14,  48},
    {L"歌词字号 (px)",     18,  56},
    {L"时间字号 (px)",     18,  54},
    {L"封面尺寸 (%)",      20, 100},
    {L"进度条粗细 (px)",   10,  60},
    {L"文字发光强度",       0, 200},
    {L"圆点发光外环",       0, 200},
    {L"流星拖尾曳光",       0, 200}
};

enum ToggleIdx : int {
    TG_SHOW_COVER = 0,
    TG_SHOW_TITLES,
    TG_SHOW_PROGRESS,
    TG_SHOW_TIME,
    TG_SHOW_RAYS,
    TG_BASE_RING,
    TG_FILM_NOISE
};

// Declarative per-template UI parameter manifest: single source of truth for
// each template's Tab 0 metadata fields, Tab 1 FX sliders, and Tab 2 style sliders/toggles.
struct TemplateUiManifest {
    VisualTemplateId id;
    bool showAlbumField;
    bool splitScrollLyrics;
    bool supportsLyricsTransition;
    std::initializer_list<SliderIdx> fxSliders;
    std::initializer_list<StyleSliderIdx> styleSliders;
    std::initializer_list<ToggleIdx> smallToggles;
};

constexpr TemplateUiManifest kTemplateUiManifests[4] = {
    {
        VisualTemplateId::CircularSpikes,
        /*showAlbumField=*/false,
        /*splitScrollLyrics=*/false,
        /*supportsLyricsTransition=*/true,
        {
            SL_BAR_COUNT, SL_GAIN, SL_START_FREQ, SL_END_FREQ, SL_SMOOTHING,
            SL_RADIUS, SL_START_ANGLE, SL_ROT_SPEED,
            SL_PARTICLES, SL_BLOOM, SL_CHROMATIC, SL_FLARE,
            SL_BG_BLUR, SL_BG_DARKEN, SL_BEAT_ZOOM, SL_BEAT_BLUR
        },
        {
            SS_TITLE_SIZE, SS_ARTIST_SIZE, SS_LYRICS_SIZE, SS_TIME_SIZE,
            SS_COVER_SIZE, SS_BAR_THICK, SS_TITLES_GLOW, SS_PLAYHEAD_RING, SS_PLAYHEAD_TRAIL
        },
        {
            TG_SHOW_COVER, TG_SHOW_TITLES, TG_SHOW_PROGRESS,
            TG_SHOW_TIME, TG_SHOW_RAYS, TG_BASE_RING
        }
    },
    {
        VisualTemplateId::CoverLyricsBars,
        /*showAlbumField=*/true,
        /*splitScrollLyrics=*/true,
        /*supportsLyricsTransition=*/false,
        {
            SL_BAR_COUNT, SL_GAIN, SL_START_FREQ, SL_END_FREQ, SL_SMOOTHING,
            SL_PARTICLES, SL_BLOOM, SL_CHROMATIC, SL_FLARE,
            SL_BG_BLUR, SL_BG_DARKEN, SL_BEAT_ZOOM, SL_BEAT_BLUR
        },
        {
            SS_TITLE_SIZE, SS_ARTIST_SIZE, SS_LYRICS_SIZE, SS_TIME_SIZE,
            SS_BAR_THICK, SS_TITLES_GLOW, SS_PLAYHEAD_RING, SS_PLAYHEAD_TRAIL
        },
        {
            TG_SHOW_COVER, TG_SHOW_TITLES, TG_SHOW_PROGRESS, TG_SHOW_TIME
        }
    },
    {
        VisualTemplateId::CircularPureBars,
        /*showAlbumField=*/true,
        /*splitScrollLyrics=*/true,
        /*supportsLyricsTransition=*/false,
        {
            SL_BAR_COUNT, SL_GAIN, SL_START_FREQ, SL_END_FREQ, SL_SMOOTHING,
            SL_RADIUS, SL_START_ANGLE, SL_ROT_SPEED,
            SL_PARTICLES, SL_BLOOM, SL_CHROMATIC, SL_FLARE,
            SL_BG_BLUR, SL_BG_DARKEN, SL_BEAT_ZOOM, SL_BEAT_BLUR
        },
        {
            SS_TITLE_SIZE, SS_ARTIST_SIZE, SS_LYRICS_SIZE, SS_TIME_SIZE,
            SS_BAR_THICK, SS_TITLES_GLOW, SS_PLAYHEAD_RING, SS_PLAYHEAD_TRAIL
        },
        {
            TG_SHOW_COVER, TG_SHOW_TITLES, TG_SHOW_PROGRESS,
            TG_SHOW_TIME, TG_SHOW_RAYS
        }
    },
    {
        VisualTemplateId::LinearSpikes,
        /*showAlbumField=*/false,
        /*splitScrollLyrics=*/false,
        /*supportsLyricsTransition=*/true,
        {
            SL_BAR_COUNT, SL_GAIN, SL_START_FREQ, SL_END_FREQ, SL_SMOOTHING,
            SL_PARTICLES, SL_BLOOM, SL_CHROMATIC, SL_FLARE,
            SL_BG_BLUR, SL_BG_DARKEN, SL_BEAT_ZOOM, SL_BEAT_BLUR
        },
        {
            SS_TITLE_SIZE, SS_ARTIST_SIZE, SS_LYRICS_SIZE, SS_TIME_SIZE,
            SS_COVER_SIZE, SS_BAR_THICK, SS_TITLES_GLOW, SS_PLAYHEAD_RING, SS_PLAYHEAD_TRAIL
        },
        {
            TG_SHOW_COVER, TG_SHOW_TITLES, TG_SHOW_PROGRESS,
            TG_SHOW_TIME, TG_SHOW_RAYS
        }
    }
};

const TemplateUiManifest& getTemplateUiManifest(VisualTemplateId tmpl) {
    int idx = std::clamp(static_cast<int>(tmpl), 0, 3);
    return kTemplateUiManifests[idx];
}

template <typename T>
bool manifestContains(std::initializer_list<T> list, T value) {
    for (T item : list) {
        if (item == value) return true;
    }
    return false;
}

COLORREF float3ToColorRef(const Float3& c) {
    return RGB(
        static_cast<int>(std::clamp(c.r, 0.0f, 1.0f) * 255.0f),
        static_cast<int>(std::clamp(c.g, 0.0f, 1.0f) * 255.0f),
        static_cast<int>(std::clamp(c.b, 0.0f, 1.0f) * 255.0f));
}

std::wstring getWindowTextStr(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring s(len + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(len);
    return s;
}

bool openFileDialog(HWND owner, const wchar_t* title, const wchar_t* filter, std::wstring& outPath) {
    wchar_t buf[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrTitle = title;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (GetOpenFileNameW(&ofn)) {
        outPath = buf;
        return true;
    }
    return false;
}

bool saveFileDialog(HWND owner, const wchar_t* title, const wchar_t* filter, const wchar_t* defExt, const std::wstring& initial, std::wstring& outPath) {
    wchar_t buf[MAX_PATH * 4] = {};
    std::wstring initDir;
    std::error_code ec;
    if (!initial.empty()) {
        fs::path ip(initial);
        if (fs::is_directory(ip, ec) || initial.back() == L'\\' || initial.back() == L'/') {
            initDir = ip.wstring();
        } else {
            if (ip.has_parent_path()) initDir = ip.parent_path().wstring();
            std::wstring fn = ip.filename().wstring();
            wcsncpy(buf, fn.c_str(), std::size(buf) - 1);
        }
    }
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrTitle = title;
    ofn.lpstrFilter = filter;
    ofn.lpstrDefExt = defExt;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(buf));
    if (!initDir.empty()) ofn.lpstrInitialDir = initDir.c_str();
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (GetSaveFileNameW(&ofn)) {
        outPath = buf;
        return true;
    }
    return false;
}

std::wstring formatBitrateText(float mbps) {
    float v = std::clamp(mbps, 1.0f, 500.0f);
    wchar_t buf[32];
    if (std::abs(v - std::round(v)) < 0.05f) {
        swprintf(buf, 32, L"%d", static_cast<int>(std::lround(v)));
    } else {
        swprintf(buf, 32, L"%.1f", v);
    }
    return buf;
}

bool isDirectoryLikePath(const std::wstring& pathStr) {
    if (pathStr.empty()) return true;
    if (pathStr.back() == L'\\' || pathStr.back() == L'/') return true;
    std::error_code ec;
    return fs::is_directory(fs::path(pathStr), ec);
}

bool isImageExtension(const std::wstring& extLower) {
    return extLower == L".png" || extLower == L".jpg" || extLower == L".jpeg" ||
           extLower == L".webp" || extLower == L".bmp";
}

bool isLyricsExtension(const std::wstring& extLower) {
    return extLower == L".lrc" || extLower == L".txt";
}

struct PresetPromptState {
    HWND edtName = nullptr;
    HBRUSH brBg = nullptr;
    HBRUSH brEdit = nullptr;
    bool accepted = false;
    bool done = false;
    std::wstring result;
};

LRESULT CALLBACK PresetPromptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<PresetPromptState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, st ? st->brBg : reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            if (st && st->edtName) {
                RECT er{};
                GetWindowRect(st->edtName, &er);
                MapWindowPoints(HWND_DESKTOP, hwnd, reinterpret_cast<LPPOINT>(&er), 2);
                ui::drawInputOutline(hdc, er, 5.0f, GetFocus() == st->edtName);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            ui::ButtonVariant v = (dis->CtlID == IDOK) ? ui::ButtonVariant::Primary : ui::ButtonVariant::Secondary;
            ui::drawModernButton(dis, v, false);
            return TRUE;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == IDOK && st) {
                st->result = getWindowTextStr(st->edtName);
                st->accepted = true;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == IDCANCEL && st) {
                st->accepted = false;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_CLOSE:
            if (st) { st->accepted = false; st->done = true; }
            DestroyWindow(hwnd);
            return 0;
        case WM_CTLCOLORSTATIC:
            if (st) {
                SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
                SetTextColor(reinterpret_cast<HDC>(wp), ui::kColText);
                return reinterpret_cast<LRESULT>(st->brBg);
            }
            break;
        case WM_CTLCOLOREDIT:
            if (st) {
                SetTextColor(reinterpret_cast<HDC>(wp), ui::kColText);
                SetBkColor(reinterpret_cast<HDC>(wp), ui::kColInput);
                return reinterpret_cast<LRESULT>(st->brEdit);
            }
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool promptPresetNameDialog(
    HWND owner, HINSTANCE hInst, HFONT font, HBRUSH brCard, HBRUSH brEdit,
    const std::wstring& defaultName, std::wstring& outName) {

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PresetPromptProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = brCard;
        wc.lpszClassName = L"MotiveMVPresetPrompt";
        RegisterClassExW(&wc);
        registered = true;
    }

    PresetPromptState st{};
    st.brBg = brCard;
    st.brEdit = brEdit;

    RECT orc{};
    GetWindowRect(owner, &orc);
    int dlgW = 410, dlgH = 166;
    int x = orc.left + ((orc.right - orc.left) - dlgW) / 2;
    int y = orc.top + ((orc.bottom - orc.top) - dlgH) / 2;

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"MotiveMVPresetPrompt",
        L"保存参数预设",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, dlgW, dlgH, owner, nullptr, hInst, &st);
    if (!dlg) return false;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(dlg, 20, &dark, sizeof(dark));
    COLORREF capCol = ui::kColCard;
    DwmSetWindowAttribute(dlg, 35, &capCol, sizeof(capCol));

    HWND lbl = CreateWindowExW(0, L"STATIC", L"请输入预设名称（保存当前模板、特效、字体与布局参数）",
                               WS_CHILD | WS_VISIBLE | SS_LEFT, 18, 16, 360, 20, dlg, nullptr, hInst, nullptr);
    SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

    st.edtName = CreateWindowExW(0, L"EDIT", defaultName.c_str(),
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                 20, 44, 356, 26, dlg, reinterpret_cast<HMENU>(101), hInst, nullptr);
    SendMessageW(st.edtName, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SendMessageW(st.edtName, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));

    HWND btnOk = CreateWindowExW(0, L"BUTTON", L"保存预设",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                 190, 86, 92, 32, dlg, reinterpret_cast<HMENU>(IDOK), hInst, nullptr);
    SendMessageW(btnOk, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    ui::enableModernHover(btnOk);

    HWND btnCancel = CreateWindowExW(0, L"BUTTON", L"取消",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                     290, 86, 86, 32, dlg, reinterpret_cast<HMENU>(IDCANCEL), hInst, nullptr);
    SendMessageW(btnCancel, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    ui::enableModernHover(btnCancel);

    EnableWindow(owner, FALSE);
    SetFocus(st.edtName);
    SendMessageW(st.edtName, EM_SETSEL, 0, -1);

    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            SendMessageW(dlg, WM_COMMAND, IDOK, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            SendMessageW(dlg, WM_COMMAND, IDCANCEL, 0);
            continue;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    if (st.accepted) {
        outName = st.result;
        return true;
    }
    return false;
}

} // namespace

AppWindow::~AppWindow() {
    cancelExport_.store(true);
    audioPlayer_.clear();
    if (audioDecodeThread_.joinable()) audioDecodeThread_.join();
    if (analysisThread_.joinable()) analysisThread_.join();
    if (exportThread_.joinable()) exportThread_.join();
    cleanupTempCover(meta_);

    if (fontNormal_) DeleteObject(fontNormal_);
    if (fontSmall_) DeleteObject(fontSmall_);
    if (fontBold_) DeleteObject(fontBold_);
    if (fontMono_) DeleteObject(fontMono_);
    if (brCanvas_) DeleteObject(brCanvas_);
    if (brCard_) DeleteObject(brCard_);
    if (brEdit_) DeleteObject(brEdit_);
    if (brLocked_) DeleteObject(brLocked_);
    if (brListBg_) DeleteObject(brListBg_);

    ui::shutdownModernUi();
}

bool AppWindow::create(HINSTANCE hInstance, int nCmdShow) {
    hInst_ = hInstance;

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    ui::initModernUi(hInstance);

    // Auto-restore last session's shared basic settings + 4 independent per-template profiles!
    loadAutoSettings(autoSettings_);
    int initIdx = std::clamp(static_cast<int>(autoSettings_.activeTemplate), 0, 3);
    cfg_ = autoSettings_.perTemplate[initIdx];
    cfg_.templateId    = autoSettings_.activeTemplate;
    cfg_.container     = autoSettings_.container;
    cfg_.width         = autoSettings_.width;
    cfg_.height        = autoSettings_.height;
    cfg_.fps           = autoSettings_.fps;
    cfg_.encoder       = autoSettings_.encoder;
    cfg_.bitrateMbps   = autoSettings_.bitrateMbps;
    cfg_.previewVolume = autoSettings_.previewVolume;
    cfg_.previewMuted  = autoSettings_.previewMuted;

    audioPlayer_.setVolume(cfg_.previewVolume);
    audioPlayer_.setMuted(cfg_.previewMuted);

    brCanvas_ = CreateSolidBrush(ui::kColCanvas);
    brCard_   = CreateSolidBrush(ui::kColCard);
    brEdit_   = CreateSolidBrush(ui::kColInput);
    brLocked_ = CreateSolidBrush(ui::kColLocked);
    brListBg_ = CreateSolidBrush(RGB(22, 28, 39));

    fontNormal_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    fontSmall_  = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    fontBold_   = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    fontMono_   = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProcThunk;
    wc.hInstance = hInstance;
    wc.hIcon = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = brCanvas_;
    wc.lpszClassName = L"MotiveMVMainWindow";
    RegisterClassExW(&wc);

    WNDCLASSEXW pwc{};
    pwc.cbSize = sizeof(pwc);
    pwc.style = CS_OWNDC;
    pwc.lpfnWndProc = DefWindowProcW;
    pwc.hInstance = hInstance;
    pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pwc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    pwc.lpszClassName = L"MotiveMVPreviewCanvas";
    RegisterClassExW(&pwc);

    hwnd_ = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        L"MotiveMVMainWindow",
        kAppTitle,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1440, 890,
        nullptr, nullptr, hInstance, this);

    if (!hwnd_) return false;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));
    COLORREF captionCol = ui::kColCanvas;
    DwmSetWindowAttribute(hwnd_, 35, &captionCol, sizeof(captionCol));

    createControls();
    pushBasicSettingsToUi();
    pushConfigToParamControls();
    applyDefaultOutputPath();
    switchRightTab(0);

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    layoutControls(rc.right - rc.left, rc.bottom - rc.top);
    refreshControlVisibility();

    previewRenderer_ = std::make_unique<GpuRenderer>();
    std::wstring gpuErr;
    if (!previewRenderer_->init(960, 540, hwndPreview_, gpuErr)) {
        MessageBoxW(hwnd_, gpuErr.c_str(), L"GPU 初始化失败", MB_ICONERROR);
        return false;
    }

    ColorPreset initTheme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
    previewRenderer_->rebuildBackground(initTheme, cfg_.bgBlurStrength);

    meta_.title = L"拖入或选择音乐文件开始制作";
    meta_.artist = L"MOTIVE MV STUDIO";
    meta_.album = L"Direct3D 11 + NVENC";
    meta_.durationSec = 0.0;
    updateStatusText(L"就绪 · GPU: " + previewRenderer_->adapterName());

    initialized_ = true;
    lastTickMs_ = GetTickCount64();
    SetTimer(hwnd_, TIMER_PREVIEW, 16, nullptr);

    ShowWindow(hwnd_, nCmdShow);
    UpdateWindow(hwnd_);
    return true;
}

int AppWindow::runMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK AppWindow::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    AppWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<AppWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handleMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void AppWindow::createControls() {
    auto mkLabel = [&](const wchar_t* text, HFONT f = nullptr, DWORD extra = 0) {
        HWND h = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | extra,
                                 0, 0, 100, 18, hwnd_, nullptr, hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f ? f : fontSmall_), TRUE);
        return h;
    };
    auto mkEdit = [&](int id, DWORD extraStyle, HFONT f = nullptr) {
        HWND h = CreateWindowExW(0, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                                 0, 0, 100, 26, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f ? f : fontNormal_), TRUE);
        SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
        framedEdits_.push_back(h);
        return h;
    };
    auto mkBtn = [&](const wchar_t* text, int id, bool bold = false) {
        HWND h = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                 0, 0, 100, 28, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? fontBold_ : fontNormal_), TRUE);
        ui::enableModernHover(h);
        return h;
    };
    auto mkToggle = [&](const wchar_t* text, int id) {
        HWND h = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                 0, 0, 120, 24, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(fontSmall_), TRUE);
        ui::enableModernHover(h);
        return h;
    };
    auto mkCombo = [&](int id) {
        HWND h = CreateWindowExW(0, L"COMBOBOX", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
                                 0, 0, 120, 260, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(fontNormal_), TRUE);
        SetWindowTheme(h, L"DarkMode_CFD", nullptr);
        SendMessageW(h, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), 22);
        SendMessageW(h, CB_SETITEMHEIGHT, 0, 24);
        ui::enableModernCombo(h);
        return h;
    };
    auto mkSlider = [&](int id, int lo, int hi) {
        HWND h = CreateWindowExW(0, ui::kModernSliderClass, L"",
                                 WS_CHILD | WS_VISIBLE,
                                 0, 0, 150, 24, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst_, nullptr);
        SendMessageW(h, TBM_SETRANGE, TRUE, MAKELPARAM(lo, hi));
        return h;
    };

    // === Left Column: Preview Monitor + Integrated Audio Transport Bar ===
    hwndPreview_ = CreateWindowExW(0, L"MotiveMVPreviewCanvas", L"",
                                   WS_CHILD | WS_VISIBLE, 0, 0, 640, 360, hwnd_, nullptr, hInst_, nullptr);

    btnPlayPause_   = mkBtn(L"", ID_BTN_PLAY_PAUSE);
    sliderTime_     = mkSlider(ID_SLIDER_TIME, 0, 1000);
    lblPreviewTime_ = mkLabel(L"00:00 / 00:00", fontMono_, SS_CENTER);
    btnMute_        = mkBtn(L"", ID_BTN_MUTE);
    sliderVolume_   = mkSlider(ID_SLIDER_VOLUME, 0, 100);
    lblVolumeVal_   = mkLabel(L"80%", fontMono_, SS_RIGHT);

    // === Left Column: Basic Settings (ZERO parentheses anywhere!) ===
    lblTemplate_ = mkLabel(L"动效模板");
    cmbTemplate_ = mkCombo(ID_CMB_TEMPLATE);
    SendMessageW(cmbTemplate_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"AE 环形尖刺"));
    SendMessageW(cmbTemplate_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"沉浸封面 + 滚动歌词 + 纯圆柱"));
    SendMessageW(cmbTemplate_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"圆盘封面 + 环绕纯圆柱 + 滚动歌词"));
    SendMessageW(cmbTemplate_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"AE 横向镜像尖刺"));

    lblContainer_ = mkLabel(L"输出格式");
    cmbContainer_ = mkCombo(ID_CMB_CONTAINER);
    SendMessageW(cmbContainer_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"MKV"));
    SendMessageW(cmbContainer_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"MP4"));

    lblPreset_ = mkLabel(L"主题配色");
    cmbPreset_ = mkCombo(ID_CMB_PRESET);
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"冰蓝"));
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"碧水"));
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"烈焰"));
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"流金"));
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"幻紫"));
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"银白"));
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"封面自适应"));
    SendMessageW(cmbPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义主色"));
    btnPickColor_ = mkBtn(L"", ID_BTN_PICK_COLOR);

    lblLyricsPos_ = mkLabel(L"歌词显示");
    cmbLyricsPos_ = mkCombo(ID_CMB_LYRICS_POS);
    rebuildLyricsPosCombo(cfg_.templateId, cfg_.lyricsPos);

    lblRes_ = mkLabel(L"分辨率");
    cmbRes_ = mkCombo(ID_CMB_RES);
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1920 × 1080"));
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1280 × 720"));
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2560 × 1440"));
    SendMessageW(cmbRes_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3840 × 2160"));

    lblFps_ = mkLabel(L"帧率 · FPS");
    edtFps_ = mkEdit(ID_EDT_FPS, ES_NUMBER, fontMono_);

    lblEncoder_ = mkLabel(L"编码器");
    cmbEncoder_ = mkCombo(ID_CMB_ENCODER);
    SendMessageW(cmbEncoder_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自动 GPU 极速"));
    SendMessageW(cmbEncoder_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"NVIDIA NVENC H.264"));
    SendMessageW(cmbEncoder_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"NVIDIA NVENC HEVC"));
    SendMessageW(cmbEncoder_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Intel QuickSync"));
    SendMessageW(cmbEncoder_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"AMD AMF"));
    SendMessageW(cmbEncoder_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"CPU libx264"));

    lblBitrate_ = mkLabel(L"视频码率 · Mbps");
    edtBitrate_ = mkEdit(ID_EDT_BITRATE, 0, fontMono_);

    lblOutput_       = mkLabel(L"输出视频路径");
    edtOutput_       = mkEdit(ID_EDT_OUTPUT, 0);
    btnBrowseOutput_ = mkBtn(L"浏览...", ID_BTN_BROWSE_OUTPUT);

    btnExport_     = mkBtn(L"一键生成动效视频", ID_BTN_EXPORT, true);
    btnOpenFolder_ = mkBtn(L"打开文件夹", ID_BTN_OPEN_FOLDER);
    btnPlayVideo_  = mkBtn(L"播放成品", ID_BTN_PLAY_VIDEO);
    EnableWindow(btnOpenFolder_, FALSE);
    EnableWindow(btnPlayVideo_, FALSE);

    progressBar_ = CreateWindowExW(0, ui::kModernProgressClass, L"",
                                   WS_CHILD | WS_VISIBLE, 0, 0, 400, 12, hwnd_, nullptr, hInst_, nullptr);
    SendMessageW(progressBar_, PBM_SETRANGE32, 0, 1000);
    lblStatus_ = mkLabel(L"初始化中...", fontSmall_);

    // === Right Column: Persistent User Preset Bar + Segmented 3-Tab Bar ===
    lblUserPreset_   = mkLabel(L"参数预设", fontSmall_);
    cmbUserPreset_   = mkCombo(ID_CMB_USER_PRESET);
    btnSavePreset_   = mkBtn(L"保存预设...", ID_BTN_SAVE_PRESET);
    btnDeletePreset_ = mkBtn(L"删除", ID_BTN_DELETE_PRESET);
    refreshUserPresetsCombo();

    btnTabMedia_  = mkBtn(L"媒体与歌词", ID_BTN_TAB_MEDIA, true);
    btnTabParams_ = mkBtn(L"特效参数",   ID_BTN_TAB_PARAMS, true);
    btnTabStyle_  = mkBtn(L"字体与布局", ID_BTN_TAB_STYLE, true);

    auto addTab0 = [&](HWND h) { tab0Controls_.push_back(h); return h; };
    auto addTab1 = [&](HWND h) { tab1Controls_.push_back(h); return h; };
    auto addTab2 = [&](HWND h) { tab2Controls_.push_back(h); return h; };

    // Tab 0 Controls
    lblAudio_       = addTab0(mkLabel(L"音乐文件（支持 FLAC / WAV / MP3 / M4A / OPUS，可拖拽导入）"));
    edtAudio_       = addTab0(mkEdit(0, ES_READONLY));
    btnBrowseAudio_ = addTab0(mkBtn(L"选择音乐...", ID_BTN_BROWSE_AUDIO));

    lblDuration_       = addTab0(mkLabel(L"音频长度 · 自动锁定"));
    edtDurationLocked_ = addTab0(mkEdit(0, ES_READONLY, fontMono_));
    SetWindowTextW(edtDurationLocked_, L"--:--  请先导入音乐文件");

    lblTitle_  = addTab0(mkLabel(L"标题"));
    edtTitle_  = addTab0(mkEdit(ID_EDT_TITLE, 0));

    lblArtist_ = addTab0(mkLabel(L"作者"));
    edtArtist_ = addTab0(mkEdit(ID_EDT_ARTIST, 0));
    lblAlbum_  = addTab0(mkLabel(L"专辑"));
    edtAlbum_  = addTab0(mkEdit(ID_EDT_ALBUM, 0));

    lblCover_       = addTab0(mkLabel(L"封面图"));
    edtCover_       = addTab0(mkEdit(0, ES_READONLY));
    btnBrowseCover_ = addTab0(mkBtn(L"更换封面...", ID_BTN_BROWSE_COVER));
    btnClearCover_  = addTab0(mkBtn(L"清除", ID_BTN_CLEAR_COVER));

    lblBg_       = addTab0(mkLabel(L"背景图（独立条目，留空使用主题暗色渐变）"));
    edtBg_       = addTab0(mkEdit(0, ES_READONLY));
    btnBrowseBg_ = addTab0(mkBtn(L"更换背景...", ID_BTN_BROWSE_BG));
    btnSyncBg_   = addTab0(mkBtn(L"同封面", ID_BTN_SYNC_BG));
    btnClearBg_  = addTab0(mkBtn(L"清除", ID_BTN_CLEAR_BG));

    lblLyrics_ = addTab0(mkLabel(L"歌词（支持 LRC 时间轴、双语滚动与自动换行）"));
    edtLyrics_ = addTab0(CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        0, 0, 300, 200, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EDT_LYRICS)), hInst_, nullptr));
    SendMessageW(edtLyrics_, WM_SETFONT, reinterpret_cast<WPARAM>(fontNormal_), TRUE);
    SendMessageW(edtLyrics_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(8, 8));
    SetWindowTheme(edtLyrics_, L"DarkMode_Explorer", nullptr);
    framedEdits_.push_back(edtLyrics_);
    btnImportLyrics_ = addTab0(mkBtn(L"导入 .lrc...", ID_BTN_IMPORT_LYRICS));
    btnClearLyrics_  = addTab0(mkBtn(L"清空歌词", ID_BTN_CLEAR_LYRICS));

    // Tab 1 Controls: 16 Modern Glowing Sliders + Beat Blur Toggle + Actions
    for (int i = 0; i < kNumSliders; ++i) {
        paramSliders_[i].lblName = addTab1(mkLabel(kSliderDefs[i].label, fontSmall_));
        paramSliders_[i].lblVal  = addTab1(mkLabel(L"", fontMono_, SS_RIGHT));
        paramSliders_[i].track   = addTab1(mkSlider(ID_PARAM_SLIDER_BASE + i, kSliderDefs[i].minVal, kSliderDefs[i].maxVal));
    }

    chkBeatBlur_      = addTab1(mkToggle(L"节拍呼吸联动加深背景模糊", ID_CHK_BEAT_BLUR));
    btnApplyFft_      = addTab1(mkBtn(L"刷新音频 FFT", ID_BTN_APPLY_FFT));
    btnResetDefaults_ = addTab1(mkBtn(L"恢复模板默认", ID_BTN_RESET_DEFAULTS));

    // Tab 2 Controls: Separate Title/Artist & Lyrics Fonts/Weights, Text/Playhead Color,
    // 9 Size/FX Sliders, Lyrics Transition Switch/Style & 7 Modern Toggle Switches
    lblFontFamily_ = addTab2(mkLabel(L"标题/作者字体", fontSmall_));
    cmbFontFamily_ = addTab2(mkCombo(ID_CMB_FONT_FAMILY));

    lblFontWeight_ = addTab2(mkLabel(L"标题/作者字重", fontSmall_));
    cmbFontWeight_ = addTab2(mkCombo(ID_CMB_FONT_WEIGHT));
    SendMessageW(cmbFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"细体 Light"));
    SendMessageW(cmbFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"常规 Regular"));
    SendMessageW(cmbFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"半粗 SemiBold"));
    SendMessageW(cmbFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"粗体 Bold"));

    lblLyricsFontFamily_ = addTab2(mkLabel(L"歌词字体", fontSmall_));
    cmbLyricsFontFamily_ = addTab2(mkCombo(ID_CMB_LYRICS_FONT_FAMILY));

    lblLyricsFontWeight_ = addTab2(mkLabel(L"歌词字重", fontSmall_));
    cmbLyricsFontWeight_ = addTab2(mkCombo(ID_CMB_LYRICS_FONT_WEIGHT));
    SendMessageW(cmbLyricsFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"细体 Light"));
    SendMessageW(cmbLyricsFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"常规 Regular"));
    SendMessageW(cmbLyricsFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"半粗 SemiBold"));
    SendMessageW(cmbLyricsFontWeight_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"粗体 Bold"));

    populateSystemFonts();

    lblTextColorMode_ = addTab2(mkLabel(L"文字颜色", fontSmall_));
    cmbTextColorMode_ = addTab2(mkCombo(ID_CMB_TEXT_COLOR_MODE));
    SendMessageW(cmbTextColorMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跟随主题配色"));
    SendMessageW(cmbTextColorMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"纯白 #FFFFFF"));
    SendMessageW(cmbTextColorMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义文字色"));
    btnPickTextColor_ = addTab2(mkBtn(L"", ID_BTN_PICK_TEXT_COLOR));

    lblPlayheadColorMode_ = addTab2(mkLabel(L"圆点外环颜色", fontSmall_));
    cmbPlayheadColorMode_ = addTab2(mkCombo(ID_CMB_PLAYHEAD_COLOR_MODE));
    SendMessageW(cmbPlayheadColorMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跟随主题配色"));
    SendMessageW(cmbPlayheadColorMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"纯白 #FFFFFF"));
    SendMessageW(cmbPlayheadColorMode_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自定义外环色"));
    btnPickPlayheadColor_ = addTab2(mkBtn(L"", ID_BTN_PICK_PLAYHEAD_COLOR));

    for (int i = 0; i < kNumStyleSliders; ++i) {
        styleSliders_[i].lblName = addTab2(mkLabel(kStyleSliderDefs[i].label, fontSmall_));
        styleSliders_[i].lblVal  = addTab2(mkLabel(L"", fontMono_, SS_RIGHT));
        styleSliders_[i].track   = addTab2(mkSlider(ID_STYLE_SLIDER_BASE + i, kStyleSliderDefs[i].minVal, kStyleSliderDefs[i].maxVal));
    }

    chkLyricsTransition_      = addTab2(mkToggle(L"歌词转场（关为硬切）", ID_CHK_LYRICS_TRANSITION));
    lblLyricsTransitionStyle_ = addTab2(mkLabel(L"转场风格", fontSmall_));
    cmbLyricsTransitionStyle_ = addTab2(mkCombo(ID_CMB_LYRICS_TRANSITION_STYLE));
    SendMessageW(cmbLyricsTransitionStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"淡入淡出"));

    chkShowCover_    = addTab2(mkToggle(L"显示封面", ID_CHK_SHOW_COVER));
    chkShowTitles_   = addTab2(mkToggle(L"显示标题", ID_CHK_SHOW_TITLES));
    chkShowProgress_ = addTab2(mkToggle(L"显示进度条", ID_CHK_SHOW_PROGRESS));
    chkShowTime_     = addTab2(mkToggle(L"显示时间", ID_CHK_SHOW_TIME));
    chkShowRays_     = addTab2(mkToggle(L"径向光束", ID_CHK_SHOW_RAYS));
    chkBaseRing_     = addTab2(mkToggle(L"尖刺中轴圆环", ID_CHK_BASE_RING));
    chkFilmNoise_    = addTab2(mkToggle(L"电影微粒噪点（抗暗部色彩断层）", ID_CHK_FILM_NOISE));
}

void AppWindow::populateSystemFonts() {
    std::vector<std::wstring> fonts;
    HDC hdc = GetDC(hwnd_);
    if (hdc) {
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        auto cb = [](const LOGFONTW* lpelfe, const TEXTMETRICW*, DWORD, LPARAM lParam) -> int {
            auto* vec = reinterpret_cast<std::vector<std::wstring>*>(lParam);
            if (lpelfe->lfFaceName[0] != L'@' && lpelfe->lfFaceName[0] != L'\0') {
                vec->emplace_back(lpelfe->lfFaceName);
            }
            return 1;
        };
        EnumFontFamiliesExW(hdc, &lf, cb, reinterpret_cast<LPARAM>(&fonts), 0);
        ReleaseDC(hwnd_, hdc);
    }
    std::sort(fonts.begin(), fonts.end());
    fonts.erase(std::unique(fonts.begin(), fonts.end()), fonts.end());

    const std::wstring featured[] = {
        L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"DengXian", L"SimHei", L"Arial"
    };
    auto fillFontCombo = [&](HWND cmb, const std::wstring& selected) {
        if (!cmb) return;
        SendMessageW(cmb, CB_RESETCONTENT, 0, 0);
        int defSel = 0;
        int idx = 0;
        for (const auto& f : featured) {
            if (std::find(fonts.begin(), fonts.end(), f) != fonts.end()) {
                SendMessageW(cmb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f.c_str()));
                if (f == selected) defSel = idx;
                ++idx;
            }
        }
        for (const auto& f : fonts) {
            bool dup = false;
            for (const auto& fe : featured) if (f == fe) { dup = true; break; }
            if (!dup) {
                SendMessageW(cmb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f.c_str()));
                if (f == selected) defSel = idx;
                ++idx;
            }
        }
        SendMessageW(cmb, CB_SETCURSEL, defSel, 0);
    };

    fillFontCombo(cmbFontFamily_, cfg_.fontFamily);
    fillFontCombo(cmbLyricsFontFamily_, cfg_.lyricsFontFamily.empty() ? cfg_.fontFamily : cfg_.lyricsFontFamily);
}

HWND AppWindow::toggleHwndFromIndex(int toggleIdx) const {
    switch (toggleIdx) {
        case TG_SHOW_COVER:    return chkShowCover_;
        case TG_SHOW_TITLES:   return chkShowTitles_;
        case TG_SHOW_PROGRESS: return chkShowProgress_;
        case TG_SHOW_TIME:     return chkShowTime_;
        case TG_SHOW_RAYS:     return chkShowRays_;
        case TG_BASE_RING:     return chkBaseRing_;
        case TG_FILM_NOISE:    return chkFilmNoise_;
        default:               return nullptr;
    }
}

bool AppWindow::isSliderApplicable(int idx, VisualTemplateId tmpl) const {
    return manifestContains(getTemplateUiManifest(tmpl).fxSliders, static_cast<SliderIdx>(idx));
}

bool AppWindow::isStyleSliderApplicable(int idx, VisualTemplateId tmpl) const {
    if (idx == SS_LYRICS_SIZE && cfg_.lyricsPos == LyricsPosition::Hidden) {
        return false;
    }
    return manifestContains(getTemplateUiManifest(tmpl).styleSliders, static_cast<StyleSliderIdx>(idx));
}

bool AppWindow::isLyricsTransitionApplicable(VisualTemplateId tmpl) const {
    if (cfg_.lyricsPos == LyricsPosition::Hidden) return false;
    return getTemplateUiManifest(tmpl).supportsLyricsTransition;
}

bool AppWindow::isCheckboxApplicable(HWND chk, VisualTemplateId tmpl) const {
    if (chk == chkFilmNoise_) return true;
    for (ToggleIdx t : getTemplateUiManifest(tmpl).smallToggles) {
        if (toggleHwndFromIndex(t) == chk) return true;
    }
    return false;
}

void AppWindow::rebuildLyricsPosCombo(VisualTemplateId tmpl, LyricsPosition desiredPos) {
    bool isSplitOrDisc = getTemplateUiManifest(tmpl).splitScrollLyrics;
    updatingControls_ = true;
    SendMessageW(cmbLyricsPos_, CB_RESETCONTENT, 0, 0);
    if (isSplitOrDisc) {
        SendMessageW(cmbLyricsPos_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"右侧滚动"));
        SendMessageW(cmbLyricsPos_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"隐藏歌词"));
        int sel = (desiredPos == LyricsPosition::Hidden) ? 1 : 0;
        SendMessageW(cmbLyricsPos_, CB_SETCURSEL, sel, 0);
        cfg_.lyricsPos = (sel == 1) ? LyricsPosition::Hidden : LyricsPosition::TopCenter;
    } else {
        SendMessageW(cmbLyricsPos_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"顶部居中"));
        SendMessageW(cmbLyricsPos_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"底部居中"));
        SendMessageW(cmbLyricsPos_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"隐藏歌词"));
        int sel = static_cast<int>(desiredPos);
        SendMessageW(cmbLyricsPos_, CB_SETCURSEL, std::clamp(sel, 0, 2), 0);
    }
    updatingControls_ = false;
}

void AppWindow::refreshUserPresetsCombo(const std::wstring& selectName) {
    userPresetNames_ = listUserPresets();
    updatingControls_ = true;
    SendMessageW(cmbUserPreset_, CB_RESETCONTENT, 0, 0);
    SendMessageW(cmbUserPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"当前自定义参数"));
    int selIdx = 0;
    for (size_t i = 0; i < userPresetNames_.size(); ++i) {
        SendMessageW(cmbUserPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(userPresetNames_[i].c_str()));
        if (!selectName.empty() && userPresetNames_[i] == selectName) {
            selIdx = static_cast<int>(i) + 1;
        }
    }
    SendMessageW(cmbUserPreset_, CB_SETCURSEL, selIdx, 0);
    EnableWindow(btnDeletePreset_, selIdx > 0 && !isExporting_.load());
    updatingControls_ = false;
}

void AppWindow::onSaveUserPreset() {
    syncUiToConfig();
    std::wstring defName = L"我的预设 1";
    int curSel = static_cast<int>(SendMessageW(cmbUserPreset_, CB_GETCURSEL, 0, 0));
    if (curSel > 0 && curSel - 1 < static_cast<int>(userPresetNames_.size())) {
        defName = userPresetNames_[curSel - 1];
    } else if (!userPresetNames_.empty()) {
        defName = L"我的预设 " + std::to_wstring(userPresetNames_.size() + 1);
    }

    std::wstring chosenName;
    if (!promptPresetNameDialog(hwnd_, hInst_, fontNormal_, brCard_, brEdit_, defName, chosenName)) {
        return;
    }
    chosenName = sanitizePresetName(chosenName);
    if (chosenName.empty()) {
        MessageBoxW(hwnd_, L"预设名称不能为空。", L"保存预设", MB_ICONWARNING);
        return;
    }

    std::wstring err;
    if (!saveUserPreset(chosenName, cfg_, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"保存预设失败", MB_ICONERROR);
        return;
    }
    refreshUserPresetsCombo(chosenName);
    autoSaveSettings();
    updateStatusText(L"已保存参数预设: " + chosenName);
}

void AppWindow::onLoadSelectedUserPreset() {
    int curSel = static_cast<int>(SendMessageW(cmbUserPreset_, CB_GETCURSEL, 0, 0));
    EnableWindow(btnDeletePreset_, curSel > 0 && !isExporting_.load());
    if (curSel <= 0 || curSel - 1 >= static_cast<int>(userPresetNames_.size())) return;

    // Preserve current template's unsaved params before loading named preset
    int oldIdx = std::clamp(static_cast<int>(cfg_.templateId), 0, 3);
    copyTemplateParams(cfg_, autoSettings_.perTemplate[oldIdx]);

    const std::wstring name = userPresetNames_[curSel - 1];
    std::wstring err;
    if (!loadUserPreset(name, cfg_, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"载入预设失败", MB_ICONERROR);
        return;
    }

    pushBasicSettingsToUi();
    pushConfigToParamControls();
    relayoutCurrentClient();
    autoSaveSettings();

    if (previewRenderer_) {
        ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
        previewRenderer_->rebuildBackground(theme, cfg_.bgBlurStrength);
    }
    triggerAsyncAudioAnalysis();
    updateStatusText(L"已载入参数预设: " + name);
}

void AppWindow::onDeleteUserPreset() {
    int curSel = static_cast<int>(SendMessageW(cmbUserPreset_, CB_GETCURSEL, 0, 0));
    if (curSel <= 0 || curSel - 1 >= static_cast<int>(userPresetNames_.size())) return;

    const std::wstring name = userPresetNames_[curSel - 1];
    std::wstring prompt = L"确定要删除参数预设「" + name + L"」吗？";
    if (MessageBoxW(hwnd_, prompt.c_str(), L"删除参数预设", MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return;
    }
    std::wstring err;
    if (!deleteUserPreset(name, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"删除失败", MB_ICONERROR);
        return;
    }
    refreshUserPresetsCombo();
    updateStatusText(L"已删除参数预设: " + name);
}

void AppWindow::autoSaveSettings() {
    if (!initialized_ || updatingControls_) return;
    int idx = std::clamp(static_cast<int>(cfg_.templateId), 0, 3);
    autoSettings_.activeTemplate = cfg_.templateId;
    copyTemplateParams(cfg_, autoSettings_.perTemplate[idx]);
    autoSettings_.container     = cfg_.container;
    autoSettings_.width         = cfg_.width;
    autoSettings_.height        = cfg_.height;
    autoSettings_.fps           = cfg_.fps;
    autoSettings_.encoder       = cfg_.encoder;
    autoSettings_.bitrateMbps   = cfg_.bitrateMbps;
    autoSettings_.previewVolume = cfg_.previewVolume;
    autoSettings_.previewMuted  = cfg_.previewMuted;
    saveAutoSettings(autoSettings_);
}

void AppWindow::pushBasicSettingsToUi() {
    updatingControls_ = true;
    SendMessageW(cmbTemplate_, CB_SETCURSEL, std::clamp(static_cast<int>(cfg_.templateId), 0, 3), 0);
    SendMessageW(cmbContainer_, CB_SETCURSEL, (cfg_.container == OutputContainer::Mp4Compat) ? 1 : 0, 0);
    SendMessageW(cmbPreset_, CB_SETCURSEL, std::clamp(static_cast<int>(cfg_.preset), 0, 7), 0);

    int rIdx = 0;
    if (cfg_.width == 1280) rIdx = 1;
    else if (cfg_.width == 2560) rIdx = 2;
    else if (cfg_.width >= 3840) rIdx = 3;
    SendMessageW(cmbRes_, CB_SETCURSEL, rIdx, 0);

    cfg_.fps = std::clamp(cfg_.fps, 1, 240);
    SetWindowTextW(edtFps_, std::to_wstring(cfg_.fps).c_str());

    SendMessageW(cmbEncoder_, CB_SETCURSEL, std::clamp(static_cast<int>(cfg_.encoder), 0, 5), 0);

    cfg_.bitrateMbps = std::clamp(cfg_.bitrateMbps, 1.0f, 500.0f);
    SetWindowTextW(edtBitrate_, formatBitrateText(cfg_.bitrateMbps).c_str());

    int volPct = std::clamp(static_cast<int>(std::lround(cfg_.previewVolume * 100.0f)), 0, 100);
    SendMessageW(sliderVolume_, TBM_SETPOS, TRUE, volPct);
    wchar_t vbuf[16];
    swprintf(vbuf, 16, L"%d%%", volPct);
    SetWindowTextW(lblVolumeVal_, vbuf);
    updatingControls_ = false;

    rebuildLyricsPosCombo(cfg_.templateId, cfg_.lyricsPos);
    InvalidateRect(btnPickColor_, nullptr, FALSE);
    InvalidateRect(btnMute_, nullptr, FALSE);
}

void AppWindow::applyControlVisibility(bool doHide, bool doShow) {
    VisualTemplateId tmpl = cfg_.templateId;
    const TemplateUiManifest& manifest = getTemplateUiManifest(tmpl);
    auto setVis = [&](HWND h, bool vis) {
        if (!h) return;
        if (vis && doShow) ShowWindow(h, SW_SHOW);
        else if (!vis && doHide) ShowWindow(h, SW_HIDE);
    };

    for (HWND h : tab0Controls_) {
        bool vis = (activeTab_ == 0);
        if (vis && (h == lblAlbum_ || h == edtAlbum_)) vis = manifest.showAlbumField;
        setVis(h, vis);
    }

    for (int i = 0; i < kNumSliders; ++i) {
        bool vis = (activeTab_ == 1) && isSliderApplicable(i, tmpl);
        setVis(paramSliders_[i].lblName, vis);
        setVis(paramSliders_[i].lblVal,  vis);
        setVis(paramSliders_[i].track,   vis);
    }
    setVis(chkBeatBlur_,      activeTab_ == 1);
    setVis(btnApplyFft_,      activeTab_ == 1);
    setVis(btnResetDefaults_, activeTab_ == 1);

    bool t2 = (activeTab_ == 2);
    setVis(lblFontFamily_,        t2);
    setVis(cmbFontFamily_,        t2);
    setVis(lblFontWeight_,        t2);
    setVis(cmbFontWeight_,        t2);
    setVis(lblLyricsFontFamily_,  t2);
    setVis(cmbLyricsFontFamily_,  t2);
    setVis(lblLyricsFontWeight_,  t2);
    setVis(cmbLyricsFontWeight_,  t2);
    setVis(lblTextColorMode_,     t2);
    setVis(cmbTextColorMode_,     t2);
    setVis(btnPickTextColor_,     t2);
    setVis(lblPlayheadColorMode_, t2);
    setVis(cmbPlayheadColorMode_, t2);
    setVis(btnPickPlayheadColor_, t2);

    for (int i = 0; i < kNumStyleSliders; ++i) {
        bool vis = t2 && isStyleSliderApplicable(i, tmpl);
        setVis(styleSliders_[i].lblName, vis);
        setVis(styleSliders_[i].lblVal,  vis);
        setVis(styleSliders_[i].track,   vis);
    }

    bool showLyrTrans = t2 && isLyricsTransitionApplicable(tmpl);
    setVis(chkLyricsTransition_,      showLyrTrans);
    setVis(lblLyricsTransitionStyle_, showLyrTrans);
    setVis(cmbLyricsTransitionStyle_, showLyrTrans);

    HWND chks[] = { chkShowCover_, chkShowTitles_, chkShowProgress_, chkShowTime_, chkShowRays_, chkBaseRing_, chkFilmNoise_ };
    for (HWND c : chks) {
        bool vis = t2 && isCheckboxApplicable(c, tmpl);
        setVis(c, vis);
    }
}

void AppWindow::refreshControlVisibility() {
    applyControlVisibility(/*doHide=*/true, /*doShow=*/true);
}

void AppWindow::relayoutCurrentClient() {
    if (!hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    // Hide outgoing controls first, move atomically with SWP_NOCOPYBITS, then show incoming controls
    // and synchronously repaint both control cards so Windows never BitBlts stale sibling pixels.
    applyControlVisibility(/*doHide=*/true, /*doShow=*/false);
    layoutControls(rc.right - rc.left, rc.bottom - rc.top);
    applyControlVisibility(/*doHide=*/false, /*doShow=*/true);
    RedrawWindow(hwnd_, &rcCardRight_,  nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    RedrawWindow(hwnd_, &rcCardExport_, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void AppWindow::switchRightTab(int tabIdx) {
    activeTab_ = std::clamp(tabIdx, 0, 2);
    applyControlVisibility(/*doHide=*/true, /*doShow=*/false);
    applyControlVisibility(/*doHide=*/false, /*doShow=*/true);
    RedrawWindow(hwnd_, &rcCardRight_, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void AppWindow::pushConfigToParamControls() {
    updatingControls_ = true;
    auto setSl = [&](int idx, int v) {
        v = std::clamp(v, kSliderDefs[idx].minVal, kSliderDefs[idx].maxVal);
        SendMessageW(paramSliders_[idx].track, TBM_SETPOS, TRUE, v);
    };
    setSl(SL_BAR_COUNT,   cfg_.barCount);
    setSl(SL_GAIN,        static_cast<int>(std::round(cfg_.spectrumGain * 100.0f)));
    setSl(SL_START_FREQ,  static_cast<int>(std::round(cfg_.startFreqHz)));
    setSl(SL_END_FREQ,    static_cast<int>(std::round(cfg_.endFreqHz)));
    setSl(SL_SMOOTHING,   static_cast<int>(std::round(cfg_.smoothing * 100.0f)));
    setSl(SL_RADIUS,      static_cast<int>(std::round(cfg_.circleRadius * 100.0f)));
    setSl(SL_START_ANGLE, static_cast<int>(std::round(cfg_.circleStartAngleDeg)));
    setSl(SL_ROT_SPEED,   static_cast<int>(std::round(cfg_.rotationSpeedDeg)));
    setSl(SL_PARTICLES,   static_cast<int>(std::round(cfg_.particleDensity * 100.0f)));
    setSl(SL_BLOOM,       static_cast<int>(std::round(cfg_.bloomStrength * 100.0f)));
    setSl(SL_CHROMATIC,   static_cast<int>(std::round(cfg_.chromaticStrength * 100.0f)));
    setSl(SL_FLARE,       static_cast<int>(std::round(cfg_.flareStrength * 100.0f)));
    setSl(SL_BG_BLUR,     static_cast<int>(std::round(cfg_.bgBlurStrength * 100.0f)));
    setSl(SL_BG_DARKEN,   static_cast<int>(std::round(cfg_.bgDarken * 100.0f)));
    setSl(SL_BEAT_ZOOM,   static_cast<int>(std::round(cfg_.beatZoomStrength * 100.0f)));
    setSl(SL_BEAT_BLUR,   static_cast<int>(std::round(cfg_.beatBlurStrength * 100.0f)));

    auto setSt = [&](int idx, int v) {
        v = std::clamp(v, kStyleSliderDefs[idx].minVal, kStyleSliderDefs[idx].maxVal);
        SendMessageW(styleSliders_[idx].track, TBM_SETPOS, TRUE, v);
    };
    setSt(SS_TITLE_SIZE,  static_cast<int>(std::round(cfg_.titleFontSize)));
    setSt(SS_ARTIST_SIZE, static_cast<int>(std::round(cfg_.artistFontSize)));
    setSt(SS_LYRICS_SIZE, static_cast<int>(std::round(cfg_.lyricsFontSize)));
    setSt(SS_TIME_SIZE,   static_cast<int>(std::round(cfg_.timeFontSize)));
    setSt(SS_COVER_SIZE,  static_cast<int>(std::round(cfg_.coverArtScalePct)));
    setSt(SS_BAR_THICK,      static_cast<int>(std::round(cfg_.progressBarThick * 10.0f)));
    setSt(SS_TITLES_GLOW,    static_cast<int>(std::round(cfg_.titlesGlowStrength * 100.0f)));
    setSt(SS_PLAYHEAD_RING,  static_cast<int>(std::round(cfg_.playheadRingStrength * 100.0f)));
    setSt(SS_PLAYHEAD_TRAIL, static_cast<int>(std::round(cfg_.playheadTrailStrength * 100.0f)));

    auto selectFontInCombo = [](HWND cmb, const std::wstring& fam) {
        if (!cmb || fam.empty()) return;
        LRESULT fIdx = SendMessageW(cmb, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                    reinterpret_cast<LPARAM>(fam.c_str()));
        if (fIdx != CB_ERR) {
            SendMessageW(cmb, CB_SETCURSEL, static_cast<WPARAM>(fIdx), 0);
        }
    };
    selectFontInCombo(cmbFontFamily_, cfg_.fontFamily);
    selectFontInCombo(cmbLyricsFontFamily_, cfg_.lyricsFontFamily.empty() ? cfg_.fontFamily : cfg_.lyricsFontFamily);

    auto weightToIdx = [](int weight) -> int {
        if (weight <= 300) return 0;
        if (weight >= 700) return 3;
        if (weight >= 600) return 2;
        return 1;
    };
    SendMessageW(cmbFontWeight_, CB_SETCURSEL, weightToIdx(cfg_.fontWeight), 0);
    SendMessageW(cmbLyricsFontWeight_, CB_SETCURSEL, weightToIdx(cfg_.lyricsFontWeight), 0);
    SendMessageW(cmbTextColorMode_, CB_SETCURSEL, std::clamp(cfg_.textColorMode, 0, 2), 0);
    SendMessageW(cmbPlayheadColorMode_, CB_SETCURSEL, std::clamp(cfg_.playheadColorMode, 0, 2), 0);
    SendMessageW(cmbLyricsTransitionStyle_, CB_SETCURSEL,
                 std::clamp(static_cast<int>(cfg_.lyricsTransitionStyle), 0, 0), 0);
    updatingControls_ = false;

    bool notExporting = !isExporting_.load();
    EnableWindow(paramSliders_[SL_BEAT_BLUR].track, notExporting && cfg_.beatBlurEnabled);
    EnableWindow(cmbLyricsTransitionStyle_, notExporting && cfg_.lyricsTransitionEnabled);

    updateParamValueLabels();
    InvalidateRect(btnPickTextColor_, nullptr, FALSE);
    InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
    InvalidateRect(chkBeatBlur_, nullptr, FALSE);
    InvalidateRect(paramSliders_[SL_BEAT_BLUR].lblVal, nullptr, FALSE);
    InvalidateRect(paramSliders_[SL_BEAT_BLUR].track, nullptr, FALSE);
    InvalidateRect(chkLyricsTransition_, nullptr, FALSE);
    InvalidateRect(lblLyricsTransitionStyle_, nullptr, FALSE);
    InvalidateRect(cmbLyricsTransitionStyle_, nullptr, FALSE);
    HWND chks[] = { chkShowCover_, chkShowTitles_, chkShowProgress_, chkShowTime_, chkShowRays_, chkBaseRing_, chkFilmNoise_ };
    for (HWND c : chks) InvalidateRect(c, nullptr, FALSE);
}

void AppWindow::pullParamControlsToConfig() {
    auto getSl = [&](int idx) -> int {
        return static_cast<int>(SendMessageW(paramSliders_[idx].track, TBM_GETPOS, 0, 0));
    };
    auto getSt = [&](int idx) -> int {
        return static_cast<int>(SendMessageW(styleSliders_[idx].track, TBM_GETPOS, 0, 0));
    };
    cfg_.barCount = getSl(SL_BAR_COUNT);
    cfg_.spectrumGain = getSl(SL_GAIN) / 100.0f;
    cfg_.startFreqHz = static_cast<float>(getSl(SL_START_FREQ));
    cfg_.endFreqHz = std::max(cfg_.startFreqHz + 200.0f, static_cast<float>(getSl(SL_END_FREQ)));
    cfg_.smoothing = getSl(SL_SMOOTHING) / 100.0f;
    cfg_.circleRadius = getSl(SL_RADIUS) / 100.0f;
    cfg_.circleStartAngleDeg = static_cast<float>(getSl(SL_START_ANGLE));
    cfg_.rotationSpeedDeg = static_cast<float>(getSl(SL_ROT_SPEED));
    cfg_.particleDensity = getSl(SL_PARTICLES) / 100.0f;
    cfg_.bloomStrength = getSl(SL_BLOOM) / 100.0f;
    cfg_.chromaticStrength = getSl(SL_CHROMATIC) / 100.0f;
    cfg_.flareStrength = getSl(SL_FLARE) / 100.0f;
    cfg_.bgBlurStrength = getSl(SL_BG_BLUR) / 100.0f;
    cfg_.bgDarken = getSl(SL_BG_DARKEN) / 100.0f;
    cfg_.beatZoomStrength = getSl(SL_BEAT_ZOOM) / 100.0f;
    cfg_.beatBlurStrength = getSl(SL_BEAT_BLUR) / 100.0f;

    cfg_.titleFontSize = static_cast<float>(getSt(SS_TITLE_SIZE));
    cfg_.artistFontSize = static_cast<float>(getSt(SS_ARTIST_SIZE));
    cfg_.lyricsFontSize = static_cast<float>(getSt(SS_LYRICS_SIZE));
    cfg_.timeFontSize = static_cast<float>(getSt(SS_TIME_SIZE));
    cfg_.coverArtScalePct = static_cast<float>(getSt(SS_COVER_SIZE));
    cfg_.progressBarThick = getSt(SS_BAR_THICK) / 10.0f;
    cfg_.titlesGlowStrength = getSt(SS_TITLES_GLOW) / 100.0f;
    cfg_.playheadRingStrength = getSt(SS_PLAYHEAD_RING) / 100.0f;
    cfg_.playheadTrailStrength = getSt(SS_PLAYHEAD_TRAIL) / 100.0f;

    auto readComboStr = [](HWND cmb, std::wstring& dst) {
        if (!cmb) return;
        int fSel = static_cast<int>(SendMessageW(cmb, CB_GETCURSEL, 0, 0));
        if (fSel >= 0) {
            int flen = static_cast<int>(SendMessageW(cmb, CB_GETLBTEXTLEN, fSel, 0));
            if (flen > 0) {
                std::wstring fam(flen + 1, L'\0');
                SendMessageW(cmb, CB_GETLBTEXT, fSel, reinterpret_cast<LPARAM>(fam.data()));
                fam.resize(flen);
                dst = std::move(fam);
            }
        }
    };
    readComboStr(cmbFontFamily_, cfg_.fontFamily);
    readComboStr(cmbLyricsFontFamily_, cfg_.lyricsFontFamily);

    static constexpr int kWeights[4] = {300, 400, 600, 700};
    int wIdx = static_cast<int>(SendMessageW(cmbFontWeight_, CB_GETCURSEL, 0, 0));
    cfg_.fontWeight = kWeights[std::clamp(wIdx, 0, 3)];
    int lwIdx = static_cast<int>(SendMessageW(cmbLyricsFontWeight_, CB_GETCURSEL, 0, 0));
    cfg_.lyricsFontWeight = kWeights[std::clamp(lwIdx, 0, 3)];

    cfg_.textColorMode = std::clamp(static_cast<int>(SendMessageW(cmbTextColorMode_, CB_GETCURSEL, 0, 0)), 0, 2);
    cfg_.playheadColorMode = std::clamp(static_cast<int>(SendMessageW(cmbPlayheadColorMode_, CB_GETCURSEL, 0, 0)), 0, 2);
    int trStyle = static_cast<int>(SendMessageW(cmbLyricsTransitionStyle_, CB_GETCURSEL, 0, 0));
    cfg_.lyricsTransitionStyle = static_cast<LyricsTransitionStyle>(std::clamp(trStyle, 0, 0));

    updateParamValueLabels();
}

void AppWindow::updateParamValueLabels() {
    wchar_t buf[32];
    auto setTxt = [&](HWND h, const wchar_t* fmt, auto val) {
        swprintf(buf, 32, fmt, val);
        SetWindowTextW(h, buf);
    };
    setTxt(paramSliders_[SL_BAR_COUNT].lblVal,   L"%d",      cfg_.barCount);
    setTxt(paramSliders_[SL_GAIN].lblVal,        L"%.2fx",   cfg_.spectrumGain);
    setTxt(paramSliders_[SL_START_FREQ].lblVal,  L"%.0fHz",  cfg_.startFreqHz);
    setTxt(paramSliders_[SL_END_FREQ].lblVal,    L"%.0fHz",  cfg_.endFreqHz);
    setTxt(paramSliders_[SL_SMOOTHING].lblVal,   L"%.0f%%",  cfg_.smoothing * 100.0f);
    setTxt(paramSliders_[SL_RADIUS].lblVal,      L"%.0f%%",  cfg_.circleRadius * 100.0f);
    setTxt(paramSliders_[SL_START_ANGLE].lblVal, L"%.0f°",   cfg_.circleStartAngleDeg);
    setTxt(paramSliders_[SL_ROT_SPEED].lblVal,   L"%+.0f°",  cfg_.rotationSpeedDeg);
    setTxt(paramSliders_[SL_PARTICLES].lblVal,   L"%.0f%%",  cfg_.particleDensity * 100.0f);
    setTxt(paramSliders_[SL_BLOOM].lblVal,       L"%.0f%%",  cfg_.bloomStrength * 100.0f);
    setTxt(paramSliders_[SL_CHROMATIC].lblVal,   L"%.2f",    cfg_.chromaticStrength);
    setTxt(paramSliders_[SL_FLARE].lblVal,       L"%.0f%%",  cfg_.flareStrength * 100.0f);
    setTxt(paramSliders_[SL_BG_BLUR].lblVal,     L"%.0f%%",  cfg_.bgBlurStrength * 100.0f);
    setTxt(paramSliders_[SL_BG_DARKEN].lblVal,   L"%.0f%%",  cfg_.bgDarken * 100.0f);
    setTxt(paramSliders_[SL_BEAT_ZOOM].lblVal,   L"%.0f%%",  cfg_.beatZoomStrength * 100.0f);
    setTxt(paramSliders_[SL_BEAT_BLUR].lblVal,   L"%.0f%%",  cfg_.beatBlurStrength * 100.0f);

    setTxt(styleSliders_[SS_TITLE_SIZE].lblVal,  L"%.0fpx",  cfg_.titleFontSize);
    setTxt(styleSliders_[SS_ARTIST_SIZE].lblVal, L"%.0fpx",  cfg_.artistFontSize);
    setTxt(styleSliders_[SS_LYRICS_SIZE].lblVal, L"%.0fpx",  cfg_.lyricsFontSize);
    setTxt(styleSliders_[SS_TIME_SIZE].lblVal,   L"%.0fpx",  cfg_.timeFontSize);
    setTxt(styleSliders_[SS_COVER_SIZE].lblVal,  L"%.0f%%",  cfg_.coverArtScalePct);
    setTxt(styleSliders_[SS_BAR_THICK].lblVal,      L"%.1fpx",  cfg_.progressBarThick);
    setTxt(styleSliders_[SS_TITLES_GLOW].lblVal,    L"%.0f%%",  cfg_.titlesGlowStrength * 100.0f);
    setTxt(styleSliders_[SS_PLAYHEAD_RING].lblVal,  L"%.0f%%",  cfg_.playheadRingStrength * 100.0f);
    setTxt(styleSliders_[SS_PLAYHEAD_TRAIL].lblVal, L"%.0f%%",  cfg_.playheadTrailStrength * 100.0f);
}

void AppWindow::paintBackgroundAndCards(HDC hdc, int W, int H) {
    if (W <= 0 || H <= 0) return;

    HDC memDc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, W, H);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    RECT full{0, 0, W, H};
    FillRect(memDc, &full, brCanvas_);

    ui::drawRoundedCard(memDc, rcCardPreview_, 10.0f, ui::kColCard, ui::kColCardBorder);
    ui::drawRoundedCard(memDc, rcCardExport_,  10.0f, ui::kColCard, ui::kColCardBorder);
    ui::drawRoundedCard(memDc, rcCardRight_,   10.0f, ui::kColCard, ui::kColCardBorder);

    // Draw clean modern rounded input pill boxes behind & around every currently visible EDIT box
    HWND focused = GetFocus();
    for (HWND h : framedEdits_) {
        if (!h || !IsWindowVisible(h)) continue;
        RECT er{};
        GetWindowRect(h, &er);
        MapWindowPoints(HWND_DESKTOP, hwnd_, reinterpret_cast<LPPOINT>(&er), 2);
        bool isMulti = (h == edtLyrics_);
        RECT box = isMulti
            ? RECT{er.left - 3, er.top - 3, er.right + 3, er.bottom + 3}
            : RECT{er.left - 3, er.top - 5, er.right + 3, er.bottom + 4};
        COLORREF fill = (h == edtDurationLocked_) ? ui::kColLocked : ui::kColInput;
        ui::drawInputBox(memDc, box, 6.0f, fill, h == focused);
    }

    BitBlt(hdc, 0, 0, W, H, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

void AppWindow::layoutControls(int W, int H) {
    if (W < 640 || H < 520) return;

    HDWP hdwp = BeginDeferWindowPos(160);
    auto place = [&](HWND h, int x, int y, int w, int hgt, UINT extraFlags = SWP_NOCOPYBITS) {
        if (!h) return;
        UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | extraFlags;
        if (hdwp) {
            hdwp = DeferWindowPos(hdwp, h, nullptr, x, y, w, hgt, flags);
        }
        if (!hdwp) {
            SetWindowPos(h, nullptr, x, y, w, hgt, flags);
        }
    };

    const int outer = 14;
    const int cardGap = 14;
    const int cp = 14; // inner card padding

    int leftCardW = std::clamp(static_cast<int>((W - outer * 2 - cardGap) * 0.56), 560, W - outer * 2 - cardGap - 460);
    int leftX = outer + cp;
    int leftW = leftCardW - cp * 2;

    int rightCardX = outer + leftCardW + cardGap;
    int rightCardW = W - rightCardX - outer;
    int rightX = rightCardX + cp;
    int rightW = rightCardW - cp * 2;

    // === Card 1: Preview Monitor + Audio Transport ===
    const int exportCardH = 342;
    int maxPrevH = std::max(220, H - outer * 2 - cardGap - exportCardH - cp * 2 - 42);
    int prevW = leftW;
    int prevH = prevW * 9 / 16;
    if (prevH > maxPrevH) {
        prevH = maxPrevH;
        prevW = prevH * 16 / 9;
    }
    int prevX = leftX + (leftW - prevW) / 2;
    int prevY = outer + cp;
    place(hwndPreview_, prevX, prevY, prevW, prevH, 0);

    int trY = prevY + prevH + 10;
    const int playW = 36;
    const int timeW = 104;
    const int muteW = 30;
    const int volSlW = 86;
    const int volLblW = 36;
    int scrubW = std::max(100, leftW - playW - timeW - muteW - volSlW - volLblW - 30);

    int tx = leftX;
    place(btnPlayPause_,   tx, trY,     playW,   28); tx += playW + 8;
    place(sliderTime_,     tx, trY + 2, scrubW,  24); tx += scrubW + 6;
    place(lblPreviewTime_, tx, trY + 6, timeW,   18); tx += timeW + 8;
    place(btnMute_,        tx, trY,     muteW,   28); tx += muteW + 4;
    place(sliderVolume_,   tx, trY + 2, volSlW,  24); tx += volSlW + 4;
    place(lblVolumeVal_,   tx, trY + 6, volLblW, 18);

    rcCardPreview_ = { outer, outer, outer + leftCardW, trY + 28 + cp };

    // === Card 2: Basic Export Controls ===
    int expTop = rcCardPreview_.bottom + cardGap;
    rcCardExport_ = { outer, expTop, outer + leftCardW, H - outer };

    int y = expTop + cp;
    int tmplW = static_cast<int>((leftW - 10) * 0.62);
    int contW = leftW - 10 - tmplW;
    place(lblTemplate_,  leftX,             y, tmplW, 18);
    place(lblContainer_, leftX + tmplW + 10,y, contW, 18);
    y += 20;
    place(cmbTemplate_,  leftX,             y, tmplW, 240);
    place(cmbContainer_, leftX + tmplW + 10,y, contW, 240);
    y += 36;

    int col3W = (leftW - 20) / 3;
    place(lblPreset_,    leftX,                   y, col3W, 18);
    place(lblLyricsPos_, leftX + col3W + 10,      y, col3W, 18);
    place(lblRes_,       leftX + (col3W + 10) * 2,y, col3W, 18);
    y += 20;
    place(cmbPreset_,    leftX,                   y, col3W - 44, 240);
    place(btnPickColor_, leftX + col3W - 40,      y, 40, 26);
    place(cmbLyricsPos_, leftX + col3W + 10,      y, col3W, 240);
    place(cmbRes_,       leftX + (col3W + 10) * 2,y, col3W, 240);
    y += 36;

    place(lblFps_,     leftX,                   y, col3W, 18);
    place(lblEncoder_, leftX + col3W + 10,      y, col3W, 18);
    place(lblBitrate_, leftX + (col3W + 10) * 2,y, col3W, 18);
    y += 20;
    place(edtFps_,     leftX + 3,                    y + 5, col3W - 6, 17);
    place(cmbEncoder_, leftX + col3W + 10,           y,     col3W,     220);
    place(edtBitrate_, leftX + (col3W + 10) * 2 + 3, y + 5, col3W - 6, 17);
    y += 36;

    place(lblOutput_,       leftX, y, leftW, 18);
    y += 20;
    place(edtOutput_,       leftX + 3, y + 5, leftW - 96, 19);
    place(btnBrowseOutput_, leftX + leftW - 84, y, 84, 28);
    y += 38;

    int auxBtnW = 92;
    int expBtnW = leftW - auxBtnW * 2 - 16;
    place(btnExport_,     leftX,                          y, expBtnW, 38);
    place(btnOpenFolder_, leftX + expBtnW + 8,            y, auxBtnW, 38);
    place(btnPlayVideo_,  leftX + expBtnW + auxBtnW + 16, y, auxBtnW, 38);
    y += 46;

    place(progressBar_, leftX, y, leftW, 12);
    y += 18;
    place(lblStatus_,   leftX, y, leftW, 20);

    // === Card 3: Right Inspector Panel ===
    rcCardRight_ = { rightCardX, outer, rightCardX + rightCardW, H - outer };

    int presetY = outer + cp;
    place(lblUserPreset_,   rightX,                presetY + 5, 58, 18);
    place(cmbUserPreset_,   rightX + 60,           presetY,     rightW - 210, 260);
    place(btnSavePreset_,   rightX + rightW - 144, presetY,     86, 26);
    place(btnDeletePreset_, rightX + rightW - 54,  presetY,     54, 26);

    int tabY = presetY + 36;
    int tabW = (rightW - 12) / 3;
    place(btnTabMedia_,  rightX,                  tabY, tabW, 34);
    place(btnTabParams_, rightX + tabW + 6,       tabY, tabW, 34);
    place(btnTabStyle_,  rightX + (tabW + 6) * 2, tabY, rightW - (tabW + 6) * 2, 34);

    VisualTemplateId tmpl = cfg_.templateId;
    const TemplateUiManifest& manifest = getTemplateUiManifest(tmpl);

    // --- Tab 0 Layout ---
    int ry = tabY + 46;
    place(lblAudio_,       rightX, ry, rightW, 18);
    ry += 20;
    place(edtAudio_,       rightX + 3, ry + 5, rightW - 108, 19);
    place(btnBrowseAudio_, rightX + rightW - 96, ry, 96, 28);
    ry += 36;

    place(lblDuration_,       rightX, ry, rightW, 18);
    ry += 20;
    place(edtDurationLocked_, rightX + 3, ry + 5, rightW - 6, 19);
    ry += 36;

    place(lblTitle_, rightX, ry, rightW, 18);
    ry += 20;
    place(edtTitle_, rightX + 3, ry + 5, rightW - 6, 19);
    ry += 36;

    if (manifest.showAlbumField) {
        int halfRW = (rightW - 12) / 2;
        place(lblArtist_, rightX,               ry, halfRW, 18);
        place(lblAlbum_,  rightX + halfRW + 12, ry, rightW - halfRW - 12, 18);
        ry += 20;
        place(edtArtist_, rightX + 3,               ry + 5, halfRW - 6, 19);
        place(edtAlbum_,  rightX + halfRW + 15,     ry + 5, rightW - halfRW - 18, 19);
    } else {
        place(lblArtist_, rightX, ry, rightW, 18);
        ry += 20;
        place(edtArtist_, rightX + 3, ry + 5, rightW - 6, 19);
    }
    ry += 36;

    place(lblCover_,       rightX, ry, rightW, 18);
    ry += 20;
    place(edtCover_,       rightX + 3, ry + 5, rightW - 170, 19);
    place(btnBrowseCover_, rightX + rightW - 158, ry, 94, 28);
    place(btnClearCover_,  rightX + rightW - 58,  ry, 58, 28);
    ry += 36;

    place(lblBg_,       rightX, ry, rightW, 18);
    ry += 20;
    place(edtBg_,       rightX + 3, ry + 5, rightW - 234, 19);
    place(btnBrowseBg_, rightX + rightW - 222, ry, 94, 28);
    place(btnSyncBg_,   rightX + rightW - 122, ry, 58, 28);
    place(btnClearBg_,  rightX + rightW - 58,  ry, 58, 28);
    ry += 36;

    place(lblLyrics_, rightX, ry, rightW, 18);
    ry += 20;
    int lyricsH = std::max(84, (H - outer - cp) - ry - 40);
    place(edtLyrics_, rightX + 3, ry + 3, rightW - 6, lyricsH);
    ry += lyricsH + 12;
    place(btnImportLyrics_, rightX,       ry, 108, 28);
    place(btnClearLyrics_,  rightX + 116, ry, 88,  28);

    // --- Tab 1 Layout (Driven directly by per-template parameter manifest!) ---
    int py = tabY + 44;
    int sColW = (rightW - 18) / 2;
    int visSl = 0;
    for (SliderIdx sIdx : manifest.fxSliders) {
        int i = static_cast<int>(sIdx);
        int col = visSl % 2;
        int row = visSl / 2;
        int cx = rightX + col * (sColW + 18);
        int cy = py + row * 54;
        place(paramSliders_[i].lblName, cx,              cy,      sColW - 64, 18);
        place(paramSliders_[i].lblVal,  cx + sColW - 64, cy,      64,         18);
        place(paramSliders_[i].track,   cx,              cy + 20, sColW,      24);
        ++visSl;
    }

    int slRows = (visSl + 1) / 2;
    int beatBlurToggleY = py + slRows * 54 + 6;
    place(chkBeatBlur_, rightX, beatBlurToggleY, rightW, 26);

    int btnY = beatBlurToggleY + 36;
    int bHalf = (rightW - 10) / 2;
    place(btnApplyFft_,      rightX,            btnY, bHalf,          34);
    place(btnResetDefaults_, rightX + bHalf + 10,btnY, rightW - bHalf - 10, 34);

    // --- Tab 2 Layout (Separate Title/Artist & Lyrics Typography + manifest-driven style sliders & toggles!) ---
    int sy = tabY + 42;
    int fontW = static_cast<int>((rightW - 14) * 0.62);
    int weightW = rightW - 14 - fontW;
    place(lblFontFamily_, rightX,             sy, fontW,   18);
    place(lblFontWeight_, rightX + fontW + 14,sy, weightW, 18);
    sy += 20;
    place(cmbFontFamily_, rightX,             sy, fontW,   340);
    place(cmbFontWeight_, rightX + fontW + 14,sy, weightW, 200);
    sy += 34;

    place(lblLyricsFontFamily_, rightX,             sy, fontW,   18);
    place(lblLyricsFontWeight_, rightX + fontW + 14,sy, weightW, 18);
    sy += 20;
    place(cmbLyricsFontFamily_, rightX,             sy, fontW,   340);
    place(cmbLyricsFontWeight_, rightX + fontW + 14,sy, weightW, 200);
    sy += 34;

    int halfSW = (rightW - 14) / 2;
    int rightHalfW = rightW - halfSW - 14;
    place(lblTextColorMode_,     rightX,               sy, halfSW,     18);
    place(lblPlayheadColorMode_, rightX + halfSW + 14, sy, rightHalfW, 18);
    sy += 20;
    place(cmbTextColorMode_,     rightX,                        sy, halfSW - 48,     200);
    place(btnPickTextColor_,     rightX + halfSW - 44,          sy, 44,              26);
    place(cmbPlayheadColorMode_, rightX + halfSW + 14,          sy, rightHalfW - 48, 200);
    place(btnPickPlayheadColor_, rightX + rightW - 44,          sy, 44,              26);
    sy += 36;

    int visSt = 0;
    for (StyleSliderIdx sIdx : manifest.styleSliders) {
        int i = static_cast<int>(sIdx);
        if (!isStyleSliderApplicable(i, tmpl)) continue;
        int col = visSt % 2;
        int row = visSt / 2;
        int cx = rightX + col * (sColW + 18);
        int cy = sy + row * 50;
        place(styleSliders_[i].lblName, cx,              cy,      sColW - 64, 18);
        place(styleSliders_[i].lblVal,  cx + sColW - 64, cy,      64,         18);
        place(styleSliders_[i].track,   cx,              cy + 20, sColW,      24);
        ++visSt;
    }

    int stRows = (visSt + 1) / 2;
    int chkY = sy + stRows * 50 + 8;

    if (isLyricsTransitionApplicable(tmpl)) {
        place(chkLyricsTransition_,      rightX,                    chkY,     halfSW,          26);
        place(lblLyricsTransitionStyle_, rightX + halfSW + 14,      chkY + 4, 56,              18);
        place(cmbLyricsTransitionStyle_, rightX + halfSW + 14 + 58, chkY,     rightHalfW - 58, 160);
        chkY += 34;
    }

    int chkW = (rightW - 16) / 3;
    int visChk = 0;
    for (ToggleIdx tIdx : manifest.smallToggles) {
        HWND c = toggleHwndFromIndex(tIdx);
        if (!c) continue;
        int col = visChk % 3;
        int row = visChk / 3;
        place(c, rightX + col * (chkW + 8), chkY + row * 30, chkW, 26);
        ++visChk;
    }
    int chkRows = (visChk + 2) / 3;
    place(chkFilmNoise_, rightX, chkY + chkRows * 30 + 4, rightW, 26);

    if (hdwp) {
        EndDeferWindowPos(hdwp);
    }
}

LRESULT AppWindow::handleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd_, &ps);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            paintBackgroundAndCards(hdc, rc.right - rc.left, rc.bottom - rc.top);
            EndPaint(hwnd_, &ps);
            return 0;
        }
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                layoutControls(LOWORD(lp), HIWORD(lp));
                RedrawWindow(hwnd_, &rcCardRight_,  nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
                RedrawWindow(hwnd_, &rcCardExport_, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = 1200;
            mmi->ptMinTrackSize.y = 760;
            return 0;
        }
        case WM_MEASUREITEM: {
            auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            if (mis->CtlType == ODT_COMBOBOX) {
                mis->itemHeight = 24;
                return TRUE;
            }
            break;
        }
        case WM_TIMER:
            if (wp == TIMER_PREVIEW) renderPreviewFrame();
            return 0;
        case WM_DROPFILES: {
            HDROP hDrop = reinterpret_cast<HDROP>(wp);
            wchar_t filePath[MAX_PATH * 4] = {};
            if (DragQueryFileW(hDrop, 0, filePath, static_cast<UINT>(std::size(filePath))) > 0) {
                fs::path p(filePath);
                std::wstring ext = p.extension().wstring();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
                if (isImageExtension(ext)) {
                    POINT dropPt{};
                    DragQueryPoint(hDrop, &dropPt);
                    RECT rcCover{}, rcBtnCover{};
                    GetWindowRect(edtCover_, &rcCover);
                    GetWindowRect(btnBrowseCover_, &rcBtnCover);
                    MapWindowPoints(HWND_DESKTOP, hwnd_, reinterpret_cast<LPPOINT>(&rcCover), 2);
                    MapWindowPoints(HWND_DESKTOP, hwnd_, reinterpret_cast<LPPOINT>(&rcBtnCover), 2);
                    RECT coverZone{rcCover.left - 8, rcCover.top - 24, rcBtnCover.right + 70, rcCover.bottom + 8};

                    if (activeTab_ == 0 && PtInRect(&coverZone, dropPt)) {
                        meta_.coverPath = filePath;
                        SetWindowTextW(edtCover_, filePath);
                        if (previewRenderer_) {
                            previewRenderer_->setCoverImage(meta_.coverPath);
                            if (cfg_.preset == ColorPresetId::AutoCover) {
                                previewRenderer_->rebuildBackground(
                                    getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor), cfg_.bgBlurStrength);
                            }
                        }
                        updateStatusText(L"已更换封面图: " + p.filename().wstring());
                    } else {
                        meta_.backgroundPath = filePath;
                        SetWindowTextW(edtBg_, filePath);
                        if (previewRenderer_) {
                            ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
                            previewRenderer_->setBackgroundImage(meta_.backgroundPath, theme);
                        }
                        updateStatusText(L"已更换背景图: " + p.filename().wstring());
                    }
                } else if (isLyricsExtension(ext)) {
                    std::wstring lrc;
                    if (readTextFileAutoEncoding(filePath, lrc)) {
                        meta_.lyricsText = lrc;
                        updatingControls_ = true;
                        SetWindowTextW(edtLyrics_, lrc.c_str());
                        updatingControls_ = false;
                        lyrics_.parse(meta_.lyricsText, std::max(1.0, meta_.durationSec));
                        updateStatusText(L"已导入歌词文件: " + p.filename().wstring());
                    }
                } else {
                    loadAudioFile(filePath);
                }
            }
            DragFinish(hDrop);
            return 0;
        }
        case WM_HSCROLL: {
            HWND hScroll = reinterpret_cast<HWND>(lp);
            if (hScroll == sliderTime_ && meta_.durationSec > 0.05) {
                LRESULT pos = SendMessageW(sliderTime_, TBM_GETPOS, 0, 0);
                previewTimeSec_ = (static_cast<double>(pos) / 1000.0) * meta_.durationSec;
                audioPlayer_.seek(previewTimeSec_);
                lastTickMs_ = GetTickCount64();
            } else if (hScroll == sliderVolume_ && !updatingControls_) {
                int v = std::clamp(static_cast<int>(SendMessageW(sliderVolume_, TBM_GETPOS, 0, 0)), 0, 100);
                cfg_.previewVolume = v / 100.0f;
                if (v > 0 && cfg_.previewMuted) {
                    cfg_.previewMuted = false;
                    audioPlayer_.setMuted(false);
                }
                audioPlayer_.setVolume(cfg_.previewVolume);
                wchar_t vbuf[16];
                swprintf(vbuf, 16, L"%d%%", v);
                SetWindowTextW(lblVolumeVal_, vbuf);
                InvalidateRect(btnMute_, nullptr, FALSE);
                autoSaveSettings();
            } else if (!updatingControls_) {
                bool handled = false;
                for (int i = 0; i < kNumSliders; ++i) {
                    if (hScroll == paramSliders_[i].track) {
                        pullParamControlsToConfig();
                        if (i == SL_BG_BLUR && previewRenderer_) {
                            ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
                            previewRenderer_->rebuildBackground(theme, cfg_.bgBlurStrength);
                        }
                        autoSaveSettings();
                        handled = true;
                        break;
                    }
                }
                if (!handled) {
                    for (int i = 0; i < kNumStyleSliders; ++i) {
                        if (hScroll == styleSliders_[i].track) {
                            pullParamControlsToConfig();
                            autoSaveSettings();
                            break;
                        }
                    }
                }
            }
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);
            if (code == BN_CLICKED) {
                switch (id) {
                    case ID_BTN_TAB_MEDIA: switchRightTab(0); break;
                    case ID_BTN_TAB_PARAMS: switchRightTab(1); break;
                    case ID_BTN_TAB_STYLE: switchRightTab(2); break;
                    case ID_BTN_BROWSE_AUDIO: onSelectAudioFile(); break;
                    case ID_BTN_BROWSE_COVER: onSelectCoverFile(); break;
                    case ID_BTN_CLEAR_COVER: onClearCoverFile(); break;
                    case ID_BTN_BROWSE_BG: onSelectBackgroundFile(); break;
                    case ID_BTN_SYNC_BG: onSyncBackgroundToCover(); break;
                    case ID_BTN_CLEAR_BG: onClearBackgroundFile(); break;
                    case ID_BTN_IMPORT_LYRICS: onImportLyricsFile(); break;
                    case ID_BTN_CLEAR_LYRICS: onClearLyrics(); break;
                    case ID_BTN_BROWSE_OUTPUT: onSelectOutputFile(); break;
                    case ID_BTN_PICK_COLOR: onPickCustomColor(); break;
                    case ID_BTN_PICK_TEXT_COLOR: onPickTextColor(); break;
                    case ID_BTN_PICK_PLAYHEAD_COLOR: onPickPlayheadColor(); break;
                    case ID_BTN_EXPORT: onStartOrCancelExport(); break;
                    case ID_BTN_OPEN_FOLDER: onOpenOutputFolder(); break;
                    case ID_BTN_PLAY_VIDEO: onPlayOutputVideo(); break;
                    case ID_BTN_PLAY_PAUSE: onTogglePreviewPlay(); break;
                    case ID_BTN_MUTE: onTogglePreviewMute(); break;
                    case ID_BTN_APPLY_FFT: triggerAsyncAudioAnalysis(); break;
                    case ID_BTN_RESET_DEFAULTS: onResetTemplateDefaults(); break;
                    case ID_BTN_SAVE_PRESET: onSaveUserPreset(); break;
                    case ID_BTN_DELETE_PRESET: onDeleteUserPreset(); break;
                    case ID_CHK_SHOW_COVER:    cfg_.showCoverArt = !cfg_.showCoverArt; InvalidateRect(chkShowCover_, nullptr, FALSE); autoSaveSettings(); break;
                    case ID_CHK_SHOW_TITLES:   cfg_.showTitles = !cfg_.showTitles; InvalidateRect(chkShowTitles_, nullptr, FALSE); autoSaveSettings(); break;
                    case ID_CHK_SHOW_PROGRESS: cfg_.showProgressBar = !cfg_.showProgressBar; InvalidateRect(chkShowProgress_, nullptr, FALSE); autoSaveSettings(); break;
                    case ID_CHK_SHOW_TIME:     cfg_.showTime = !cfg_.showTime; InvalidateRect(chkShowTime_, nullptr, FALSE); autoSaveSettings(); break;
                    case ID_CHK_SHOW_RAYS:     cfg_.showRadialRays = !cfg_.showRadialRays; InvalidateRect(chkShowRays_, nullptr, FALSE); autoSaveSettings(); break;
                    case ID_CHK_BASE_RING:     cfg_.showBaseRingThroughSpikes = !cfg_.showBaseRingThroughSpikes; InvalidateRect(chkBaseRing_, nullptr, FALSE); autoSaveSettings(); break;
                    case ID_CHK_FILM_NOISE:    cfg_.enableFilmNoise = !cfg_.enableFilmNoise; InvalidateRect(chkFilmNoise_, nullptr, FALSE); autoSaveSettings(); break;
                    case ID_CHK_BEAT_BLUR:
                        cfg_.beatBlurEnabled = !cfg_.beatBlurEnabled;
                        EnableWindow(paramSliders_[SL_BEAT_BLUR].track, !isExporting_.load() && cfg_.beatBlurEnabled);
                        InvalidateRect(chkBeatBlur_, nullptr, FALSE);
                        InvalidateRect(paramSliders_[SL_BEAT_BLUR].track, nullptr, FALSE);
                        InvalidateRect(paramSliders_[SL_BEAT_BLUR].lblVal, nullptr, FALSE);
                        autoSaveSettings();
                        break;
                    case ID_CHK_LYRICS_TRANSITION:
                        cfg_.lyricsTransitionEnabled = !cfg_.lyricsTransitionEnabled;
                        EnableWindow(cmbLyricsTransitionStyle_, !isExporting_.load() && cfg_.lyricsTransitionEnabled);
                        InvalidateRect(chkLyricsTransition_, nullptr, FALSE);
                        InvalidateRect(cmbLyricsTransitionStyle_, nullptr, FALSE);
                        InvalidateRect(lblLyricsTransitionStyle_, nullptr, FALSE);
                        autoSaveSettings();
                        break;
                }
            } else if ((code == EN_SETFOCUS || code == EN_KILLFOCUS) && !updatingControls_) {
                if (code == EN_KILLFOCUS) {
                    if (id == ID_EDT_FPS) {
                        int prevFps = lastAnalyzedFps_;
                        parseFpsEdit(true);
                        autoSaveSettings();
                        if (cfg_.fps != prevFps && !meta_.audioPath.empty()) {
                            triggerAsyncAudioAnalysis();
                        }
                    } else if (id == ID_EDT_BITRATE) {
                        parseBitrateEdit(true);
                        autoSaveSettings();
                    }
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (code == EN_CHANGE && !updatingControls_) {
                if (id == ID_EDT_TITLE || id == ID_EDT_ARTIST || id == ID_EDT_ALBUM || id == ID_EDT_LYRICS) {
                    onMetadataEdited();
                } else if (id == ID_EDT_FPS) {
                    if (parseFpsEdit(false)) autoSaveSettings();
                } else if (id == ID_EDT_BITRATE) {
                    if (parseBitrateEdit(false)) autoSaveSettings();
                } else if (id == ID_EDT_OUTPUT) {
                    cfg_.outputPath = getWindowTextStr(edtOutput_);
                }
            } else if ((code == CBN_DROPDOWN || code == CBN_CLOSEUP) && lp) {
                InvalidateRect(reinterpret_cast<HWND>(lp), nullptr, FALSE);
            } else if (code == CBN_SELCHANGE && !updatingControls_) {
                if (id == ID_CMB_USER_PRESET) {
                    onLoadSelectedUserPreset();
                } else {
                    onSettingsChanged(id == ID_CMB_TEMPLATE, id == ID_CMB_CONTAINER, false);
                    if (id == ID_CMB_LYRICS_POS) {
                        relayoutCurrentClient();
                    }
                    if (id == ID_CMB_PRESET) {
                        InvalidateRect(btnPickColor_, nullptr, FALSE);
                        InvalidateRect(btnPickTextColor_, nullptr, FALSE);
                        InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
                    }
                    if (id == ID_CMB_TEXT_COLOR_MODE) InvalidateRect(btnPickTextColor_, nullptr, FALSE);
                    if (id == ID_CMB_PLAYHEAD_COLOR_MODE) InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
                }
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            HWND ctl = reinterpret_cast<HWND>(lp);
            SetBkMode(hdc, TRANSPARENT);
            if (ctl == edtDurationLocked_) {
                SetTextColor(hdc, ui::kColAccentHi);
                SetBkColor(hdc, ui::kColLocked);
                return reinterpret_cast<LRESULT>(brLocked_);
            }
            if (ctl == edtAudio_ || ctl == edtCover_ || ctl == edtBg_ ||
                ctl == edtFps_ || ctl == edtBitrate_ || ctl == edtOutput_) {
                SetTextColor(hdc, ui::kColSubText);
                SetBkColor(hdc, ui::kColInput);
                return reinterpret_cast<LRESULT>(brEdit_);
            }
            if (ctl == lblPreviewTime_ || ctl == lblVolumeVal_ || ctl == lblStatus_) {
                SetTextColor(hdc, ui::kColText);
                SetBkColor(hdc, ui::kColCard);
                return reinterpret_cast<LRESULT>(brCard_);
            }
            for (int i = 0; i < kNumSliders; ++i) {
                if (ctl == paramSliders_[i].lblVal) {
                    bool muted = (i == SL_BEAT_BLUR && !cfg_.beatBlurEnabled);
                    SetTextColor(hdc, muted ? ui::kColMuted : ui::kColAccentHi);
                    SetBkColor(hdc, ui::kColCard);
                    return reinterpret_cast<LRESULT>(brCard_);
                }
            }
            for (int i = 0; i < kNumStyleSliders; ++i) {
                if (ctl == styleSliders_[i].lblVal) {
                    SetTextColor(hdc, ui::kColAccentHi);
                    SetBkColor(hdc, ui::kColCard);
                    return reinterpret_cast<LRESULT>(brCard_);
                }
            }
            if (ctl == lblLyricsTransitionStyle_ && !cfg_.lyricsTransitionEnabled) {
                SetTextColor(hdc, ui::kColMuted);
                SetBkColor(hdc, ui::kColCard);
                return reinterpret_cast<LRESULT>(brCard_);
            }
            SetTextColor(hdc, ui::kColSubText);
            SetBkColor(hdc, ui::kColCard);
            return reinterpret_cast<LRESULT>(brCard_);
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, ui::kColText);
            SetBkColor(hdc, ui::kColInput);
            return reinterpret_cast<LRESULT>(brEdit_);
        }
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, ui::kColText);
            SetBkColor(hdc, RGB(22, 28, 39));
            return reinterpret_cast<LRESULT>(brListBg_);
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (dis->CtlType == ODT_COMBOBOX) {
                ui::drawModernComboItem(dis, fontNormal_);
                return TRUE;
            }
            switch (dis->CtlID) {
                case ID_BTN_EXPORT:
                    ui::drawModernButton(dis, isExporting_.load() ? ui::ButtonVariant::Danger : ui::ButtonVariant::Primary, false);
                    return TRUE;
                case ID_BTN_TAB_MEDIA:
                    ui::drawModernButton(dis, ui::ButtonVariant::Tab, activeTab_ == 0);
                    return TRUE;
                case ID_BTN_TAB_PARAMS:
                    ui::drawModernButton(dis, ui::ButtonVariant::Tab, activeTab_ == 1);
                    return TRUE;
                case ID_BTN_TAB_STYLE:
                    ui::drawModernButton(dis, ui::ButtonVariant::Tab, activeTab_ == 2);
                    return TRUE;
                case ID_BTN_PLAY_PAUSE:
                    ui::drawModernButton(dis, ui::ButtonVariant::IconPlayPause, isPlayingPreview_);
                    return TRUE;
                case ID_BTN_MUTE:
                    ui::drawModernButton(dis, ui::ButtonVariant::IconVolume, cfg_.previewMuted, 0, cfg_.previewVolume);
                    return TRUE;
                case ID_BTN_PICK_COLOR: {
                    Float3 acc = previewRenderer_ ? previewRenderer_->autoCoverAccent() : Float3{0.42f, 0.84f, 1.0f};
                    ColorPreset curTheme = getColorPreset(cfg_.preset, acc, cfg_.customColor);
                    ui::drawModernButton(dis, ui::ButtonVariant::ColorSwatch, false, float3ToColorRef(curTheme.spectrumColor));
                    return TRUE;
                }
                case ID_BTN_PICK_TEXT_COLOR: {
                    Float3 tc = cfg_.customTextColor;
                    if (cfg_.textColorMode == 1) tc = {1.0f, 1.0f, 1.0f};
                    else if (cfg_.textColorMode == 0) {
                        Float3 acc = previewRenderer_ ? previewRenderer_->autoCoverAccent() : Float3{0.42f, 0.84f, 1.0f};
                        tc = getColorPreset(cfg_.preset, acc, cfg_.customColor).titlesColor;
                    }
                    ui::drawModernButton(dis, ui::ButtonVariant::ColorSwatch, false, float3ToColorRef(tc));
                    return TRUE;
                }
                case ID_BTN_PICK_PLAYHEAD_COLOR: {
                    Float3 pc = cfg_.customPlayheadColor;
                    if (cfg_.playheadColorMode == 1) pc = {1.0f, 1.0f, 1.0f};
                    else if (cfg_.playheadColorMode == 0) {
                        Float3 acc = previewRenderer_ ? previewRenderer_->autoCoverAccent() : Float3{0.42f, 0.84f, 1.0f};
                        ColorPreset curTheme = getColorPreset(cfg_.preset, acc, cfg_.customColor);
                        pc = {
                            curTheme.progressColor.r * 0.55f + curTheme.spectrumColor.r * 0.45f,
                            curTheme.progressColor.g * 0.55f + curTheme.spectrumColor.g * 0.45f,
                            curTheme.progressColor.b * 0.55f + curTheme.spectrumColor.b * 0.45f
                        };
                    }
                    ui::drawModernButton(dis, ui::ButtonVariant::ColorSwatch, false, float3ToColorRef(pc));
                    return TRUE;
                }
                case ID_BTN_DELETE_PRESET:
                case ID_BTN_CLEAR_COVER:
                case ID_BTN_CLEAR_BG:
                case ID_BTN_CLEAR_LYRICS:
                    ui::drawModernButton(dis, ui::ButtonVariant::Subtle, false);
                    return TRUE;
                case ID_CHK_SHOW_COVER:    ui::drawModernToggle(dis, cfg_.showCoverArt, fontSmall_); return TRUE;
                case ID_CHK_SHOW_TITLES:   ui::drawModernToggle(dis, cfg_.showTitles, fontSmall_); return TRUE;
                case ID_CHK_SHOW_PROGRESS: ui::drawModernToggle(dis, cfg_.showProgressBar, fontSmall_); return TRUE;
                case ID_CHK_SHOW_TIME:     ui::drawModernToggle(dis, cfg_.showTime, fontSmall_); return TRUE;
                case ID_CHK_SHOW_RAYS:     ui::drawModernToggle(dis, cfg_.showRadialRays, fontSmall_); return TRUE;
                case ID_CHK_BASE_RING:     ui::drawModernToggle(dis, cfg_.showBaseRingThroughSpikes, fontSmall_); return TRUE;
                case ID_CHK_FILM_NOISE:    ui::drawModernToggle(dis, cfg_.enableFilmNoise, fontSmall_); return TRUE;
                case ID_CHK_BEAT_BLUR:         ui::drawModernToggle(dis, cfg_.beatBlurEnabled, fontSmall_); return TRUE;
                case ID_CHK_LYRICS_TRANSITION: ui::drawModernToggle(dis, cfg_.lyricsTransitionEnabled, fontSmall_); return TRUE;
                default:
                    if (dis->CtlType == ODT_BUTTON) {
                        ui::drawModernButton(dis, ui::ButtonVariant::Secondary, false);
                        return TRUE;
                    }
                    break;
            }
            break;
        }
        case WM_APP_ANALYSIS_DONE: {
            bool ok = (wp != 0);
            if (ok) {
                updateStatusText(L"频谱分析完成 · 实时音画同步预览中");
            } else {
                updateStatusText(L"音频频谱分析失败，请检查文件格式");
            }
            return 0;
        }
        case WM_APP_AUDIO_DECODED: {
            if (wp != 0) {
                std::vector<int16_t> pcm;
                double dur = 0.0;
                {
                    std::lock_guard<std::mutex> lk(decodedPcmMutex_);
                    pcm = std::move(pendingPcm_);
                    dur = pendingPcmDur_;
                }
                if (!pcm.empty()) {
                    audioPlayer_.setVolume(cfg_.previewVolume);
                    audioPlayer_.setMuted(cfg_.previewMuted);
                    audioPlayer_.setPcmData(std::move(pcm), dur);
                    audioPlayer_.seek(previewTimeSec_);
                    if (isPlayingPreview_ && !isExporting_.load()) {
                        audioPlayer_.play();
                    }
                }
            }
            return 0;
        }
        case WM_APP_EXPORT_PROGRESS: {
            ExportProgress p;
            {
                std::lock_guard<std::mutex> lk(progressMutex_);
                p = latestProgress_;
            }
            int barVal = static_cast<int>(std::clamp(p.progress01 * 1000.0, 0.0, 1000.0));
            SendMessageW(progressBar_, PBM_SETPOS, barVal, 0);
            wchar_t buf[256];
            if (p.totalFrames > 0 && p.currentFps > 0.1) {
                swprintf(buf, 256, L"%ls  %d/%d 帧 (%.1f%%) · %.1f FPS · 剩余 %.1fs",
                         p.stage.c_str(), p.currentFrame, p.totalFrames, p.progress01 * 100.0,
                         p.currentFps, p.etaSec);
            } else {
                swprintf(buf, 256, L"%ls  (%.0f%%)", p.stage.c_str(), p.progress01 * 100.0);
            }
            updateStatusText(buf);
            return 0;
        }
        case WM_APP_EXPORT_DONE: {
            if (exportThread_.joinable()) exportThread_.join();
            ExportResult r;
            {
                std::lock_guard<std::mutex> lk(progressMutex_);
                r = latestResult_;
            }
            isExporting_.store(false);
            setControlsEnabledForExport(false);

            if (r.cancelled) {
                SendMessageW(progressBar_, PBM_SETPOS, 0, 0);
                updateStatusText(L"已取消导出");
            } else if (r.success) {
                lastExportedFile_ = r.outputPath;
                EnableWindow(btnOpenFolder_, TRUE);
                EnableWindow(btnPlayVideo_, TRUE);
                SendMessageW(progressBar_, PBM_SETPOS, 1000, 0);
                wchar_t buf[300];
                swprintf(buf, 300, L"生成成功 · 耗时 %.2fs · 均速 %.1f FPS (%.2fx) · %ls",
                         r.elapsedSec, r.averageFps, r.realtimeSpeedup, r.encoderUsed.c_str());
                updateStatusText(buf);
            } else {
                SendMessageW(progressBar_, PBM_SETPOS, 0, 0);
                updateStatusText(L"生成失败: " + r.errorMessage);
                MessageBoxW(hwnd_, r.errorMessage.c_str(), L"导出失败", MB_ICONERROR);
            }
            return 0;
        }
        case WM_CLOSE: {
            if (isExporting_.load()) {
                int r = MessageBoxW(hwnd_, L"正在导出视频，确定要中止并退出吗？", L"确认退出", MB_YESNO | MB_ICONWARNING);
                if (r != IDYES) return 0;
                cancelExport_.store(true);
            }
            autoSaveSettings();
            audioPlayer_.clear();
            KillTimer(hwnd_, TIMER_PREVIEW);
            DestroyWindow(hwnd_);
            return 0;
        }
        case WM_DESTROY: {
            previewRenderer_.reset();
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void AppWindow::triggerAsyncAudioAnalysis() {
    if (meta_.audioPath.empty() || isExporting_.load()) return;
    if (analysisThread_.joinable()) analysisThread_.join();
    {
        std::lock_guard<std::mutex> lk(analysisMutex_);
        analysisReady_ = false;
    }

    uint64_t gen = ++analysisGen_;
    std::wstring audioCopy = meta_.audioPath;
    double durCopy = meta_.durationSec;
    AudioAnalyzeOptions opts;
    lastAnalyzedFps_ = std::clamp(cfg_.fps, 1, 240);
    opts.fps = lastAnalyzedFps_;
    opts.numBins = cfg_.barCount;
    opts.startFreqHz = cfg_.startFreqHz;
    opts.endFreqHz = cfg_.endFreqHz;
    opts.smoothing = cfg_.smoothing;
    opts.logScale = (cfg_.templateId == VisualTemplateId::CoverLyricsBars ||
                     cfg_.templateId == VisualTemplateId::CircularPureBars);

    updateStatusText(L"正在分析音频频谱...");
    analysisThread_ = std::thread([this, gen, audioCopy, durCopy, opts]() {
        AudioAnalysis temp;
        std::wstring aErr;
        bool ok = analyzeAudioForVideo(audioCopy, durCopy, opts, temp, aErr, nullptr);
        if (ok && gen == analysisGen_.load()) {
            std::lock_guard<std::mutex> lk(analysisMutex_);
            analysis_ = std::move(temp);
            analysisReady_ = true;
        }
        if (gen == analysisGen_.load()) {
            PostMessageW(hwnd_, WM_APP_ANALYSIS_DONE, ok ? 1 : 0, 0);
        }
    });
}

void AppWindow::triggerAsyncAudioDecode() {
    if (meta_.audioPath.empty()) return;
    audioPlayer_.clear();
    if (audioDecodeThread_.joinable()) audioDecodeThread_.join();

    uint64_t gen = ++audioDecodeGen_;
    std::wstring audioCopy = meta_.audioPath;
    double durCopy = meta_.durationSec;
    audioDecodeThread_ = std::thread([this, gen, audioCopy, durCopy]() {
        std::vector<int16_t> pcm;
        std::wstring err;
        bool ok = AudioPlayer::decodeStereoPcm(audioCopy, pcm, err);
        if (ok && gen == audioDecodeGen_.load()) {
            std::lock_guard<std::mutex> lk(decodedPcmMutex_);
            pendingPcm_ = std::move(pcm);
            pendingPcmDur_ = durCopy;
        }
        if (gen == audioDecodeGen_.load()) {
            PostMessageW(hwnd_, WM_APP_AUDIO_DECODED, ok ? 1 : 0, 0);
        }
    });
}

void AppWindow::onSelectAudioFile() {
    std::wstring path;
    if (openFileDialog(hwnd_, L"选择音乐文件",
                       L"音频文件 (*.flac;*.mp3;*.wav;*.m4a;*.ogg;*.opus;*.aac;*.wma)\0*.flac;*.mp3;*.wav;*.m4a;*.ogg;*.opus;*.aac;*.wma\0所有文件 (*.*)\0*.*\0",
                       path)) {
        loadAudioFile(path);
    }
}

void AppWindow::loadAudioFile(const std::wstring& path) {
    if (isExporting_.load()) return;

    updateStatusText(L"正在读取音频标签与封面...");
    TrackMetadata loaded;
    std::wstring err;
    if (!loadTrackMetadata(path, loaded, err)) {
        MessageBoxW(hwnd_, err.c_str(), L"读取音频失败", MB_ICONERROR);
        updateStatusText(L"读取音频失败: " + err);
        return;
    }

    cleanupTempCover(meta_);
    meta_ = std::move(loaded);
    previewTimeSec_ = 0.0;

    std::wstring durText = formatTimeDetailed(meta_.durationSec);
    if (!meta_.audioCodecName.empty()) {
        std::wstring upper = meta_.audioCodecName;
        std::transform(upper.begin(), upper.end(), upper.begin(), ::towupper);
        durText += L"  |  " + upper + L" " + std::to_wstring(meta_.sampleRate / 1000) + L"kHz";
    }
    durText += L"  · 已锁定";

    updatingControls_ = true;
    SetWindowTextW(edtAudio_, meta_.audioPath.c_str());
    SetWindowTextW(edtDurationLocked_, durText.c_str());
    SetWindowTextW(edtTitle_, meta_.title.c_str());
    SetWindowTextW(edtArtist_, meta_.artist.c_str());
    SetWindowTextW(edtAlbum_, meta_.album.c_str());
    SetWindowTextW(edtCover_, meta_.coverPath.empty() ? L"未检测到嵌入封面" : meta_.coverPath.c_str());
    SetWindowTextW(edtBg_, meta_.backgroundPath.empty() ? L"未指定（使用暗色渐变背景）" : meta_.backgroundPath.c_str());
    SetWindowTextW(edtLyrics_, meta_.lyricsText.c_str());
    updatingControls_ = false;

    applyDefaultOutputPath();
    lyrics_.parse(meta_.lyricsText, meta_.durationSec);

    if (previewRenderer_) {
        previewRenderer_->setCoverImage(meta_.coverPath);
        ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
        previewRenderer_->setBackgroundImage(meta_.backgroundPath, theme);
        InvalidateRect(btnPickColor_, nullptr, FALSE);
        InvalidateRect(btnPickTextColor_, nullptr, FALSE);
        InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
    }

    triggerAsyncAudioAnalysis();
    triggerAsyncAudioDecode();
}

void AppWindow::applyDefaultOutputPath() {
    fs::path outDir(getDefaultOutputsDirectory());
    if (meta_.audioPath.empty()) {
        cfg_.outputPath.clear();
        updatingControls_ = true;
        SetWindowTextW(edtOutput_, (outDir.wstring() + L"\\").c_str());
        updatingControls_ = false;
        return;
    }
    fs::path p(meta_.audioPath);
    std::wstring ext = (cfg_.container == OutputContainer::MkvLossless) ? L"_MV.mkv" : L"_MV.mp4";
    fs::path out = outDir / (p.stem().wstring() + ext);
    cfg_.outputPath = out.wstring();
    updatingControls_ = true;
    SetWindowTextW(edtOutput_, cfg_.outputPath.c_str());
    updatingControls_ = false;
}

void AppWindow::onSelectCoverFile() {
    std::wstring path;
    if (openFileDialog(hwnd_, L"选择封面图片",
                       L"图片文件 (*.png;*.jpg;*.jpeg;*.webp;*.bmp)\0*.png;*.jpg;*.jpeg;*.webp;*.bmp\0所有文件 (*.*)\0*.*\0",
                       path)) {
        meta_.coverPath = path;
        SetWindowTextW(edtCover_, path.c_str());
        if (previewRenderer_) {
            previewRenderer_->setCoverImage(meta_.coverPath);
            if (cfg_.preset == ColorPresetId::AutoCover) {
                previewRenderer_->rebuildBackground(
                    getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor), cfg_.bgBlurStrength);
                InvalidateRect(btnPickColor_, nullptr, FALSE);
                InvalidateRect(btnPickTextColor_, nullptr, FALSE);
                InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
            }
        }
    }
}

void AppWindow::onClearCoverFile() {
    meta_.coverPath.clear();
    SetWindowTextW(edtCover_, L"已清除封面");
    if (previewRenderer_) previewRenderer_->setCoverImage(L"");
}

void AppWindow::onSelectBackgroundFile() {
    std::wstring path;
    if (openFileDialog(hwnd_, L"选择背景图片",
                       L"图片文件 (*.png;*.jpg;*.jpeg;*.webp;*.bmp)\0*.png;*.jpg;*.jpeg;*.webp;*.bmp\0所有文件 (*.*)\0*.*\0",
                       path)) {
        meta_.backgroundPath = path;
        SetWindowTextW(edtBg_, path.c_str());
        if (previewRenderer_) {
            ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
            previewRenderer_->setBackgroundImage(meta_.backgroundPath, theme);
        }
    }
}

void AppWindow::onSyncBackgroundToCover() {
    meta_.backgroundPath = meta_.coverPath;
    SetWindowTextW(edtBg_, meta_.backgroundPath.empty() ? L"未指定（使用暗色渐变背景）" : meta_.backgroundPath.c_str());
    if (previewRenderer_) {
        ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
        previewRenderer_->setBackgroundImage(meta_.backgroundPath, theme);
    }
}

void AppWindow::onClearBackgroundFile() {
    meta_.backgroundPath.clear();
    SetWindowTextW(edtBg_, L"已清除背景图（使用暗色渐变背景）");
    if (previewRenderer_) {
        ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
        previewRenderer_->setBackgroundImage(L"", theme);
    }
}

void AppWindow::onImportLyricsFile() {
    std::wstring path;
    if (openFileDialog(hwnd_, L"选择歌词文件",
                       L"歌词文件 (*.lrc;*.txt)\0*.lrc;*.txt\0所有文件 (*.*)\0*.*\0",
                       path)) {
        std::wstring text;
        if (readTextFileAutoEncoding(path, text)) {
            meta_.lyricsText = text;
            updatingControls_ = true;
            SetWindowTextW(edtLyrics_, text.c_str());
            updatingControls_ = false;
            lyrics_.parse(meta_.lyricsText, std::max(1.0, meta_.durationSec));
        }
    }
}

void AppWindow::onClearLyrics() {
    meta_.lyricsText.clear();
    updatingControls_ = true;
    SetWindowTextW(edtLyrics_, L"");
    updatingControls_ = false;
    lyrics_.parse(L"", std::max(1.0, meta_.durationSec));
}

void AppWindow::onSelectOutputFile() {
    std::wstring out;
    bool isMkv = (cfg_.container == OutputContainer::MkvLossless);
    const wchar_t* filter = isMkv
        ? L"MKV 视频 (*.mkv)\0*.mkv\0MP4 视频 (*.mp4)\0*.mp4\0"
        : L"MP4 视频 (*.mp4)\0*.mp4\0MKV 视频 (*.mkv)\0*.mkv\0";
    std::wstring initial = isDirectoryLikePath(cfg_.outputPath)
        ? getDefaultOutputsDirectory()
        : cfg_.outputPath;
    if (saveFileDialog(hwnd_, L"选择输出视频路径", filter, isMkv ? L"mkv" : L"mp4", initial, out)) {
        cfg_.outputPath = out;
        updatingControls_ = true;
        SetWindowTextW(edtOutput_, out.c_str());
        std::wstring ext = fs::path(out).extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (ext == L".mkv") {
            cfg_.container = OutputContainer::MkvLossless;
            SendMessageW(cmbContainer_, CB_SETCURSEL, 0, 0);
        } else if (ext == L".mp4") {
            cfg_.container = OutputContainer::Mp4Compat;
            SendMessageW(cmbContainer_, CB_SETCURSEL, 1, 0);
        }
        updatingControls_ = false;
        autoSaveSettings();
    }
}

void AppWindow::onPickCustomColor() {
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = hwnd_;
    cc.lpCustColors = customColorsPalette_;
    cc.rgbResult = float3ToColorRef(cfg_.customColor);
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        cfg_.customColor.r = GetRValue(cc.rgbResult) / 255.0f;
        cfg_.customColor.g = GetGValue(cc.rgbResult) / 255.0f;
        cfg_.customColor.b = GetBValue(cc.rgbResult) / 255.0f;
        cfg_.preset = ColorPresetId::Custom;
        updatingControls_ = true;
        SendMessageW(cmbPreset_, CB_SETCURSEL, static_cast<int>(ColorPresetId::Custom), 0);
        updatingControls_ = false;
        InvalidateRect(btnPickColor_, nullptr, FALSE);
        InvalidateRect(btnPickTextColor_, nullptr, FALSE);
        InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
        if (previewRenderer_) {
            ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
            previewRenderer_->rebuildBackground(theme, cfg_.bgBlurStrength);
        }
        autoSaveSettings();
    }
}

void AppWindow::onPickTextColor() {
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = hwnd_;
    cc.lpCustColors = customColorsPalette_;
    cc.rgbResult = float3ToColorRef(cfg_.customTextColor);
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        cfg_.customTextColor.r = GetRValue(cc.rgbResult) / 255.0f;
        cfg_.customTextColor.g = GetGValue(cc.rgbResult) / 255.0f;
        cfg_.customTextColor.b = GetBValue(cc.rgbResult) / 255.0f;
        cfg_.textColorMode = 2;
        updatingControls_ = true;
        SendMessageW(cmbTextColorMode_, CB_SETCURSEL, 2, 0);
        updatingControls_ = false;
        InvalidateRect(btnPickTextColor_, nullptr, FALSE);
        autoSaveSettings();
    }
}

void AppWindow::onPickPlayheadColor() {
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = hwnd_;
    cc.lpCustColors = customColorsPalette_;
    cc.rgbResult = float3ToColorRef(cfg_.customPlayheadColor);
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        cfg_.customPlayheadColor.r = GetRValue(cc.rgbResult) / 255.0f;
        cfg_.customPlayheadColor.g = GetGValue(cc.rgbResult) / 255.0f;
        cfg_.customPlayheadColor.b = GetBValue(cc.rgbResult) / 255.0f;
        cfg_.playheadColorMode = 2;
        updatingControls_ = true;
        SendMessageW(cmbPlayheadColorMode_, CB_SETCURSEL, 2, 0);
        updatingControls_ = false;
        InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
        autoSaveSettings();
    }
}

void AppWindow::onResetTemplateDefaults() {
    VisualTemplateId curTmpl = cfg_.templateId;
    RenderConfig fresh;
    applyTemplateDefaults(fresh, curTmpl);
    if (curTmpl == VisualTemplateId::CoverLyricsBars ||
        curTmpl == VisualTemplateId::CircularPureBars) {
        fresh.preset = ColorPresetId::AutoCover;
    }
    copyTemplateParams(fresh, cfg_);

    updatingControls_ = true;
    SendMessageW(cmbUserPreset_, CB_SETCURSEL, 0, 0);
    EnableWindow(btnDeletePreset_, FALSE);
    updatingControls_ = false;

    pushBasicSettingsToUi();
    pushConfigToParamControls();
    relayoutCurrentClient();
    autoSaveSettings();
    if (previewRenderer_) {
        ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
        previewRenderer_->rebuildBackground(theme, cfg_.bgBlurStrength);
    }
    triggerAsyncAudioAnalysis();
    updateStatusText(L"已恢复当前模板默认参数（其余模板设置不受影响）");
}

void AppWindow::onTogglePreviewPlay() {
    isPlayingPreview_ = !isPlayingPreview_;
    InvalidateRect(btnPlayPause_, nullptr, FALSE);
    if (isPlayingPreview_) {
        audioPlayer_.seek(previewTimeSec_);
        audioPlayer_.play();
    } else {
        audioPlayer_.pause();
    }
    lastTickMs_ = GetTickCount64();
}

void AppWindow::onTogglePreviewMute() {
    cfg_.previewMuted = !cfg_.previewMuted;
    audioPlayer_.setMuted(cfg_.previewMuted);
    InvalidateRect(btnMute_, nullptr, FALSE);
    autoSaveSettings();
}

void AppWindow::onMetadataEdited() {
    meta_.title = getWindowTextStr(edtTitle_);
    meta_.artist = getWindowTextStr(edtArtist_);
    meta_.album = getWindowTextStr(edtAlbum_);
    meta_.lyricsText = getWindowTextStr(edtLyrics_);
    lyrics_.parse(meta_.lyricsText, std::max(1.0, meta_.durationSec));
}

bool AppWindow::parseFpsEdit(bool normalizeUi) {
    std::wstring txt = getWindowTextStr(edtFps_);
    bool valid = false;
    int parsed = cfg_.fps;
    if (!txt.empty()) {
        wchar_t* endPtr = nullptr;
        long v = std::wcstol(txt.c_str(), &endPtr, 10);
        if (endPtr && endPtr != txt.c_str()) {
            while (*endPtr == L' ' || *endPtr == L'\t') ++endPtr;
            if (*endPtr == L'\0' && v >= 1 && v <= 240) {
                parsed = static_cast<int>(v);
                valid = true;
            } else if (*endPtr == L'\0' && normalizeUi && v > 0) {
                parsed = std::clamp(static_cast<int>(v), 1, 240);
                valid = true;
            }
        }
    }
    if (valid) {
        cfg_.fps = parsed;
    }
    if (normalizeUi) {
        cfg_.fps = std::clamp(cfg_.fps, 1, 240);
        updatingControls_ = true;
        SetWindowTextW(edtFps_, std::to_wstring(cfg_.fps).c_str());
        updatingControls_ = false;
    }
    return valid;
}

bool AppWindow::parseBitrateEdit(bool normalizeUi) {
    std::wstring txt = getWindowTextStr(edtBitrate_);
    bool valid = false;
    float parsed = cfg_.bitrateMbps;
    if (!txt.empty()) {
        wchar_t* endPtr = nullptr;
        float v = std::wcstof(txt.c_str(), &endPtr);
        if (endPtr && endPtr != txt.c_str() && std::isfinite(v)) {
            while (*endPtr == L' ' || *endPtr == L'\t') ++endPtr;
            if (*endPtr == L'\0' && v >= 1.0f && v <= 500.0f) {
                parsed = v;
                valid = true;
            } else if (*endPtr == L'\0' && normalizeUi && v > 0.0f) {
                parsed = std::clamp(v, 1.0f, 500.0f);
                valid = true;
            }
        }
    }
    if (valid) {
        cfg_.bitrateMbps = parsed;
    }
    if (normalizeUi) {
        cfg_.bitrateMbps = std::clamp(cfg_.bitrateMbps, 1.0f, 500.0f);
        updatingControls_ = true;
        SetWindowTextW(edtBitrate_, formatBitrateText(cfg_.bitrateMbps).c_str());
        updatingControls_ = false;
    }
    return valid;
}

void AppWindow::syncUiToConfig() {
    int tIdx = static_cast<int>(SendMessageW(cmbTemplate_, CB_GETCURSEL, 0, 0));
    cfg_.templateId = static_cast<VisualTemplateId>(std::clamp(tIdx, 0, 3));

    int cIdx = static_cast<int>(SendMessageW(cmbContainer_, CB_GETCURSEL, 0, 0));
    cfg_.container = (cIdx == 1) ? OutputContainer::Mp4Compat : OutputContainer::MkvLossless;

    int pIdx = static_cast<int>(SendMessageW(cmbPreset_, CB_GETCURSEL, 0, 0));
    cfg_.preset = static_cast<ColorPresetId>(std::clamp(pIdx, 0, 7));

    int lIdx = static_cast<int>(SendMessageW(cmbLyricsPos_, CB_GETCURSEL, 0, 0));
    int lCount = static_cast<int>(SendMessageW(cmbLyricsPos_, CB_GETCOUNT, 0, 0));
    if (lCount <= 2) {
        cfg_.lyricsPos = (lIdx == 1) ? LyricsPosition::Hidden : LyricsPosition::TopCenter;
    } else {
        cfg_.lyricsPos = static_cast<LyricsPosition>(std::clamp(lIdx, 0, 2));
    }

    int rIdx = static_cast<int>(SendMessageW(cmbRes_, CB_GETCURSEL, 0, 0));
    switch (rIdx) {
        case 1: cfg_.width = 1280; cfg_.height = 720; break;
        case 2: cfg_.width = 2560; cfg_.height = 1440; break;
        case 3: cfg_.width = 3840; cfg_.height = 2160; break;
        default: cfg_.width = 1920; cfg_.height = 1080; break;
    }

    parseFpsEdit(true);

    int eIdx = static_cast<int>(SendMessageW(cmbEncoder_, CB_GETCURSEL, 0, 0));
    cfg_.encoder = static_cast<EncoderPreference>(std::clamp(eIdx, 0, 5));

    parseBitrateEdit(true);

    pullParamControlsToConfig();
    std::wstring outTxt = getWindowTextStr(edtOutput_);
    cfg_.outputPath = isDirectoryLikePath(outTxt) ? L"" : outTxt;
}

void AppWindow::onSettingsChanged(bool templateChanged, bool formatChanged, bool fpsChanged) {
    if (templateChanged) {
        // 1. Save outgoing template's current advanced/typography/color settings into its own slot!
        int oldIdx = std::clamp(static_cast<int>(cfg_.templateId), 0, 3);
        pullParamControlsToConfig();
        copyTemplateParams(cfg_, autoSettings_.perTemplate[oldIdx]);

        // 2. Switch to newly selected template and restore THAT template's own saved profile!
        int newIdx = std::clamp(static_cast<int>(SendMessageW(cmbTemplate_, CB_GETCURSEL, 0, 0)), 0, 3);
        auto newTmpl = static_cast<VisualTemplateId>(newIdx);
        copyTemplateParams(autoSettings_.perTemplate[newIdx], cfg_);
        cfg_.templateId = newTmpl;

        updatingControls_ = true;
        SendMessageW(cmbUserPreset_, CB_SETCURSEL, 0, 0);
        EnableWindow(btnDeletePreset_, FALSE);
        updatingControls_ = false;

        pushBasicSettingsToUi();
        pushConfigToParamControls();
        relayoutCurrentClient();
        triggerAsyncAudioAnalysis();
    } else {
        syncUiToConfig();
        if (fpsChanged) {
            triggerAsyncAudioAnalysis();
        }
        if (formatChanged && !isDirectoryLikePath(cfg_.outputPath)) {
            fs::path p(cfg_.outputPath);
            p.replace_extension((cfg_.container == OutputContainer::MkvLossless) ? L".mkv" : L".mp4");
            cfg_.outputPath = p.wstring();
            updatingControls_ = true;
            SetWindowTextW(edtOutput_, cfg_.outputPath.c_str());
            updatingControls_ = false;
        }
    }
    if (previewRenderer_) {
        ColorPreset theme = getColorPreset(cfg_.preset, previewRenderer_->autoCoverAccent(), cfg_.customColor);
        previewRenderer_->rebuildBackground(theme, cfg_.bgBlurStrength);
    }
    InvalidateRect(btnPickColor_, nullptr, FALSE);
    InvalidateRect(btnPickTextColor_, nullptr, FALSE);
    InvalidateRect(btnPickPlayheadColor_, nullptr, FALSE);
    autoSaveSettings();
}

void AppWindow::setControlsEnabledForExport(bool exporting) {
    auto en = [&](HWND h) { if (h) EnableWindow(h, !exporting); };
    en(cmbUserPreset_); en(btnSavePreset_);
    if (btnDeletePreset_) {
        int curSel = static_cast<int>(SendMessageW(cmbUserPreset_, CB_GETCURSEL, 0, 0));
        EnableWindow(btnDeletePreset_, !exporting && curSel > 0);
    }
    en(btnBrowseAudio_); en(edtTitle_); en(edtArtist_); en(edtAlbum_);
    en(btnBrowseCover_); en(btnClearCover_); en(btnBrowseBg_); en(btnSyncBg_); en(btnClearBg_);
    en(edtLyrics_); en(btnImportLyrics_); en(btnClearLyrics_);
    en(cmbTemplate_); en(cmbContainer_); en(cmbPreset_); en(btnPickColor_);
    en(cmbLyricsPos_); en(cmbRes_); en(edtFps_); en(cmbEncoder_); en(edtBitrate_);
    en(edtOutput_); en(btnBrowseOutput_);
    en(btnApplyFft_); en(btnResetDefaults_); en(chkBeatBlur_);
    for (int i = 0; i < kNumSliders; ++i) {
        if (i == SL_BEAT_BLUR) {
            if (paramSliders_[i].track) EnableWindow(paramSliders_[i].track, !exporting && cfg_.beatBlurEnabled);
        } else {
            en(paramSliders_[i].track);
        }
    }
    en(cmbFontFamily_); en(cmbFontWeight_);
    en(cmbLyricsFontFamily_); en(cmbLyricsFontWeight_);
    en(cmbTextColorMode_); en(btnPickTextColor_);
    en(cmbPlayheadColorMode_); en(btnPickPlayheadColor_);
    for (int i = 0; i < kNumStyleSliders; ++i) en(styleSliders_[i].track);
    en(chkLyricsTransition_);
    if (cmbLyricsTransitionStyle_) EnableWindow(cmbLyricsTransitionStyle_, !exporting && cfg_.lyricsTransitionEnabled);
    en(chkShowCover_); en(chkShowTitles_); en(chkShowProgress_);
    en(chkShowTime_); en(chkShowRays_); en(chkBaseRing_); en(chkFilmNoise_);

    SetWindowTextW(btnExport_, exporting ? L"中止生成" : L"一键生成动效视频");
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void AppWindow::onStartOrCancelExport() {
    if (isExporting_.load()) {
        cancelExport_.store(true);
        updateStatusText(L"正在中止导出...");
        return;
    }

    if (meta_.audioPath.empty()) {
        MessageBoxW(hwnd_, L"请先选择或拖入一个音乐文件！", L"提示", MB_ICONINFORMATION);
        return;
    }

    onMetadataEdited();
    syncUiToConfig();
    autoSaveSettings();
    if (isDirectoryLikePath(cfg_.outputPath)) {
        applyDefaultOutputPath();
    }

    // Pause live preview audio cleanly while exporting
    audioPlayer_.pause();
    isPlayingPreview_ = false;
    InvalidateRect(btnPlayPause_, nullptr, FALSE);

    if (analysisThread_.joinable()) analysisThread_.join();

    isExporting_.store(true);
    cancelExport_.store(false);
    setControlsEnabledForExport(true);
    SendMessageW(progressBar_, PBM_SETPOS, 0, 0);

    TrackMetadata metaCopy = meta_;
    RenderConfig cfgCopy = cfg_;

    exportThread_ = std::thread([this, metaCopy, cfgCopy]() {
        const AudioAnalysis* cachedPtr = nullptr;
        AudioAnalysis cachedCopy;
        {
            std::lock_guard<std::mutex> lk(analysisMutex_);
            if (analysisReady_ && analysis_.totalFrames > 0) {
                cachedCopy = analysis_;
                cachedPtr = &cachedCopy;
            }
        }

        ExportResult r = exportMusicVideo(
            metaCopy,
            cfgCopy,
            cachedPtr,
            cancelExport_,
            [this](const ExportProgress& p) {
                {
                    std::lock_guard<std::mutex> lk(progressMutex_);
                    latestProgress_ = p;
                }
                PostMessageW(hwnd_, WM_APP_EXPORT_PROGRESS, 0, 0);
            });

        {
            std::lock_guard<std::mutex> lk(progressMutex_);
            latestResult_ = std::move(r);
        }
        PostMessageW(hwnd_, WM_APP_EXPORT_DONE, 0, 0);
    });
}

void AppWindow::onOpenOutputFolder() {
    if (lastExportedFile_.empty()) return;
    std::wstring arg = L"/select,\"" + lastExportedFile_ + L"\"";
    ShellExecuteW(hwnd_, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
}

void AppWindow::onPlayOutputVideo() {
    if (lastExportedFile_.empty()) return;
    ShellExecuteW(hwnd_, L"open", lastExportedFile_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void AppWindow::updateStatusText(const std::wstring& text) {
    SetWindowTextW(lblStatus_, text.c_str());
}

void AppWindow::renderPreviewFrame() {
    if (!previewRenderer_) return;
    if (isExporting_.load()) return;

    ULONGLONG now = GetTickCount64();
    double dt = std::min(0.1, (now - lastTickMs_) / 1000.0);
    lastTickMs_ = now;

    double dur = (meta_.durationSec > 0.05) ? meta_.durationSec : 180.0;
    if (isPlayingPreview_) {
        if (audioPlayer_.hasAudio() && audioPlayer_.isPlaying()) {
            // Exact hardware-locked A/V sync during live audio preview!
            previewTimeSec_ = audioPlayer_.currentTimeSec();
        } else {
            previewTimeSec_ += dt;
            if (previewTimeSec_ >= dur) previewTimeSec_ = 0.0;
        }
    }

    if (meta_.durationSec > 0.05) {
        int sliderPos = static_cast<int>(std::clamp((previewTimeSec_ / meta_.durationSec) * 1000.0, 0.0, 1000.0));
        SendMessageW(sliderTime_, TBM_SETPOS, TRUE, sliderPos);
        std::wstring tTxt = formatTimeMMSS(previewTimeSec_) + L" / " + formatTimeMMSS(meta_.durationSec);
        SetWindowTextW(lblPreviewTime_, tTxt.c_str());
    }

    float demoBins[AudioAnalysis::kMaxBins];
    FrameParams fp{};
    fp.timeSec = previewTimeSec_;
    fp.durationSec = dur;

    bool usedRealAudio = false;
    {
        std::lock_guard<std::mutex> lk(analysisMutex_);
        if (analysisReady_ && analysis_.totalFrames > 0) {
            int fIdx = static_cast<int>(std::llround(previewTimeSec_ * analysis_.fps));
            fp.bins = analysis_.frameBins(fIdx);
            fp.numBins = analysis_.numBins;
            fp.bass = analysis_.frameBass(fIdx);
            fp.rms = analysis_.frameRms(fIdx);
            usedRealAudio = true;
        }
    }

    if (!usedRealAudio) {
        int n = std::clamp(cfg_.barCount, 16, AudioAnalysis::kMaxBins);
        float t = static_cast<float>(previewTimeSec_);
        float beat = 0.35f + 0.45f * std::pow(std::max(0.0f, std::sin(t * 4.2f)), 4.0f);
        for (int i = 0; i < n; ++i) {
            float a = static_cast<float>(i) / n * 6.2831853f;
            float wave = 0.08f + 0.25f * std::pow(std::abs(std::sin(a * 3.0f + t * 2.1f)), 2.2f) +
                         0.32f * beat * std::pow(std::abs(std::cos(a * 5.0f - t * 3.4f)), 3.0f);
            demoBins[i] = wave;
        }
        fp.bins = demoBins;
        fp.numBins = n;
        fp.bass = beat * 0.65f;
        fp.rms = 0.35f;
    }

    if (cfg_.lyricsPos != LyricsPosition::Hidden && !lyrics_.empty()) {
        fp.lyric = lyrics_.evaluate(previewTimeSec_, cfg_.lyricsTransitionEnabled, cfg_.lyricsTransitionStyle);
        fp.scrollLyrics = lyrics_.evaluateScroll(previewTimeSec_);
    }

    previewRenderer_->renderFrame(meta_, cfg_, fp, true);
}

} // namespace motive
