#include "ModernTheme.h"
#include "Theme.h"
#include <algorithm>
#include <objidl.h>
using std::min;
using std::max;
#pragma warning(push)
#pragma warning(disable: 4458)
#include <gdiplus.h>
#pragma warning(pop)
#include <cwchar>
#include <cmath>

#pragma comment(lib, "gdiplus.lib")

namespace ModernTheme {

static inline int DpiScale(int px) {
    return MulDiv(px, Theme::CurrentDpi(), 96);
}

static inline Gdiplus::Color ToGdip(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

static void BuildRoundRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    path.Reset();
    if (w <= 0.0f || h <= 0.0f) return;
    float maxR = (std::min)(w, h) * 0.5f;
    if (r > maxR) r = maxR;
    if (r <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

bool EnableWindowDarkMode(HWND hwnd, bool enable) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    BOOL darkMode = enable ? TRUE : FALSE;

    HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    if (FAILED(hr)) {
        DWORD attr19 = 19;
        DwmSetWindowAttribute(hwnd, attr19, &darkMode, sizeof(darkMode));
    }

    const auto& tokens = Theme::Tokens();
    DWORD corner = tokens.sharpWindowCorners ? DWMWCP_DONOTROUND : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

    COLORREF captionCol = tokens.bgWindow;
    COLORREF textCol = tokens.textPrimary;
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &captionCol, sizeof(captionCol));
    DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &textCol, sizeof(textCol));
    return true;
}

bool SetWindowCornerPreference(HWND hwnd, DWORD cornerPreference) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPreference, sizeof(cornerPreference));
    return SUCCEEDED(hr);
}

bool ApplyModernWindowStyle(HWND hwnd) {
    bool ok1 = EnableWindowDarkMode(hwnd, true);
    bool ok2 = SetWindowCornerPreference(hwnd, DWMWCP_ROUND);
    return ok1 || ok2;
}

// Smooth alpha-blended antialiased halo glow
void DrawGlow(HDC hdc, RECT rect, int baseRadius, COLORREF glowColor, int layers, int /*step*/) {
    if (!layers || glowColor == CLR_INVALID || rect.right <= rect.left || rect.bottom <= rect.top) return;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    const BYTE alphas[4] = { 0, 52, 26, 12 };
    int maxL = (std::min)(layers, 3);
    for (int i = maxL; i >= 1; --i) {
        float expand = static_cast<float>(i) * 1.5f;
        float x = static_cast<float>(rect.left) - expand + 0.5f;
        float y = static_cast<float>(rect.top) - expand + 0.5f;
        float w = static_cast<float>(rect.right - rect.left) + expand * 2.0f - 1.0f;
        float h = static_cast<float>(rect.bottom - rect.top) + expand * 2.0f - 1.0f;
        float r = static_cast<float>(baseRadius) + expand;

        Gdiplus::GraphicsPath path;
        BuildRoundRectPath(path, x, y, w, h, r);
        Gdiplus::Pen pen(ToGdip(glowColor, alphas[i]), 1.5f);
        g.DrawPath(&pen, &path);
    }
}

void FillRoundedRectAlpha(HDC hdc, RECT rect, int radius, COLORREF fillColor, BYTE fillAlpha,
                          COLORREF borderColor, BYTE borderAlpha, float borderWidth) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    float inset = (borderWidth > 0.0f) ? 0.5f : 0.0f;
    float x = static_cast<float>(rect.left) + inset;
    float y = static_cast<float>(rect.top) + inset;
    float w = static_cast<float>(rect.right - rect.left) - inset * 2.0f;
    float h = static_cast<float>(rect.bottom - rect.top) - inset * 2.0f;
    if (w <= 0.5f || h <= 0.5f) return;

    Gdiplus::GraphicsPath path;
    BuildRoundRectPath(path, x, y, w, h, static_cast<float>(radius));

    if (fillAlpha > 0 && fillColor != CLR_INVALID) {
        Gdiplus::SolidBrush brush(ToGdip(fillColor, fillAlpha));
        g.FillPath(&brush, &path);
    }

    if (borderWidth > 0.0f && borderAlpha > 0 && borderColor != CLR_INVALID) {
        Gdiplus::Pen pen(ToGdip(borderColor, borderAlpha), borderWidth);
        g.DrawPath(&pen, &path);
    }
}

void FillRoundedRect(HDC hdc, RECT rect, int radius, COLORREF fillColor, COLORREF borderColor, int borderWidth) {
    FillRoundedRectAlpha(hdc, rect, radius, fillColor, 255, borderColor,
                         (borderWidth > 0 && borderColor != CLR_INVALID) ? 255 : 0,
                         static_cast<float>(borderWidth));
}

