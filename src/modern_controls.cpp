#include "modern_controls.h"

#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace motive::ui {

namespace {

ULONG_PTR g_gdipToken = 0;
const wchar_t* kPropHover = L"MotiveHoverState";
const wchar_t* kPropOrigProc = L"MotiveOrigWndProc";

Gdiplus::Color toGdip(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

void addRoundRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float maxR = std::min(w, h) * 0.5f;
    r = std::clamp(r, 0.5f, maxR);
    float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

std::wstring getTextOf(HWND h) {
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring s(len + 1, L'\0');
    GetWindowTextW(h, s.data(), len + 1);
    s.resize(len);
    return s;
}

LRESULT CALLBACK hoverSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto orig = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kPropOrigProc));
    if (msg == WM_MOUSEMOVE) {
        if (!GetPropW(hwnd, kPropHover)) {
            SetPropW(hwnd, kPropHover, reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (msg == WM_MOUSELEAVE) {
        RemovePropW(hwnd, kPropHover);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (msg == WM_SETCURSOR) {
        if (IsWindowEnabled(hwnd)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
    } else if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, kPropHover);
        RemovePropW(hwnd, kPropOrigProc);
    }
    return orig ? CallWindowProcW(orig, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK modernComboSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto orig = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kPropOrigProc));
    if (msg == WM_ERASEBKGND) {
        return 1;
    } else if (msg == WM_MOUSEMOVE) {
        if (!GetPropW(hwnd, kPropHover)) {
            SetPropW(hwnd, kPropHover, reinterpret_cast<HANDLE>(1));
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (msg == WM_MOUSELEAVE) {
        RemovePropW(hwnd, kPropHover);
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (msg == WM_SETCURSOR) {
        if (IsWindowEnabled(hwnd)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
    } else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_ENABLE) {
        InvalidateRect(hwnd, nullptr, FALSE);
    } else if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int w = std::max(1, static_cast<int>(rc.right - rc.left));
        int h = std::max(1, static_cast<int>(rc.bottom - rc.top));

        bool disabled = !IsWindowEnabled(hwnd);
        bool hovered  = !disabled && (GetPropW(hwnd, kPropHover) != nullptr);
        bool dropped  = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
        bool focused  = dropped || (GetFocus() == hwnd);

        HDC memDc = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ oldBmp = SelectObject(memDc, bmp);

        {
            Gdiplus::Graphics g(memDc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.Clear(toGdip(kColCard));

            Gdiplus::GraphicsPath path;
            addRoundRectPath(path, 0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f, 6.0f);

            COLORREF fillCol = disabled ? RGB(20, 25, 34)
                                        : (hovered || dropped ? RGB(32, 41, 57) : kColInput);
            COLORREF borderCol = disabled ? RGB(34, 42, 56)
                                          : (focused ? kColAccent
                                                     : (hovered ? RGB(66, 86, 118) : kColInputBorder));
            Gdiplus::SolidBrush fillBr(toGdip(fillCol));
            Gdiplus::Pen borderPen(toGdip(borderCol), focused ? 1.3f : 1.0f);
            g.FillPath(&fillBr, &path);
            g.DrawPath(&borderPen, &path);

            // Crisp vector chevron on the right
            float cx = static_cast<float>(w) - 14.0f;
            float cy = static_cast<float>(h) * 0.5f;
            Gdiplus::Pen chevPen(toGdip(disabled ? kColMuted : (focused ? kColAccentHi : kColSubText)), 1.6f);
            chevPen.SetStartCap(Gdiplus::LineCapRound);
            chevPen.SetEndCap(Gdiplus::LineCapRound);
            chevPen.SetLineJoin(Gdiplus::LineJoinRound);
            Gdiplus::PointF pts[3] = {
                {cx - 4.0f, cy - (dropped ? -1.8f : 1.8f)},
                {cx,        cy + (dropped ? -2.2f : 2.2f)},
                {cx + 4.0f, cy - (dropped ? -1.8f : 1.8f)}
            };
            g.DrawLines(&chevPen, pts, 3);

            // Selected text via GDI ClearType
            int sel = static_cast<int>(SendMessageW(hwnd, CB_GETCURSEL, 0, 0));
            if (sel >= 0) {
                int len = static_cast<int>(SendMessageW(hwnd, CB_GETLBTEXTLEN, sel, 0));
                if (len > 0) {
                    std::wstring txt(len + 1, L'\0');
                    SendMessageW(hwnd, CB_GETLBTEXT, sel, reinterpret_cast<LPARAM>(txt.data()));
                    txt.resize(len);
                    HFONT hf = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
                    HGDIOBJ oldF = hf ? SelectObject(memDc, hf) : nullptr;
                    SetBkMode(memDc, TRANSPARENT);
                    SetTextColor(memDc, disabled ? kColMuted : kColText);
                    RECT tr{10, 0, std::max(12, w - 26), h};
                    DrawTextW(memDc, txt.c_str(), static_cast<int>(txt.size()), &tr,
                              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                    if (oldF) SelectObject(memDc, oldF);
                }
            }
        }

        BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDc);
        EndPaint(hwnd, &ps);
        return 0;
    } else if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, kPropHover);
        RemovePropW(hwnd, kPropOrigProc);
    }
    return orig ? CallWindowProcW(orig, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

// =========================================================================
// Custom Lightweight Modern Slider (compatible with TBM_SETRANGE/SETPOS/GETPOS)
// =========================================================================
struct SliderState {
    int minVal = 0;
    int maxVal = 100;
    int pos = 0;
    bool hovered = false;
    bool dragging = false;
};

int sliderPosFromX(const SliderState* st, const RECT& rc, int mx) {
    const int pad = 9;
    int trackW = std::max(1, static_cast<int>(rc.right - rc.left) - pad * 2);
    float t = std::clamp(static_cast<float>(mx - pad) / static_cast<float>(trackW), 0.0f, 1.0f);
    return st->minVal + static_cast<int>(std::lround(t * static_cast<float>(st->maxVal - st->minVal)));
}

LRESULT CALLBACK modernSliderProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SliderState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE: {
            st = new SliderState();
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            return 0;
        }
        case WM_DESTROY: {
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        }
        case TBM_SETRANGE: {
            if (st) {
                st->minVal = static_cast<short>(LOWORD(lp));
                st->maxVal = static_cast<short>(HIWORD(lp));
                if (st->maxVal <= st->minVal) st->maxVal = st->minVal + 1;
                st->pos = std::clamp(st->pos, st->minVal, st->maxVal);
                if (wp) InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case TBM_SETPOS: {
            if (st) {
                int np = std::clamp(static_cast<int>(lp), st->minVal, st->maxVal);
                if (np != st->pos) {
                    st->pos = np;
                    if (wp) InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }
        case TBM_GETPOS: {
            return st ? st->pos : 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SETCURSOR:
            if (IsWindowEnabled(hwnd)) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_LBUTTONDOWN: {
            if (!st || !IsWindowEnabled(hwnd)) return 0;
            SetCapture(hwnd);
            st->dragging = true;
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int np = sliderPosFromX(st, rc, static_cast<short>(LOWORD(lp)));
            st->pos = np;
            InvalidateRect(hwnd, nullptr, FALSE);
            SendMessageW(GetParent(hwnd), WM_HSCROLL, MAKEWPARAM(SB_THUMBTRACK, np), reinterpret_cast<LPARAM>(hwnd));
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!st) return 0;
            if (!st->hovered) {
                st->hovered = true;
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (st->dragging) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                int np = sliderPosFromX(st, rc, static_cast<short>(LOWORD(lp)));
                if (np != st->pos) {
                    st->pos = np;
                    InvalidateRect(hwnd, nullptr, FALSE);
                    SendMessageW(GetParent(hwnd), WM_HSCROLL, MAKEWPARAM(SB_THUMBTRACK, np), reinterpret_cast<LPARAM>(hwnd));
                }
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (st && st->dragging) {
                st->dragging = false;
                ReleaseCapture();
                InvalidateRect(hwnd, nullptr, FALSE);
                SendMessageW(GetParent(hwnd), WM_HSCROLL, MAKEWPARAM(SB_ENDSCROLL, st->pos), reinterpret_cast<LPARAM>(hwnd));
            }
            return 0;
        }
        case WM_CAPTURECHANGED: {
            if (st && st->dragging) {
                st->dragging = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            if (st && st->hovered) {
                st->hovered = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (!st || !IsWindowEnabled(hwnd)) return 0;
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            int step = std::max(1, (st->maxVal - st->minVal) / 40);
            int np = std::clamp(st->pos + (delta > 0 ? step : -step), st->minVal, st->maxVal);
            if (np != st->pos) {
                st->pos = np;
                InvalidateRect(hwnd, nullptr, FALSE);
                SendMessageW(GetParent(hwnd), WM_HSCROLL, MAKEWPARAM(SB_ENDSCROLL, np), reinterpret_cast<LPARAM>(hwnd));
            }
            return 0;
        }
        case WM_ENABLE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = std::max(1, static_cast<int>(rc.right - rc.left));
            int h = std::max(1, static_cast<int>(rc.bottom - rc.top));

            HDC memDc = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBmp = SelectObject(memDc, bmp);

            {
                Gdiplus::Graphics g(memDc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                g.Clear(toGdip(kColCard));

                bool enabled = IsWindowEnabled(hwnd) != FALSE;
                float pad = 9.0f;
                float trackX = pad;
                float trackW = std::max(2.0f, static_cast<float>(w) - pad * 2.0f);
                float cy = static_cast<float>(h) * 0.5f;
                float trackH = (st && (st->hovered || st->dragging)) ? 5.0f : 4.0f;
                float t = 0.0f;
                if (st && st->maxVal > st->minVal) {
                    t = std::clamp(static_cast<float>(st->pos - st->minVal) / static_cast<float>(st->maxVal - st->minVal), 0.0f, 1.0f);
                }
                float fillW = trackW * t;

                // Track background
                Gdiplus::GraphicsPath bgPath;
                addRoundRectPath(bgPath, trackX, cy - trackH * 0.5f, trackW, trackH, trackH * 0.5f);
                Gdiplus::SolidBrush bgBr(Gdiplus::Color(255, 38, 47, 65));
                g.FillPath(&bgBr, &bgPath);

                // Active gradient fill
                if (fillW > 1.0f) {
                    Gdiplus::GraphicsPath fgPath;
                    addRoundRectPath(fgPath, trackX, cy - trackH * 0.5f, std::max(trackH, fillW), trackH, trackH * 0.5f);
                    Gdiplus::LinearGradientBrush fgBr(
                        Gdiplus::PointF(trackX, cy),
                        Gdiplus::PointF(trackX + trackW, cy),
                        enabled ? toGdip(kColAccent) : Gdiplus::Color(255, 70, 86, 108),
                        enabled ? toGdip(kColAccentHi) : Gdiplus::Color(255, 86, 104, 128));
                    g.FillPath(&fgBr, &fgPath);
                }

                // Thumb with subtle optical glow on hover/drag
                float thumbX = trackX + fillW;
                float thumbR = (st && st->dragging) ? 6.8f : ((st && st->hovered) ? 6.2f : 5.2f);
                if (enabled && st && (st->hovered || st->dragging)) {
                    Gdiplus::SolidBrush haloBr(Gdiplus::Color(st->dragging ? 85 : 52, 68, 184, 255));
                    float hr = thumbR + 4.0f;
                    g.FillEllipse(&haloBr, thumbX - hr, cy - hr, hr * 2.0f, hr * 2.0f);
                }
                Gdiplus::SolidBrush thumbBr(enabled ? Gdiplus::Color(255, 245, 250, 255) : Gdiplus::Color(255, 130, 142, 162));
                g.FillEllipse(&thumbBr, thumbX - thumbR, cy - thumbR, thumbR * 2.0f, thumbR * 2.0f);
                Gdiplus::Pen ringPen(enabled ? toGdip(kColAccent, 210) : Gdiplus::Color(180, 90, 102, 122), 1.4f);
                g.DrawEllipse(&ringPen, thumbX - thumbR, cy - thumbR, thumbR * 2.0f, thumbR * 2.0f);
            }

            BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldBmp);
            DeleteObject(bmp);
            DeleteDC(memDc);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// =========================================================================
// Custom Lightweight Modern Progress Bar (compatible with PBM_SETRANGE32/SETPOS)
// =========================================================================
struct ProgressState {
    int maxVal = 1000;
    int pos = 0;
};

LRESULT CALLBACK modernProgressProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<ProgressState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE:
            st = new ProgressState();
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            return 0;
        case WM_DESTROY:
            delete st;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        case PBM_SETRANGE32:
            if (st) {
                st->maxVal = std::max(1, static_cast<int>(lp));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case PBM_SETPOS:
            if (st) {
                int np = std::clamp(static_cast<int>(wp), 0, st->maxVal);
                if (np != st->pos) {
                    st->pos = np;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = std::max(1, static_cast<int>(rc.right - rc.left));
            int h = std::max(1, static_cast<int>(rc.bottom - rc.top));

            HDC memDc = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBmp = SelectObject(memDc, bmp);

            {
                Gdiplus::Graphics g(memDc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                g.Clear(toGdip(kColCard));

                float barH = std::min(static_cast<float>(h) - 2.0f, 8.0f);
                float y0 = (static_cast<float>(h) - barH) * 0.5f;
                float r = barH * 0.5f;

                Gdiplus::GraphicsPath bgPath;
                addRoundRectPath(bgPath, 0.5f, y0, static_cast<float>(w) - 1.0f, barH, r);
                Gdiplus::SolidBrush bgBr(Gdiplus::Color(255, 29, 37, 52));
                g.FillPath(&bgBr, &bgPath);

                float frac = (st && st->maxVal > 0) ? std::clamp(static_cast<float>(st->pos) / static_cast<float>(st->maxVal), 0.0f, 1.0f) : 0.0f;
                float fillW = (static_cast<float>(w) - 1.0f) * frac;
                if (fillW > 1.5f) {
                    Gdiplus::GraphicsPath fgPath;
                    addRoundRectPath(fgPath, 0.5f, y0, std::max(barH, fillW), barH, r);
                    Gdiplus::LinearGradientBrush fgBr(
                        Gdiplus::PointF(0.0f, y0),
                        Gdiplus::PointF(static_cast<float>(w), y0),
                        toGdip(kColAccent),
                        toGdip(kColAccentHi));
                    g.FillPath(&fgBr, &fgPath);
                }
            }

            BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldBmp);
            DeleteObject(bmp);
            DeleteDC(memDc);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void initModernUi(HINSTANCE hInst) {
    if (!g_gdipToken) {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&g_gdipToken, &input, nullptr);
    }

    WNDCLASSEXW swc{};
    swc.cbSize = sizeof(swc);
    swc.style = CS_HREDRAW | CS_VREDRAW;
    swc.lpfnWndProc = modernSliderProc;
    swc.hInstance = hInst;
    swc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    swc.lpszClassName = kModernSliderClass;
    RegisterClassExW(&swc);

    WNDCLASSEXW pwc{};
    pwc.cbSize = sizeof(pwc);
    pwc.style = CS_HREDRAW | CS_VREDRAW;
    pwc.lpfnWndProc = modernProgressProc;
    pwc.hInstance = hInst;
    pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pwc.lpszClassName = kModernProgressClass;
    RegisterClassExW(&pwc);
}

void shutdownModernUi() {
    if (g_gdipToken) {
        Gdiplus::GdiplusShutdown(g_gdipToken);
        g_gdipToken = 0;
    }
}

void enableModernHover(HWND hwnd) {
    if (!hwnd) return;
    if (GetPropW(hwnd, kPropOrigProc)) return;
    LONG_PTR prev = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(hoverSubclassProc));
    SetPropW(hwnd, kPropOrigProc, reinterpret_cast<HANDLE>(prev));
}

void enableModernCombo(HWND hwnd) {
    if (!hwnd) return;
    if (GetPropW(hwnd, kPropOrigProc)) return;
    LONG_PTR prev = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(modernComboSubclassProc));
    SetPropW(hwnd, kPropOrigProc, reinterpret_cast<HANDLE>(prev));
}

bool isControlHovered(HWND hwnd) {
    return hwnd && GetPropW(hwnd, kPropHover) != nullptr;
}

void drawRoundedCard(HDC hdc, const RECT& rc, float radius, COLORREF fill, COLORREF border) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = static_cast<float>(rc.left) + 0.5f;
    float y = static_cast<float>(rc.top) + 0.5f;
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;
    if (w <= 2.0f || h <= 2.0f) return;

    Gdiplus::GraphicsPath path;
    addRoundRectPath(path, x, y, w, h, radius);
    Gdiplus::SolidBrush fillBr(toGdip(fill));
    Gdiplus::Pen borderPen(toGdip(border), 1.0f);
    g.FillPath(&fillBr, &path);
    g.DrawPath(&borderPen, &path);
}

void drawInputBox(HDC hdc, const RECT& rc, float radius, COLORREF fill, bool focused) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = static_cast<float>(rc.left) + 0.5f;
    float y = static_cast<float>(rc.top) + 0.5f;
    float w = static_cast<float>(rc.right - rc.left) - 1.0f;
    float h = static_cast<float>(rc.bottom - rc.top) - 1.0f;
    if (w <= 2.0f || h <= 2.0f) return;

    Gdiplus::GraphicsPath path;
    addRoundRectPath(path, x, y, w, h, radius);
    Gdiplus::SolidBrush fillBr(toGdip(fill));
    Gdiplus::Pen pen(focused ? toGdip(kColAccent, 235) : toGdip(kColInputBorder), focused ? 1.4f : 1.0f);
    g.FillPath(&fillBr, &path);
    g.DrawPath(&pen, &path);
}

void drawInputOutline(HDC hdc, const RECT& rc, float radius, bool focused) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float x = static_cast<float>(rc.left) - 1.5f;
    float y = static_cast<float>(rc.top) - 1.5f;
    float w = static_cast<float>(rc.right - rc.left) + 3.0f;
    float h = static_cast<float>(rc.bottom - rc.top) + 3.0f;
    if (w <= 2.0f || h <= 2.0f) return;

    Gdiplus::GraphicsPath path;
    addRoundRectPath(path, x, y, w, h, radius);
    Gdiplus::Pen pen(focused ? toGdip(kColAccent, 230) : toGdip(kColInputBorder), focused ? 1.5f : 1.0f);
    g.DrawPath(&pen, &path);
}

void drawModernButton(
    const DRAWITEMSTRUCT* dis,
    ButtonVariant variant,
    bool activeOrChecked,
    COLORREF swatchColor,
    float volume01) {

    const RECT& rc = dis->rcItem;
    int w = std::max(1, static_cast<int>(rc.right - rc.left));
    int h = std::max(1, static_cast<int>(rc.bottom - rc.top));
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
    bool hovered  = !disabled && isControlHovered(dis->hwndItem);

    HDC memDc = CreateCompatibleDC(dis->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.Clear(toGdip(kColCard));

        float r = (variant == ButtonVariant::Primary || variant == ButtonVariant::Danger) ? 8.0f : 6.0f;
        Gdiplus::GraphicsPath path;
        addRoundRectPath(path, 0.5f, 0.5f, static_cast<float>(w) - 1.0f, static_cast<float>(h) - 1.0f, r);

        COLORREF borderCol = RGB(45, 56, 76);
        COLORREF textCol = disabled ? RGB(92, 104, 124) : kColText;

        if (variant == ButtonVariant::Primary) {
            Gdiplus::Color c1 = disabled ? Gdiplus::Color(255, 42, 54, 72)
                                         : (pressed ? Gdiplus::Color(255, 22, 118, 212)
                                                    : (hovered ? Gdiplus::Color(255, 46, 158, 255)
                                                               : Gdiplus::Color(255, 28, 138, 242)));
            Gdiplus::Color c2 = disabled ? Gdiplus::Color(255, 42, 54, 72)
                                         : (pressed ? Gdiplus::Color(255, 36, 146, 228)
                                                    : (hovered ? Gdiplus::Color(255, 84, 206, 250)
                                                               : Gdiplus::Color(255, 56, 184, 244)));
            Gdiplus::LinearGradientBrush br(Gdiplus::PointF(0, 0), Gdiplus::PointF(static_cast<float>(w), 0), c1, c2);
            g.FillPath(&br, &path);
            borderCol = disabled ? RGB(54, 66, 86) : RGB(86, 190, 255);
            textCol = disabled ? RGB(130, 144, 166) : RGB(255, 255, 255);
        } else if (variant == ButtonVariant::Danger) {
            Gdiplus::Color c1 = pressed ? Gdiplus::Color(255, 184, 48, 60)
                                        : (hovered ? Gdiplus::Color(255, 236, 82, 94)
                                                   : Gdiplus::Color(255, 216, 62, 76));
            Gdiplus::SolidBrush br(c1);
            g.FillPath(&br, &path);
            borderCol = RGB(255, 116, 128);
            textCol = RGB(255, 255, 255);
        } else if (variant == ButtonVariant::Tab) {
            COLORREF bg = activeOrChecked ? RGB(31, 44, 64)
                                          : (hovered ? RGB(26, 33, 47) : RGB(18, 23, 33));
            Gdiplus::SolidBrush br(toGdip(bg));
            g.FillPath(&br, &path);
            borderCol = activeOrChecked ? RGB(56, 142, 232) : RGB(34, 43, 59);
            textCol = activeOrChecked ? RGB(245, 250, 255) : (hovered ? kColText : kColSubText);

            if (activeOrChecked) {
                // Luminous sleek bottom accent indicator
                Gdiplus::GraphicsPath ind;
                addRoundRectPath(ind, static_cast<float>(w) * 0.24f, static_cast<float>(h) - 3.2f,
                                 static_cast<float>(w) * 0.52f, 2.4f, 1.2f);
                Gdiplus::LinearGradientBrush ibr(
                    Gdiplus::PointF(0, 0), Gdiplus::PointF(static_cast<float>(w), 0),
                    toGdip(kColAccent), toGdip(kColAccentHi));
                g.FillPath(&ibr, &ind);
            }
        } else if (variant == ButtonVariant::Subtle) {
            COLORREF bg = disabled ? RGB(22, 27, 38)
                                   : (pressed ? RGB(28, 36, 50)
                                              : (hovered ? RGB(42, 32, 42) : RGB(24, 30, 42)));
            Gdiplus::SolidBrush br(toGdip(bg));
            g.FillPath(&br, &path);
            borderCol = hovered ? RGB(140, 68, 78) : RGB(40, 50, 68);
            textCol = disabled ? RGB(82, 94, 114) : (hovered ? RGB(255, 146, 154) : kColSubText);
        } else {
            COLORREF bg = disabled ? RGB(22, 28, 38)
                                   : (pressed ? RGB(24, 33, 48)
                                              : (hovered ? RGB(39, 51, 70) : RGB(30, 39, 54)));
            Gdiplus::SolidBrush br(toGdip(bg));
            g.FillPath(&br, &path);
            borderCol = disabled ? RGB(36, 44, 58) : (hovered ? RGB(72, 116, 172) : RGB(46, 58, 78));
        }

        Gdiplus::Pen bPen(toGdip(borderCol), 1.0f);
        g.DrawPath(&bPen, &path);

        if (variant == ButtonVariant::ColorSwatch) {
            // Draw crisp rounded color swatch dot + text or full swatch pill
            float swH = std::max(10.0f, static_cast<float>(h) - 10.0f);
            float swW = std::max(14.0f, static_cast<float>(w) - 12.0f);
            Gdiplus::GraphicsPath swPath;
            addRoundRectPath(swPath, (static_cast<float>(w) - swW) * 0.5f, (static_cast<float>(h) - swH) * 0.5f, swW, swH, 4.0f);
            Gdiplus::SolidBrush swBr(toGdip(swatchColor));
            g.FillPath(&swBr, &swPath);
            Gdiplus::Pen swPen(Gdiplus::Color(160, 255, 255, 255), 1.0f);
            g.DrawPath(&swPen, &swPath);
        } else if (variant == ButtonVariant::IconPlayPause) {
            float cx = static_cast<float>(w) * 0.5f;
            float cy = static_cast<float>(h) * 0.5f;
            Gdiplus::SolidBrush icBr(toGdip(activeOrChecked ? kColAccentHi : kColText));
            if (activeOrChecked) {
                // Playing -> show Pause bars
                g.FillRectangle(&icBr, cx - 4.8f, cy - 5.5f, 3.2f, 11.0f);
                g.FillRectangle(&icBr, cx + 1.6f, cy - 5.5f, 3.2f, 11.0f);
            } else {
                // Paused -> show crisp Play triangle
                Gdiplus::PointF tri[3] = {
                    {cx - 4.0f, cy - 6.0f},
                    {cx + 6.0f, cy},
                    {cx - 4.0f, cy + 6.0f}
                };
                g.FillPolygon(&icBr, tri, 3);
            }
        } else if (variant == ButtonVariant::IconVolume) {
            float cx = static_cast<float>(w) * 0.5f;
            float cy = static_cast<float>(h) * 0.5f;
            bool muted = activeOrChecked || (volume01 <= 0.005f);
            Gdiplus::Color icCol = muted ? Gdiplus::Color(255, 232, 92, 104) : toGdip(kColText);
            Gdiplus::SolidBrush spBr(icCol);
            Gdiplus::PointF body[6] = {
                {cx - 7.5f, cy - 2.6f},
                {cx - 4.2f, cy - 2.6f},
                {cx - 0.5f, cy - 6.0f},
                {cx - 0.5f, cy + 6.0f},
                {cx - 4.2f, cy + 2.6f},
                {cx - 7.5f, cy + 2.6f}
            };
            g.FillPolygon(&spBr, body, 6);
            Gdiplus::Pen wPen(icCol, 1.5f);
            wPen.SetStartCap(Gdiplus::LineCapRound);
            wPen.SetEndCap(Gdiplus::LineCapRound);
            if (muted) {
                g.DrawLine(&wPen, cx + 2.2f, cy - 3.2f, cx + 7.4f, cy + 3.2f);
                g.DrawLine(&wPen, cx + 7.4f, cy - 3.2f, cx + 2.2f, cy + 3.2f);
            } else {
                if (volume01 > 0.05f) {
                    g.DrawArc(&wPen, cx - 1.5f, cy - 3.6f, 6.0f, 7.2f, -52.0f, 104.0f);
                }
                if (volume01 > 0.45f) {
                    g.DrawArc(&wPen, cx - 2.5f, cy - 6.2f, 10.6f, 12.4f, -52.0f, 104.0f);
                }
            }
        } else {
            // ClearType text centered via GDI
            HFONT hf = reinterpret_cast<HFONT>(SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0));
            HGDIOBJ oldF = hf ? SelectObject(memDc, hf) : nullptr;
            SetBkMode(memDc, TRANSPARENT);
            SetTextColor(memDc, textCol);
            RECT tr{0, 0, w, h};
            std::wstring txt = getTextOf(dis->hwndItem);
            DrawTextW(memDc, txt.c_str(), static_cast<int>(txt.size()), &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (oldF) SelectObject(memDc, oldF);
        }
    }

    BitBlt(dis->hDC, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

void drawModernToggle(const DRAWITEMSTRUCT* dis, bool checked, HFONT font) {
    const RECT& rc = dis->rcItem;
    int w = std::max(1, static_cast<int>(rc.right - rc.left));
    int h = std::max(1, static_cast<int>(rc.bottom - rc.top));
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool hovered  = !disabled && isControlHovered(dis->hwndItem);

    HDC memDc = CreateCompatibleDC(dis->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.Clear(toGdip(kColCard));

        float pillW = 32.0f;
        float pillH = 17.0f;
        float py = (static_cast<float>(h) - pillH) * 0.5f;
        Gdiplus::GraphicsPath pPath;
        addRoundRectPath(pPath, 1.0f, py, pillW, pillH, pillH * 0.5f);

        Gdiplus::Color trackCol = disabled
            ? Gdiplus::Color(255, 34, 42, 56)
            : (checked ? (hovered ? Gdiplus::Color(255, 58, 174, 255) : toGdip(kColAccent))
                       : (hovered ? Gdiplus::Color(255, 54, 66, 88) : Gdiplus::Color(255, 42, 52, 70)));
        Gdiplus::SolidBrush trBr(trackCol);
        g.FillPath(&trBr, &pPath);

        float knobD = 12.6f;
        float knobX = checked ? (1.0f + pillW - knobD - 2.2f) : (1.0f + 2.2f);
        float knobY = py + (pillH - knobD) * 0.5f;
        Gdiplus::SolidBrush knBr(disabled ? Gdiplus::Color(255, 130, 140, 158) : Gdiplus::Color(255, 248, 252, 255));
        g.FillEllipse(&knBr, knobX, knobY, knobD, knobD);

        HGDIOBJ oldF = font ? SelectObject(memDc, font) : nullptr;
        SetBkMode(memDc, TRANSPARENT);
        SetTextColor(memDc, disabled ? RGB(95, 108, 128) : (checked ? kColText : kColSubText));
        RECT tr{39, 0, w, h};
        std::wstring txt = getTextOf(dis->hwndItem);
        DrawTextW(memDc, txt.c_str(), static_cast<int>(txt.size()), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (oldF) SelectObject(memDc, oldF);
    }

    BitBlt(dis->hDC, rc.left, rc.top, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

void drawModernComboItem(const DRAWITEMSTRUCT* dis, HFONT font) {
    if (dis->itemID == static_cast<UINT>(-1)) return;
    const RECT& rc = dis->rcItem;
    bool selected = (dis->itemState & ODS_SELECTED) != 0;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool inEdit   = (dis->itemState & ODS_COMBOBOXEDIT) != 0;

    COLORREF bg = inEdit ? kColInput : (selected ? RGB(36, 56, 86) : RGB(22, 28, 39));
    HBRUSH br = CreateSolidBrush(bg);
    FillRect(dis->hDC, &rc, br);
    DeleteObject(br);

    if (!inEdit && selected) {
        RECT bar{rc.left, rc.top + 3, rc.left + 3, rc.bottom - 3};
        HBRUSH ab = CreateSolidBrush(kColAccent);
        FillRect(dis->hDC, &bar, ab);
        DeleteObject(ab);
    }

    int len = static_cast<int>(SendMessageW(dis->hwndItem, CB_GETLBTEXTLEN, dis->itemID, 0));
    if (len > 0) {
        std::wstring txt(len + 1, L'\0');
        SendMessageW(dis->hwndItem, CB_GETLBTEXT, dis->itemID, reinterpret_cast<LPARAM>(txt.data()));
        txt.resize(len);

        HGDIOBJ oldF = font ? SelectObject(dis->hDC, font) : nullptr;
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, disabled ? kColMuted : (selected && !inEdit ? RGB(255, 255, 255) : kColText));
        RECT tr = rc;
        tr.left += 8;
        tr.right -= 6;
        DrawTextW(dis->hDC, txt.c_str(), static_cast<int>(txt.size()), &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (oldF) SelectObject(dis->hDC, oldF);
    }
}

} // namespace motive::ui
