#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace motive::ui {

// Refined dark studio color palette (Linear / DaVinci Resolve inspired)
constexpr COLORREF kColCanvas      = RGB(12, 15, 20);   // #0C0F14 outer backdrop
constexpr COLORREF kColCard        = RGB(20, 25, 35);   // #141923 elevated card
constexpr COLORREF kColCardBorder  = RGB(35, 44, 60);   // #232C3C crisp 1px card border
constexpr COLORREF kColInput       = RGB(26, 33, 46);   // #1A212E edit/combo interior
constexpr COLORREF kColInputBorder = RGB(44, 55, 74);   // #2C374A input subtle outline
constexpr COLORREF kColLocked      = RGB(17, 21, 30);   // #11151E read-only duration field
constexpr COLORREF kColText        = RGB(238, 243, 250);// #EEF3FA primary text
constexpr COLORREF kColSubText     = RGB(155, 168, 190);// #9BA8BE secondary label
constexpr COLORREF kColMuted       = RGB(112, 126, 150);// #707E96 muted hint
constexpr COLORREF kColAccent      = RGB(38, 152, 248); // #2698F8 luminous sky azure
constexpr COLORREF kColAccentHi    = RGB(86, 204, 242); // #56CCF2 highlight cyan
constexpr COLORREF kColDanger      = RGB(222, 68, 82);  // #DE4452 cancel/danger

constexpr wchar_t kModernSliderClass[]   = L"MotiveModernSlider";
constexpr wchar_t kModernProgressClass[] = L"MotiveModernProgress";

enum class ButtonVariant : int {
    Secondary = 0,
    Primary,
    Danger,
    Subtle,
    Tab,
    ColorSwatch,
    IconPlayPause,
    IconVolume
};

// Initialize / shutdown GDI+ and register custom lightweight control classes
void initModernUi(HINSTANCE hInst);
void shutdownModernUi();

// Attach hover tracking + hand cursor to any owner-draw button/toggle
void enableModernHover(HWND hwnd);
// Subclass any CBS_DROPDOWNLIST ComboBox with sleek dark rounded GDI+ painting & vector chevron
void enableModernCombo(HWND hwnd);
bool isControlHovered(HWND hwnd);

// Rounded card & input frame painting helpers (GDI+ anti-aliased)
void drawRoundedCard(HDC hdc, const RECT& rc, float radius, COLORREF fill, COLORREF border);
void drawInputBox(HDC hdc, const RECT& rc, float radius, COLORREF fill, bool focused);
void drawInputOutline(HDC hdc, const RECT& rc, float radius, bool focused);

// Owner-draw renderers called from WM_DRAWITEM
void drawModernButton(
    const DRAWITEMSTRUCT* dis,
    ButtonVariant variant,
    bool activeOrChecked,
    COLORREF swatchColor = RGB(106, 215, 255),
    float volume01 = 0.8f);

void drawModernToggle(const DRAWITEMSTRUCT* dis, bool checked, HFONT font);

void drawModernComboItem(const DRAWITEMSTRUCT* dis, HFONT font);

} // namespace motive::ui