void DrawScanlines(HDC /*hdc*/, RECT /*rect*/, const Theme::ThemeTokens& /*tokens*/) {
    return;
}

void DrawCornerTicks(HDC hdc, RECT rect, COLORREF color, bool topLeft, bool bottomRight) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen pen(ToGdip(color, 180), 1.5f);
    float leg = static_cast<float>(DpiScale(7));
    float l = static_cast<float>(rect.left) + 0.5f;
    float t = static_cast<float>(rect.top) + 0.5f;
    float r = static_cast<float>(rect.right) - 0.5f;
    float b = static_cast<float>(rect.bottom) - 0.5f;

    if (topLeft) {
        g.DrawLine(&pen, l, t + leg, l, t);
        g.DrawLine(&pen, l, t, l + leg, t);
    }
    if (bottomRight) {
        g.DrawLine(&pen, r, b - leg, r, b);
        g.DrawLine(&pen, r, b, r - leg, b);
    }
}

static COLORREF BlendRgb(COLORREF base, COLORREF tint, int tintAlpha255) {
    int inv = 255 - tintAlpha255;
    int r = (GetRValue(base) * inv + GetRValue(tint) * tintAlpha255) / 255;
    int g = (GetGValue(base) * inv + GetGValue(tint) * tintAlpha255) / 255;
    int b = (GetBValue(base) * inv + GetBValue(tint) * tintAlpha255) / 255;
    return RGB(r, g, b);
}

void DrawModernButton(HDC hdc, RECT rect, const wchar_t* text, bool isHovered, bool isPressed,
                      bool isAccent, COLORREF accentColor, bool isSolidCTA) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    const auto& tokens = Theme::Tokens();
    int rad = DpiScale(tokens.cornerRadiusButton > 0 ? tokens.cornerRadiusButton : 5);

    // Clear child button corner pixels cleanly with card/window background to prevent square bleed
    FillRect(hdc, &rect, Theme::Brush(tokens.bgCard));

    COLORREF bg, border, textColor;
    float borderW = 1.0f;

    if (isAccent && isSolidCTA) {
        // Primary Call-To-Action button (e.g. unsaved Apply action)
        if (isPressed) {
            bg = BlendRgb(accentColor, RGB(0, 0, 0), 48);
        } else if (isHovered) {
            bg = BlendRgb(accentColor, RGB(255, 255, 255), 36);
        } else {
            bg = accentColor;
        }
        border = bg;
        textColor = tokens.textOnAccent;
    } else if (isAccent) {
        // Selected segmented / preset pill: refined translucent tint + crisp accent stroke (G-Helper style)
        int tintAlpha = isPressed ? 76 : (isHovered ? 64 : 48);
        bg = BlendRgb(tokens.bgControl, accentColor, tintAlpha);
        border = accentColor;
        borderW = 1.5f;
        textColor = tokens.textPrimary;
    } else {
        if (isPressed) {
            bg = BlendRgb(tokens.bgControl, accentColor, 28);
            border = accentColor;
            textColor = tokens.textPrimary;
        } else if (isHovered) {
            bg = tokens.bgCardHover;
            border = BlendRgb(tokens.borderCard, accentColor, 110);
            textColor = tokens.textPrimary;
        } else {
            bg = tokens.bgControl;
            border = tokens.borderCard;
            textColor = tokens.textSecondary;
        }
    }

    FillRoundedRectAlpha(hdc, rect, rad, bg, 255, border, 255, borderW);

    if (text && *text) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, textColor);
        int btnW = rect.right - rect.left;
        HFONT font = isAccent ? Theme::Font(Theme::FontSizeRole::Body) :
                     ((btnW < DpiScale(64)) ? Theme::Font(Theme::FontSizeRole::Small) : Theme::Font(Theme::FontSizeRole::Body));
        HGDIOBJ oldFont = SelectObject(hdc, font);

        RECT textRect = rect;
        if (isPressed) OffsetRect(&textRect, 0, 1);
        DrawTextW(hdc, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(hdc, oldFont);
    }
}

void DrawModernPillToggle(HDC hdc, RECT rect, const wchar_t* leftText, const wchar_t* rightText, bool isRightSelected, COLORREF accentColor) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    const auto& tokens = Theme::Tokens();
    FillRect(hdc, &rect, Theme::Brush(tokens.bgWindow));

    int h = rect.bottom - rect.top;
    int radius = (std::min)(DpiScale(8), h / 2);

    // Outer recessed track
    FillRoundedRectAlpha(hdc, rect, radius, tokens.bgControl, 255, tokens.borderCard, 255, 1.0f);

    int midX = rect.left + (rect.right - rect.left) / 2;
    int pad = (std::max)(2, DpiScale(3));
    RECT leftRect  = { rect.left + pad, rect.top + pad, midX - 1, rect.bottom - pad };
    RECT rightRect = { midX + 1, rect.top + pad, rect.right - pad, rect.bottom - pad };
    int pillRadius = (std::max)(2, radius - pad);

    RECT activeRect   = isRightSelected ? rightRect : leftRect;
    RECT inactiveRect = isRightSelected ? leftRect : rightRect;
    const wchar_t* activeLabel   = isRightSelected ? rightText : leftText;
    const wchar_t* inactiveLabel = isRightSelected ? leftText : rightText;

    // Active capsule with crisp accent fill
    FillRoundedRectAlpha(hdc, activeRect, pillRadius, accentColor, 255, accentColor, 255, 0.0f);

    SetBkMode(hdc, TRANSPARENT);
    int halfW = midX - rect.left;
    HFONT activeFont   = (halfW < DpiScale(105)) ? Theme::Font(Theme::FontSizeRole::Body) : Theme::Font(Theme::FontSizeRole::Subheader);
    HFONT inactiveFont = Theme::Font(Theme::FontSizeRole::Body);

    HGDIOBJ oldFont = SelectObject(hdc, activeFont);
    SetTextColor(hdc, tokens.textOnAccent);
    DrawTextW(hdc, activeLabel, -1, &activeRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(hdc, inactiveFont);
    SetTextColor(hdc, tokens.textSecondary);
    DrawTextW(hdc, inactiveLabel, -1, &inactiveRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(hdc, oldFont);
}

void DrawToggleSwitch(HDC hdc, RECT switchRect, bool isChecked, bool isHovered, COLORREF accentColor) {
    if (switchRect.right <= switchRect.left || switchRect.bottom <= switchRect.top) return;

    const auto& tokens = Theme::Tokens();
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    float x = static_cast<float>(switchRect.left) + 0.5f;
    float y = static_cast<float>(switchRect.top) + 0.5f;
    float w = static_cast<float>(switchRect.right - switchRect.left) - 1.0f;
    float h = static_cast<float>(switchRect.bottom - switchRect.top) - 1.0f;
    float r = h * 0.5f;

    Gdiplus::GraphicsPath trackPath;
    BuildRoundRectPath(trackPath, x, y, w, h, r);

    if (isChecked) {
        COLORREF fillCol = isHovered ? BlendRgb(accentColor, RGB(255, 255, 255), 32) : accentColor;
        Gdiplus::SolidBrush fillBrush(ToGdip(fillCol, 255));
        g.FillPath(&fillBrush, &trackPath);
    } else {
        Gdiplus::SolidBrush fillBrush(ToGdip(isHovered ? tokens.bgCardHover : tokens.bgControl, 255));
        Gdiplus::Pen borderPen(ToGdip(isHovered ? tokens.borderCardHover : tokens.borderCard, 255), 1.0f);
        g.FillPath(&fillBrush, &trackPath);
        g.DrawPath(&borderPen, &trackPath);
    }

    float pad = (std::max)(2.0f, h * 0.16f);
    float knobD = h - pad * 2.0f;
    float knobX = isChecked ? (x + w - pad - knobD) : (x + pad);
    float knobY = y + pad;

    COLORREF knobCol = isChecked ? tokens.textOnAccent : (isHovered ? tokens.textPrimary : tokens.textSecondary);
    if (isChecked && GetRValue(knobCol) < 40 && GetGValue(knobCol) < 40 && GetBValue(knobCol) < 40) {
        knobCol = RGB(250, 252, 255); // Crisp white knob on cyan/blue switch track
    }
    Gdiplus::SolidBrush knobBrush(ToGdip(knobCol, 255));
    g.FillEllipse(&knobBrush, knobX, knobY, knobD, knobD);
}

void DrawProgressBar(HDC hdc, RECT rect, double percent, COLORREF barColor, COLORREF bgColor) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    if (percent > 1.0) percent /= 100.0;
    if (percent < 0.0) percent = 0.0;
    if (percent > 1.0) percent = 1.0;

    int height = rect.bottom - rect.top;
    int radius = (std::max)(2, height / 2);

    // Subtle recessed track
    FillRoundedRectAlpha(hdc, rect, radius, bgColor, 255, Theme::Tokens().borderCard, 160, 1.0f);

    int totalWidth = rect.right - rect.left;
    int fillWidth = static_cast<int>(std::round(totalWidth * percent));
    if (fillWidth >= 4) {
        RECT fillRect = { rect.left, rect.top, rect.left + fillWidth, rect.bottom };
        FillRoundedRectAlpha(hdc, fillRect, radius, barColor, 255, barColor, 0, 0.0f);
    }
}

void DrawRadialGauge(HDC hdc, RECT rect, double percent, COLORREF arcColor, COLORREF trackColor) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;
    if (percent > 1.0) percent /= 100.0;
    if (percent < 0.0) percent = 0.0;
    if (percent > 1.0) percent = 1.0;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    float stroke = (std::max)(2.5f, static_cast<float>(DpiScale(3)));
    float pad = stroke + 1.0f;
    float x = static_cast<float>(rect.left) + pad;
    float y = static_cast<float>(rect.top) + pad;
    float w = static_cast<float>(rect.right - rect.left) - pad * 2.0f;
    float h = static_cast<float>(rect.bottom - rect.top) - pad * 2.0f;
    float sz = (std::min)(w, h);
    if (sz < 8.0f) return;

    // 240-degree sweep starting at 150 degrees (bottom-left to bottom-right)
    Gdiplus::Pen trackPen(ToGdip(trackColor, 180), stroke);
    trackPen.SetStartCap(Gdiplus::LineCapRound);
    trackPen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawArc(&trackPen, x, y, sz, sz, 150.0f, 240.0f);

    float activeSweep = static_cast<float>(240.0 * percent);
    if (activeSweep > 3.0f) {
        Gdiplus::Pen arcPen(ToGdip(arcColor, 245), stroke);
        arcPen.SetStartCap(Gdiplus::LineCapRound);
        arcPen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&arcPen, x, y, sz, sz, 150.0f, activeSweep);
    }
}

void DrawStatusBadge(HDC hdc, RECT rect, const wchar_t* text, COLORREF dotColor, COLORREF badgeBg, COLORREF textColor) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    const auto& tokens = Theme::Tokens();
    int height = rect.bottom - rect.top;
    int radius = height / 2;

    FillRoundedRectAlpha(hdc, rect, radius, badgeBg, 255, BlendRgb(tokens.borderCard, dotColor, 65), 255, 1.0f);

    int dotSize = DpiScale(7);
    int dotX = rect.left + DpiScale(10);
    int dotY = rect.top + (height - dotSize) / 2;

    {
        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::SolidBrush haloBrush(ToGdip(dotColor, 55));
        g.FillEllipse(&haloBrush, static_cast<float>(dotX - 2), static_cast<float>(dotY - 2),
                      static_cast<float>(dotSize + 4), static_cast<float>(dotSize + 4));
        Gdiplus::SolidBrush dotBrush(ToGdip(dotColor, 255));
        g.FillEllipse(&dotBrush, static_cast<float>(dotX), static_cast<float>(dotY),
                      static_cast<float>(dotSize), static_cast<float>(dotSize));
    }

    if (text && *text) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, textColor);
        HGDIOBJ oldFont = SelectObject(hdc, Theme::Font(Theme::FontSizeRole::Small));
        RECT textRect = { dotX + dotSize + DpiScale(7), rect.top, rect.right - DpiScale(8), rect.bottom };
        DrawTextW(hdc, text, -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(hdc, oldFont);
    }
}

void DrawModernCard(HDC hdc, RECT rect, const wchar_t* title, bool isHovered) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    const auto& tokens = Theme::Tokens();
    COLORREF border = isHovered ? BlendRgb(tokens.borderCard, tokens.borderCardHover, 160) : tokens.borderCard;
    COLORREF bg = isHovered ? tokens.bgCardHover : tokens.bgCard;
    int rad = DpiScale(tokens.cornerRadius);

    if (isHovered && tokens.glowEnabled) {
        DrawGlow(hdc, rect, rad, tokens.borderCardHover, 2, tokens.glowStep);
    }

    FillRoundedRectAlpha(hdc, rect, rad, bg, 255, border, 255, isHovered ? 1.5f : 1.0f);

    // Subtle 1px top specular highlight on dark themes for crisp depth separation
    if (tokens.id != Theme::ThemeId::Solarized && rad >= 4) {
        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Pen topEdge(Gdiplus::Color(16, 255, 255, 255), 1.0f);
        g.DrawLine(&topEdge,
                   static_cast<float>(rect.left + rad), static_cast<float>(rect.top + 1),
                   static_cast<float>(rect.right - rad), static_cast<float>(rect.top + 1));
    }

    if (title && *title) {
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, tokens.textPrimary);
        HGDIOBJ oldFont = SelectObject(hdc, Theme::Font(Theme::FontSizeRole::Subheader));
        RECT titleRect = { rect.left + DpiScale(14), rect.top + DpiScale(8), rect.right - DpiScale(14), rect.top + DpiScale(28) };
        DrawTextW(hdc, title, -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
        SelectObject(hdc, oldFont);
    }
}

void DrawTelemetryMetric(HDC hdc, RECT rect, const wchar_t* label, const wchar_t* value, const wchar_t* unit, COLORREF accentColor) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    const auto& tokens = Theme::Tokens();
    FillRoundedRectAlpha(hdc, rect, DpiScale(tokens.cardCornerRadius), tokens.bgCard, 255, tokens.borderCard, 255, 1.0f);

    SetBkMode(hdc, TRANSPARENT);
    RECT barRect = { rect.left + DpiScale(3), rect.top + DpiScale(6), rect.left + DpiScale(6), rect.bottom - DpiScale(6) };
    FillRoundedRectAlpha(hdc, barRect, 2, accentColor, 255, accentColor, 0, 0.0f);

    if (label && *label) {
        SetTextColor(hdc, tokens.textMuted);
        HGDIOBJ oldFont = SelectObject(hdc, Theme::Font(Theme::FontSizeRole::Small));
        RECT lblRect = { rect.left + DpiScale(12), rect.top + DpiScale(4), rect.right - DpiScale(8), rect.top + DpiScale(18) };
        DrawTextW(hdc, label, -1, &lblRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
        SelectObject(hdc, oldFont);
    }

    if (value && *value) {
        SetTextColor(hdc, tokens.textPrimary);
        HGDIOBJ oldFont = SelectObject(hdc, Theme::Font(Theme::FontSizeRole::Mono));
        RECT valRect = { rect.left + DpiScale(12), rect.top + DpiScale(20), rect.right - DpiScale(8), rect.bottom - DpiScale(4) };

        wchar_t fullText[64];
        if (unit && *unit) swprintf_s(fullText, L"%s %s", value, unit);
        else swprintf_s(fullText, L"%s", value);
        DrawTextW(hdc, fullText, -1, &valRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
        SelectObject(hdc, oldFont);
    }
}

void DrawModernSectionHeader(HDC hdc, RECT rect, const wchar_t* title, const wchar_t* subtitle, COLORREF accentColor) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;

    const auto& tokens = Theme::Tokens();
    SetBkMode(hdc, TRANSPARENT);
    if (accentColor == 0) accentColor = tokens.accentPrimary;

    int h = rect.bottom - rect.top;
    int pillW = (std::max)(3, DpiScale(3));
    int dotH = (std::max)(DpiScale(12), h * 62 / 100);
    int dotY = rect.top + (h - dotH) / 2;
    RECT indicatorRect = { rect.left, dotY, rect.left + pillW, dotY + dotH };
    FillRoundedRectAlpha(hdc, indicatorRect, 2, accentColor, 255, accentColor, 0, 0.0f);

    SetTextColor(hdc, tokens.textPrimary);
    HGDIOBJ oldFont = SelectObject(hdc, Theme::Font(Theme::FontSizeRole::Subheader));
    RECT titleRect = { rect.left + pillW + DpiScale(8), rect.top, rect.right, rect.bottom };
    DrawTextW(hdc, title, -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);

    if (subtitle && *subtitle) {
        SIZE titleSz{};
        GetTextExtentPoint32W(hdc, title, static_cast<int>(wcslen(title)), &titleSz);
        SelectObject(hdc, Theme::Font(Theme::FontSizeRole::Small));
        SetTextColor(hdc, accentColor);
        RECT subRect = { titleRect.left + titleSz.cx + DpiScale(10), rect.top, rect.right - DpiScale(68), rect.bottom };
        if (subRect.right > subRect.left + DpiScale(30)) {
            DrawTextW(hdc, subtitle, -1, &subRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
    }

    SelectObject(hdc, oldFont);

    // Subtle hairline separator under section header
    Gdiplus::Graphics g(hdc);
    Gdiplus::Pen linePen(ToGdip(tokens.borderCard, 130), 1.0f);
    g.DrawLine(&linePen, static_cast<float>(rect.left), static_cast<float>(rect.bottom),
               static_cast<float>(rect.right), static_cast<float>(rect.bottom));
}

} // namespace ModernTheme
