#include "UI.h"
#include "Theme.h"
#include "ModernTheme.h"
#include "PowerManager.h"
#include "GpuManager.h"
#include "CpuManager.h"
#include "DisplayManager.h"
#include "WindowsPowerManager.h"
#include "OptimusManager.h"
#include "LedManager.h"
#include "FanManager.h"
#include "Monitor.h"
#include "AudioVisualizer.h"
#include "ScreenAmbient.h"
#include <windowsx.h>
#include <uxtheme.h>
#include <algorithm>
#include <objidl.h>
using std::min;
using std::max;
#pragma warning(push)
#pragma warning(disable: 4458)
#include <gdiplus.h>
#pragma warning(pop)
#include <shellapi.h>
#include <strsafe.h>
#include <cmath>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "gdiplus.lib")

static UI* g_uiInstance = nullptr;
static UINT s_msgTaskbarCreated = 0;

static constexpr int kCompactLogicalW = 356;
static constexpr int kCompactLogicalH = 152;
static constexpr int kWindowLogicalW  = 1080;
static constexpr int kWindowLogicalH  = 780;

UI::UI() = default;

UI::~UI() {
    Shutdown();
}

HICON UI::CreateProceduralAppIcon(int sizePx) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(BITMAPV5HEADER);
    bi.bV5Width = sizePx;
    bi.bV5Height = -sizePx; // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    HDC screenDC = GetDC(nullptr);
    void* bits = nullptr;
    HBITMAP hColor = CreateDIBSection(screenDC, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDC);
    if (!hColor || !bits) return nullptr;

    memset(bits, 0, static_cast<size_t>(sizePx * sizePx * 4));

    {
        Gdiplus::Bitmap bmp(sizePx, sizePx, sizePx * 4, PixelFormat32bppARGB, static_cast<BYTE*>(bits));
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

        float s = static_cast<float>(sizePx);
        float pad = s * 0.06f;
        float rad = s * 0.24f;
        float w = s - pad * 2.0f;
        float d = rad * 2.0f;

        Gdiplus::GraphicsPath bgPath;
        bgPath.AddArc(pad, pad, d, d, 180.0f, 90.0f);
        bgPath.AddArc(pad + w - d, pad, d, d, 270.0f, 90.0f);
        bgPath.AddArc(pad + w - d, pad + w - d, d, d, 0.0f, 90.0f);
        bgPath.AddArc(pad, pad + w - d, d, d, 90.0f, 90.0f);
        bgPath.CloseFigure();

        Gdiplus::LinearGradientBrush bgBrush(
            Gdiplus::PointF(0.0f, 0.0f), Gdiplus::PointF(s, s),
            Gdiplus::Color(255, 16, 22, 34), Gdiplus::Color(255, 10, 14, 22));
        g.FillPath(&bgBrush, &bgPath);

        Gdiplus::Pen borderPen(Gdiplus::Color(240, 0, 210, 255), (std::max)(1.2f, s * 0.055f));
        g.DrawPath(&borderPen, &bgPath);

        // Crisp Cryo-Cyan lightning bolt emblem
        Gdiplus::PointF bolt[6] = {
            Gdiplus::PointF(s * 0.56f, s * 0.18f),
            Gdiplus::PointF(s * 0.28f, s * 0.53f),
            Gdiplus::PointF(s * 0.48f, s * 0.53f),
            Gdiplus::PointF(s * 0.42f, s * 0.82f),
            Gdiplus::PointF(s * 0.72f, s * 0.46f),
            Gdiplus::PointF(s * 0.52f, s * 0.46f)
        };
        Gdiplus::SolidBrush boltBrush(Gdiplus::Color(255, 0, 224, 255));
        g.FillPolygon(&boltBrush, bolt, 6);
    }

    HBITMAP hMask = CreateBitmap(sizePx, sizePx, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(hColor);
    DeleteObject(hMask);
    return hIcon;
}

void UI::LoadPreWindowSettings() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\PowerConfigurator", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD val = 0;
        DWORD size = sizeof(val);
        if (RegQueryValueExW(hKey, Theme::ThemeRegKey(), nullptr, nullptr, reinterpret_cast<BYTE*>(&val), &size) == ERROR_SUCCESS) {
            if (val <= static_cast<DWORD>(Theme::ThemeId::Legacy)) {
                Theme::SetTheme(nullptr, static_cast<Theme::ThemeId>(val));
            }
        }
        size = sizeof(val);
        if (RegQueryValueExW(hKey, L"WidgetCompact", nullptr, nullptr, reinterpret_cast<BYTE*>(&val), &size) == ERROR_SUCCESS) {
            m_compactMode = (val != 0);
        }
        size = sizeof(val);
        if (RegQueryValueExW(hKey, L"WidgetAlwaysOnTop", nullptr, nullptr, reinterpret_cast<BYTE*>(&val), &size) == ERROR_SUCCESS) {
            m_alwaysOnTop = (val != 0);
        }
        RegCloseKey(hKey);
    }
}

bool UI::Initialize(HINSTANCE hInstance, int nCmdShow,
                    PowerManager* powerMgr, GpuManager* gpuMgr,
                    CpuManager* cpuMgr, DisplayManager* displayMgr,
                    WindowsPowerManager* winPowerMgr, OptimusManager* optimusMgr,
                    LedManager* ledMgr, FanManager* fanMgr, Monitor* monitor) {
    m_hInstance = hInstance;
    m_powerMgr = powerMgr;
    m_gpuMgr = gpuMgr;
    m_cpuMgr = cpuMgr;
    m_displayMgr = displayMgr;
    m_winPowerMgr = winPowerMgr;
    m_optimusMgr = optimusMgr;
    m_ledMgr = ledMgr;
    m_fanMgr = fanMgr;
    m_monitor = monitor;
    m_isShutDown = false;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Gdiplus::GdiplusStartupInput gdipIn;
    Gdiplus::GdiplusStartup(&m_gdiplusToken, &gdipIn, nullptr);

    HDC hdc = GetDC(nullptr);
    m_dpiX = GetDeviceCaps(hdc, LOGPIXELSX);
    m_dpiY = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(nullptr, hdc);

    Theme::SetDpi(m_dpiY);
    Theme::Init();
    LoadPreWindowSettings(); // Pre-load theme & compact mode before window/font creation

    m_systemModelName = DetectSystemModelName();
    m_systemModelUpper = m_systemModelName;
    std::transform(m_systemModelUpper.begin(), m_systemModelUpper.end(), m_systemModelUpper.begin(), ::towupper);
    m_gpuCardTitle = (m_gpuMgr && m_gpuMgr->IsAvailable()) ? m_gpuMgr->GetShortDeviceTitle() : L"GRAPHICS GPU";

    // Auto-adapt default Performance GPU limit & Refresh Rate to the host machine's actual hardware capabilities!
    if (m_powerMgr) {
        if (m_gpuMgr && m_gpuMgr->IsAvailable()) {
            unsigned int minMw = 0, maxMw = 0, curMw = 0;
            if (m_gpuMgr->GetPowerLimitConstraintsMw(&minMw, &maxMw) && maxMw >= 35000 && maxMw <= 600000) {
                m_powerMgr->GetPerformanceProfileMutable().gpuPowerLimitMw = static_cast<int>(maxMw);
            } else if (m_gpuMgr->GetPowerLimitMw(&curMw) && curMw >= 35000) {
                m_powerMgr->GetPerformanceProfileMutable().gpuPowerLimitMw = static_cast<int>(curMw);
            }
        }
        if (m_displayMgr) {
            int dw = 1920, dh = 1080;
            m_displayMgr->GetCurrentResolution(&dw, &dh);
            int maxHz = m_displayMgr->GetMaxSupportedRefreshRate(dw, dh);
            int minHz = m_displayMgr->GetMinSupportedRefreshRate(dw, dh);
            if (maxHz > 0) m_powerMgr->GetPerformanceProfileMutable().refreshRateHz = maxHz;
            if (minHz > 0) m_powerMgr->GetBatteryProfileMutable().refreshRateHz = minHz;
        }
    }

    const auto& tokens = Theme::Tokens();
    m_customLedColor = RGB(0, 180, 255);
    m_customSecColor = tokens.accentSecondary;

    s_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    m_appIconBig   = CreateProceduralAppIcon(64);
    m_appIconSmall = CreateProceduralAppIcon(32);

    if (!RegisterWindowClass(hInstance)) return false;
    if (!CreateMainWindow(hInstance, nCmdShow)) return false;

    CreateControls();
    CreateTrayIcon();

    // Load persisted profiles, sliders, fan/LED/power preferences before applying initial hardware state
    LoadSettings();

    bool startOnAc = (m_powerMgr && m_powerMgr->IsOnAcPower());
    m_isPerformanceMode = startOnAc;
    if (m_powerMgr) {
        m_powerMgr->ApplyProfile(m_isPerformanceMode ? ProfileType::Performance : ProfileType::Battery);
    }

    if (m_monitor) {
        m_monitor->SetUiVisible(nCmdShow != SW_HIDE);
        m_monitor->Start();
    }

    return true;
}

void UI::EnsureBackbuffer(HDC refDC, int width, int height) {
    if (width <= 0 || height <= 0) return;
    if (m_backDC && m_backBmp && m_backW == width && m_backH == height) return;

    ReleaseBackbuffer();
    m_backDC = CreateCompatibleDC(refDC);
    m_backBmp = CreateCompatibleBitmap(refDC, width, height);
    m_backOldBmp = SelectObject(m_backDC, m_backBmp);
    m_backW = width;
    m_backH = height;
}

void UI::ReleaseBackbuffer() {
    if (m_backDC) {
        if (m_backOldBmp) {
            SelectObject(m_backDC, m_backOldBmp);
            m_backOldBmp = nullptr;
        }
        if (m_backBmp) {
            DeleteObject(m_backBmp);
            m_backBmp = nullptr;
        }
        DeleteDC(m_backDC);
        m_backDC = nullptr;
    }
    m_backW = 0;
    m_backH = 0;
}

void UI::Shutdown() {
    if (m_isShutDown) return;
    m_isShutDown = true;

    SaveSettings();
    DestroyTrayIcon();

    if (m_monitor) {
        m_monitor->Stop();
    }

    ReleaseBackbuffer();

    if (m_hCardHoverBrush) { DeleteObject(m_hCardHoverBrush); m_hCardHoverBrush = nullptr; }
    if (m_hCardBorderPen)  { DeleteObject(m_hCardBorderPen);  m_hCardBorderPen = nullptr; }

    if (m_appIconBig)   { DestroyIcon(m_appIconBig);   m_appIconBig = nullptr; }
    if (m_appIconSmall) { DestroyIcon(m_appIconSmall); m_appIconSmall = nullptr; }

    // Theme::Shutdown owns all cached HFONTs (including m_fontLarge) — no double-free!
    Theme::Shutdown();
    m_fontTitle = m_fontSemi = m_fontNormal = m_fontSmall = m_fontLarge = m_fontMonospace = nullptr;

    if (m_gdiplusToken) {
        Gdiplus::GdiplusShutdown(m_gdiplusToken);
        m_gdiplusToken = 0;
    }
}

int UI::RunMessageLoop() {
    MSG msg{};
    while (GetMessage(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessage(m_hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
    return static_cast<int>(msg.wParam);
}

bool UI::RegisterWindowClass(HINSTANCE hInstance) {
    WNDCLASSEXW wcex{};
    wcex.cbSize = sizeof(WNDCLASSEXW);
    wcex.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wcex.lpfnWndProc = StaticWndProc;
    wcex.cbClsExtra = 0;
    wcex.cbWndExtra = sizeof(LONG_PTR);
    wcex.hInstance = hInstance;
    wcex.hIcon = m_appIconBig ? m_appIconBig : LoadIcon(nullptr, IDI_APPLICATION);
    wcex.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wcex.hbrBackground = nullptr;
    wcex.lpszMenuName = nullptr;
    wcex.lpszClassName = L"PowerConfiguratorWindow";
    wcex.hIconSm = m_appIconSmall ? m_appIconSmall : LoadIcon(nullptr, IDI_APPLICATION);

    return RegisterClassExW(&wcex) != 0;
}

RECT UI::LayoutToClient(RECT r) const {
    if (!m_compactMode && m_scrollY != 0) {
        OffsetRect(&r, 0, -m_scrollY);
    }
    return r;
}

COLORREF UI::GetLedPresetColor(int index) const {
    switch (index) {
        case 0: return RGB(0, 180, 255);   // Alien Cyan
        case 1: return RGB(0, 64, 255);    // Deep Blue
        case 2: return RGB(255, 0, 51);    // Neon Red
        case 3: return RGB(0, 255, 102);   // Emerald Green
        case 4: return RGB(255, 0, 128);   // Cyber Magenta
        case 5: return RGB(255, 204, 0);   // Solar Yellow
        case 6: return RGB(255, 102, 0);   // Amber Orange
        case 7: return RGB(255, 255, 255); // Pure White
        case 8: return m_customLedColor;   // Custom RGB
        default: return RGB(0, 180, 255);
    }
}

LRESULT CALLBACK UI::ButtonSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData) {
    UI* pUi = reinterpret_cast<UI*>(dwRefData);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            if (pUi && pUi->m_hoveredButton != hwnd) {
                HWND oldHover = pUi->m_hoveredButton;
                pUi->m_hoveredButton = hwnd;
                if (oldHover && IsWindow(oldHover)) InvalidateRect(oldHover, nullptr, FALSE);
                InvalidateRect(hwnd, nullptr, FALSE);

                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            break;
        }
        case WM_MOUSELEAVE: {
            if (pUi && pUi->m_hoveredButton == hwnd) {
                pUi->m_hoveredButton = nullptr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK UI::CheckboxSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData) {
    UI* pUi = reinterpret_cast<UI*>(dwRefData);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;

            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, (std::max)(1, w), (std::max)(1, h));
            HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

            const auto& tokens = Theme::Tokens();
            bool onHeader = (pUi && (hwnd == pUi->m_chkAutoPower || hwnd == pUi->m_chkStartup));
            COLORREF bg = onHeader ? tokens.bgWindow : tokens.bgCard;
            FillRect(memDC, &rc, Theme::Brush(bg));

            bool isChecked = (SendMessage(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED);
            bool isHovered = (pUi && pUi->m_hoveredButton == hwnd);

            int swW = pUi ? pUi->ScaleX(32) : 32;
            int swH = pUi ? pUi->ScaleY(17) : 17;
            int swY = (h - swH) / 2;
            RECT rSwitch = { 0, swY, swW, swY + swH };

            ModernTheme::DrawToggleSwitch(memDC, rSwitch, isChecked, isHovered, tokens.accentPrimary);

            wchar_t text[128] = { 0 };
            GetWindowTextW(hwnd, text, 128);
            if (text[0]) {
                SetBkMode(memDC, TRANSPARENT);
                SetTextColor(memDC, (isHovered || isChecked) ? tokens.textPrimary : tokens.textSecondary);
                HGDIOBJ oldFont = SelectObject(memDC, Theme::Font(Theme::FontSizeRole::Body));
                int textLeft = swW + (pUi ? pUi->ScaleX(8) : 8);
                RECT rText = { textLeft, 0, rc.right, rc.bottom };
                DrawTextW(memDC, text, -1, &rText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(memDC, oldFont);
            }

            BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (pUi && pUi->m_hoveredButton != hwnd) {
                HWND oldHover = pUi->m_hoveredButton;
                pUi->m_hoveredButton = hwnd;
                if (oldHover && IsWindow(oldHover)) InvalidateRect(oldHover, nullptr, FALSE);
                InvalidateRect(hwnd, nullptr, FALSE);

                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            break;
        }

        case WM_MOUSELEAVE: {
            if (pUi && pUi->m_hoveredButton == hwnd) {
                pUi->m_hoveredButton = nullptr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }

        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_KEYUP: {
            LRESULT res = DefSubclassProc(hwnd, msg, wParam, lParam);
            InvalidateRect(hwnd, nullptr, FALSE);
            return res;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK UI::ComboSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData) {
    UI* pUi = reinterpret_cast<UI*>(dwRefData);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_MOUSEMOVE: {
            if (pUi && pUi->m_hoveredCombo != hwnd) {
                HWND old = pUi->m_hoveredCombo;
                pUi->m_hoveredCombo = hwnd;
                if (old && IsWindow(old)) InvalidateRect(old, nullptr, FALSE);
                InvalidateRect(hwnd, nullptr, FALSE);
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
            }
            break;
        }

        case WM_MOUSELEAVE: {
            if (pUi && pUi->m_hoveredCombo == hwnd) {
                pUi->m_hoveredCombo = nullptr;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;

            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, (std::max)(1, w), (std::max)(1, h));
            HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

            const auto& tokens = Theme::Tokens();
            FillRect(memDC, &rc, Theme::Brush(tokens.bgCard));

            bool isEnabled = IsWindowEnabled(hwnd) != FALSE;
            bool isDropped = (SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != FALSE);
            bool isHovered = isEnabled && (pUi && pUi->m_hoveredCombo == hwnd);

            COLORREF fillCol = !isEnabled ? tokens.bgCard : (isHovered || isDropped ? tokens.bgCardHover : tokens.bgControl);
            COLORREF borderCol = isDropped ? tokens.accentPrimary : (isHovered ? tokens.borderCardHover : tokens.borderCard);
            int rad = pUi ? pUi->ScaleX(tokens.cornerRadiusButton > 0 ? tokens.cornerRadiusButton : 5) : 6;

            ModernTheme::FillRoundedRectAlpha(memDC, rc, rad, fillCol, isEnabled ? 255 : 140,
                                              borderCol, isEnabled ? 255 : 120, isDropped ? 1.5f : 1.0f);

            int padX = pUi ? pUi->ScaleX(10) : 10;
            int chevronSpace = pUi ? pUi->ScaleX(24) : 24;
            int textLeft = padX;

            int sel = static_cast<int>(SendMessageW(hwnd, CB_GETCURSEL, 0, 0));
            if (pUi && hwnd == pUi->m_comboLedColor && sel >= 0) {
                int dotSz = pUi->ScaleX(10);
                int dotY = (h - dotSz) / 2;
                COLORREF swatchCol = pUi->GetLedPresetColor(sel);
                Gdiplus::Graphics g(memDC);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                Gdiplus::SolidBrush sb(Gdiplus::Color(255, GetRValue(swatchCol), GetGValue(swatchCol), GetBValue(swatchCol)));
                Gdiplus::Pen sp(Gdiplus::Color(160, 255, 255, 255), 1.0f);
                g.FillEllipse(&sb, static_cast<float>(padX), static_cast<float>(dotY), static_cast<float>(dotSz), static_cast<float>(dotSz));
                g.DrawEllipse(&sp, static_cast<float>(padX), static_cast<float>(dotY), static_cast<float>(dotSz), static_cast<float>(dotSz));
                textLeft += dotSz + pUi->ScaleX(8);
            }

            if (sel >= 0) {
                wchar_t itemText[128] = { 0 };
                if (SendMessageW(hwnd, CB_GETLBTEXT, sel, reinterpret_cast<LPARAM>(itemText)) != CB_ERR) {
                    SetBkMode(memDC, TRANSPARENT);
                    SetTextColor(memDC, isEnabled ? tokens.textPrimary : tokens.textMuted);
                    HGDIOBJ oldFont = SelectObject(memDC, Theme::Font(Theme::FontSizeRole::Body));
                    RECT rText = { textLeft, 0, w - chevronSpace, h };
                    DrawTextW(memDC, itemText, -1, &rText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                    SelectObject(memDC, oldFont);
                }
            }

            // Crisp antialiased dropdown chevron
            {
                Gdiplus::Graphics g(memDC);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                COLORREF chevCol = !isEnabled ? tokens.textMuted : (isDropped || isHovered ? tokens.accentPrimary : tokens.textSecondary);
                Gdiplus::Pen chevPen(Gdiplus::Color(255, GetRValue(chevCol), GetGValue(chevCol), GetBValue(chevCol)), 1.6f);
                chevPen.SetStartCap(Gdiplus::LineCapRound);
                chevPen.SetEndCap(Gdiplus::LineCapRound);
                float cx = static_cast<float>(w - (pUi ? pUi->ScaleX(13) : 13));
                float cy = static_cast<float>(h) * 0.5f;
                float arm = static_cast<float>(pUi ? pUi->ScaleX(4) : 4);
                if (isDropped) {
                    g.DrawLine(&chevPen, cx - arm, cy + arm * 0.5f, cx, cy - arm * 0.5f);
                    g.DrawLine(&chevPen, cx, cy - arm * 0.5f, cx + arm, cy + arm * 0.5f);
                } else {
                    g.DrawLine(&chevPen, cx - arm, cy - arm * 0.4f, cx, cy + arm * 0.6f);
                    g.DrawLine(&chevPen, cx, cy + arm * 0.6f, cx + arm, cy - arm * 0.4f);
                }
            }

            BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK UI::SliderSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR /*uIdSubclass*/, DWORD_PTR dwRefData) {
    UI* pUi = reinterpret_cast<UI*>(dwRefData);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEMOVE: {
            if (pUi) {
                if (auto* s = pUi->GetSliderAnimState(hwnd)) {
                    if (!s->isHovered) {
                        s->isHovered = true;
                        InvalidateRect(hwnd, nullptr, FALSE);
                        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                        TrackMouseEvent(&tme);
                    }
                }
            }
            break;
        }
        case WM_MOUSELEAVE: {
            if (pUi) {
                if (auto* s = pUi->GetSliderAnimState(hwnd)) {
                    if (s->isHovered) {
                        s->isHovered = false;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
            }
            break;
        }
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT UI::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        CREATESTRUCT* pcs = reinterpret_cast<CREATESTRUCT*>(lParam);
        UI* pUi = static_cast<UI*>(pcs->lpCreateParams);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pUi));
        pUi->m_hwnd = hwnd;
        g_uiInstance = pUi;
    }
    UI* pUi = reinterpret_cast<UI*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
    return pUi ? pUi->WndProc(hwnd, msg, wParam, lParam) : DefWindowProc(hwnd, msg, wParam, lParam);
}

LRESULT UI::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == s_msgTaskbarCreated || (s_msgTaskbarCreated == 0 && msg == RegisterWindowMessageW(L"TaskbarCreated"))) {
        if (s_msgTaskbarCreated == 0) s_msgTaskbarCreated = msg;
        CreateTrayIcon();
        return 0;
    }

    switch (msg) {
        case WM_APP_SHOW_EXISTING:
            ShowWindow(m_hwnd, SW_RESTORE);
            SetForegroundWindow(m_hwnd);
            if (m_monitor) m_monitor->SetUiVisible(true);
            return 0;

        case WM_SHOWWINDOW:
            if (m_monitor) {
                m_monitor->SetUiVisible(wParam != FALSE);
            }
            break;

        case WM_DISPLAYCHANGE:
            if (m_monitor) {
                m_monitor->NotifyDisplayOrPowerChanged();
            }
            break;

        case WM_POWERBROADCAST:
            if (m_powerMgr) {
                m_powerMgr->OnPowerBroadcast(wParam, lParam);
            }
            if (m_monitor) {
                m_monitor->NotifyDisplayOrPowerChanged();
            }
            if (m_autoLedEnabled && m_ledMgr && m_powerMgr) {
                if (m_powerMgr->IsOnAcPower()) {
                    m_ledMgr->ApplyPerformanceMode();
                } else {
                    m_ledMgr->ApplyBatteryMode();
                }
            }
            return TRUE;

        case WM_APP_METRICS_UPDATED:
            if (m_monitor) {
                UpdateMetrics(m_monitor->GetLatestMetrics());
            }
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            OnPaint(hdc, ps.rcPaint);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DPICHANGED: {
            const RECT* suggestedRect = reinterpret_cast<const RECT*>(lParam);
            m_dpiX = LOWORD(wParam);
            m_dpiY = HIWORD(wParam);
            Theme::SetDpi(m_dpiY);
            Theme::RebuildGdiCache();
            RefreshFonts();
            ReleaseBackbuffer();

            SetWindowPos(hwnd, nullptr, suggestedRect->left, suggestedRect->top,
                         suggestedRect->right - suggestedRect->left,
                         suggestedRect->bottom - suggestedRect->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);

            RECT clientRect;
            GetClientRect(hwnd, &clientRect);
            const auto& metrics = Theme::ScaledMetrics(m_dpiX);
            m_layout = Layout::Compute(clientRect.right - clientRect.left, clientRect.bottom - clientRect.top, metrics, m_compactMode, m_dpiX);
            m_contentHeight = m_layout.totalContentHeight;
            LayoutControls();
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            return 0;
        }

        case WM_SIZE:
            OnSize(static_cast<UINT>(wParam), LOWORD(lParam), HIWORD(lParam));
            return 0;

        case WM_TIMER:
            OnTimer(wParam);
            return 0;

        case WM_COMMAND:
            OnCommand(wParam, lParam);
            return 0;

        case WM_NOTIFY: {
            LRESULT lRes = 0;
            if (OnNotify(wParam, lParam, &lRes)) {
                return lRes;
            }
            return DefWindowProc(hwnd, msg, wParam, lParam);
        }

        case WM_HSCROLL:
            OnHScroll(wParam, lParam);
            return 0;

        case WM_VSCROLL:
            OnVScroll(wParam, lParam);
            return 0;

        case WM_MOUSEWHEEL:
            OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;

        case WM_MEASUREITEM: {
            LPMEASUREITEMSTRUCT lpmis = reinterpret_cast<LPMEASUREITEMSTRUCT>(lParam);
            if (lpmis && lpmis->CtlType == ODT_COMBOBOX) {
                lpmis->itemHeight = static_cast<UINT>(ScaleY(24));
                return TRUE;
            }
            break;
        }

        case WM_CTLCOLORDLG:
            return reinterpret_cast<INT_PTR>(Theme::Brush(Theme::Tokens().bgWindow));

        case WM_CTLCOLORSTATIC: {
            HDC hdcStatic = reinterpret_cast<HDC>(wParam);
            HWND hCtl = reinterpret_cast<HWND>(lParam);
            const auto& tokens = Theme::Tokens();

            bool isMutedDesc = (hCtl == m_lblGpuModeDesc || hCtl == m_lblFanStatus || hCtl == m_lblRefreshStatus);
            bool isValueHighlight = (hCtl == m_lblCpuWatts || hCtl == m_lblGpuWatts || hCtl == m_lblCpuMinVal || hCtl == m_lblCpuMaxVal);
            SetTextColor(hdcStatic, isMutedDesc ? tokens.textSecondary : (isValueHighlight ? tokens.textPrimary : tokens.textSecondary));

            bool onHeader = (hCtl == m_chkAutoPower || hCtl == m_chkStartup);
            COLORREF bg = onHeader ? tokens.bgWindow : tokens.bgCard;
            SetBkColor(hdcStatic, bg);
            return reinterpret_cast<INT_PTR>(Theme::Brush(bg));
        }

        case WM_CTLCOLORBTN: {
            HDC hdcBtn = reinterpret_cast<HDC>(wParam);
            HWND hCtl = reinterpret_cast<HWND>(lParam);
            const auto& tokens = Theme::Tokens();
            SetTextColor(hdcBtn, tokens.textPrimary);
            bool onHeader = (hCtl == m_chkAutoPower || hCtl == m_chkStartup ||
                             hCtl == m_btnProfileToggle || hCtl == m_btnCompact || hCtl == m_btnTheme);
            COLORREF bg = onHeader ? tokens.bgWindow : tokens.bgCard;
            SetBkColor(hdcBtn, bg);
            return reinterpret_cast<INT_PTR>(Theme::Brush(bg));
        }

        case WM_CTLCOLORLISTBOX: {
            HDC hdcList = reinterpret_cast<HDC>(wParam);
            HWND hList = reinterpret_cast<HWND>(lParam);
            if (hList) {
                SetWindowTheme(hList, (Theme::Current() == Theme::ThemeId::Solarized) ? L"Explorer" : L"DarkMode_Explorer", nullptr);
            }
            const auto& tokens = Theme::Tokens();
            SetTextColor(hdcList, tokens.textPrimary);
            SetBkColor(hdcList, tokens.bgOverlay);
            return reinterpret_cast<INT_PTR>(Theme::Brush(tokens.bgOverlay));
        }

        case WM_CTLCOLOREDIT: {
            HDC hdcEdit = reinterpret_cast<HDC>(wParam);
            const auto& tokens = Theme::Tokens();
            SetTextColor(hdcEdit, tokens.textPrimary);
            SetBkColor(hdcEdit, tokens.bgControl);
            return reinterpret_cast<INT_PTR>(Theme::Brush(tokens.bgControl));
        }

        case WM_DRAWITEM: {
            LPDRAWITEMSTRUCT pDIS = reinterpret_cast<LPDRAWITEMSTRUCT>(lParam);
            if (!pDIS) return FALSE;
            const auto& tokens = Theme::Tokens();

            // Dark Owner-Drawn ComboBox popup rows
            if (pDIS->CtlType == ODT_COMBOBOX) {
                if (pDIS->itemID == static_cast<UINT>(-1)) return TRUE;

                bool isSel = (pDIS->itemState & ODS_SELECTED) != 0;
                COLORREF rowBg = isSel ? tokens.bgCardHover : tokens.bgOverlay;
                FillRect(pDIS->hDC, &pDIS->rcItem, Theme::Brush(rowBg));

                if (isSel) {
                    RECT bar = { pDIS->rcItem.left + ScaleX(2), pDIS->rcItem.top + ScaleY(3),
                                 pDIS->rcItem.left + ScaleX(5), pDIS->rcItem.bottom - ScaleY(3) };
                    ModernTheme::FillRoundedRectAlpha(pDIS->hDC, bar, 2, tokens.accentPrimary, 255, tokens.accentPrimary, 0, 0.0f);
                }

                int textLeft = pDIS->rcItem.left + ScaleX(10);
                if (pDIS->CtlID == IDC_COMBO_LED_COLOR) {
                    int dotSz = ScaleX(10);
                    int dotY = pDIS->rcItem.top + (pDIS->rcItem.bottom - pDIS->rcItem.top - dotSz) / 2;
                    COLORREF sc = GetLedPresetColor(static_cast<int>(pDIS->itemID));
                    Gdiplus::Graphics g(pDIS->hDC);
                    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                    Gdiplus::SolidBrush sb(Gdiplus::Color(255, GetRValue(sc), GetGValue(sc), GetBValue(sc)));
                    g.FillEllipse(&sb, static_cast<float>(textLeft), static_cast<float>(dotY),
                                  static_cast<float>(dotSz), static_cast<float>(dotSz));
                    textLeft += dotSz + ScaleX(8);
                }

                wchar_t buf[128] = { 0 };
                if (SendMessageW(pDIS->hwndItem, CB_GETLBTEXT, pDIS->itemID, reinterpret_cast<LPARAM>(buf)) != CB_ERR) {
                    SetBkMode(pDIS->hDC, TRANSPARENT);
                    SetTextColor(pDIS->hDC, isSel ? tokens.textPrimary : tokens.textSecondary);
                    HGDIOBJ oldFont = SelectObject(pDIS->hDC, Theme::Font(Theme::FontSizeRole::Body));
                    RECT rText = { textLeft, pDIS->rcItem.top, pDIS->rcItem.right - ScaleX(8), pDIS->rcItem.bottom };
                    DrawTextW(pDIS->hDC, buf, -1, &rText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                    SelectObject(pDIS->hDC, oldFont);
                }
                return TRUE;
            }

            // Unified Owner-Drawn Buttons (handles EVERY button cleanly including Sync FX & Pin!)
            if (pDIS->CtlType == ODT_BUTTON) {
                bool isPressed = (pDIS->itemState & ODS_SELECTED) != 0;
                bool isHovered = (pDIS->hwndItem == m_hoveredButton);
                bool isFocused = (pDIS->itemState & ODS_FOCUS) != 0;

                if (pDIS->CtlID == IDC_PROFILE_TOGGLE) {
                    COLORREF accentColor = m_isPerformanceMode ? tokens.accentPrimary : tokens.accentWarning;
                    ModernTheme::DrawModernPillToggle(pDIS->hDC, pDIS->rcItem,
                        L"Eco Saver", L"Performance",
                        m_isPerformanceMode, accentColor);
                    if (isFocused) {
                        RECT focusRect = pDIS->rcItem;
                        InflateRect(&focusRect, -1, -1);
                        ModernTheme::FillRoundedRectAlpha(pDIS->hDC, focusRect, ScaleX(8), CLR_INVALID, 0, tokens.borderFocus, 200, 1.5f);
                    }
                    return TRUE;
                }

                wchar_t text[64] = { 0 };
                GetWindowTextW(pDIS->hwndItem, text, 64);

                bool isSelected = false;
                bool isSolidCTA = false;
                COLORREF accent = tokens.accentPrimary;

                switch (pDIS->CtlID) {
                    case IDC_BTN_APPLY: {
                        bool isDirty = (m_currentCpuWatts != m_appliedCpuWatts || m_currentGpuWatts != m_appliedGpuWatts);
                        isSelected = isDirty;
                        isSolidCTA = isDirty;
                        accent = isDirty ? tokens.accentPrimary : tokens.accentSuccess;
                        break;
                    }
                    case IDC_BTN_FAN_SILENT:
                        isSelected = (m_activeFanPreset == FanPreset::Silent);
                        accent = tokens.accentPrimary;
                        break;
                    case IDC_BTN_FAN_BALANCED:
                        isSelected = (m_activeFanPreset == FanPreset::Balanced);
                        accent = tokens.accentPrimary;
                        break;
                    case IDC_BTN_FAN_COOL:
                        isSelected = (m_activeFanPreset == FanPreset::Cool);
                        accent = tokens.accentPrimary;
                        break;
                    case IDC_BTN_FAN_MAX:
                        isSelected = (m_activeFanPreset == FanPreset::Max);
                        accent = tokens.accentWarning;
                        break;
                    case IDC_RDO_GPU_AUTO:
                        isSelected = (m_activeGpuMode == GpuMode::Auto);
                        accent = tokens.accentGpu;
                        break;
                    case IDC_RDO_GPU_INTEGRATED:
                        isSelected = (m_activeGpuMode == GpuMode::IntegratedOnly);
                        accent = tokens.accentSuccess;
                        break;
                    case IDC_RDO_GPU_HYBRID:
                        isSelected = (m_activeGpuMode == GpuMode::Hybrid);
                        accent = tokens.accentGpu;
                        break;
                    case IDC_RDO_GPU_DISCRETE:
                        isSelected = (m_activeGpuMode == GpuMode::DiscreteOnly);
                        accent = tokens.accentWarning;
                        break;
                    case IDC_BTN_LED_APPLY:
                        isSelected = true;
                        isSolidCTA = false;
                        accent = tokens.accentLed;
                        break;
                    case IDC_BTN_LED_PICK_COLOR:
                        accent = m_customLedColor;
                        break;
                    case IDC_BTN_LED_ON:
                    case IDC_BTN_LED_RESTORE:
                        accent = tokens.accentPrimary;
                        break;
                    case IDC_BTN_LED_OFF:
                        accent = tokens.accentDanger;
                        break;
                    case IDC_BTN_LED_RAINBOW:
                    case IDC_BTN_LED_FETCH:
                        accent = tokens.accentLed;
                        break;
                    case IDC_BTN_CLOSE:
                        wcscpy_s(text, L"\u2715");
                        accent = tokens.accentDanger;
                        break;
                    case IDC_BTN_COMPACT:
                        wcscpy_s(text, m_compactMode ? L"EXPAND" : L"MINI");
                        accent = tokens.accentSecondary;
                        break;
                    case IDC_BTN_PIN:
                        wcscpy_s(text, L"PIN");
                        isSelected = m_alwaysOnTop;
                        accent = tokens.accentPrimary;
                        break;
                    case IDC_BTN_THEME_CYCLE:
                        wcscpy_s(text, L"THEME");
                        accent = tokens.accentPrimary;
                        break;
                    default:
                        if (pDIS->CtlID >= IDC_BTN_THEME_0 && pDIS->CtlID <= IDC_BTN_THEME_4) {
                            int themeIdx = pDIS->CtlID - IDC_BTN_THEME_0;
                            isSelected = (static_cast<int>(Theme::Current()) == themeIdx);
                            if (themeIdx == 0) accent = RGB(255, 0, 168);
                            else if (themeIdx == 1) accent = RGB(0, 210, 255);
                            else if (themeIdx == 2) accent = RGB(124, 92, 255);
                            else if (themeIdx == 3) accent = RGB(255, 176, 0);
                            else if (themeIdx == 4) accent = RGB(38, 139, 210);
                        }
                        break;
                }

                // Clear header button corners with bgWindow when positioned in top command bar
                if (pDIS->CtlID == IDC_BTN_COMPACT || pDIS->CtlID == IDC_BTN_THEME_CYCLE ||
                    pDIS->CtlID == IDC_BTN_CLOSE || pDIS->CtlID == IDC_BTN_PIN) {
                    FillRect(pDIS->hDC, &pDIS->rcItem, Theme::Brush(m_compactMode ? tokens.bgControl : tokens.bgWindow));
                }

                ModernTheme::DrawModernButton(pDIS->hDC, pDIS->rcItem, text, isHovered, isPressed, isSelected, accent, isSolidCTA);

                if (isFocused) {
                    RECT focusRect = pDIS->rcItem;
                    InflateRect(&focusRect, -1, -1);
                    ModernTheme::FillRoundedRectAlpha(pDIS->hDC, focusRect, ScaleX(tokens.cornerRadiusButton), CLR_INVALID, 0, tokens.borderFocus, 200, 1.5f);
                }
                return TRUE;
            }
            return DefWindowProc(hwnd, msg, wParam, lParam);
        }

        case WM_SYSCOMMAND:
            if ((wParam & 0xFFF0) == SC_MINIMIZE) {
                ShowWindow(m_hwnd, SW_HIDE);
                if (m_monitor) m_monitor->SetUiVisible(false);
                return 0;
            }
            return DefWindowProc(hwnd, msg, wParam, lParam);

        case WM_SETCURSOR: {
            HWND hTarget = reinterpret_cast<HWND>(wParam);
            if (hTarget != hwnd && hTarget != nullptr) {
                wchar_t className[32] = { 0 };
                GetClassNameW(hTarget, className, 32);
                if (_wcsicmp(className, L"BUTTON") == 0 || _wcsicmp(className, TRACKBAR_CLASSW) == 0 || _wcsicmp(className, L"COMBOBOX") == 0) {
                    SetCursor(LoadCursor(nullptr, IDC_HAND));
                    return TRUE;
                }
            }
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                POINT ptLayout = { pt.x, pt.y + (m_compactMode ? 0 : m_scrollY) };
                const auto& L = m_layout;
                if (L.clientWidth > 0 && (m_compactMode || pt.y >= L.rHeaderBar.bottom)) {
                    bool overCard = PtInRect(&L.rCardCpu, ptLayout) || PtInRect(&L.rCardGpu, ptLayout) ||
                                    PtInRect(&L.rCardPower, ptLayout) || PtInRect(&L.rCardFan, ptLayout);
                    if (overCard) {
                        SetCursor(LoadCursor(nullptr, IDC_HAND));
                        return TRUE;
                    }
                }
            }
            return DefWindowProc(hwnd, msg, wParam, lParam);
        }

        case WM_NCHITTEST: {
            if (m_borderless) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);

                RECT grabRect = { 0, 0, 0, 0 };
                if (m_compactMode && m_layout.clientWidth > 0) {
                    grabRect = m_layout.rCompactGrab;
                } else {
                    RECT client;
                    GetClientRect(hwnd, &client);
                    grabRect = { 0, 0, client.right, ScaleY(34) };
                }

                if (PtInRect(&grabRect, pt)) {
                    HWND hChild = ChildWindowFromPoint(hwnd, pt);
                    if (hChild == nullptr || hChild == hwnd) {
                        return HTCAPTION;
                    }
                }
            }
            return DefWindowProc(hwnd, msg, wParam, lParam);
        }

        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);

            int x = GET_X_LPARAM(lParam);
            int y = GET_Y_LPARAM(lParam);
            POINT pt = { x, y + (m_compactMode ? 0 : m_scrollY) };

            int newHovered = -1;
            const auto& L = m_layout;
            if (L.clientWidth > 0 && (m_compactMode || y >= L.rHeaderBar.bottom)) {
                if (PtInRect(&L.rCardCpu, pt)) newHovered = 0;
                else if (PtInRect(&L.rCardGpu, pt)) newHovered = 1;
                else if (PtInRect(&L.rCardPower, pt)) newHovered = 2;
                else if (PtInRect(&L.rCardFan, pt)) newHovered = 3;
            }

            if (newHovered != m_hoveredCard) {
                m_hoveredCard = newHovered;
                if (L.clientWidth > 0) {
                    RECT telemetryRect = LayoutToClient(L.rTelemetry);
                    InvalidateRect(m_hwnd, &telemetryRect, FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE: {
            if (m_hoveredCard != -1) {
                m_hoveredCard = -1;
                const auto& L = m_layout;
                if (L.clientWidth > 0) {
                    RECT telemetryRect = LayoutToClient(L.rTelemetry);
                    InvalidateRect(m_hwnd, &telemetryRect, FALSE);
                }
            }
            return 0;
        }

        case WM_CLOSE:
            ShowWindow(m_hwnd, SW_HIDE);
            if (m_monitor) m_monitor->SetUiVisible(false);
            return 0;

        case WM_DESTROY:
            g_uiInstance = nullptr;
            PostQuitMessage(0);
            return 0;

        case WM_NCDESTROY:
            g_uiInstance = nullptr;
            return 0;

        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            if (m_compactMode) {
                mmi->ptMinTrackSize.x = ScaleX(kCompactLogicalW);
                mmi->ptMinTrackSize.y = ScaleY(kCompactLogicalH);
            } else {
                mmi->ptMinTrackSize.x = ScaleX(520);
                mmi->ptMinTrackSize.y = ScaleY(460);
            }
            return 0;
        }

        case WM_TRAYICON:
            if (lParam == WM_RBUTTONUP) {
                POINT pt;
                GetCursorPos(&pt);
                ShowTrayMenu(pt);
            } else if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                ToggleWindowVisibility();
            }
            return 0;

        default:
            return DefWindowProc(hwnd, msg, wParam, lParam);
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

bool UI::CreateMainWindow(HINSTANCE hInstance, int nCmdShow) {
    m_borderless = m_compactMode;

    RECT workArea{};
    SystemParametersInfo(SPI_GETWORKAREA, 0, &workArea, 0);
    int screenW = workArea.right - workArea.left;
    int screenH = workArea.bottom - workArea.top;

    const int clientWidth = m_compactMode ? ScaleX(kCompactLogicalW) :
        ((screenW >= 1200) ? (std::min)(ScaleX(kWindowLogicalW), screenW - 36) : (std::min)(ScaleX(580), screenW - 36));
    const int clientHeight = m_compactMode ? ScaleY(kCompactLogicalH) :
        (std::min)(ScaleY(kWindowLogicalH), screenH - 56);

    DWORD style = m_compactMode ?
        (WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN) :
        (WS_OVERLAPPEDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_VSCROLL);

    DWORD exStyle = m_compactMode ?
        (WS_EX_TOOLWINDOW | (m_alwaysOnTop ? WS_EX_TOPMOST : 0)) :
        (WS_EX_APPWINDOW | (m_alwaysOnTop ? WS_EX_TOPMOST : 0));

    RECT rect = { 0, 0, clientWidth, clientHeight };
    AdjustWindowRectEx(&rect, style, FALSE, exStyle);

    int winW = rect.right - rect.left;
    int winH = rect.bottom - rect.top;
    int posX = workArea.left + (std::max)(0, (screenW - winW) / 2);
    int posY = workArea.top + (std::max)(0, (screenH - winH) / 2);

    std::wstring winTitle = L"Power Configurator \u2014 " + m_systemModelName;
    m_hwnd = CreateWindowExW(
        exStyle,
        L"PowerConfiguratorWindow",
        winTitle.c_str(),
        style,
        posX, posY,
        winW, winH,
        nullptr, nullptr, hInstance, this);

    if (!m_hwnd) return false;

    if (m_appIconBig)   SendMessageW(m_hwnd, WM_SETICON, ICON_BIG,   reinterpret_cast<LPARAM>(m_appIconBig));
    if (m_appIconSmall) SendMessageW(m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(m_appIconSmall));

    // Apply dark Windows 11 scrollbar & DWM fused caption chrome
    SetWindowTheme(m_hwnd, (Theme::Current() == Theme::ThemeId::Solarized) ? L"Explorer" : L"DarkMode_Explorer", nullptr);
    Theme::SetTheme(m_hwnd, Theme::Current());

    UINT winDpi = GetDpiForWindow(m_hwnd);
    if (winDpi > 0) {
        m_dpiX = m_dpiY = winDpi;
        Theme::SetDpi(m_dpiY);
    }

    RECT clientRect;
    GetClientRect(m_hwnd, &clientRect);
    const auto& metrics = Theme::ScaledMetrics(m_dpiX);
    m_layout = Layout::Compute(clientRect.right - clientRect.left, clientRect.bottom - clientRect.top, metrics, m_compactMode, m_dpiX);
    m_contentHeight = m_layout.totalContentHeight;

    if (nCmdShow != SW_HIDE) {
        ShowWindow(m_hwnd, nCmdShow);
        UpdateWindow(m_hwnd);
    }
    return true;
}

void UI::RefreshFonts() {
    m_fontTitle     = Theme::Font(Theme::FontSizeRole::Title);
    m_fontSemi      = Theme::Font(Theme::FontSizeRole::Subheader);
    m_fontNormal    = Theme::Font(Theme::FontSizeRole::Body);
    m_fontSmall     = Theme::Font(Theme::FontSizeRole::Small);
    m_fontMonospace = Theme::Font(Theme::FontSizeRole::Mono);
    m_fontLarge     = Theme::Font(Theme::FontSizeRole::Metric);

    HWND bodyControls[] = {
        m_chkAutoPower, m_chkStartup,
        m_lblCpuTitle, m_lblCpuWatts, m_lblGpuTitle, m_lblGpuWatts,
        m_chkAutoFan, m_lblFanStatus,
        m_chkAutoRefresh, m_comboRefreshRate,
        m_comboLedZone, m_comboLedMode, m_comboLedColor,
        m_lblLedBrightness, m_lblLedSpeed, m_chkAutoLed,
        m_lblPowerMode, m_comboPowerMode,
        m_lblSleep, m_comboSleep,
        m_lblDisplayTimeout, m_comboDisplayTimeout,
        m_lblCpuMinTitle, m_lblCpuMinVal,
        m_lblCpuMaxTitle, m_lblCpuMaxVal
    };
    for (HWND h : bodyControls) {
        if (h) SetControlFont(h, m_fontNormal);
    }

    if (m_lblGpuModeDesc)   SetControlFont(m_lblGpuModeDesc, m_fontSmall);
    if (m_lblRefreshStatus) SetControlFont(m_lblRefreshStatus, m_fontSmall);

    bool isLight = (Theme::Current() == Theme::ThemeId::Solarized);
    if (m_hwnd) {
        SetWindowTheme(m_hwnd, isLight ? L"Explorer" : L"DarkMode_Explorer", nullptr);
    }

    HWND combos[] = {
        m_comboRefreshRate, m_comboLedZone, m_comboLedMode, m_comboLedColor,
        m_comboPowerMode, m_comboSleep, m_comboDisplayTimeout
    };
    int closedFaceH = ScaleY(22);
    int dropRowH    = ScaleY(24);
    for (HWND hc : combos) {
        if (hc) {
            SetWindowTheme(hc, isLight ? L"CFD" : L"DarkMode_CFD", nullptr);
            SendMessageW(hc, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), closedFaceH);
            SendMessageW(hc, CB_SETITEMHEIGHT, 0, dropRowH);
        }
    }
}

void UI::CreateControls() {
    if (m_layout.clientWidth == 0 || m_layout.clientHeight == 0) {
        RECT clientRect;
        GetClientRect(m_hwnd, &clientRect);
        const auto& metrics = Theme::ScaledMetrics(m_dpiX);
        m_layout = Layout::Compute(clientRect.right - clientRect.left, clientRect.bottom - clientRect.top, metrics, m_compactMode, m_dpiX);
    }
    const auto& L = m_layout;

    auto SetupOwnerDrawButton = [this](HWND btn) {
        if (btn) SetWindowSubclass(btn, ButtonSubclassProc, 0, reinterpret_cast<DWORD_PTR>(this));
    };
    auto SetupCheckbox = [this](HWND chk) {
        if (chk) SetWindowSubclass(chk, CheckboxSubclassProc, 0, reinterpret_cast<DWORD_PTR>(this));
    };
    auto SetupCombo = [this](HWND cmb) {
        if (cmb) SetWindowSubclass(cmb, ComboSubclassProc, 0, reinterpret_cast<DWORD_PTR>(this));
    };
    auto SetupSlider = [this](HWND sld) {
        if (sld) SetWindowSubclass(sld, SliderSubclassProc, 0, reinterpret_cast<DWORD_PTR>(this));
    };

    constexpr DWORD kComboStyle = WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL;

    // ===== Top Command Header =====
    m_btnProfileToggle = CreateWindowExW(0, L"BUTTON", L"",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rProfileToggle.left, L.rProfileToggle.top,
        L.rProfileToggle.right - L.rProfileToggle.left, L.rProfileToggle.bottom - L.rProfileToggle.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_PROFILE_TOGGLE), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnProfileToggle);

    m_chkAutoPower = CreateWindowExW(0, L"BUTTON", L"Auto AC / Battery",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        L.rChkAutoPower.left, L.rChkAutoPower.top,
        L.rChkAutoPower.right - L.rChkAutoPower.left, L.rChkAutoPower.bottom - L.rChkAutoPower.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_CHK_AUTO_POWER), m_hInstance, nullptr);
    SetupCheckbox(m_chkAutoPower);
    SendMessage(m_chkAutoPower, BM_SETCHECK, BST_CHECKED, 0);

    m_chkStartup = CreateWindowExW(0, L"BUTTON", L"Start at Login",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        L.rChkStartup.left, L.rChkStartup.top,
        L.rChkStartup.right - L.rChkStartup.left, L.rChkStartup.bottom - L.rChkStartup.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_CHK_STARTUP), m_hInstance, nullptr);
    SetupCheckbox(m_chkStartup);

    // ===== Section 1: Hardware Power Limits =====
    m_lblCpuTitle = CreateWindowExW(0, L"STATIC", L"CPU Power Target:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblCpuTitle.left, L.rLblCpuTitle.top,
        L.rLblCpuTitle.right - L.rLblCpuTitle.left, L.rLblCpuTitle.bottom - L.rLblCpuTitle.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_STATIC_FAN_LABEL), m_hInstance, nullptr);

    m_sliderCpu = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
        L.rSliderCpu.left, L.rSliderCpu.top,
        L.rSliderCpu.right - L.rSliderCpu.left, L.rSliderCpu.bottom - L.rSliderCpu.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_CPU), m_hInstance, nullptr);
    SendMessage(m_sliderCpu, TBM_SETRANGE, TRUE, MAKELPARAM(15, 125));
    SendMessage(m_sliderCpu, TBM_SETPOS, TRUE, 45);
    SetupSlider(m_sliderCpu);

    m_lblCpuWatts = CreateWindowExW(0, L"STATIC", L"45 W",
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
        L.rLblCpuWatts.left, L.rLblCpuWatts.top,
        L.rLblCpuWatts.right - L.rLblCpuWatts.left, L.rLblCpuWatts.bottom - L.rLblCpuWatts.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_CPU_WATTS), m_hInstance, nullptr);

    m_lblGpuTitle = CreateWindowExW(0, L"STATIC", L"GPU TGP Ceiling:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblGpuTitle.left, L.rLblGpuTitle.top,
        L.rLblGpuTitle.right - L.rLblGpuTitle.left, L.rLblGpuTitle.bottom - L.rLblGpuTitle.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_STATIC_FAN_LABEL), m_hInstance, nullptr);

    m_sliderGpu = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
        L.rSliderGpu.left, L.rSliderGpu.top,
        L.rSliderGpu.right - L.rSliderGpu.left, L.rSliderGpu.bottom - L.rSliderGpu.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_GPU), m_hInstance, nullptr);
    int minGpuW = 35;
    int maxGpuW = 140;
    if (m_gpuMgr && m_gpuMgr->IsAvailable()) {
        unsigned int minMw = 0, maxMw = 0, limitMw = 0;
        if (m_gpuMgr->GetPowerLimitConstraintsMw(&minMw, &maxMw) && maxMw >= 35000 && maxMw <= 600000) {
            minGpuW = (std::max)(25, static_cast<int>(minMw / 1000));
            maxGpuW = static_cast<int>(maxMw / 1000);
        } else if (m_gpuMgr->GetPowerLimitMw(&limitMw) && limitMw > 0) {
            maxGpuW = static_cast<int>(limitMw / 1000);
        }
        if (minGpuW >= maxGpuW) minGpuW = (std::max)(25, maxGpuW / 2);
    }
    SendMessage(m_sliderGpu, TBM_SETRANGE, TRUE, MAKELPARAM(minGpuW, maxGpuW));
    SendMessage(m_sliderGpu, TBM_SETPOS, TRUE, (std::clamp)(80, minGpuW, maxGpuW));
    SetupSlider(m_sliderGpu);

    m_lblGpuWatts = CreateWindowExW(0, L"STATIC", L"80 W",
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
        L.rLblGpuWatts.left, L.rLblGpuWatts.top,
        L.rLblGpuWatts.right - L.rLblGpuWatts.left, L.rLblGpuWatts.bottom - L.rLblGpuWatts.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_GPU_WATTS), m_hInstance, nullptr);

    m_btnApply = CreateWindowExW(0, L"BUTTON", L"Limits Active \u2713",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnApply.left, L.rBtnApply.top,
        L.rBtnApply.right - L.rBtnApply.left, L.rBtnApply.bottom - L.rBtnApply.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_APPLY), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnApply);

    // ===== Section 2: GPU Working Mode =====
    m_btnGpuAuto = CreateWindowExW(0, L"BUTTON", L"Auto DDS",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnGpuAuto.left, L.rBtnGpuAuto.top,
        L.rBtnGpuAuto.right - L.rBtnGpuAuto.left, L.rBtnGpuAuto.bottom - L.rBtnGpuAuto.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_RDO_GPU_AUTO), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnGpuAuto);

    m_btnGpuIntegrated = CreateWindowExW(0, L"BUTTON", L"Eco iGPU",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnGpuIntegrated.left, L.rBtnGpuIntegrated.top,
        L.rBtnGpuIntegrated.right - L.rBtnGpuIntegrated.left, L.rBtnGpuIntegrated.bottom - L.rBtnGpuIntegrated.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_RDO_GPU_INTEGRATED), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnGpuIntegrated);

    m_btnGpuHybrid = CreateWindowExW(0, L"BUTTON", L"Hybrid",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnGpuHybrid.left, L.rBtnGpuHybrid.top,
        L.rBtnGpuHybrid.right - L.rBtnGpuHybrid.left, L.rBtnGpuHybrid.bottom - L.rBtnGpuHybrid.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_RDO_GPU_HYBRID), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnGpuHybrid);

    m_btnGpuDiscrete = CreateWindowExW(0, L"BUTTON", L"dGPU Direct",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnGpuDiscrete.left, L.rBtnGpuDiscrete.top,
        L.rBtnGpuDiscrete.right - L.rBtnGpuDiscrete.left, L.rBtnGpuDiscrete.bottom - L.rBtnGpuDiscrete.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_RDO_GPU_DISCRETE), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnGpuDiscrete);

    m_lblGpuModeDesc = CreateWindowExW(0, L"STATIC", L"Optimus Hybrid: Automatic GPU switching per application",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblGpuModeDesc.left, L.rLblGpuModeDesc.top,
        L.rLblGpuModeDesc.right - L.rLblGpuModeDesc.left, L.rLblGpuModeDesc.bottom - L.rLblGpuModeDesc.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_GPU_MODE_DESC), m_hInstance, nullptr);

    // ===== Section 3: Cooling & Fans =====
    m_btnFanSilent = CreateWindowExW(0, L"BUTTON", L"Silent",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnFanSilent.left, L.rBtnFanSilent.top,
        L.rBtnFanSilent.right - L.rBtnFanSilent.left, L.rBtnFanSilent.bottom - L.rBtnFanSilent.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_FAN_SILENT), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnFanSilent);

    m_btnFanBalanced = CreateWindowExW(0, L"BUTTON", L"Balanced",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnFanBalanced.left, L.rBtnFanBalanced.top,
        L.rBtnFanBalanced.right - L.rBtnFanBalanced.left, L.rBtnFanBalanced.bottom - L.rBtnFanBalanced.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_FAN_BALANCED), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnFanBalanced);

    m_btnFanCool = CreateWindowExW(0, L"BUTTON", L"Cool",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnFanCool.left, L.rBtnFanCool.top,
        L.rBtnFanCool.right - L.rBtnFanCool.left, L.rBtnFanCool.bottom - L.rBtnFanCool.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_FAN_COOL), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnFanCool);

    m_btnFanMax = CreateWindowExW(0, L"BUTTON", L"G-Mode",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnFanMax.left, L.rBtnFanMax.top,
        L.rBtnFanMax.right - L.rBtnFanMax.left, L.rBtnFanMax.bottom - L.rBtnFanMax.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_FAN_MAX), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnFanMax);

    m_chkAutoFan = CreateWindowExW(0, L"BUTTON", L"Auto Curve",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        L.rChkAutoFan.left, L.rChkAutoFan.top,
        L.rChkAutoFan.right - L.rChkAutoFan.left, L.rChkAutoFan.bottom - L.rChkAutoFan.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_CHK_AUTO_FAN), m_hInstance, nullptr);
    SetupCheckbox(m_chkAutoFan);
    SendMessage(m_chkAutoFan, BM_SETCHECK, BST_CHECKED, 0);

    m_sliderFan = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | TBS_HORZ | TBS_NOTICKS,
        0, 0, 0, 0,
        m_hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_FAN), m_hInstance, nullptr);
    SendMessage(m_sliderFan, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SetupSlider(m_sliderFan);

    m_lblFanStatus = CreateWindowExW(0, L"STATIC", L"BIOS Dynamic Thermal Curve",
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
        L.rLblFanStatus.left, L.rLblFanStatus.top,
        L.rLblFanStatus.right - L.rLblFanStatus.left, L.rLblFanStatus.bottom - L.rLblFanStatus.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_STATIC_FAN_LABEL), m_hInstance, nullptr);

    // ===== Section 4: Display Refresh Rate =====
    m_chkAutoRefresh = CreateWindowExW(0, L"BUTTON", L"Auto Refresh",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        L.rChkAutoRefresh.left, L.rChkAutoRefresh.top,
        L.rChkAutoRefresh.right - L.rChkAutoRefresh.left, L.rChkAutoRefresh.bottom - L.rChkAutoRefresh.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_CHK_AUTO_REFRESH), m_hInstance, nullptr);
    SetupCheckbox(m_chkAutoRefresh);
    SendMessage(m_chkAutoRefresh, BM_SETCHECK, BST_CHECKED, 0);

    m_comboRefreshRate = CreateWindowExW(0, L"COMBOBOX", L"",
        kComboStyle,
        L.rComboRefreshRate.left, L.rComboRefreshRate.top,
        L.rComboRefreshRate.right - L.rComboRefreshRate.left, L.rComboRefreshRate.bottom - L.rComboRefreshRate.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_COMBO_REFRESH), m_hInstance, nullptr);
    SetupCombo(m_comboRefreshRate);

    int dispW = 2560, dispH = 1600;
    if (m_displayMgr) {
        m_displayMgr->GetCurrentResolution(&dispW, &dispH);
        auto rates = m_displayMgr->GetAvailableRefreshRates(dispW, dispH);
        int currentRate = m_displayMgr->GetCurrentRefreshRate();
        for (int r : rates) {
            std::wstring rStr = std::to_wstring(r) + L" Hz";
            int idx = static_cast<int>(SendMessage(m_comboRefreshRate, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rStr.c_str())));
            if (r == currentRate) {
                SendMessage(m_comboRefreshRate, CB_SETCURSEL, idx, 0);
            }
        }
        if (SendMessage(m_comboRefreshRate, CB_GETCURSEL, 0, 0) == CB_ERR && !rates.empty()) {
            SendMessage(m_comboRefreshRate, CB_SETCURSEL, 0, 0);
        }
    }
    EnableWindow(m_comboRefreshRate, FALSE);

    std::wstring dispSpecStr = std::to_wstring(dispW) + L"\u00D7" + std::to_wstring(dispH) + L" G-Sync";
    m_lblRefreshStatus = CreateWindowExW(0, L"STATIC", dispSpecStr.c_str(),
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
        L.rLblDispSpec.left, L.rLblDispSpec.top,
        L.rLblDispSpec.right - L.rLblDispSpec.left, L.rLblDispSpec.bottom - L.rLblDispSpec.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_STATIC_FAN_LABEL), m_hInstance, nullptr);

    // ===== Section 5: AlienFX Lighting Studio =====
    m_comboLedZone = CreateWindowExW(0, L"COMBOBOX", L"",
        kComboStyle,
        L.rComboLedZone.left, L.rComboLedZone.top,
        L.rComboLedZone.right - L.rComboLedZone.left, L.rComboLedZone.bottom - L.rComboLedZone.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_COMBO_LED_ZONE), m_hInstance, nullptr);
    SetupCombo(m_comboLedZone);
    SendMessage(m_comboLedZone, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"All Lighting Zones"));
    SendMessage(m_comboLedZone, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"RGB Keyboard"));
    SendMessage(m_comboLedZone, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Touchpad / Trackpad"));
    SendMessage(m_comboLedZone, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Alien Logo (Rear Lid)"));
    SendMessage(m_comboLedZone, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"AlienHead Power Button"));
    SendMessage(m_comboLedZone, CB_SETCURSEL, 0, 0);

    m_comboLedMode = CreateWindowExW(0, L"COMBOBOX", L"",
        kComboStyle,
        L.rComboLedMode.left, L.rComboLedMode.top,
        L.rComboLedMode.right - L.rComboLedMode.left, L.rComboLedMode.bottom - L.rComboLedMode.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_COMBO_LED_MODE), m_hInstance, nullptr);
    SetupCombo(m_comboLedMode);
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Static (Solid Color)"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Breathing (Pulse)"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Rainbow Wave"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Spectrum Cycle"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Color Pulse / Flash"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Morph (Dual Color)"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Scanner (Night Rider)"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Laser Burst (AWCC)"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Cyber Neon Wave"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Stealth Night Dim"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"LEDs Off"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Music: Visualizer EQ"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Music: Bass Beat Pulse"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Music: Reactive Wave"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ambient: Screen Sync"));
    SendMessage(m_comboLedMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Ambient: Multi-Zone"));
    SendMessage(m_comboLedMode, CB_SETCURSEL, 0, 0);

    m_comboLedColor = CreateWindowExW(0, L"COMBOBOX", L"",
        kComboStyle,
        L.rComboLedColor.left, L.rComboLedColor.top,
        L.rComboLedColor.right - L.rComboLedColor.left, L.rComboLedColor.bottom - L.rComboLedColor.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_COMBO_LED_COLOR), m_hInstance, nullptr);
    SetupCombo(m_comboLedColor);
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Alien Cyan"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Deep Blue"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Neon Red"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Emerald Green"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Cyber Magenta"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Solar Yellow"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Amber Orange"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Pure White"));
    SendMessage(m_comboLedColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Custom RGB..."));
    SendMessage(m_comboLedColor, CB_SETCURSEL, 0, 0);

    m_btnPickColor = CreateWindowExW(0, L"BUTTON", L"Custom...",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnPickColor.left, L.rBtnPickColor.top,
        L.rBtnPickColor.right - L.rBtnPickColor.left, L.rBtnPickColor.bottom - L.rBtnPickColor.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_LED_PICK_COLOR), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnPickColor);

    m_btnApplyLed = CreateWindowExW(0, L"BUTTON", L"Apply FX",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnApplyLed.left, L.rBtnApplyLed.top,
        L.rBtnApplyLed.right - L.rBtnApplyLed.left, L.rBtnApplyLed.bottom - L.rBtnApplyLed.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_LED_APPLY), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnApplyLed);

    m_lblLedBrightness = CreateWindowExW(0, L"STATIC", L"Brightness: 100%",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblLedBrightness.left, L.rLblLedBrightness.top,
        L.rLblLedBrightness.right - L.rLblLedBrightness.left, L.rLblLedBrightness.bottom - L.rLblLedBrightness.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_LED_BRIGHTNESS), m_hInstance, nullptr);

    m_sliderLedBrightness = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
        L.rSliderLedBrightness.left, L.rSliderLedBrightness.top,
        L.rSliderLedBrightness.right - L.rSliderLedBrightness.left, L.rSliderLedBrightness.bottom - L.rSliderLedBrightness.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_LED_BRIGHTNESS), m_hInstance, nullptr);
    SendMessage(m_sliderLedBrightness, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessage(m_sliderLedBrightness, TBM_SETPOS, TRUE, 100);
    SetupSlider(m_sliderLedBrightness);

    m_lblLedSpeed = CreateWindowExW(0, L"STATIC", L"Tempo: 7 (Fast)",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblLedSpeed.left, L.rLblLedSpeed.top,
        L.rLblLedSpeed.right - L.rLblLedSpeed.left, L.rLblLedSpeed.bottom - L.rLblLedSpeed.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_LED_SPEED), m_hInstance, nullptr);

    m_sliderLedSpeed = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
        L.rSliderLedSpeed.left, L.rSliderLedSpeed.top,
        L.rSliderLedSpeed.right - L.rSliderLedSpeed.left, L.rSliderLedSpeed.bottom - L.rSliderLedSpeed.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_LED_SPEED), m_hInstance, nullptr);
    SendMessage(m_sliderLedSpeed, TBM_SETRANGE, TRUE, MAKELPARAM(1, 10));
    SendMessage(m_sliderLedSpeed, TBM_SETPOS, TRUE, 7);
    SetupSlider(m_sliderLedSpeed);

    m_chkAutoLed = CreateWindowExW(0, L"BUTTON", L"Eco LEDs on Battery",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        L.rChkAutoLed.left, L.rChkAutoLed.top,
        L.rChkAutoLed.right - L.rChkAutoLed.left, L.rChkAutoLed.bottom - L.rChkAutoLed.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_CHK_AUTO_LED), m_hInstance, nullptr);
    SetupCheckbox(m_chkAutoLed);
    SendMessage(m_chkAutoLed, BM_SETCHECK, BST_CHECKED, 0);

    m_btnLedFetch = CreateWindowExW(0, L"BUTTON", L"AWCC Presets \u25BE",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnLedFetch.left, L.rBtnLedFetch.top,
        L.rBtnLedFetch.right - L.rBtnLedFetch.left, L.rBtnLedFetch.bottom - L.rBtnLedFetch.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_LED_FETCH), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnLedFetch);

    m_btnLedRestore = CreateWindowExW(0, L"BUTTON", L"Default Cyan",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnLedRestore.left, L.rBtnLedRestore.top,
        L.rBtnLedRestore.right - L.rBtnLedRestore.left, L.rBtnLedRestore.bottom - L.rBtnLedRestore.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_LED_RESTORE), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnLedRestore);

    m_btnLedOn = CreateWindowExW(0, L"BUTTON", L"All ON",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnLedOn.left, L.rBtnLedOn.top,
        L.rBtnLedOn.right - L.rBtnLedOn.left, L.rBtnLedOn.bottom - L.rBtnLedOn.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_LED_ON), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnLedOn);

    m_btnLedRainbow = CreateWindowExW(0, L"BUTTON", L"Rainbow Wave",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnLedRainbow.left, L.rBtnLedRainbow.top,
        L.rBtnLedRainbow.right - L.rBtnLedRainbow.left, L.rBtnLedRainbow.bottom - L.rBtnLedRainbow.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_LED_RAINBOW), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnLedRainbow);

    m_btnLedOff = CreateWindowExW(0, L"BUTTON", L"Blackout",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnLedOff.left, L.rBtnLedOff.top,
        L.rBtnLedOff.right - L.rBtnLedOff.left, L.rBtnLedOff.bottom - L.rBtnLedOff.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_BTN_LED_OFF), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnLedOff);

    // ===== Section 7: Windows Power Controls =====
    m_lblPowerMode = CreateWindowExW(0, L"STATIC", L"Power Mode:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblPowerMode.left, L.rLblPowerMode.top,
        L.rLblPowerMode.right - L.rLblPowerMode.left, L.rLblPowerMode.bottom - L.rLblPowerMode.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_POWERMODE), m_hInstance, nullptr);

    m_comboPowerMode = CreateWindowExW(0, L"COMBOBOX", L"",
        kComboStyle,
        L.rComboPowerMode.left, L.rComboPowerMode.top,
        L.rComboPowerMode.right - L.rComboPowerMode.left, L.rComboPowerMode.bottom - L.rComboPowerMode.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_COMBO_POWERMODE), m_hInstance, nullptr);
    SetupCombo(m_comboPowerMode);
    SendMessageW(m_comboPowerMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Best Power Efficiency"));
    SendMessageW(m_comboPowerMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Balanced"));
    SendMessageW(m_comboPowerMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Best Performance"));
    SendMessageW(m_comboPowerMode, CB_SETCURSEL, 1, 0);

    m_lblSleep = CreateWindowExW(0, L"STATIC", L"Sleep After:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblSleepTitle.left, L.rLblSleepTitle.top,
        L.rLblSleepTitle.right - L.rLblSleepTitle.left, L.rLblSleepTitle.bottom - L.rLblSleepTitle.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_SLEEP), m_hInstance, nullptr);

    m_comboSleep = CreateWindowExW(0, L"COMBOBOX", L"",
        kComboStyle,
        L.rComboSleep.left, L.rComboSleep.top,
        L.rComboSleep.right - L.rComboSleep.left, L.rComboSleep.bottom - L.rComboSleep.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_COMBO_SLEEP), m_hInstance, nullptr);
    SetupCombo(m_comboSleep);
    SendMessageW(m_comboSleep, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Never"));
    SendMessageW(m_comboSleep, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"10 min"));
    SendMessageW(m_comboSleep, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"20 min"));
    SendMessageW(m_comboSleep, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"30 min"));
    SendMessageW(m_comboSleep, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"60 min"));
    SendMessageW(m_comboSleep, CB_SETCURSEL, 2, 0);

    m_lblDisplayTimeout = CreateWindowExW(0, L"STATIC", L"Screen Off:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblDisplayTimeoutTitle.left, L.rLblDisplayTimeoutTitle.top,
        L.rLblDisplayTimeoutTitle.right - L.rLblDisplayTimeoutTitle.left, L.rLblDisplayTimeoutTitle.bottom - L.rLblDisplayTimeoutTitle.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_DISPLAY_TO), m_hInstance, nullptr);

    m_comboDisplayTimeout = CreateWindowExW(0, L"COMBOBOX", L"",
        kComboStyle,
        L.rComboDisplayTimeout.left, L.rComboDisplayTimeout.top,
        L.rComboDisplayTimeout.right - L.rComboDisplayTimeout.left, L.rComboDisplayTimeout.bottom - L.rComboDisplayTimeout.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_COMBO_DISPLAY), m_hInstance, nullptr);
    SetupCombo(m_comboDisplayTimeout);
    SendMessageW(m_comboDisplayTimeout, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Never"));
    SendMessageW(m_comboDisplayTimeout, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"5 min"));
    SendMessageW(m_comboDisplayTimeout, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"10 min"));
    SendMessageW(m_comboDisplayTimeout, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"15 min"));
    SendMessageW(m_comboDisplayTimeout, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"30 min"));
    SendMessageW(m_comboDisplayTimeout, CB_SETCURSEL, 1, 0);

    m_lblCpuMinTitle = CreateWindowExW(0, L"STATIC", L"CPU Min State:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblCpuMinTitle.left, L.rLblCpuMinTitle.top,
        L.rLblCpuMinTitle.right - L.rLblCpuMinTitle.left, L.rLblCpuMinTitle.bottom - L.rLblCpuMinTitle.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_STATIC_FAN_LABEL), m_hInstance, nullptr);

    m_sliderCpuMin = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
        L.rSliderCpuMin.left, L.rSliderCpuMin.top,
        L.rSliderCpuMin.right - L.rSliderCpuMin.left, L.rSliderCpuMin.bottom - L.rSliderCpuMin.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_CPU_MIN), m_hInstance, nullptr);
    SendMessageW(m_sliderCpuMin, TBM_SETRANGE, TRUE, MAKELPARAM(5, 100));
    SendMessageW(m_sliderCpuMin, TBM_SETPOS, TRUE, 5);
    SetupSlider(m_sliderCpuMin);

    m_lblCpuMinVal = CreateWindowExW(0, L"STATIC", L"5%",
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
        L.rLblCpuMinVal.left, L.rLblCpuMinVal.top,
        L.rLblCpuMinVal.right - L.rLblCpuMinVal.left, L.rLblCpuMinVal.bottom - L.rLblCpuMinVal.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_CPU_MIN), m_hInstance, nullptr);

    m_lblCpuMaxTitle = CreateWindowExW(0, L"STATIC", L"CPU Max State:",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
        L.rLblCpuMaxTitle.left, L.rLblCpuMaxTitle.top,
        L.rLblCpuMaxTitle.right - L.rLblCpuMaxTitle.left, L.rLblCpuMaxTitle.bottom - L.rLblCpuMaxTitle.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_STATIC_FAN_LABEL), m_hInstance, nullptr);

    m_sliderCpuMax = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
        L.rSliderCpuMax.left, L.rSliderCpuMax.top,
        L.rSliderCpuMax.right - L.rSliderCpuMax.left, L.rSliderCpuMax.bottom - L.rSliderCpuMax.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_CPU_MAX), m_hInstance, nullptr);
    SendMessageW(m_sliderCpuMax, TBM_SETRANGE, TRUE, MAKELPARAM(5, 100));
    SendMessageW(m_sliderCpuMax, TBM_SETPOS, TRUE, 100);
    SetupSlider(m_sliderCpuMax);

    m_lblCpuMaxVal = CreateWindowExW(0, L"STATIC", L"100%",
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
        L.rLblCpuMaxVal.left, L.rLblCpuMaxVal.top,
        L.rLblCpuMaxVal.right - L.rLblCpuMaxVal.left, L.rLblCpuMaxVal.bottom - L.rLblCpuMaxVal.top,
        m_hwnd, reinterpret_cast<HMENU>(IDC_LBL_CPU_MAX), m_hInstance, nullptr);

    // ===== Section 8: Theme Swatch Selector =====
    const wchar_t* themeNames[5] = { L"Cyberpunk", L"Cryo Stealth", L"Spectrum", L"Phosphor", L"Solarized" };
    for (int i = 0; i < 5; ++i) {
        m_btnThemeSwatches[i] = CreateWindowExW(0, L"BUTTON", themeNames[i],
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            L.rBtnThemeSwatches[i].left, L.rBtnThemeSwatches[i].top,
            L.rBtnThemeSwatches[i].right - L.rBtnThemeSwatches[i].left, L.rBtnThemeSwatches[i].bottom - L.rBtnThemeSwatches[i].top,
            m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_THEME_0 + i)), m_hInstance, nullptr);
        SetupOwnerDrawButton(m_btnThemeSwatches[i]);
    }

    // Chrome buttons
    m_btnPin = CreateWindowExW(0, L"BUTTON", L"PIN",
        WS_CHILD | (m_compactMode ? WS_VISIBLE : 0) | BS_OWNERDRAW,
        L.rBtnPin.left, L.rBtnPin.top,
        L.rBtnPin.right - L.rBtnPin.left, L.rBtnPin.bottom - L.rBtnPin.top,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_PIN)), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnPin);

    m_btnClose = CreateWindowExW(0, L"BUTTON", L"\u2715",
        WS_CHILD | (m_compactMode ? WS_VISIBLE : 0) | BS_OWNERDRAW,
        L.rCloseBtn.left, L.rCloseBtn.top,
        L.rCloseBtn.right - L.rCloseBtn.left, L.rCloseBtn.bottom - L.rCloseBtn.top,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_CLOSE)), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnClose);

    m_btnCompact = CreateWindowExW(0, L"BUTTON", m_compactMode ? L"EXPAND" : L"MINI",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnCompact.left, L.rBtnCompact.top,
        L.rBtnCompact.right - L.rBtnCompact.left, L.rBtnCompact.bottom - L.rBtnCompact.top,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_COMPACT)), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnCompact);

    m_btnTheme = CreateWindowExW(0, L"BUTTON", L"THEME",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        L.rBtnTheme.left, L.rBtnTheme.top,
        L.rBtnTheme.right - L.rBtnTheme.left, L.rBtnTheme.bottom - L.rBtnTheme.top,
        m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_THEME_CYCLE)), m_hInstance, nullptr);
    SetupOwnerDrawButton(m_btnTheme);

    RefreshFonts();

    // Tooltips
    m_hwndTooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASS, nullptr,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        m_hwnd, nullptr, m_hInstance, nullptr);
    if (m_hwndTooltip) {
        SetWindowPos(m_hwndTooltip, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        AddTooltip(m_btnTheme, L"Cycle Interface Theme (Cryo Stealth, Cyberpunk, Spectrum, Phosphor, Solarized)");
        AddTooltip(m_btnCompact, L"Toggle Compact Floating Mini-HUD");
        AddTooltip(m_btnPin, L"Pin / Unpin Always-on-Top Overlay");
        AddTooltip(m_btnClose, L"Hide to System Tray");
        AddTooltip(m_btnProfileToggle, L"Switch between Eco Battery Saver and Unleashed Performance Mode");
        AddTooltip(m_chkAutoPower, L"Automatically switch profiles when AC power is plugged or unplugged");
        AddTooltip(m_chkStartup, L"Launch Power Configurator silently in system tray at Windows sign-in");
        AddTooltip(m_btnFanSilent, L"Silent: ultra-quiet acoustic thermal curve");
        AddTooltip(m_btnFanBalanced, L"Balanced: dynamic BIOS load regulation");
        AddTooltip(m_btnFanCool, L"Cool: unlocks Alienware Performance EC profile (135W TGP) with dynamic cooling");
        AddTooltip(m_btnFanMax, L"G-Mode: 100% full-speed GameShift fans and maximum thermal headroom");
        AddTooltip(m_chkAutoFan, L"Allow firmware thermal controller to regulate fan RPM dynamically");
        AddTooltip(m_sliderCpu, L"Configure CPU sustained power / boost profile (15W - 125W)");
        AddTooltip(m_sliderGpu, L"Configure NVIDIA RTX GPU TGP ceiling via Alienware EC & NVML");
        AddTooltip(m_btnApply, L"Re-apply CPU and GPU power limits immediately");
        AddTooltip(m_chkAutoRefresh, L"Automatically switch display between 240Hz on AC and 60Hz on Battery");
        AddTooltip(m_comboRefreshRate, L"Select manual panel refresh rate");
        AddTooltip(m_comboLedZone, L"Select AlienFX zone (All Zones, Keyboard, Trackpad, Rear Logo, Power Button)");
        AddTooltip(m_comboLedMode, L"Select hardware effect, live WASAPI audio visualizer, or DWM screen ambilight");
        AddTooltip(m_comboLedColor, L"Choose lighting color preset or custom RGB");
        AddTooltip(m_btnPickColor, L"Open full RGB color palette");
        AddTooltip(m_btnApplyLed, L"Apply lighting settings to AlienFX controllers");
        AddTooltip(m_btnLedFetch, L"Load profiles from AlienFX Tools & Alienware Command Center");
        AddTooltip(m_btnLedRestore, L"Restore signature Alienware Cryo-Cyan lighting");
        AddTooltip(m_btnLedOn, L"Turn on all lighting zones");
        AddTooltip(m_btnLedRainbow, L"Activate Rainbow Wave across all zones");
        AddTooltip(m_btnLedOff, L"Turn off all RGB lighting zones");
    }

    m_animCpu.hwnd = m_sliderCpu;                 m_animCpu.currentPos = 45.0f;           m_animCpu.targetPos = 45.0f;
    m_animGpu.hwnd = m_sliderGpu;                 m_animGpu.currentPos = 80.0f;           m_animGpu.targetPos = 80.0f;
    m_animFan.hwnd = m_sliderFan;                 m_animFan.currentPos = 0.0f;            m_animFan.targetPos = 0.0f;
    m_animLedBrightness.hwnd = m_sliderLedBrightness; m_animLedBrightness.currentPos = 100.0f; m_animLedBrightness.targetPos = 100.0f;
    m_animLedSpeed.hwnd = m_sliderLedSpeed;       m_animLedSpeed.currentPos = 7.0f;       m_animLedSpeed.targetPos = 7.0f;
    m_animCpuMin.hwnd = m_sliderCpuMin;           m_animCpuMin.currentPos = 5.0f;         m_animCpuMin.targetPos = 5.0f;
    m_animCpuMax.hwnd = m_sliderCpuMax;           m_animCpuMax.currentPos = 100.0f;       m_animCpuMax.targetPos = 100.0f;

    LayoutControls();
}

void UI::DrawTelemetryCard(HDC hdc, const RECT& rect, const wchar_t* title, const wchar_t* badgeText,
                           const wchar_t* heroValue, double gaugePercent, COLORREF accentColor,
                           const wchar_t* row1Key, const wchar_t* row1Val,
                           const wchar_t* row2Key, const wchar_t* row2Val,
                           const wchar_t* row3Key, const wchar_t* row3Val, bool isHovered) {
    const auto& tokens = Theme::Tokens();
    ModernTheme::DrawModernCard(hdc, rect, nullptr, isHovered);

    // Sleek antialiased left accent indicator bar
    int barW = (std::max)(2, ScaleX(3));
    RECT accentBar = { rect.left + ScaleX(4), rect.top + ScaleY(12), rect.left + ScaleX(4) + barW, rect.bottom - ScaleY(12) };
    ModernTheme::FillRoundedRectAlpha(hdc, accentBar, 2, accentColor, 235, accentColor, 0, 0.0f);

    int padL = rect.left + ScaleX(15);
    int padR = rect.right - ScaleX(14);

    // Top-right radial arc gauge
    int gaugeSz = ScaleX(38);
    RECT rGauge = { padR - gaugeSz, rect.top + ScaleY(10), padR, rect.top + ScaleY(10) + gaugeSz };
    ModernTheme::DrawRadialGauge(hdc, rGauge, gaugePercent, accentColor, tokens.bgControl);

    SetBkMode(hdc, TRANSPARENT);

    // 1. Card Title (clean uppercase header with DT_NOCLIP so glyphs are never sliced!)
    HGDIOBJ oldFont = SelectObject(hdc, m_fontSmall);
    SetTextColor(hdc, tokens.textSecondary);
    RECT tRect = { padL, rect.top + ScaleY(10), rGauge.left - ScaleX(6), rect.top + ScaleY(26) };
    DrawTextW(hdc, title, -1, &tRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP | DT_END_ELLIPSIS);

    // 2. Hero Metric Value + secondary badge tag
    SelectObject(hdc, m_fontLarge);
    SetTextColor(hdc, tokens.textPrimary);
    RECT vRect = { padL, rect.top + ScaleY(26), rGauge.left - ScaleX(4), rect.top + ScaleY(66) };
    DrawTextW(hdc, heroValue, -1, &vRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);

    if (badgeText && *badgeText) {
        SelectObject(hdc, m_fontSmall);
        SetTextColor(hdc, accentColor);
        RECT bRect = { padR - ScaleX(84), rect.top + ScaleY(50), padR, rect.top + ScaleY(66) };
        DrawTextW(hdc, badgeText, -1, &bRect, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
    }

    // 3. Antialiased progress bar pill
    RECT barRect = { padL, rect.top + ScaleY(70), padR, rect.top + ScaleY(75) };
    ModernTheme::DrawProgressBar(hdc, barRect, gaugePercent, accentColor, tokens.bgControl);

    // 4. Clean 2-column tabular footer rows (muted label on left, crisp mono value on right)
    auto DrawKvRow = [&](int topOffset, const wchar_t* k, const wchar_t* v) {
        if (!k || !*k) return;
        RECT rk = { padL, rect.top + ScaleY(topOffset), padL + ScaleX(82), rect.top + ScaleY(topOffset + 18) };
        RECT rv = { padL + ScaleX(74), rect.top + ScaleY(topOffset), padR, rect.top + ScaleY(topOffset + 18) };
        SelectObject(hdc, m_fontSmall);
        SetTextColor(hdc, tokens.textMuted);
        DrawTextW(hdc, k, -1, &rk, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
        SelectObject(hdc, m_fontMonospace);
        SetTextColor(hdc, tokens.textPrimary);
        DrawTextW(hdc, v ? v : L"--", -1, &rv, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    };

    DrawKvRow(83,  row1Key, row1Val);
    DrawKvRow(103, row2Key, row2Val);
    DrawKvRow(123, row3Key, row3Val);

    SelectObject(hdc, oldFont);
}

void UI::OnPaint(HDC hdc, const RECT& rcPaint) {
    RECT client;
    GetClientRect(m_hwnd, &client);
    int width = client.right - client.left;
    int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;

    if (m_layout.clientWidth == 0 || m_layout.clientHeight == 0) {
        const auto& metrics = Theme::ScaledMetrics(m_dpiX);
        m_layout = Layout::Compute(width, height, metrics, m_compactMode, m_dpiX);
    }

    EnsureBackbuffer(hdc, width, height);
    HDC memDC = m_backDC;
    if (!memDC) return;

    int savedDC = SaveDC(memDC);
    IntersectClipRect(memDC, rcPaint.left, rcPaint.top, rcPaint.right, rcPaint.bottom);

    const auto& tokens = Theme::Tokens();
    const auto& L = m_layout;
    int curRate = m_cachedMetrics.currentRefreshRateHz > 0 ? m_cachedMetrics.currentRefreshRateHz : 240;

    // 1. Window Canvas Background
    FillRect(memDC, &client, Theme::Brush(tokens.bgWindow));

    if (m_compactMode) {
        // Outer subtle border on borderless popup widget
        ModernTheme::FillRoundedRectAlpha(memDC, client, ScaleX(8), tokens.bgWindow, 255, tokens.borderCard, 255, 1.0f);

        // 1. Grab Bar
        RECT grabRect = L.rCompactGrab;
        if (grabRect.right > grabRect.left && grabRect.bottom > grabRect.top) {
            ModernTheme::FillRoundedRectAlpha(memDC, grabRect, ScaleX(6), tokens.bgControl, 255, tokens.borderCard, 255, 1.0f);

            COLORREF dotCol = m_cachedMetrics.isOnAc ? tokens.accentPrimary : tokens.accentWarning;
            int dotSz = ScaleX(7);
            int dotX = grabRect.left + ScaleX(9);
            int dotY = grabRect.top + (grabRect.bottom - grabRect.top - dotSz) / 2;
            {
                Gdiplus::Graphics g(memDC);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                Gdiplus::SolidBrush sb(Gdiplus::Color(255, GetRValue(dotCol), GetGValue(dotCol), GetBValue(dotCol)));
                g.FillEllipse(&sb, static_cast<float>(dotX), static_cast<float>(dotY), static_cast<float>(dotSz), static_cast<float>(dotSz));
            }

            SetBkMode(memDC, TRANSPARENT);
            SetTextColor(memDC, tokens.textPrimary);
            HGDIOBJ oldTitleFont = SelectObject(memDC, m_fontSmall);
            int maxTitleRight = (L.rBtnPin.left > grabRect.left + ScaleX(30)) ? (L.rBtnPin.left - ScaleX(6)) : (grabRect.right - ScaleX(110));
            RECT titleRect = { dotX + dotSz + ScaleX(7), grabRect.top, maxTitleRight, grabRect.bottom };
            DrawTextW(memDC, m_systemModelUpper.c_str(), -1, &titleRect,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(memDC, oldTitleFont);
        }

        // 2. Three Fully DPI-Scaled Mini Telemetry Cards (Zero clipping at 125%-175% DPI!)
        auto DrawMiniCard = [&](const RECT& rcCard, const wchar_t* label, const wchar_t* valStr, const wchar_t* subStr, COLORREF col) {
            ModernTheme::DrawModernCard(memDC, rcCard, nullptr, false);
            RECT bar = { rcCard.left + ScaleX(3), rcCard.top + ScaleY(7), rcCard.left + ScaleX(6), rcCard.bottom - ScaleY(7) };
            ModernTheme::FillRoundedRectAlpha(memDC, bar, 2, col, 240, col, 0, 0.0f);

            int lx = rcCard.left + ScaleX(10);
            int rx = rcCard.right - ScaleX(6);
            SetBkMode(memDC, TRANSPARENT);

            HGDIOBJ of = SelectObject(memDC, m_fontSmall);
            SetTextColor(memDC, tokens.textMuted);
            RECT rLbl = { lx, rcCard.top + ScaleY(5), rx, rcCard.top + ScaleY(20) };
            DrawTextW(memDC, label, -1, &rLbl, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);

            SelectObject(memDC, m_fontSemi);
            SetTextColor(memDC, tokens.textPrimary);
            RECT rVal = { lx, rcCard.top + ScaleY(21), rx, rcCard.top + ScaleY(43) };
            DrawTextW(memDC, valStr, -1, &rVal, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);

            SelectObject(memDC, m_fontSmall);
            SetTextColor(memDC, col);
            RECT rSub = { lx, rcCard.top + ScaleY(44), rx, rcCard.bottom - ScaleY(4) };
            DrawTextW(memDC, subStr, -1, &rSub, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(memDC, of);
        };

        // Mini Card 1: Battery
        COLORREF battColor = (m_cachedMetrics.batteryPercent <= 20) ? tokens.accentThermalDanger :
                             (m_cachedMetrics.batteryPercent <= 40) ? tokens.accentWarning : tokens.accentSuccess;
        std::wstring battPctStr = (m_cachedMetrics.batteryPercent >= 0 && m_cachedMetrics.batteryPercent <= 100) ?
                                  (std::to_wstring(m_cachedMetrics.batteryPercent) + L"%") : L"AC";
        std::wstring battSubStr = m_cachedMetrics.isOnAc ? (m_cachedMetrics.isCharging ? L"Charging" : L"AC Online") : L"Battery";
        DrawMiniCard(L.rCardPower, L"BATTERY", battPctStr.c_str(), battSubStr.c_str(), battColor);

        // Mini Card 2: CPU Temp (Honest hardware sensor reading)
        int cpuT = static_cast<int>(std::round(m_cachedMetrics.cpuTemperatureC));
        std::wstring cpuValStr = (cpuT > 0) ? (std::to_wstring(cpuT) + L"\u00B0C") : L"--\u00B0C";
        COLORREF cpuCol = (cpuT >= 88) ? tokens.accentThermalDanger : ((cpuT >= 76) ? tokens.accentWarning : tokens.accentCpu);
        std::wstring cpuSubStr = L"Load " + std::to_wstring(static_cast<int>(std::round(m_cachedMetrics.cpuUsagePercent))) + L"%";
        DrawMiniCard(L.rCardCpu, L"CPU TEMP", cpuValStr.c_str(), cpuSubStr.c_str(), cpuCol);

        // Mini Card 3: GPU Temp
        int gpuT = m_cachedMetrics.gpuTemperatureC;
        std::wstring gpuValStr = (gpuT > 0) ? (std::to_wstring(gpuT) + L"\u00B0C") : (m_gpuMgr && m_gpuMgr->IsAvailable() ? L"Sleep" : L"--\u00B0C");
        COLORREF gpuCol = (gpuT >= 85) ? tokens.accentThermalDanger : ((gpuT >= 75) ? tokens.accentWarning : tokens.accentGpu);
        std::wstring gpuSubStr = (m_cachedMetrics.gpuPowerDrawW > 0.5) ?
            (std::to_wstring(static_cast<int>(std::round(m_cachedMetrics.gpuPowerDrawW))) + L" W") :
            (gpuT > 0 ? L"Idle" : L"D3 Standby");
        DrawMiniCard(L.rCardGpu, L"NVIDIA GPU", gpuValStr.c_str(), gpuSubStr.c_str(), gpuCol);
    } else {
        // ====================================================================
        // 1. Sticky Top Command Bar (Pinned at y=0, never scrolls away!)
        // ====================================================================
        FillRect(memDC, &L.rHeaderBar, Theme::Brush(tokens.bgWindow));
        {
            Gdiplus::Graphics g(memDC);
            Gdiplus::Pen sepPen(Gdiplus::Color(150, GetRValue(tokens.borderCard), GetGValue(tokens.borderCard), GetBValue(tokens.borderCard)), 1.0f);
            g.DrawLine(&sepPen, static_cast<float>(L.rHeaderBar.left), static_cast<float>(L.rHeaderBar.bottom - 1),
                       static_cast<float>(L.rHeaderBar.right), static_cast<float>(L.rHeaderBar.bottom - 1));
        }

        if (L.rBrandTitle.right > L.rBrandTitle.left) {
            SetBkMode(memDC, TRANSPARENT);
            HGDIOBJ of = SelectObject(memDC, m_fontTitle);
            SetTextColor(memDC, tokens.textPrimary);
            RECT rt = L.rBrandTitle;
            DrawTextW(memDC, m_systemModelUpper.c_str(), -1, &rt, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

            SelectObject(memDC, m_fontSmall);
            SetTextColor(memDC, tokens.accentPrimary);
            RECT rs = L.rBrandSubtitle;
            DrawTextW(memDC, L"POWER & THERMAL STUDIO", -1, &rs, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
            SelectObject(memDC, of);
        }

        if (L.rHeaderBadge.right > L.rHeaderBadge.left) {
            COLORREF dotCol = m_cachedMetrics.isOnAc ? tokens.accentSuccess : tokens.accentWarning;
            std::wstring pillText = std::to_wstring(curRate) + L"Hz \u00B7 " +
                (m_cachedMetrics.isOnAc ? L"AC \u00B7 " : L"BAT \u00B7 ") +
                (m_isPerformanceMode ? L"PERF" : L"ECO");
            ModernTheme::DrawStatusBadge(memDC, L.rHeaderBadge, pillText.c_str(), dotCol, tokens.bgCard, tokens.textPrimary);
        }

        // ====================================================================
        // 2. Scrollable Dashboard Viewport (Clipped cleanly below Header Bar!)
        // ====================================================================
        int scrollClipDC = SaveDC(memDC);
        IntersectClipRect(memDC, 0, L.rHeaderBar.bottom, width, height);
        SetViewportOrgEx(memDC, 0, -m_scrollY, nullptr);

        // Left Column Section Cards
        ModernTheme::DrawModernCard(memDC, L.rLimits, nullptr);
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrLimits, L"HARDWARE POWER LIMITS", L"", tokens.accentCpu);

        ModernTheme::DrawModernCard(memDC, L.rGpuMode, nullptr);
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrGpuMode, L"GPU MUX & OPTIMUS", L"", tokens.accentGpu);

        ModernTheme::DrawModernCard(memDC, L.rFans, nullptr);
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrFans, L"COOLING & THERMAL CURVE", L"", tokens.accentFan);

        ModernTheme::DrawModernCard(memDC, L.rDisplay, nullptr);
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrDisplay, L"DISPLAY REFRESH RATE", L"", tokens.accentDisplay);

        ModernTheme::DrawModernCard(memDC, L.rLed, nullptr);
        std::wstring ledStatusSubtitle;
        if (m_ledMgr && m_ledMgr->IsDynamicEffectActive()) {
            LedEffect eff = m_ledMgr->GetActiveDynamicEffect();
            if (eff == LedEffect::MusicVisualizer) ledStatusSubtitle = L"Live EQ";
            else if (eff == LedEffect::MusicBeatPulse) ledStatusSubtitle = L"Beat Pulse";
            else if (eff == LedEffect::MusicWave) ledStatusSubtitle = L"Audio Wave";
            else if (eff == LedEffect::AmbientScreen) ledStatusSubtitle = L"Ambilight";
            else if (eff == LedEffect::AmbientMultiZone) ledStatusSubtitle = L"Multi-Zone";
        }
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrLed, L"ALIENFX LIGHTING STUDIO", ledStatusSubtitle.c_str(), tokens.accentLed);

        // Live Dynamic Audio / Ambilight Mini Swatch inside rLedPreview (isolated 30 FPS rect)
        if (m_ledMgr && m_ledMgr->IsDynamicEffectActive() && L.rLedPreview.right > L.rLedPreview.left) {
            LedEffect eff = m_ledMgr->GetActiveDynamicEffect();
            if (eff == LedEffect::AmbientScreen || eff == LedEffect::AmbientMultiZone) {
                if (m_ledMgr->GetScreenAmbient()) {
                    AmbientColor ac = m_ledMgr->GetScreenAmbient()->GetAverageColor();
                    ModernTheme::FillRoundedRectAlpha(memDC, L.rLedPreview, ScaleX(4), RGB(ac.r, ac.g, ac.b), 255, tokens.borderCard, 255, 1.0f);
                }
            } else if (m_ledMgr->GetAudioVisualizer()) {
                float b = 0, m = 0, t = 0;
                m_ledMgr->GetAudioVisualizer()->GetSpectrum(b, m, t);
                int barW = ScaleX(6);
                int gap = ScaleX(3);
                int maxH = L.rLedPreview.bottom - L.rLedPreview.top - ScaleY(2);
                int bx = L.rLedPreview.right - 3 * barW - 2 * gap;
                int baseB = L.rLedPreview.bottom - ScaleY(1);

                int hB = (std::max)(ScaleY(2), static_cast<int>(b * maxH));
                int hM = (std::max)(ScaleY(2), static_cast<int>(m * maxH));
                int hT = (std::max)(ScaleY(2), static_cast<int>(t * maxH));
                ModernTheme::FillRoundedRectAlpha(memDC, { bx, baseB - hB, bx + barW, baseB }, 2, tokens.accentGpu, 255, 0, 0, 0.0f);
                ModernTheme::FillRoundedRectAlpha(memDC, { bx + barW + gap, baseB - hM, bx + 2 * barW + gap, baseB }, 2, tokens.accentPrimary, 255, 0, 0, 0.0f);
                ModernTheme::FillRoundedRectAlpha(memDC, { bx + 2 * (barW + gap), baseB - hT, bx + 3 * barW + 2 * gap, baseB }, 2, tokens.accentWarning, 255, 0, 0, 0.0f);
            }
        }

        // Right Column: Live Hardware Telemetry Grid (Honest Sensor Readings + Radial Arcs)
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrTelemetry, L"LIVE HARDWARE TELEMETRY", L"", tokens.accentPrimary);

        // Card 1: CPU Processor
        int cpuTempInt = static_cast<int>(std::round(m_cachedMetrics.cpuTemperatureC));
        std::wstring cpuHero = (cpuTempInt > 0) ? (std::to_wstring(cpuTempInt) + L"\u00B0C") : L"--\u00B0C";
        COLORREF cpuAccent = (cpuTempInt >= 88) ? tokens.accentDanger : ((cpuTempInt >= 76) ? tokens.accentWarning : tokens.accentCpu);
        std::wstring cpuBadge = std::to_wstring(static_cast<int>(std::round(m_cachedMetrics.cpuUsagePercent))) + L"% LOAD";
        wchar_t clockBuf[32] = L"--";
        if (m_cachedMetrics.cpuClockGhz > 0.05) {
            swprintf_s(clockBuf, L"%.2f GHz", m_cachedMetrics.cpuClockGhz);
        }
        std::wstring cpuPl1Val = std::to_wstring(m_currentCpuWatts) + L" W";
        std::wstring cpuStateVal = (cpuTempInt >= 88) ? L"High Load" : (m_isPerformanceMode ? L"Turbo Boost" : L"Efficiency");
        DrawTelemetryCard(memDC, L.rCardCpu, L"CPU PROCESSOR", cpuBadge.c_str(), cpuHero.c_str(),
                          m_cachedMetrics.cpuUsagePercent, cpuAccent,
                          L"Core Clock", clockBuf,
                          L"Power Target", cpuPl1Val.c_str(),
                          L"P-State", cpuStateVal.c_str(),
                          m_hoveredCard == 0);

        // Card 2: NVIDIA dGPU
        int gpuTempInt = m_cachedMetrics.gpuTemperatureC;
        bool gpuAwake = (gpuTempInt > 0 || m_cachedMetrics.gpuClockMhz > 0);
        std::wstring gpuHero = (gpuTempInt > 0) ? (std::to_wstring(gpuTempInt) + L"\u00B0C") :
                               (m_gpuMgr && m_gpuMgr->IsAvailable() ? L"Sleep" : L"N/A");
        COLORREF gpuAccent = (gpuTempInt >= 85) ? tokens.accentDanger : ((gpuTempInt >= 75) ? tokens.accentWarning : tokens.accentGpu);
        std::wstring gpuBadge = gpuAwake ? (std::to_wstring(m_cachedMetrics.gpuUsagePercent) + L"% UTIL") : L"D3 STANDBY";
        std::wstring gpuClkVal = gpuAwake ? (std::to_wstring(m_cachedMetrics.gpuClockMhz) + L" MHz") : L"0 MHz (Off)";
        std::wstring gpuPwrVal = std::to_wstring(static_cast<int>(std::round(m_cachedMetrics.gpuPowerDrawW))) + L" / " + std::to_wstring(m_currentGpuWatts) + L" W";
        std::wstring gpuMuxVal = GetGpuModeStatusString(m_activeGpuMode);
        DrawTelemetryCard(memDC, L.rCardGpu, m_gpuCardTitle.c_str(), gpuBadge.c_str(), gpuHero.c_str(),
                          gpuAwake ? static_cast<double>(m_cachedMetrics.gpuUsagePercent) : 0.0, gpuAccent,
                          L"Core Clock", gpuClkVal.c_str(),
                          L"Board Power", gpuPwrVal.c_str(),
                          L"MUX Mode", gpuMuxVal.c_str(),
                          m_hoveredCard == 1);

        // Card 3: Power & Battery
        int batPct = (m_cachedMetrics.batteryPercent >= 0 && m_cachedMetrics.batteryPercent <= 100) ? m_cachedMetrics.batteryPercent : 100;
        std::wstring batHero = std::to_wstring(batPct) + L"%";
        COLORREF batAccent = !m_cachedMetrics.isOnAc && batPct <= 20 ? tokens.accentDanger :
                             (m_cachedMetrics.isOnAc ? tokens.accentSuccess : tokens.accentWarning);
        const wchar_t* batBadge = m_cachedMetrics.isOnAc ? L"AC ONLINE" : L"ON BATTERY";
        const wchar_t* batSrcVal = m_cachedMetrics.isOnAc ? L"AC Adapter" : L"Internal Li-Ion";
        const wchar_t* batStateVal = m_cachedMetrics.isCharging ? L"Charging" : (m_cachedMetrics.isOnAc ? L"Charged / Bypass" : L"Discharging");
        const wchar_t* batProfVal = m_isPerformanceMode ? L"Performance" : L"Eco Saver";
        DrawTelemetryCard(memDC, L.rCardPower, L"POWER & BATTERY", batBadge, batHero.c_str(),
                          static_cast<double>(batPct), batAccent,
                          L"Power Source", batSrcVal,
                          L"Charge State", batStateVal,
                          L"Active Mode", batProfVal,
                          m_hoveredCard == 2);

        // Card 4: Cooling Tachometer (Honest hardware RPM or BIOS curve state)
        int fan1R = m_cachedMetrics.fan1Rpm;
        int fan2R = m_cachedMetrics.fan2Rpm;
        int maxRpm = (std::max)(fan1R, fan2R);
        bool hasHwTach = (m_fanMgr && !m_fanMgr->GetDetectedFanIds().empty());

        std::wstring fanProfileTag = L"BALANCED";
        int estCurvePct = 45;
        if (m_activeFanPreset == FanPreset::Silent)   { fanProfileTag = L"SILENT";   estCurvePct = 20; }
        else if (m_activeFanPreset == FanPreset::Balanced) { fanProfileTag = L"BALANCED"; estCurvePct = 48; }
        else if (m_activeFanPreset == FanPreset::Cool) { fanProfileTag = L"COOL 0xA1"; estCurvePct = 72; }
        else if (m_activeFanPreset == FanPreset::Max)  { fanProfileTag = L"G-MODE";   estCurvePct = 100; }

        std::wstring fanHero = (maxRpm > 0) ? (std::to_wstring(maxRpm) + L" RPM") :
                               (hasHwTach ? L"0 RPM" : (m_activeFanPreset == FanPreset::Max ? L"100% MAX" : L"BIOS Auto"));
        int rpmBarPct = (maxRpm > 0) ? (std::clamp)(maxRpm * 100 / 6200, 5, 100) : estCurvePct;
        COLORREF fanAccent = (maxRpm >= 5400 || m_activeFanPreset == FanPreset::Max) ? tokens.accentWarning : tokens.accentDisplay;

        std::wstring f1Str = (fan1R > 0 || hasHwTach) ? (std::to_wstring(fan1R) + L" RPM") : L"EC Managed";
        std::wstring f2Str = (fan2R > 0 || hasHwTach) ? (std::to_wstring(fan2R) + L" RPM") : L"EC Managed";
        std::wstring ecCurveStr = (m_activeFanPreset == FanPreset::Max) ? L"GameShift 100%" :
                                  (m_activeFanPreset == FanPreset::Cool ? L"Performance 0xA1" :
                                  (m_activeFanPreset == FanPreset::Silent ? L"Quiet 0xA3" : L"Dynamic 0xA0"));
        DrawTelemetryCard(memDC, L.rCardFan, L"COOLING TACHOMETER", fanProfileTag.c_str(), fanHero.c_str(),
                          static_cast<double>(rpmBarPct), fanAccent,
                          L"CPU Fan 1", f1Str.c_str(),
                          L"GPU Fan 2", f2Str.c_str(),
                          L"EC Profile", ecCurveStr.c_str(),
                          m_hoveredCard == 3);

        // Section 7: Windows Power Profile
        ModernTheme::DrawModernCard(memDC, L.rWinPower, nullptr);
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrWinPower, L"WINDOWS POWER PROFILE", L"", tokens.accentPrimary);

        // Section 8: Interface Theme Selector
        ModernTheme::DrawModernCard(memDC, L.rThemeSection, nullptr);
        ModernTheme::DrawModernSectionHeader(memDC, L.rHdrTheme, L"INTERFACE THEME", L"", tokens.accentSecondary);

        SetViewportOrgEx(memDC, 0, 0, nullptr);
        RestoreDC(memDC, scrollClipDC);
    }

    RestoreDC(memDC, savedDC);
    BitBlt(hdc, rcPaint.left, rcPaint.top,
           rcPaint.right - rcPaint.left, rcPaint.bottom - rcPaint.top,
           memDC, rcPaint.left, rcPaint.top, SRCCOPY);
}

void UI::DrawDarkBackground(HDC hdc, RECT rect) {
    FillRect(hdc, &rect, Theme::Brush(Theme::Tokens().bgWindow));
}

void UI::DrawSectionHeader(HDC hdc, RECT rect, const wchar_t* title) {
    ModernTheme::DrawModernSectionHeader(hdc, rect, title, nullptr, Theme::Tokens().accentPrimary);
}

void UI::FillRoundedRect(HDC hdc, RECT rect, int cornerRadius, HBRUSH /*brush*/) {
    const auto& tokens = Theme::Tokens();
    ModernTheme::FillRoundedRect(hdc, rect, cornerRadius, tokens.bgCard, tokens.borderCard, 1);
}

void UI::DrawCard(HDC hdc, RECT rect, const wchar_t* title, const wchar_t* value, const wchar_t* /*unit*/, COLORREF accentColor, bool isHovered) {
    DrawTelemetryCard(hdc, rect, title, L"", value, 0.0, accentColor, L"", L"", L"", L"", L"", L"", isHovered);
}

void UI::AddTooltip(HWND hwndCtl, const wchar_t* text) {
    if (!m_hwndTooltip || !hwndCtl) return;
    TOOLINFOW ti{};
    ti.cbSize = sizeof(TOOLINFOW);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = m_hwnd;
    ti.uId = reinterpret_cast<UINT_PTR>(hwndCtl);
    ti.lpszText = const_cast<LPWSTR>(text);
    SendMessageW(m_hwndTooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

HFONT UI::CreateCustomFont(int height, int weight) {
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

void UI::SetControlFont(HWND hwnd, HFONT font) {
    SendMessage(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

Layout Layout::Compute(int clientWidth, int clientHeight, const Theme::ThemeMetrics& metrics, bool compactMode, int dpi) {
    Layout L{};
    L.clientWidth = clientWidth;
    L.clientHeight = clientHeight;

    auto Scale = [dpi](int val) { return MulDiv(val, dpi, 96); };

    // §15: Compact Floating Mini-HUD (356 x 152 logical, 100% DPI-scaled)
    if (compactMode) {
        L.margin = Scale(8);
        L.gap = Scale(6);
        L.sectionGap = Scale(6);
        L.controlHeight = Scale(26);
        L.labelHeight = Scale(14);
        L.buttonHeight = Scale(22);
        L.cardHeight = Scale(66);
        L.cornerRadius = Scale(6);
        L.cornerRadiusButton = Scale(5);
        L.cardCornerRadius = Scale(6);

        int left = L.margin;
        int right = clientWidth - L.margin;
        int y = Scale(7);

        int grabH = Scale(26);
        L.rCompactGrab = { left, y, right, y + grabH };

        int closeW  = Scale(24);
        int expandW = Scale(58);
        int pinW    = Scale(38);
        L.rCloseBtn   = { right - Scale(2) - closeW, y + Scale(2), right - Scale(2), y + grabH - Scale(2) };
        L.rBtnCompact = { L.rCloseBtn.left - Scale(4) - expandW, y + Scale(2), L.rCloseBtn.left - Scale(4), y + grabH - Scale(2) };
        L.rBtnPin     = { L.rBtnCompact.left - Scale(4) - pinW, y + Scale(2), L.rBtnCompact.left - Scale(4), y + grabH - Scale(2) };
        L.rBtnTheme   = { 0, 0, 0, 0 };

        y += grabH + Scale(6);

        int toggleH = Scale(30);
        L.rProfileToggle = { left, y, right, y + toggleH };
        y += toggleH + Scale(6);

        int cardH = Scale(68);
        int availW = right - left;
        int cardGap = Scale(6);
        int cardW = (availW - 2 * cardGap) / 3;

        L.rCardPower = { left, y, left + cardW, y + cardH };
        L.rCardCpu   = { left + cardW + cardGap, y, left + 2 * cardW + cardGap, y + cardH };
        L.rCardGpu   = { left + 2 * (cardW + cardGap), y, right, y + cardH };

        L.rTelemetry = { left, y, right, y + cardH };
        L.totalContentHeight = y + cardH + Scale(7);
        return L;
    }

    // ========================================================================
    // Full Windowed Mode — Clean, Spacious Responsive Two-Column Dashboard
    // ========================================================================
    L.margin = Scale(16);
    L.gap = Scale(12);
    L.sectionGap = Scale(14);
    L.controlHeight = metrics.controlHeight;
    L.labelHeight = metrics.labelHeight;
    L.sliderHeight = metrics.sliderHeight;
    L.buttonHeight = metrics.buttonHeight;
    L.cornerRadius = metrics.cornerRadius;
    L.cornerRadiusButton = metrics.cornerRadiusButton;
    L.cardCornerRadius = metrics.cardCornerRadius;

    int twoColThreshold = Scale(880);
    L.isTwoColumn = (clientWidth >= twoColThreshold);

    int maxContainerW = L.isTwoColumn ? Scale(1320) : Scale(640);
    int containerW = (std::min)(clientWidth - 2 * L.margin, maxContainerW);
    int startX = (std::max)(L.margin, (clientWidth - containerW) / 2);
    int rightEdge = startX + containerW;

    // Sticky Top Command Bar
    L.rCloseBtn = { 0, 0, 0, 0 };
    L.rBtnPin   = { 0, 0, 0, 0 };

    if (L.isTwoColumn) {
        int hdrH = Scale(58);
        L.rHeaderBar = { 0, 0, clientWidth, hdrH };

        int brandW = Scale(192);
        L.rBrandTitle    = { startX, Scale(10), startX + brandW, Scale(31) };
        L.rBrandSubtitle = { startX, Scale(32), startX + brandW, Scale(47) };

        int toggleX = startX + brandW + Scale(12);
        int toggleW = Scale(236);
        L.rProfileToggle = { toggleX, Scale(12), toggleX + toggleW, Scale(46) };

        int chkLeft = L.rProfileToggle.right + Scale(16);
        int chkW = Scale(164);
        L.rChkAutoPower = { chkLeft, Scale(10), chkLeft + chkW, Scale(28) };
        L.rChkStartup   = { chkLeft, Scale(30), chkLeft + chkW, Scale(48) };

        int btnW = Scale(62);
        int btnH = Scale(30);
        int btnY = Scale(14);
        L.rBtnTheme   = { rightEdge - btnW, btnY, rightEdge, btnY + btnH };
        L.rBtnCompact = { L.rBtnTheme.left - Scale(8) - btnW, btnY, L.rBtnTheme.left - Scale(8), btnY + btnH };

        int badgeRight = L.rBtnCompact.left - Scale(10);
        int badgeW = Scale(154);
        if (badgeRight - badgeW > chkLeft + chkW + Scale(6)) {
            L.rHeaderBadge = { badgeRight - badgeW, Scale(15), badgeRight, Scale(43) };
        } else {
            L.rHeaderBadge = { 0, 0, 0, 0 };
        }
    } else {
        int hdrH = Scale(84);
        L.rHeaderBar = { 0, 0, clientWidth, hdrH };
        L.rBrandTitle = { 0, 0, 0, 0 };
        L.rBrandSubtitle = { 0, 0, 0, 0 };

        int btnW = Scale(60);
        int btnH = Scale(30);
        L.rBtnTheme   = { rightEdge - btnW, Scale(11), rightEdge, Scale(11) + btnH };
        L.rBtnCompact = { L.rBtnTheme.left - Scale(6) - btnW, Scale(11), L.rBtnTheme.left - Scale(6), Scale(11) + btnH };

        int toggleW = (std::min)(Scale(250), static_cast<int>(L.rBtnCompact.left - startX - Scale(10)));
        L.rProfileToggle = { startX, Scale(9), startX + toggleW, Scale(43) };

        int halfChk = (containerW - Scale(10)) / 2;
        L.rChkAutoPower = { startX, Scale(52), startX + halfChk, Scale(74) };
        L.rChkStartup   = { startX + halfChk + Scale(10), Scale(52), rightEdge, Scale(74) };
        L.rHeaderBadge  = { 0, 0, 0, 0 };
    }

    int y = L.rHeaderBar.bottom + Scale(14);

    int colGap = Scale(16);
    int leftColX = startX;
    int leftColW = L.isTwoColumn ? ((containerW - colGap) / 2) : containerW;
    int rightColX = L.isTwoColumn ? (startX + leftColW + colGap) : startX;
    int rightColW = leftColW;

    int leftY = y;
    int rightY = L.isTwoColumn ? y : 0;
    int pad = Scale(14);
    int ctlH = Scale(28);

    // ------------------------------------------------------------------------
    // LEFT COLUMN
    // ------------------------------------------------------------------------
    // Section 1: Hardware Power Limits
    int limitsH = Scale(138);
    L.rLimits = { leftColX, leftY, leftColX + leftColW, leftY + limitsH };
    L.rHdrLimits = { leftColX + pad, leftY + Scale(8), leftColX + leftColW - pad, leftY + Scale(28) };
    int curY = leftY + Scale(36);

    int lblW = Scale(122);
    int valW = Scale(52);
    int sliderW = (std::max)(Scale(60), leftColW - 2 * pad - lblW - valW - Scale(12));

    L.rLblCpuTitle = { leftColX + pad, curY, leftColX + pad + lblW, curY + Scale(22) };
    L.rSliderCpu   = { leftColX + pad + lblW + Scale(6), curY - Scale(2), leftColX + pad + lblW + Scale(6) + sliderW, curY + Scale(24) };
    L.rLblCpuWatts = { leftColX + leftColW - pad - valW, curY, leftColX + leftColW - pad, curY + Scale(22) };
    curY += Scale(30);

    L.rLblGpuTitle = { leftColX + pad, curY, leftColX + pad + lblW, curY + Scale(22) };
    L.rSliderGpu   = { leftColX + pad + lblW + Scale(6), curY - Scale(2), leftColX + pad + lblW + Scale(6) + sliderW, curY + Scale(24) };
    L.rLblGpuWatts = { leftColX + leftColW - pad - valW, curY, leftColX + leftColW - pad, curY + Scale(22) };
    curY += Scale(31);

    int applyW = (std::min)(Scale(240), leftColW - 2 * pad);
    int applyLeft = leftColX + (leftColW - applyW) / 2;
    L.rBtnApply = { applyLeft, curY, applyLeft + applyW, curY + ctlH };
    leftY += limitsH + L.sectionGap;

    // Section 2: GPU Working Mode
    int gpuModeH = Scale(96);
    L.rGpuMode = { leftColX, leftY, leftColX + leftColW, leftY + gpuModeH };
    L.rHdrGpuMode = { leftColX + pad, leftY + Scale(8), leftColX + leftColW - pad, leftY + Scale(28) };
    curY = leftY + Scale(35);

    int segGap = Scale(6);
    int segBtnW = (leftColW - 2 * pad - 3 * segGap) / 4;
    int segX = leftColX + pad;
    L.rBtnGpuAuto       = { segX, curY, segX + segBtnW, curY + ctlH }; segX += segBtnW + segGap;
    L.rBtnGpuIntegrated = { segX, curY, segX + segBtnW, curY + ctlH }; segX += segBtnW + segGap;
    L.rBtnGpuHybrid     = { segX, curY, segX + segBtnW, curY + ctlH }; segX += segBtnW + segGap;
    L.rBtnGpuDiscrete   = { segX, curY, leftColX + leftColW - pad, curY + ctlH };
    curY += ctlH + Scale(6);

    L.rLblGpuModeDesc = { leftColX + pad, curY, leftColX + leftColW - pad, curY + Scale(18) };
    leftY += gpuModeH + L.sectionGap;

    // Section 3: Cooling & Thermal Curve
    int fansH = Scale(100);
    L.rFans = { leftColX, leftY, leftColX + leftColW, leftY + fansH };
    L.rHdrFans = { leftColX + pad, leftY + Scale(8), leftColX + leftColW - pad, leftY + Scale(28) };
    curY = leftY + Scale(35);

    int fanBtnW = (leftColW - 2 * pad - 3 * segGap) / 4;
    int fbX = leftColX + pad;
    L.rBtnFanSilent   = { fbX, curY, fbX + fanBtnW, curY + ctlH }; fbX += fanBtnW + segGap;
    L.rBtnFanBalanced = { fbX, curY, fbX + fanBtnW, curY + ctlH }; fbX += fanBtnW + segGap;
    L.rBtnFanCool     = { fbX, curY, fbX + fanBtnW, curY + ctlH }; fbX += fanBtnW + segGap;
    L.rBtnFanMax      = { fbX, curY, leftColX + leftColW - pad, curY + ctlH };
    curY += ctlH + Scale(8);

    int chkFanW = Scale(126);
    L.rChkAutoFan   = { leftColX + pad, curY, leftColX + pad + chkFanW, curY + Scale(20) };
    L.rSliderFan    = { 0, 0, 0, 0 };
    L.rLblFanStatus = { leftColX + pad + chkFanW + Scale(8), curY, leftColX + leftColW - pad, curY + Scale(20) };
    leftY += fansH + L.sectionGap;

    // Section 4: Display Refresh Rate
    int dispH = Scale(76);
    L.rDisplay = { leftColX, leftY, leftColX + leftColW, leftY + dispH };
    L.rHdrDisplay = { leftColX + pad, leftY + Scale(8), leftColX + leftColW - pad, leftY + Scale(28) };
    curY = leftY + Scale(36);

    int autoRefW = Scale(136);
    int comboRefW = Scale(116);
    L.rChkAutoRefresh   = { leftColX + pad, curY + Scale(3), leftColX + pad + autoRefW, curY + Scale(25) };
    L.rComboRefreshRate = { leftColX + pad + autoRefW + Scale(8), curY, leftColX + pad + autoRefW + Scale(8) + comboRefW, curY + ctlH };
    L.rLblDispSpec      = { L.rComboRefreshRate.right + Scale(10), curY + Scale(3), leftColX + leftColW - pad, curY + Scale(25) };
    leftY += dispH + L.sectionGap;

    // Section 5: AlienFX Lighting Studio (Un-cramped 2-row action footer so every button is spacious!)
    int ledH = Scale(252);
    L.rLed = { leftColX, leftY, leftColX + leftColW, leftY + ledH };
    L.rHdrLed = { leftColX + pad, leftY + Scale(8), leftColX + leftColW - pad, leftY + Scale(28) };
    L.rLedPreview = { L.rHdrLed.right - Scale(56), L.rHdrLed.top + Scale(2), L.rHdrLed.right, L.rHdrLed.bottom - Scale(3) };
    curY = leftY + Scale(36);

    int halfComboW = (leftColW - 2 * pad - Scale(10)) / 2;
    L.rComboLedZone = { leftColX + pad, curY, leftColX + pad + halfComboW, curY + ctlH };
    L.rComboLedMode = { leftColX + pad + halfComboW + Scale(10), curY, leftColX + leftColW - pad, curY + ctlH };
    curY += ctlH + Scale(8);

    int ledColGap = Scale(8);
    int availRow2 = leftColW - 2 * pad - 2 * ledColGap;
    int cComboW = availRow2 * 44 / 100;
    int cPickW  = availRow2 * 26 / 100;
    int r2X = leftColX + pad;
    L.rComboLedColor = { r2X, curY, r2X + cComboW, curY + ctlH }; r2X += cComboW + ledColGap;
    L.rBtnPickColor  = { r2X, curY, r2X + cPickW, curY + ctlH };  r2X += cPickW + ledColGap;
    L.rBtnApplyLed   = { r2X, curY, leftColX + leftColW - pad, curY + ctlH };
    curY += ctlH + Scale(9);

    int brLblW = Scale(126);
    L.rLblLedBrightness    = { leftColX + pad, curY, leftColX + pad + brLblW, curY + Scale(22) };
    L.rSliderLedBrightness = { leftColX + pad + brLblW + Scale(8), curY - Scale(2), leftColX + leftColW - pad, curY + Scale(24) };
    curY += Scale(28);

    L.rLblLedSpeed    = { leftColX + pad, curY, leftColX + pad + brLblW, curY + Scale(22) };
    L.rSliderLedSpeed = { leftColX + pad + brLblW + Scale(8), curY - Scale(2), leftColX + leftColW - pad, curY + Scale(24) };
    curY += Scale(30);

    // Row 5a: Eco toggle switch + AWCC Presets dropdown button + Default Cyan restore
    int chkLedW = Scale(170);
    L.rChkAutoLed = { leftColX + pad, curY + Scale(3), leftColX + pad + chkLedW, curY + Scale(25) };
    int r5aLeft = leftColX + pad + chkLedW + Scale(8);
    int r5aW = (leftColX + leftColW - pad - r5aLeft - Scale(6)) / 2;
    L.rBtnLedFetch   = { r5aLeft, curY, r5aLeft + r5aW, curY + ctlH };
    L.rBtnLedRestore = { r5aLeft + r5aW + Scale(6), curY, leftColX + leftColW - pad, curY + ctlH };
    curY += ctlH + Scale(7);

    // Row 5b: 3 Equal-Width Spacious Quick Actions (All ON | Rainbow Wave | Blackout)
    int qGap = Scale(8);
    int qW = (leftColW - 2 * pad - 2 * qGap) / 3;
    int qX = leftColX + pad;
    L.rBtnLedOn      = { qX, curY, qX + qW, curY + ctlH }; qX += qW + qGap;
    L.rBtnLedRainbow = { qX, curY, qX + qW, curY + ctlH }; qX += qW + qGap;
    L.rBtnLedOff     = { qX, curY, leftColX + leftColW - pad, curY + ctlH };
    leftY += ledH + L.sectionGap;

    // ------------------------------------------------------------------------
    // RIGHT COLUMN
    // ------------------------------------------------------------------------
    if (!L.isTwoColumn) {
        rightY = leftY;
        rightColX = leftColX;
        rightColW = leftColW;
    }

    // Section 6: Live Hardware Telemetry (2x2 Hero Grid)
    int hdrTelTop = rightY;
    L.rHdrTelemetry = { rightColX + Scale(4), hdrTelTop, rightColX + rightColW - Scale(4), hdrTelTop + Scale(22) };
    rightY += Scale(30);

    int cardGap = Scale(12);
    L.cardW = (rightColW - cardGap) / 2;
    L.cardH = Scale(150);
    L.col1 = rightColX;
    L.col2 = rightColX + L.cardW + cardGap;
    L.row1 = rightY;
    L.row2 = rightY + L.cardH + cardGap;

    L.rCardCpu   = { L.col1, L.row1, L.col1 + L.cardW, L.row1 + L.cardH };
    L.rCardGpu   = { L.col2, L.row1, L.col2 + L.cardW, L.row1 + L.cardH };
    L.rCardPower = { L.col1, L.row2, L.col1 + L.cardW, L.row2 + L.cardH };
    L.rCardFan   = { L.col2, L.row2, L.col2 + L.cardW, L.row2 + L.cardH };

    rightY += 2 * L.cardH + cardGap;
    // Include entire rHdrTelemetry + glow margin so 1Hz partial invalidation NEVER slices titles!
    L.rTelemetry = { rightColX - Scale(4), hdrTelTop - Scale(4), rightColX + rightColW + Scale(4), rightY + Scale(4) };
    rightY += L.sectionGap;

    // Section 7: Windows Power Profile (Uniform Aligned Form Grid)
    int winPowerH = Scale(176);
    L.rWinPower = { rightColX, rightY, rightColX + rightColW, rightY + winPowerH };
    L.rHdrWinPower = { rightColX + pad, rightY + Scale(8), rightColX + rightColW - pad, rightY + Scale(28) };
    curY = rightY + Scale(36);

    int formLblW = Scale(104);
    L.rLblPowerMode   = { rightColX + pad, curY, rightColX + pad + formLblW, curY + ctlH };
    L.rComboPowerMode = { rightColX + pad + formLblW + Scale(6), curY, rightColX + rightColW - pad, curY + ctlH };
    curY += ctlH + Scale(8);

    int halfWp = (rightColW - 2 * pad - Scale(12)) / 2;
    int toLblW = Scale(78);
    L.rLblSleepTitle = { rightColX + pad, curY, rightColX + pad + toLblW, curY + ctlH };
    L.rComboSleep    = { rightColX + pad + toLblW + Scale(4), curY, rightColX + pad + halfWp, curY + ctlH };

    int dtLeft = rightColX + pad + halfWp + Scale(12);
    L.rLblDisplayTimeoutTitle = { dtLeft, curY, dtLeft + toLblW, curY + ctlH };
    L.rComboDisplayTimeout    = { dtLeft + toLblW + Scale(4), curY, rightColX + rightColW - pad, curY + ctlH };
    curY += ctlH + Scale(10);

    int cpuValW = Scale(46);
    int cpuTrackW = (std::max)(Scale(60), rightColW - 2 * pad - formLblW - cpuValW - Scale(12));
    L.rLblCpuMinTitle = { rightColX + pad, curY, rightColX + pad + formLblW, curY + Scale(22) };
    L.rSliderCpuMin   = { rightColX + pad + formLblW + Scale(6), curY - Scale(2), rightColX + pad + formLblW + Scale(6) + cpuTrackW, curY + Scale(24) };
    L.rLblCpuMinVal   = { rightColX + rightColW - pad - cpuValW, curY, rightColX + rightColW - pad, curY + Scale(22) };
    curY += Scale(30);

    L.rLblCpuMaxTitle = { rightColX + pad, curY, rightColX + pad + formLblW, curY + Scale(22) };
    L.rSliderCpuMax   = { rightColX + pad + formLblW + Scale(6), curY - Scale(2), rightColX + pad + formLblW + Scale(6) + cpuTrackW, curY + Scale(24) };
    L.rLblCpuMaxVal   = { rightColX + rightColW - pad - cpuValW, curY, rightColX + rightColW - pad, curY + Scale(22) };
    rightY += winPowerH + L.sectionGap;

    // Section 8: Interface Theme Selector
    int themeH = Scale(76);
    L.rThemeSection = { rightColX, rightY, rightColX + rightColW, rightY + themeH };
    L.rHdrTheme = { rightColX + pad, rightY + Scale(8), rightColX + rightColW - pad, rightY + Scale(28) };
    curY = rightY + Scale(36);

    int swatchGap = Scale(6);
    int swatchW = (rightColW - 2 * pad - 4 * swatchGap) / 5;
    int swX = rightColX + pad;
    for (int i = 0; i < 5; ++i) {
        L.rBtnThemeSwatches[i] = { swX, curY, (i == 4) ? (rightColX + rightColW - pad) : (swX + swatchW), curY + ctlH };
        swX += swatchW + swatchGap;
    }
    rightY += themeH + L.sectionGap;

    L.totalContentHeight = (std::max)(leftY, rightY) + Scale(4);
    return L;
}

void UI::OnSize(UINT state, int cx, int cy) {
    if (state == SIZE_MINIMIZED) {
        if (m_monitor) m_monitor->SetUiVisible(false);
        return;
    }
    if (m_monitor && IsWindowVisible(m_hwnd)) {
        m_monitor->SetUiVisible(true);
    }

    const auto& metrics = Theme::ScaledMetrics(m_dpiX);
    m_layout = Layout::Compute(cx, cy, metrics, m_compactMode, m_dpiX);
    m_contentHeight = m_layout.totalContentHeight;

    if (!m_compactMode) {
        if (cy < m_contentHeight) {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            si.nMin = 0;
            si.nMax = m_contentHeight;
            si.nPage = static_cast<UINT>(cy);
            m_scrollY = (std::clamp)(m_scrollY, 0, m_contentHeight - cy);
            si.nPos = m_scrollY;
            SetScrollInfo(m_hwnd, SB_VERT, &si, TRUE);
            ShowScrollBar(m_hwnd, SB_VERT, TRUE);
        } else {
            m_scrollY = 0;
            ShowScrollBar(m_hwnd, SB_VERT, FALSE);
        }
    } else {
        m_scrollY = 0;
        ShowScrollBar(m_hwnd, SB_VERT, FALSE);
    }

    LayoutControls();
    InvalidateRect(m_hwnd, nullptr, TRUE);
}

void UI::LayoutControls() {
    if (!m_hwnd) return;

    const auto& L = m_layout;
    int offY = m_compactMode ? 0 : -m_scrollY;
    int clipTop = m_compactMode ? 0 : L.rHeaderBar.bottom;

    bool showNormal = !m_compactMode;

    HDWP hdwp = BeginDeferWindowPos(64);
    auto PlaceHeaderCtl = [&](HWND hwnd, const RECT& r, bool vis) {
        if (!hwnd) return;
        if (!vis || r.right <= r.left || r.bottom <= r.top) {
            ShowWindow(hwnd, SW_HIDE);
            return;
        }
        ShowWindow(hwnd, SW_SHOW);
        if (hdwp) {
            hdwp = DeferWindowPos(hdwp, hwnd, nullptr, r.left, r.top,
                                  r.right - r.left, r.bottom - r.top,
                                  SWP_NOZORDER | SWP_NOACTIVATE);
        }
    };

    auto PlaceScrollCtl = [&](HWND hwnd, const RECT& r, bool vis) {
        if (!hwnd) return;
        int topY = r.top + offY;
        if (!vis || r.right <= r.left || r.bottom <= r.top || topY < clipTop - 2) {
            ShowWindow(hwnd, SW_HIDE);
            return;
        }
        ShowWindow(hwnd, SW_SHOW);
        if (hdwp) {
            hdwp = DeferWindowPos(hdwp, hwnd, nullptr, r.left, topY,
                                  r.right - r.left, r.bottom - r.top,
                                  SWP_NOZORDER | SWP_NOACTIVATE);
        }
    };

    // Pinned Header Controls (never scroll!)
    PlaceHeaderCtl(m_btnProfileToggle, L.rProfileToggle, true);
    PlaceHeaderCtl(m_chkAutoPower,     L.rChkAutoPower,  showNormal);
    PlaceHeaderCtl(m_chkStartup,       L.rChkStartup,    showNormal);
    PlaceHeaderCtl(m_btnCompact,       L.rBtnCompact,    true);
    PlaceHeaderCtl(m_btnTheme,         L.rBtnTheme,      showNormal);
    PlaceHeaderCtl(m_btnClose,         L.rCloseBtn,      m_compactMode);
    PlaceHeaderCtl(m_btnPin,           L.rBtnPin,        m_compactMode);

    // Scrollable Card Controls
    PlaceScrollCtl(m_lblCpuTitle,  L.rLblCpuTitle,  showNormal);
    PlaceScrollCtl(m_sliderCpu,    L.rSliderCpu,    showNormal);
    PlaceScrollCtl(m_lblCpuWatts,  L.rLblCpuWatts,  showNormal);
    PlaceScrollCtl(m_lblGpuTitle,  L.rLblGpuTitle,  showNormal);
    PlaceScrollCtl(m_sliderGpu,    L.rSliderGpu,    showNormal);
    PlaceScrollCtl(m_lblGpuWatts,  L.rLblGpuWatts,  showNormal);
    PlaceScrollCtl(m_btnApply,     L.rBtnApply,     showNormal);

    PlaceScrollCtl(m_btnGpuAuto,       L.rBtnGpuAuto,       showNormal);
    PlaceScrollCtl(m_btnGpuIntegrated, L.rBtnGpuIntegrated, showNormal);
    PlaceScrollCtl(m_btnGpuHybrid,     L.rBtnGpuHybrid,     showNormal);
    PlaceScrollCtl(m_btnGpuDiscrete,   L.rBtnGpuDiscrete,   showNormal);
    PlaceScrollCtl(m_lblGpuModeDesc,   L.rLblGpuModeDesc,   showNormal);

    PlaceScrollCtl(m_btnFanSilent,   L.rBtnFanSilent,   showNormal);
    PlaceScrollCtl(m_btnFanBalanced, L.rBtnFanBalanced, showNormal);
    PlaceScrollCtl(m_btnFanCool,     L.rBtnFanCool,     showNormal);
    PlaceScrollCtl(m_btnFanMax,      L.rBtnFanMax,      showNormal);
    PlaceScrollCtl(m_chkAutoFan,     L.rChkAutoFan,     showNormal);
    PlaceScrollCtl(m_sliderFan,      L.rSliderFan,      false);
    PlaceScrollCtl(m_lblFanStatus,   L.rLblFanStatus,   showNormal);

    PlaceScrollCtl(m_chkAutoRefresh,   L.rChkAutoRefresh,   showNormal);
    PlaceScrollCtl(m_comboRefreshRate, L.rComboRefreshRate, showNormal);
    PlaceScrollCtl(m_lblRefreshStatus, L.rLblDispSpec,      showNormal);

    PlaceScrollCtl(m_comboLedZone,        L.rComboLedZone,        showNormal);
    PlaceScrollCtl(m_comboLedMode,        L.rComboLedMode,        showNormal);
    PlaceScrollCtl(m_comboLedColor,       L.rComboLedColor,       showNormal);
    PlaceScrollCtl(m_btnPickColor,        L.rBtnPickColor,        showNormal);
    PlaceScrollCtl(m_btnApplyLed,         L.rBtnApplyLed,         showNormal);
    PlaceScrollCtl(m_lblLedBrightness,    L.rLblLedBrightness,    showNormal);
    PlaceScrollCtl(m_sliderLedBrightness, L.rSliderLedBrightness, showNormal);
    PlaceScrollCtl(m_lblLedSpeed,         L.rLblLedSpeed,         showNormal);
    PlaceScrollCtl(m_sliderLedSpeed,      L.rSliderLedSpeed,      showNormal);
    PlaceScrollCtl(m_chkAutoLed,          L.rChkAutoLed,          showNormal);
    PlaceScrollCtl(m_btnLedFetch,         L.rBtnLedFetch,         showNormal);
    PlaceScrollCtl(m_btnLedRestore,       L.rBtnLedRestore,       showNormal);
    PlaceScrollCtl(m_btnLedOn,            L.rBtnLedOn,            showNormal);
    PlaceScrollCtl(m_btnLedRainbow,       L.rBtnLedRainbow,       showNormal);
    PlaceScrollCtl(m_btnLedOff,           L.rBtnLedOff,           showNormal);

    PlaceScrollCtl(m_lblPowerMode,        L.rLblPowerMode,           showNormal);
    PlaceScrollCtl(m_comboPowerMode,      L.rComboPowerMode,         showNormal);
    PlaceScrollCtl(m_lblSleep,            L.rLblSleepTitle,          showNormal);
    PlaceScrollCtl(m_comboSleep,          L.rComboSleep,             showNormal);
    PlaceScrollCtl(m_lblDisplayTimeout,   L.rLblDisplayTimeoutTitle, showNormal);
    PlaceScrollCtl(m_comboDisplayTimeout, L.rComboDisplayTimeout,    showNormal);
    PlaceScrollCtl(m_lblCpuMinTitle,      L.rLblCpuMinTitle,         showNormal);
    PlaceScrollCtl(m_sliderCpuMin,        L.rSliderCpuMin,           showNormal);
    PlaceScrollCtl(m_lblCpuMinVal,        L.rLblCpuMinVal,           showNormal);
    PlaceScrollCtl(m_lblCpuMaxTitle,      L.rLblCpuMaxTitle,         showNormal);
    PlaceScrollCtl(m_sliderCpuMax,        L.rSliderCpuMax,           showNormal);
    PlaceScrollCtl(m_lblCpuMaxVal,        L.rLblCpuMaxVal,           showNormal);

    for (int i = 0; i < 5; ++i) {
        PlaceScrollCtl(m_btnThemeSwatches[i], L.rBtnThemeSwatches[i], showNormal);
    }

    if (hdwp) {
        EndDeferWindowPos(hdwp);
    }
}

void UI::OnTimer(UINT_PTR timerId) {
    if (timerId == IDT_SLIDER_ANIM) {
        UpdateSliderAnimations();
    } else if (timerId == IDT_LED_DYNAMIC) {
        if (m_ledMgr && m_ledMgr->IsDynamicEffectActive()) {
            m_ledMgr->TickDynamicEffects();
            if (!m_compactMode && IsWindowVisible(m_hwnd)) {
                RECT rcPrev = LayoutToClient(m_layout.rLedPreview);
                InvalidateRect(m_hwnd, &rcPrev, FALSE);
            }
        } else {
            KillTimer(m_hwnd, IDT_LED_DYNAMIC);
        }
    }
}

UI::SliderAnimState* UI::GetSliderAnimState(HWND hSlider) {
    if (hSlider == m_sliderCpu) return &m_animCpu;
    if (hSlider == m_sliderGpu) return &m_animGpu;
    if (hSlider == m_sliderFan) return &m_animFan;
    if (hSlider == m_sliderLedBrightness) return &m_animLedBrightness;
    if (hSlider == m_sliderLedSpeed) return &m_animLedSpeed;
    if (hSlider == m_sliderCpuMin) return &m_animCpuMin;
    if (hSlider == m_sliderCpuMax) return &m_animCpuMax;
    return nullptr;
}

void UI::AnimateSliderTo(HWND hSlider, int targetVal) {
    if (!hSlider) return;
    SliderAnimState* s = GetSliderAnimState(hSlider);
    if (!s) {
        SendMessage(hSlider, TBM_SETPOS, TRUE, targetVal);
        InvalidateRect(hSlider, nullptr, FALSE);
        return;
    }

    if (!s->isAnimating) {
        s->currentPos = static_cast<float>(SendMessage(hSlider, TBM_GETPOS, 0, 0));
    }
    s->targetPos = static_cast<float>(targetVal);

    if (std::abs(s->targetPos - s->currentPos) > 0.5f) {
        s->isAnimating = true;
        SetTimer(m_hwnd, IDT_SLIDER_ANIM, 16, nullptr);
    } else {
        s->currentPos = s->targetPos;
        s->isAnimating = false;
        SendMessage(hSlider, TBM_SETPOS, TRUE, targetVal);
        InvalidateRect(hSlider, nullptr, FALSE);
    }
}

void UI::UpdateSliderAnimations() {
    bool anyAnimating = false;
    SliderAnimState* sliders[] = { &m_animCpu, &m_animGpu, &m_animFan, &m_animLedBrightness, &m_animLedSpeed, &m_animCpuMin, &m_animCpuMax };

    for (auto* s : sliders) {
        if (!s || !s->hwnd || !s->isAnimating) continue;

        float diff = s->targetPos - s->currentPos;
        if (std::abs(diff) < 0.4f) {
            s->currentPos = s->targetPos;
            s->isAnimating = false;
        } else {
            s->currentPos += diff * 0.28f;
            anyAnimating = true;
        }

        int intVal = static_cast<int>(std::round(s->currentPos));
        SendMessage(s->hwnd, TBM_SETPOS, TRUE, intVal);

        if (s->hwnd == m_sliderCpu && m_lblCpuWatts) {
            m_currentCpuWatts = intVal;
            SetWindowTextW(m_lblCpuWatts, (std::to_wstring(intVal) + L" W").c_str());
        } else if (s->hwnd == m_sliderGpu && m_lblGpuWatts) {
            m_currentGpuWatts = intVal;
            SetWindowTextW(m_lblGpuWatts, (std::to_wstring(intVal) + L" W").c_str());
        } else if (s->hwnd == m_sliderLedBrightness && m_lblLedBrightness) {
            m_currentLedBrightness = intVal;
            SetWindowTextW(m_lblLedBrightness, (L"Brightness: " + std::to_wstring(intVal) + L"%").c_str());
        } else if (s->hwnd == m_sliderLedSpeed && m_lblLedSpeed) {
            m_currentLedSpeed = intVal;
            std::wstring spdDesc = (intVal <= 3) ? L" (Slow)" : (intVal <= 7) ? L" (Med)" : L" (Fast)";
            SetWindowTextW(m_lblLedSpeed, (L"Tempo: " + std::to_wstring(intVal) + spdDesc).c_str());
        } else if (s->hwnd == m_sliderCpuMin && m_lblCpuMinVal) {
            SetWindowTextW(m_lblCpuMinVal, (std::to_wstring(intVal) + L"%").c_str());
        } else if (s->hwnd == m_sliderCpuMax && m_lblCpuMaxVal) {
            SetWindowTextW(m_lblCpuMaxVal, (std::to_wstring(intVal) + L"%").c_str());
        }

        InvalidateRect(s->hwnd, nullptr, FALSE);
    }

    if (!anyAnimating) {
        KillTimer(m_hwnd, IDT_SLIDER_ANIM);
        UpdateApplyButtonState();
    }
}

void UI::UpdateApplyButtonState() {
    if (!m_btnApply) return;
    bool isDirty = (m_currentCpuWatts != m_appliedCpuWatts || m_currentGpuWatts != m_appliedGpuWatts);
    std::wstring label = isDirty ?
        (L"Apply Power Limits (" + std::to_wstring(m_currentCpuWatts) + L"W / " + std::to_wstring(m_currentGpuWatts) + L"W)") :
        (L"Limits Active \u2713  (" + std::to_wstring(m_appliedCpuWatts) + L"W CPU \u00B7 " + std::to_wstring(m_appliedGpuWatts) + L"W GPU)");
    SetWindowTextW(m_btnApply, label.c_str());
    InvalidateRect(m_btnApply, nullptr, FALSE);
}

void UI::OnCommand(WPARAM wParam, LPARAM /*lParam*/) {
    int id = LOWORD(wParam);
    int code = HIWORD(wParam);
    if (m_updatingControls) return;

    switch (id) {
        case IDC_PROFILE_TOGGLE: {
            POINT pt;
            if (GetCursorPos(&pt) && m_btnProfileToggle && ScreenToClient(m_btnProfileToggle, &pt)) {
                RECT rc;
                GetClientRect(m_btnProfileToggle, &rc);
                if (pt.x >= 0 && pt.x <= rc.right && pt.y >= 0 && pt.y <= rc.bottom) {
                    bool wantPerf = (pt.x >= rc.right / 2);
                    OnProfileToggle(wantPerf);
                    break;
                }
            }
            OnProfileToggle(!m_isPerformanceMode);
            break;
        }
        case IDC_BTN_APPLY:
            OnApplySettings();
            break;
        case IDC_CHK_STARTUP:
            if (code == BN_CLICKED) {
                bool checked = (SendMessage(m_chkStartup, BM_GETCHECK, 0, 0) == BST_CHECKED);
                OnStartupToggle(checked);
            }
            break;
        case IDC_CHK_AUTO_POWER:
            if (code == BN_CLICKED) {
                bool checked = (SendMessage(m_chkAutoPower, BM_GETCHECK, 0, 0) == BST_CHECKED);
                OnAutoPowerChange(checked);
            }
            break;
        case IDC_BTN_FAN_SILENT:
            OnFanPreset(FanPreset::Silent);
            break;
        case IDC_BTN_FAN_BALANCED:
            OnFanPreset(FanPreset::Balanced);
            break;
        case IDC_BTN_FAN_COOL:
            OnFanPreset(FanPreset::Cool);
            break;
        case IDC_BTN_FAN_MAX:
            OnFanPreset(FanPreset::Max);
            break;
        case IDC_CHK_AUTO_FAN:
            if (code == BN_CLICKED) {
                bool checked = (SendMessage(m_chkAutoFan, BM_GETCHECK, 0, 0) == BST_CHECKED);
                OnAutoFanChange(checked);
            }
            break;
        case IDC_CHK_AUTO_REFRESH:
            if (code == BN_CLICKED) {
                bool checked = (SendMessage(m_chkAutoRefresh, BM_GETCHECK, 0, 0) == BST_CHECKED);
                OnRefreshRateAutoChange(checked);
            }
            break;
        case IDC_COMBO_REFRESH:
            if (code == CBN_SELCHANGE) {
                InvalidateRect(m_comboRefreshRate, nullptr, FALSE);
                int sel = static_cast<int>(SendMessage(m_comboRefreshRate, CB_GETCURSEL, 0, 0));
                OnRefreshRateManualChange(sel);
            } else if (code == CBN_DROPDOWN || code == CBN_CLOSEUP) {
                InvalidateRect(m_comboRefreshRate, nullptr, FALSE);
            }
            break;
        case IDC_COMBO_LED_ZONE:
        case IDC_COMBO_LED_MODE:
        case IDC_COMBO_LED_COLOR: {
            HWND hCmb = (id == IDC_COMBO_LED_ZONE) ? m_comboLedZone :
                        ((id == IDC_COMBO_LED_MODE) ? m_comboLedMode : m_comboLedColor);
            if (hCmb) InvalidateRect(hCmb, nullptr, FALSE);
            if (code == CBN_SELCHANGE) {
                if (id == IDC_COMBO_LED_COLOR && SendMessage(m_comboLedColor, CB_GETCURSEL, 0, 0) == 8) {
                    OnLedPickColor();
                } else {
                    OnLedApply();
                }
            }
            break;
        }
        case IDC_CHK_AUTO_LED:
            if (code == BN_CLICKED) {
                bool checked = (SendMessage(m_chkAutoLed, BM_GETCHECK, 0, 0) == BST_CHECKED);
                OnAutoLedChange(checked);
            }
            break;
        case IDC_BTN_LED_ON:
            OnLedOn();
            break;
        case IDC_BTN_LED_OFF:
            OnLedOff();
            break;
        case IDC_BTN_LED_RESTORE:
            OnLedRestore();
            break;
        case IDC_BTN_LED_RAINBOW:
            OnLedRainbow();
            break;
        case IDC_BTN_LED_PICK_COLOR:
            OnLedPickColor();
            break;
        case IDC_BTN_LED_APPLY:
            OnLedApply();
            break;
        case IDC_BTN_LED_FETCH:
            OnLedFetch();
            break;
        case IDC_BTN_CLOSE:
            PostMessage(m_hwnd, WM_CLOSE, 0, 0);
            break;
        case IDC_BTN_COMPACT:
            ToggleCompactMode();
            break;
        case IDC_BTN_PIN:
            ToggleAlwaysOnTop();
            if (m_btnPin) InvalidateRect(m_btnPin, nullptr, FALSE);
            SaveSettings();
            break;
        case IDC_BTN_THEME_CYCLE:
            CycleNextTheme();
            break;
        case IDC_RDO_GPU_AUTO:
            OnGpuModeChange(GpuMode::Auto);
            break;
        case IDC_RDO_GPU_INTEGRATED:
            OnGpuModeChange(GpuMode::IntegratedOnly);
            break;
        case IDC_RDO_GPU_HYBRID:
            OnGpuModeChange(GpuMode::Hybrid);
            break;
        case IDC_RDO_GPU_DISCRETE:
            OnGpuModeChange(GpuMode::DiscreteOnly);
            break;
        case IDC_COMBO_POWERMODE:
            if (m_comboPowerMode) InvalidateRect(m_comboPowerMode, nullptr, FALSE);
            if (code == CBN_SELCHANGE) {
                int sel = static_cast<int>(SendMessage(m_comboPowerMode, CB_GETCURSEL, 0, 0));
                OnPowerModeChange(sel);
            }
            break;
        case IDC_COMBO_SLEEP:
            if (m_comboSleep) InvalidateRect(m_comboSleep, nullptr, FALSE);
            if (code == CBN_SELCHANGE) {
                int sel = static_cast<int>(SendMessage(m_comboSleep, CB_GETCURSEL, 0, 0));
                OnSleepTimeoutChange(sel);
            }
            break;
        case IDC_COMBO_DISPLAY:
            if (m_comboDisplayTimeout) InvalidateRect(m_comboDisplayTimeout, nullptr, FALSE);
            if (code == CBN_SELCHANGE) {
                int sel = static_cast<int>(SendMessage(m_comboDisplayTimeout, CB_GETCURSEL, 0, 0));
                OnDisplayTimeoutChange(sel);
            }
            break;
        case IDC_BTN_THEME_0:
        case IDC_BTN_THEME_1:
        case IDC_BTN_THEME_2:
        case IDC_BTN_THEME_3:
        case IDC_BTN_THEME_4:
            OnThemeSwatchClick(id - IDC_BTN_THEME_0);
            break;
        case IDC_TRAY_THEME_CYBERPUNK: ApplyTheme(Theme::ThemeId::Cyberpunk); break;
        case IDC_TRAY_THEME_STEALTH:   ApplyTheme(Theme::ThemeId::Stealth);   break;
        case IDC_TRAY_THEME_SPECTRUM:  ApplyTheme(Theme::ThemeId::Spectrum);  break;
        case IDC_TRAY_THEME_PHOSPHOR:  ApplyTheme(Theme::ThemeId::Phosphor);  break;
        case IDC_TRAY_THEME_SOLARIZED: ApplyTheme(Theme::ThemeId::Solarized); break;
        case IDC_TRAY_THEME_LEGACY:    ApplyTheme(Theme::ThemeId::Legacy);    break;
        case IDC_TRAY_SHOW:
            ShowWindow(m_hwnd, SW_RESTORE);
            SetForegroundWindow(m_hwnd);
            if (m_monitor) m_monitor->SetUiVisible(true);
            break;
        case IDC_TRAY_EXIT:
            DestroyWindow(m_hwnd);
            break;
        case IDC_TRAY_PROFILE_BATTERY: OnProfileToggle(false); break;
        case IDC_TRAY_PROFILE_PERF:    OnProfileToggle(true);  break;
        case IDC_TRAY_FAN_SILENT:      OnFanPreset(FanPreset::Silent);   break;
        case IDC_TRAY_FAN_BALANCED:    OnFanPreset(FanPreset::Balanced); break;
        case IDC_TRAY_FAN_COOL:        OnFanPreset(FanPreset::Cool);     break;
        case IDC_TRAY_FAN_MAX:         OnFanPreset(FanPreset::Max);      break;
        case IDC_TRAY_LEDS_OFF:        OnLedOff(); break;
        case IDC_TRAY_WIDGET_COMPACT:  ToggleCompactMode(); break;
        case IDC_TRAY_WIDGET_ALWAYS_ON_TOP: ToggleAlwaysOnTop(); break;
    }
}

void UI::ApplyTheme(Theme::ThemeId id) {
    Theme::SetTheme(m_hwnd, id);
    RefreshFonts();
    SaveSettings();
    RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void UI::CycleNextTheme() {
    int cur = static_cast<int>(Theme::Current());
    int next = (cur + 1) % 5; // Cycle through the 5 primary themes
    ApplyTheme(static_cast<Theme::ThemeId>(next));
}

bool UI::OnNotify(WPARAM /*wParam*/, LPARAM lParam, LRESULT* pResult) {
    if (!pResult) return false;
    LPNMHDR pNmhdr = reinterpret_cast<LPNMHDR>(lParam);
    if (!pNmhdr) return false;

    if (pNmhdr->code == NM_CUSTOMDRAW) {
        HWND hCtl = pNmhdr->hwndFrom;
        bool isSlider = (hCtl == m_sliderCpu || hCtl == m_sliderGpu || hCtl == m_sliderFan ||
                         hCtl == m_sliderLedBrightness || hCtl == m_sliderLedSpeed ||
                         hCtl == m_sliderCpuMin || hCtl == m_sliderCpuMax);
        if (isSlider) {
            LPNMCUSTOMDRAW lpnmcd = reinterpret_cast<LPNMCUSTOMDRAW>(lParam);
            if (lpnmcd->dwDrawStage == CDDS_PREPAINT) {
                const auto& tokens = Theme::Tokens();
                COLORREF accentColor = tokens.accentPrimary;
                if (hCtl == m_sliderCpu) accentColor = tokens.accentCpu;
                else if (hCtl == m_sliderGpu) accentColor = tokens.accentGpu;
                else if (hCtl == m_sliderLedBrightness || hCtl == m_sliderLedSpeed) accentColor = tokens.accentLed;

                RECT rcClient;
                GetClientRect(hCtl, &rcClient);
                int w = rcClient.right - rcClient.left;
                int h = rcClient.bottom - rcClient.top;
                if (w <= 0 || h <= 0) return false;

                HDC hdc = lpnmcd->hdc;
                HDC memDC = CreateCompatibleDC(hdc);
                HBITMAP memBmp = CreateCompatibleBitmap(hdc, w, h);
                HGDIOBJ oldBmp = SelectObject(memDC, memBmp);

                FillRect(memDC, &rcClient, Theme::Brush(tokens.bgCard));

                int pos    = static_cast<int>(SendMessage(hCtl, TBM_GETPOS, 0, 0));
                int minVal = static_cast<int>(SendMessage(hCtl, TBM_GETRANGEMIN, 0, 0));
                int maxVal = static_cast<int>(SendMessage(hCtl, TBM_GETRANGEMAX, 0, 0));

                SliderAnimState* s = GetSliderAnimState(hCtl);
                float activePos = (s && s->isAnimating) ? s->currentPos : static_cast<float>(pos);
                bool isHot = (s && (s->isDragging || s->isHovered || s->isAnimating));

                int marginX = ScaleX(10);
                int trackH  = (std::max)(4, ScaleY(6));
                int centerY = h / 2;
                RECT rcTrack = { marginX, centerY - trackH / 2, w - marginX, centerY + (trackH + 1) / 2 };

                int trackW = (std::max)(1, static_cast<int>(rcTrack.right - rcTrack.left));
                float ratio = (maxVal > minVal) ? ((activePos - minVal) / static_cast<float>(maxVal - minVal)) : 0.0f;
                ratio = (std::clamp)(ratio, 0.0f, 1.0f);
                int thumbX = rcTrack.left + static_cast<int>(std::round(ratio * trackW));

                // Antialiased rounded track & active fill
                ModernTheme::FillRoundedRectAlpha(memDC, rcTrack, trackH / 2, tokens.bgControl, 255, tokens.borderCard, 200, 1.0f);
                if (thumbX > rcTrack.left + 2) {
                    RECT rcActive = { rcTrack.left, rcTrack.top, thumbX, rcTrack.bottom };
                    ModernTheme::FillRoundedRectAlpha(memDC, rcActive, trackH / 2, accentColor, 255, accentColor, 0, 0.0f);
                }

                // Fluent antialiased circular knob with hover/drag halo
                {
                    Gdiplus::Graphics g(memDC);
                    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

                    float rOuter = static_cast<float>(isHot ? ScaleX(8) : ScaleX(7));
                    float cx = static_cast<float>(thumbX);
                    float cy = static_cast<float>(centerY);

                    if (isHot) {
                        Gdiplus::SolidBrush halo(Gdiplus::Color(48, GetRValue(accentColor), GetGValue(accentColor), GetBValue(accentColor)));
                        float hr = rOuter + static_cast<float>(ScaleX(4));
                        g.FillEllipse(&halo, cx - hr, cy - hr, hr * 2.0f, hr * 2.0f);
                    }

                    Gdiplus::SolidBrush outerBrush(Gdiplus::Color(255, GetRValue(accentColor), GetGValue(accentColor), GetBValue(accentColor)));
                    g.FillEllipse(&outerBrush, cx - rOuter, cy - rOuter, rOuter * 2.0f, rOuter * 2.0f);

                    float rInner = rOuter * 0.48f;
                    Gdiplus::SolidBrush innerBrush(Gdiplus::Color(255, 245, 248, 255));
                    g.FillEllipse(&innerBrush, cx - rInner, cy - rInner, rInner * 2.0f, rInner * 2.0f);
                }

                BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
                SelectObject(memDC, oldBmp);
                DeleteObject(memBmp);
                DeleteDC(memDC);

                *pResult = CDRF_SKIPDEFAULT;
                return true;
            }
        }
    }
    return false;
}

void UI::OnHScroll(WPARAM wParam, LPARAM lParam) {
    HWND hSlider = reinterpret_cast<HWND>(lParam);
    int code = LOWORD(wParam);
    int val = static_cast<int>(SendMessage(hSlider, TBM_GETPOS, 0, 0));

    SliderAnimState* s = GetSliderAnimState(hSlider);
    if (s) {
        if (code == TB_THUMBTRACK) {
            s->isDragging = true;
            s->isAnimating = false;
            s->currentPos = static_cast<float>(val);
            s->targetPos = static_cast<float>(val);
        } else if (code == TB_THUMBPOSITION || code == TB_ENDTRACK) {
            s->isDragging = false;
            s->currentPos = static_cast<float>(val);
            s->targetPos = static_cast<float>(val);
        }
    }

    if (hSlider == m_sliderCpu) {
        m_currentCpuWatts = val;
        SetWindowTextW(m_lblCpuWatts, (std::to_wstring(val) + L" W").c_str());
        InvalidateRect(m_sliderCpu, nullptr, FALSE);
        UpdateApplyButtonState();
    } else if (hSlider == m_sliderGpu) {
        m_currentGpuWatts = val;
        SetWindowTextW(m_lblGpuWatts, (std::to_wstring(val) + L" W").c_str());
        InvalidateRect(m_sliderGpu, nullptr, FALSE);
        UpdateApplyButtonState();
    } else if (hSlider == m_sliderFan) {
        m_currentFanPercent = val;
        InvalidateRect(m_sliderFan, nullptr, FALSE);
    } else if (hSlider == m_sliderLedBrightness) {
        m_currentLedBrightness = val;
        if (m_lblLedBrightness) SetWindowTextW(m_lblLedBrightness, (L"Brightness: " + std::to_wstring(val) + L"%").c_str());
        InvalidateRect(m_sliderLedBrightness, nullptr, FALSE);
    } else if (hSlider == m_sliderLedSpeed) {
        m_currentLedSpeed = val;
        if (m_lblLedSpeed) {
            std::wstring spdDesc = (val <= 3) ? L" (Slow)" : (val <= 7) ? L" (Med)" : L" (Fast)";
            SetWindowTextW(m_lblLedSpeed, (L"Tempo: " + std::to_wstring(val) + spdDesc).c_str());
        }
        InvalidateRect(m_sliderLedSpeed, nullptr, FALSE);
    } else if (hSlider == m_sliderCpuMin) {
        if (m_lblCpuMinVal) SetWindowTextW(m_lblCpuMinVal, (std::to_wstring(val) + L"%").c_str());
        InvalidateRect(m_sliderCpuMin, nullptr, FALSE);
    } else if (hSlider == m_sliderCpuMax) {
        if (m_lblCpuMaxVal) SetWindowTextW(m_lblCpuMaxVal, (std::to_wstring(val) + L"%").c_str());
        InvalidateRect(m_sliderCpuMax, nullptr, FALSE);
    }

    if (code != TB_THUMBPOSITION && code != TB_ENDTRACK) {
        return;
    }

    if (hSlider == m_sliderCpu) {
        ApplyCpuPowerSettings(val);
        SaveSettings();
    } else if (hSlider == m_sliderGpu) {
        ApplyGpuPowerSettings(val);
        SaveSettings();
    } else if (hSlider == m_sliderLedBrightness || hSlider == m_sliderLedSpeed) {
        OnLedApply();
    } else if (hSlider == m_sliderFan) {
        OnFanSliderChange(val);
    } else if (hSlider == m_sliderCpuMin) {
        OnCpuMinSliderChange(val);
    } else if (hSlider == m_sliderCpuMax) {
        OnCpuMaxSliderChange(val);
    }
}

void UI::OnVScroll(WPARAM wParam, LPARAM /*lParam*/) {
    int code = LOWORD(wParam);
    int pos = HIWORD(wParam);
    RECT client;
    GetClientRect(m_hwnd, &client);
    int clientH = client.bottom - client.top;
    int maxScroll = (std::max)(0, m_contentHeight - clientH);
    int newScroll = m_scrollY;

    switch (code) {
        case SB_LINEUP:   newScroll -= ScaleY(36); break;
        case SB_LINEDOWN: newScroll += ScaleY(36); break;
        case SB_PAGEUP:   newScroll -= clientH; break;
        case SB_PAGEDOWN: newScroll += clientH; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_TRACKPOS;
            newScroll = GetScrollInfo(m_hwnd, SB_VERT, &si) ? si.nTrackPos : pos;
            break;
        }
    }
    newScroll = (std::clamp)(newScroll, 0, maxScroll);
    if (newScroll != m_scrollY) {
        m_scrollY = newScroll;
        SetScrollPos(m_hwnd, SB_VERT, m_scrollY, TRUE);
        LayoutControls();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void UI::OnMouseWheel(short zDelta) {
    RECT client;
    GetClientRect(m_hwnd, &client);
    int clientH = client.bottom - client.top;
    int maxScroll = (std::max)(0, m_contentHeight - clientH);
    if (maxScroll <= 0) return;

    int scrollAmount = (zDelta / WHEEL_DELTA) * ScaleY(60);
    int newScroll = (std::clamp)(m_scrollY - scrollAmount, 0, maxScroll);

    if (newScroll != m_scrollY) {
        m_scrollY = newScroll;
        SetScrollPos(m_hwnd, SB_VERT, m_scrollY, TRUE);
        LayoutControls();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }
}

void UI::OnDestroy() {
    PostQuitMessage(0);
}

void UI::OnProfileChanged(ProfileType type) {
    m_isPerformanceMode = (type == ProfileType::Performance);
    UpdateProfileToggle(type);

    if (m_powerMgr) {
        const ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfile() : m_powerMgr->GetBatteryProfile();

        ApplyCpuPowerSettings(profile.cpuPl1Watts);
        ApplyGpuPowerSettings(profile.gpuPowerLimitMw / 1000);

        // Respect AutoFan mode & choose sensible acoustic defaults (Cool 0xA1 unlocks 135W quietly without 100% G-Mode scream!)
        bool autoFan = (m_fanMgr && m_fanMgr->IsAutoMode());
        FanPreset targetPreset = m_isPerformanceMode ? FanPreset::Cool : FanPreset::Silent;
        m_activeFanPreset = targetPreset;
        if (m_fanMgr) {
            m_fanMgr->ApplyPreset(targetPreset);
            m_fanMgr->EnableAutoMode(autoFan);
        }
        if (m_chkAutoFan) {
            SendMessage(m_chkAutoFan, BM_SETCHECK, autoFan ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        if (m_lblFanStatus) {
            SetWindowTextW(m_lblFanStatus, m_isPerformanceMode ? L"Performance Curve (135W TGP)" : L"Silent Eco Curve");
        }

        UpdateSlidersFromProfile(profile);
        UpdateRefreshRateControls(profile);
        UpdateWindowsPowerControls(profile);
    }

    if (m_autoLedEnabled && m_ledMgr) {
        if (m_isPerformanceMode) m_ledMgr->ApplyPerformanceMode();
        else m_ledMgr->ApplyBatteryMode();
    }

    if (m_btnProfileToggle) InvalidateRect(m_btnProfileToggle, nullptr, FALSE);
    if (m_btnFanSilent)     InvalidateRect(m_btnFanSilent, nullptr, FALSE);
    if (m_btnFanBalanced)   InvalidateRect(m_btnFanBalanced, nullptr, FALSE);
    if (m_btnFanCool)       InvalidateRect(m_btnFanCool, nullptr, FALSE);
    if (m_btnFanMax)        InvalidateRect(m_btnFanMax, nullptr, FALSE);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void UI::OnProfileToggle(bool isPerformance) {
    m_isPerformanceMode = isPerformance;
    if (m_powerMgr) {
        // ApplyProfile invokes the profile-changed callback which delegates to OnProfileChanged once!
        m_powerMgr->ApplyProfile(isPerformance ? ProfileType::Performance : ProfileType::Battery);
    }
    SaveSettings();
}

void UI::OnCpuSliderChange(int value) {
    m_currentCpuWatts = value;
    SetWindowTextW(m_lblCpuWatts, (std::to_wstring(value) + L" W").c_str());
    ApplyCpuPowerSettings(value);
}

void UI::OnGpuSliderChange(int value) {
    m_currentGpuWatts = value;
    SetWindowTextW(m_lblGpuWatts, (std::to_wstring(value) + L" W").c_str());
    ApplyGpuPowerSettings(value);
}

void UI::ApplyCpuPowerSettings(int cpuWatts) {
    if (!m_winPowerMgr) return;

    int minCpuPct = 5;
    int maxCpuPct = 25;
    BoostPolicy boost = BoostPolicy::Disabled;
    int epp = 4;
    CoolingPolicy cooling = CoolingPolicy::Passive;
    int maxFreqMhz = 1200; // 0 = Uncapped in Windows power scheme!

    if (cpuWatts <= 18) {
        minCpuPct = 5;  maxCpuPct = 25;  boost = BoostPolicy::Disabled;   epp = 4; cooling = CoolingPolicy::Passive; maxFreqMhz = 1200;
    } else if (cpuWatts <= 28) {
        minCpuPct = 5;  maxCpuPct = 45;  boost = BoostPolicy::Disabled;   epp = 3; cooling = CoolingPolicy::Passive; maxFreqMhz = 1800;
    } else if (cpuWatts <= 45) {
        minCpuPct = 5;  maxCpuPct = 75;  boost = BoostPolicy::Enabled;    epp = 2; cooling = CoolingPolicy::Active;  maxFreqMhz = 2800;
    } else if (cpuWatts <= 65) {
        minCpuPct = 10; maxCpuPct = 95;  boost = BoostPolicy::Enabled;    epp = 1; cooling = CoolingPolicy::Active;  maxFreqMhz = 3800;
    } else {
        minCpuPct = 20; maxCpuPct = 100; boost = BoostPolicy::Aggressive; epp = 0; cooling = CoolingPolicy::Active;  maxFreqMhz = 0;
    }

    m_winPowerMgr->SetProcessorMinState(minCpuPct, minCpuPct);
    m_winPowerMgr->SetProcessorMaxState(maxCpuPct, maxCpuPct);
    m_winPowerMgr->SetProcessorBoostPolicy(boost, boost);
    m_winPowerMgr->SetProcessorEnergyPerfPreference(epp, epp);
    m_winPowerMgr->SetSystemCoolingPolicy(cooling, cooling);
    // CRITICAL FIX: Always write maxFreqMhz (including 0 = Uncapped) so dragging back >65W removes any prior <=3.8GHz cap!
    m_winPowerMgr->SetProcessorMaxFrequency(maxFreqMhz, maxFreqMhz);
    m_winPowerMgr->CommitActiveScheme();

    if (m_powerMgr) {
        ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
        profile.cpuPl1Watts = cpuWatts;
        profile.cpuMinStatePercent = minCpuPct;
        profile.cpuMaxStatePercent = maxCpuPct;
        profile.boostPolicy = boost;
        profile.coolingPolicy = cooling;
        UpdateWindowsPowerControls(profile);
    }

    m_appliedCpuWatts = cpuWatts;
    UpdateApplyButtonState();
}

void UI::ApplyGpuPowerSettings(int gpuWatts) {
    if (m_powerMgr) {
        ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
        profile.gpuPowerLimitMw = gpuWatts * 1000;
    }

    if (m_gpuMgr && m_gpuMgr->IsAvailable()) {
        m_gpuMgr->SetPowerLimitMw(gpuWatts * 1000);
    }

    // Alienware BIOS EC Power Uncap:
    // 0xA3 = Quiet (55W), 0xA0 = Balanced (65-80W), 0xA1 = Performance (115-135W full TGP without 100% fan scream!).
    // Reserve 0xAB + GameShift 100% fans ONLY when user explicitly selects FanPreset::Max (G-Mode)!
    if (m_fanMgr) {
        if (m_activeFanPreset == FanPreset::Max) {
            m_fanMgr->SetAwccThermalProfile(0xA1);
            m_fanMgr->SetAwccThermalProfile(0xAB);
            m_fanMgr->SetGameShift(true);
        } else if (gpuWatts <= 55) {
            m_fanMgr->SetGameShift(false);
            m_fanMgr->SetAwccThermalProfile(0xA3);
        } else if (gpuWatts <= 90) {
            m_fanMgr->SetGameShift(false);
            m_fanMgr->SetAwccThermalProfile(0xA0);
        } else {
            m_fanMgr->SetGameShift(false);
            m_fanMgr->SetAwccThermalProfile(0xA1);
        }
    }

    m_appliedGpuWatts = gpuWatts;
    UpdateApplyButtonState();
}

void UI::OnRefreshRateAutoChange(bool checked) {
    if (m_powerMgr) {
        m_powerMgr->GetBatteryProfileMutable().autoRefreshRate = checked;
        m_powerMgr->GetPerformanceProfileMutable().autoRefreshRate = checked;
    }
    EnableWindow(m_comboRefreshRate, checked ? FALSE : TRUE);
    InvalidateRect(m_comboRefreshRate, nullptr, FALSE);

    if (checked && m_displayMgr && m_powerMgr) {
        bool onAc = m_powerMgr->IsOnAcPower();
        int dw = 1920, dh = 1080;
        m_displayMgr->GetCurrentResolution(&dw, &dh);
        int targetRate = onAc ? m_displayMgr->GetMaxSupportedRefreshRate(dw, dh) : m_displayMgr->GetMinSupportedRefreshRate(dw, dh);
        m_displayMgr->ApplyRefreshRateForProfile(!onAc, targetRate);
        int curRate = m_displayMgr->GetCurrentRefreshRate();
        m_cachedMetrics.currentRefreshRateHz = curRate;

        int count = static_cast<int>(SendMessage(m_comboRefreshRate, CB_GETCOUNT, 0, 0));
        for (int i = 0; i < count; ++i) {
            wchar_t buf[32];
            SendMessage(m_comboRefreshRate, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(buf));
            if (_wtoi(buf) == curRate) {
                SendMessage(m_comboRefreshRate, CB_SETCURSEL, i, 0);
                break;
            }
        }
    }
    if (m_monitor) m_monitor->NotifyDisplayOrPowerChanged();
    SaveSettings();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void UI::OnRefreshRateManualChange(int index) {
    if (index >= 0 && m_displayMgr) {
        wchar_t text[32];
        SendMessage(m_comboRefreshRate, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text));
        int rate = _wtoi(text);
        if (rate > 0 && m_displayMgr->SetRefreshRate(rate)) {
            m_cachedMetrics.currentRefreshRateHz = rate;
            if (m_chkAutoRefresh) {
                SendMessage(m_chkAutoRefresh, BM_SETCHECK, BST_UNCHECKED, 0);
                InvalidateRect(m_chkAutoRefresh, nullptr, FALSE);
            }
            if (m_powerMgr) {
                ProfileSettings& profile = m_isPerformanceMode ?
                    m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
                profile.autoRefreshRate = false;
                profile.refreshRateHz = rate;
            }
            if (m_monitor) m_monitor->NotifyDisplayOrPowerChanged();
            SaveSettings();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }
}

static bool RunHiddenCommand(const std::wstring& cmdLine, DWORD* outExitCode = nullptr) {
    std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
    buf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 4000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (outExitCode) *outExitCode = exitCode;
    return exitCode == 0;
}

bool UI::IsStartupTaskRegistered() const {
    DWORD code = 1;
    return RunHiddenCommand(L"schtasks.exe /Query /TN \"PowerConfigurator\"", &code);
}

void UI::OnStartupToggle(bool checked) {
    // Clean up legacy HKCU\...\Run entry (Windows silently blocks requireAdministrator binaries in Run key!)
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, L"PowerConfigurator");
        RegCloseKey(hKey);
    }

    if (checked) {
        wchar_t exePath[MAX_PATH] = { 0 };
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring cmd = L"schtasks.exe /Create /TN \"PowerConfigurator\" /TR \"\\\"" +
                           std::wstring(exePath) + L"\\\" --minimized\" /SC ONLOGON /RL HIGHEST /F";
        RunHiddenCommand(cmd);
    } else {
        RunHiddenCommand(L"schtasks.exe /Delete /TN \"PowerConfigurator\" /F");
    }
}

void UI::OnApplySettings() {
    int cpuWatts = static_cast<int>(SendMessage(m_sliderCpu, TBM_GETPOS, 0, 0));
    int gpuWatts = static_cast<int>(SendMessage(m_sliderGpu, TBM_GETPOS, 0, 0));

    ApplyCpuPowerSettings(cpuWatts);
    ApplyGpuPowerSettings(gpuWatts);
    SaveSettings();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void UI::OnAutoPowerChange(bool checked) {
    if (m_powerMgr) {
        m_powerMgr->SetAutoSwitchEnabled(checked);
    }
    SaveSettings();
}

void UI::OnGpuModeChange(GpuMode mode) {
    m_activeGpuMode = mode;
    if (m_optimusMgr) {
        m_optimusMgr->SetGpuMode(mode);
    }
    UpdateGpuModeDisplay(mode);
    if (m_monitor) m_monitor->NotifyDisplayOrPowerChanged();
    SaveSettings();
}

void UI::OnFanSliderChange(int value) {
    if (m_fanMgr) {
        m_fanMgr->EnableAutoMode(false);
        m_fanMgr->SetFanSpeed(value);
        if (m_chkAutoFan) {
            SendMessage(m_chkAutoFan, BM_SETCHECK, BST_UNCHECKED, 0);
            InvalidateRect(m_chkAutoFan, nullptr, FALSE);
        }
    }
}

void UI::OnAutoFanChange(bool checked) {
    if (m_fanMgr) {
        m_fanMgr->EnableAutoMode(checked);
        if (checked) {
            FanPreset preset = m_isPerformanceMode ? FanPreset::Balanced : FanPreset::Silent;
            m_activeFanPreset = preset;
            m_fanMgr->ApplyPreset(preset);
            if (m_lblFanStatus) SetWindowTextW(m_lblFanStatus, L"BIOS Dynamic Thermal Curve");
        }
    }
    if (m_btnFanSilent)   InvalidateRect(m_btnFanSilent, nullptr, FALSE);
    if (m_btnFanBalanced) InvalidateRect(m_btnFanBalanced, nullptr, FALSE);
    if (m_btnFanCool)     InvalidateRect(m_btnFanCool, nullptr, FALSE);
    if (m_btnFanMax)      InvalidateRect(m_btnFanMax, nullptr, FALSE);
    SaveSettings();
}

void UI::OnFanPreset(FanPreset preset) {
    m_activeFanPreset = preset;
    if (m_fanMgr) {
        bool useAuto = (preset == FanPreset::Balanced || preset == FanPreset::Silent);
        m_fanMgr->EnableAutoMode(useAuto);
        if (m_chkAutoFan) {
            SendMessage(m_chkAutoFan, BM_SETCHECK, useAuto ? BST_CHECKED : BST_UNCHECKED, 0);
            InvalidateRect(m_chkAutoFan, nullptr, FALSE);
        }
        m_fanMgr->ApplyPreset(preset);
        if (m_lblFanStatus) {
            const wchar_t* statusText = L"Balanced Dynamic Curve";
            if (preset == FanPreset::Silent) statusText = L"Quiet Acoustic Curve (55W)";
            else if (preset == FanPreset::Cool) statusText = L"Performance 0xA1 (135W TGP)";
            else if (preset == FanPreset::Max) statusText = L"GameShift G-Mode (100% Fans)";
            SetWindowTextW(m_lblFanStatus, statusText);
        }
    }
    if (m_btnFanSilent)   InvalidateRect(m_btnFanSilent, nullptr, FALSE);
    if (m_btnFanBalanced) InvalidateRect(m_btnFanBalanced, nullptr, FALSE);
    if (m_btnFanCool)     InvalidateRect(m_btnFanCool, nullptr, FALSE);
    if (m_btnFanMax)      InvalidateRect(m_btnFanMax, nullptr, FALSE);
    SaveSettings();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void UI::OnAutoLedChange(bool checked) {
    m_autoLedEnabled = checked;
    SaveSettings();
}

void UI::OnLedOff() {
    KillTimer(m_hwnd, IDT_LED_DYNAMIC);
    if (m_ledMgr) {
        m_ledMgr->StopDynamicEffects();
        m_ledMgr->TurnOffAllLeds();
    }
    if (m_comboLedMode) {
        SendMessage(m_comboLedMode, CB_SETCURSEL, 10, 0);
        InvalidateRect(m_comboLedMode, nullptr, FALSE);
    }
    SaveSettings();
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void UI::OnLedRestore() {
    KillTimer(m_hwnd, IDT_LED_DYNAMIC);
    if (m_comboLedZone)  { SendMessage(m_comboLedZone, CB_SETCURSEL, 0, 0);  InvalidateRect(m_comboLedZone, nullptr, FALSE); }
    if (m_comboLedMode)  { SendMessage(m_comboLedMode, CB_SETCURSEL, 0, 0);  InvalidateRect(m_comboLedMode, nullptr, FALSE); }
    if (m_comboLedColor) { SendMessage(m_comboLedColor, CB_SETCURSEL, 0, 0); InvalidateRect(m_comboLedColor, nullptr, FALSE); }
    OnLedApply();
}

void UI::OnLedOn() {
    if (m_comboLedMode && SendMessage(m_comboLedMode, CB_GETCURSEL, 0, 0) == 10) {
        SendMessage(m_comboLedMode, CB_SETCURSEL, 0, 0);
        InvalidateRect(m_comboLedMode, nullptr, FALSE);
    }
    if (m_sliderLedBrightness && SendMessage(m_sliderLedBrightness, TBM_GETPOS, 0, 0) == 0) {
        SendMessage(m_sliderLedBrightness, TBM_SETPOS, TRUE, 100);
        m_currentLedBrightness = 100;
        if (m_lblLedBrightness) SetWindowTextW(m_lblLedBrightness, L"Brightness: 100%");
        InvalidateRect(m_sliderLedBrightness, nullptr, FALSE);
    }
    OnLedApply();
}

void UI::OnLedRainbow() {
    if (m_comboLedZone) { SendMessage(m_comboLedZone, CB_SETCURSEL, 0, 0); InvalidateRect(m_comboLedZone, nullptr, FALSE); }
    if (m_comboLedMode) { SendMessage(m_comboLedMode, CB_SETCURSEL, static_cast<WPARAM>(LedEffect::Rainbow), 0); InvalidateRect(m_comboLedMode, nullptr, FALSE); }
    OnLedApply();
}

void UI::OnLedPickColor() {
    CHOOSECOLORW cc{};
    static COLORREF customColors[16] = {
        RGB(0, 180, 255), RGB(0, 64, 255), RGB(255, 0, 51), RGB(0, 255, 102),
        RGB(255, 0, 128), RGB(255, 204, 0), RGB(255, 102, 0), RGB(255, 255, 255),
        RGB(128, 0, 255), RGB(0, 255, 255), RGB(255, 255, 0), RGB(255, 0, 0),
        RGB(0, 255, 0), RGB(0, 0, 255), RGB(192, 192, 192), RGB(64, 64, 64)
    };
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = m_hwnd;
    cc.lpCustColors = customColors;
    cc.rgbResult = m_customLedColor;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;

    if (ChooseColorW(&cc)) {
        m_customLedColor = cc.rgbResult;
        if (m_comboLedColor) {
            SendMessage(m_comboLedColor, CB_SETCURSEL, 8, 0);
            InvalidateRect(m_comboLedColor, nullptr, FALSE);
        }
        if (m_btnPickColor) InvalidateRect(m_btnPickColor, nullptr, FALSE);
        OnLedApply();
    }
}

void UI::OnLedApply() {
    if (!m_ledMgr) return;

    int zoneIdx = (m_comboLedZone) ? static_cast<int>(SendMessage(m_comboLedZone, CB_GETCURSEL, 0, 0)) : 0;
    LightingZone zone = LightingZone::All;
    switch (zoneIdx) {
        case 1: zone = LightingZone::Keyboard; break;
        case 2: zone = LightingZone::Trackpad; break;
        case 3: zone = LightingZone::Logo; break;
        case 4: zone = LightingZone::PowerButton; break;
        default: zone = LightingZone::All; break;
    }

    int modeIdx = (m_comboLedMode) ? static_cast<int>(SendMessage(m_comboLedMode, CB_GETCURSEL, 0, 0)) : 0;
    LedEffect effect = (modeIdx >= 0 && modeIdx <= 15) ? static_cast<LedEffect>(modeIdx) : LedEffect::Static;

    int colorIdx = (m_comboLedColor) ? static_cast<int>(SendMessage(m_comboLedColor, CB_GETCURSEL, 0, 0)) : 0;
    COLORREF cRef = GetLedPresetColor(colorIdx);
    LedColor priColor(GetRValue(cRef), GetGValue(cRef), GetBValue(cRef));
    LedColor secColor(GetRValue(m_customSecColor), GetGValue(m_customSecColor), GetBValue(m_customSecColor));

    int brightness = (m_sliderLedBrightness) ?
        static_cast<int>(SendMessage(m_sliderLedBrightness, TBM_GETPOS, 0, 0)) : m_currentLedBrightness;
    int speed = (m_sliderLedSpeed) ?
        static_cast<int>(SendMessage(m_sliderLedSpeed, TBM_GETPOS, 0, 0)) : m_currentLedSpeed;

    if (effect == LedEffect::Off || brightness == 0) {
        if (zone == LightingZone::All) m_ledMgr->TurnOffAllLeds();
        else m_ledMgr->TurnOffZone(zone);
    } else {
        m_ledMgr->SetZoneEffect(zone, effect, priColor, secColor, brightness, speed);
        m_ledMgr->SaveCustomProfile(L"Custom", priColor, brightness, effect);
    }

    if (effect >= LedEffect::MusicVisualizer) {
        SetTimer(m_hwnd, IDT_LED_DYNAMIC, 33, nullptr);
    } else {
        KillTimer(m_hwnd, IDT_LED_DYNAMIC);
    }

    RECT hdrRect = LayoutToClient(m_layout.rHdrLed);
    InvalidateRect(m_hwnd, &hdrRect, FALSE);
    SaveSettings();
}

void UI::OnLedFetch() {
    if (!m_ledMgr) return;

    m_ledMgr->SyncAlienFxTools();
    auto profiles = m_ledMgr->FetchAlienFxToolsProfiles();

    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING | MF_DISABLED, 0, L"AlienFX / AWCC Presets");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    const UINT baseId = 20000;
    for (size_t i = 0; i < profiles.size(); ++i) {
        AppendMenuW(hMenu, MF_STRING, baseId + static_cast<UINT>(i), profiles[i].c_str());
    }

    RECT rcBtn{};
    GetWindowRect(m_btnLedFetch, &rcBtn);
    int selected = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, rcBtn.left, rcBtn.bottom, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);

    if (selected >= static_cast<int>(baseId) && selected < static_cast<int>(baseId + profiles.size())) {
        const std::wstring& chosen = profiles[static_cast<size_t>(selected - baseId)];
        m_ledMgr->ApplyAlienFxToolsProfile(chosen);

        if (chosen.find(L"Cyan") != std::wstring::npos && m_comboLedColor) SendMessage(m_comboLedColor, CB_SETCURSEL, 0, 0);
        else if (chosen.find(L"Night Rider") != std::wstring::npos && m_comboLedColor) SendMessage(m_comboLedColor, CB_SETCURSEL, 2, 0);

        if (m_comboLedMode) {
            if (chosen.find(L"Static") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 0, 0);
            else if (chosen.find(L"Breathing") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 1, 0);
            else if (chosen.find(L"Rainbow Wave") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 2, 0);
            else if (chosen.find(L"Spectrum") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 3, 0);
            else if (chosen.find(L"Scanner") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 6, 0);
            else if (chosen.find(L"Laser") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 7, 0);
            else if (chosen.find(L"Neon Wave") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 8, 0);
            else if (chosen.find(L"Stealth") != std::wstring::npos) SendMessage(m_comboLedMode, CB_SETCURSEL, 9, 0);
            InvalidateRect(m_comboLedMode, nullptr, FALSE);
        }
        if (m_comboLedColor) InvalidateRect(m_comboLedColor, nullptr, FALSE);
        SaveSettings();
    }
}

void UI::UpdateProfileToggle(ProfileType type) {
    m_isPerformanceMode = (type == ProfileType::Performance);
    if (m_btnProfileToggle) {
        InvalidateRect(m_btnProfileToggle, nullptr, FALSE);
    }
}

void UI::UpdateSlidersFromProfile(const ProfileSettings& profile) {
    m_updatingControls = true;
    int minGpuW = 35, maxGpuW = 140;
    if (m_sliderGpu) {
        minGpuW = static_cast<int>(SendMessage(m_sliderGpu, TBM_GETRANGEMIN, 0, 0));
        maxGpuW = static_cast<int>(SendMessage(m_sliderGpu, TBM_GETRANGEMAX, 0, 0));
    }
    m_currentCpuWatts = (std::clamp)(profile.cpuPl1Watts, 15, 125);
    m_currentGpuWatts = (std::clamp)(profile.gpuPowerLimitMw / 1000, minGpuW, maxGpuW);
    m_appliedCpuWatts = m_currentCpuWatts;
    m_appliedGpuWatts = m_currentGpuWatts;

    if (m_sliderCpu) {
        AnimateSliderTo(m_sliderCpu, m_currentCpuWatts);
        SetWindowTextW(m_lblCpuWatts, (std::to_wstring(m_currentCpuWatts) + L" W").c_str());
    }
    if (m_sliderGpu) {
        AnimateSliderTo(m_sliderGpu, m_currentGpuWatts);
        SetWindowTextW(m_lblGpuWatts, (std::to_wstring(m_currentGpuWatts) + L" W").c_str());
    }
    UpdateApplyButtonState();
    m_updatingControls = false;
}

void UI::UpdateRefreshRateControls(const ProfileSettings& profile) {
    if (m_chkAutoRefresh) {
        SendMessage(m_chkAutoRefresh, BM_SETCHECK, profile.autoRefreshRate ? BST_CHECKED : BST_UNCHECKED, 0);
        InvalidateRect(m_chkAutoRefresh, nullptr, FALSE);
    }
    if (m_comboRefreshRate) {
        // Respect Auto Refresh toggle instead of unconditionally re-enabling!
        EnableWindow(m_comboRefreshRate, profile.autoRefreshRate ? FALSE : TRUE);
        int count = static_cast<int>(SendMessage(m_comboRefreshRate, CB_GETCOUNT, 0, 0));
        for (int i = 0; i < count; ++i) {
            wchar_t buf[32];
            SendMessage(m_comboRefreshRate, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(buf));
            if (_wtoi(buf) == profile.refreshRateHz) {
                SendMessage(m_comboRefreshRate, CB_SETCURSEL, i, 0);
                break;
            }
        }
        InvalidateRect(m_comboRefreshRate, nullptr, FALSE);
    }
}

void UI::UpdateWindowsPowerControls(const ProfileSettings& profile) {
    m_updatingControls = true;
    if (m_comboPowerMode) {
        int idx = 1;
        if (profile.powerMode == PowerMode::MaximumBatteryLife || profile.powerMode == PowerMode::BetterBattery) idx = 0;
        else if (profile.powerMode == PowerMode::Balanced) idx = 1;
        else idx = 2;
        SendMessageW(m_comboPowerMode, CB_SETCURSEL, idx, 0);
        InvalidateRect(m_comboPowerMode, nullptr, FALSE);
    }
    if (m_comboSleep) {
        int idx = 0;
        if (profile.sleepMinutes <= 0) idx = 0;
        else if (profile.sleepMinutes <= 10) idx = 1;
        else if (profile.sleepMinutes <= 20) idx = 2;
        else if (profile.sleepMinutes <= 30) idx = 3;
        else idx = 4;
        SendMessageW(m_comboSleep, CB_SETCURSEL, idx, 0);
        InvalidateRect(m_comboSleep, nullptr, FALSE);
    }
    if (m_comboDisplayTimeout) {
        int idx = 0;
        if (profile.displayTurnOffMinutes <= 0) idx = 0;
        else if (profile.displayTurnOffMinutes <= 5) idx = 1;
        else if (profile.displayTurnOffMinutes <= 10) idx = 2;
        else if (profile.displayTurnOffMinutes <= 15) idx = 3;
        else idx = 4;
        SendMessageW(m_comboDisplayTimeout, CB_SETCURSEL, idx, 0);
        InvalidateRect(m_comboDisplayTimeout, nullptr, FALSE);
    }
    if (m_sliderCpuMin) {
        SendMessageW(m_sliderCpuMin, TBM_SETPOS, TRUE, profile.cpuMinStatePercent);
        InvalidateRect(m_sliderCpuMin, nullptr, FALSE);
        if (m_lblCpuMinVal) SetWindowTextW(m_lblCpuMinVal, (std::to_wstring(profile.cpuMinStatePercent) + L"%").c_str());
    }
    if (m_sliderCpuMax) {
        SendMessageW(m_sliderCpuMax, TBM_SETPOS, TRUE, profile.cpuMaxStatePercent);
        InvalidateRect(m_sliderCpuMax, nullptr, FALSE);
        if (m_lblCpuMaxVal) SetWindowTextW(m_lblCpuMaxVal, (std::to_wstring(profile.cpuMaxStatePercent) + L"%").c_str());
    }
    m_updatingControls = false;
}

void UI::UpdateMetrics(const SystemMetrics& metrics) {
    m_cachedMetrics = metrics;
    if (!IsWindowVisible(m_hwnd)) return;

    if (m_lblRefreshStatus && metrics.currentWidth > 0 && metrics.currentHeight > 0) {
        std::wstring spec = std::to_wstring(metrics.currentWidth) + L"\u00D7" + std::to_wstring(metrics.currentHeight) + L" G-Sync";
        wchar_t cur[64] = { 0 };
        GetWindowTextW(m_lblRefreshStatus, cur, 64);
        if (spec != cur) {
            SetWindowTextW(m_lblRefreshStatus, spec.c_str());
        }
    }

    const auto& L = m_layout;
    if (!m_compactMode && L.rHeaderBadge.right > L.rHeaderBadge.left) {
        InvalidateRect(m_hwnd, &L.rHeaderBadge, FALSE);
    }
    RECT rcTel = LayoutToClient(L.rTelemetry);
    InvalidateRect(m_hwnd, &rcTel, FALSE);
}

void UI::UpdateFanDisplay() {}
void UI::UpdateLedDisplay() {}

void UI::UpdateGpuModeDisplay(GpuMode mode) {
    m_activeGpuMode = mode;
    if (m_lblGpuModeDesc) {
        switch (mode) {
            case GpuMode::Auto:
                SetWindowTextW(m_lblGpuModeDesc, L"Dynamic Display Switch (Advanced Optimus) enabled");
                break;
            case GpuMode::IntegratedOnly:
                SetWindowTextW(m_lblGpuModeDesc, L"Eco iGPU Only: NVIDIA dGPU powered down for battery");
                break;
            case GpuMode::Hybrid:
                SetWindowTextW(m_lblGpuModeDesc, L"Optimus Hybrid: Automatic GPU switching per application");
                break;
            case GpuMode::DiscreteOnly:
                SetWindowTextW(m_lblGpuModeDesc, L"Direct MUX (dGPU Only): Lowest latency & max FPS");
                break;
        }
    }
    if (m_btnGpuAuto)       InvalidateRect(m_btnGpuAuto, nullptr, FALSE);
    if (m_btnGpuIntegrated) InvalidateRect(m_btnGpuIntegrated, nullptr, FALSE);
    if (m_btnGpuHybrid)     InvalidateRect(m_btnGpuHybrid, nullptr, FALSE);
    if (m_btnGpuDiscrete)   InvalidateRect(m_btnGpuDiscrete, nullptr, FALSE);
}

void UI::OnPowerModeChange(int index) {
    PowerMode mode = PowerMode::Balanced;
    if (index == 0) mode = PowerMode::MaximumBatteryLife;
    else if (index == 2) mode = PowerMode::MaximumPerformance;

    if (m_winPowerMgr) {
        m_winPowerMgr->SetPowerMode(mode);
        m_winPowerMgr->CommitActiveScheme();
    }
    if (m_powerMgr) {
        ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
        profile.powerMode = mode;
    }
    SaveSettings();
}

void UI::OnSleepTimeoutChange(int index) {
    const int mins[] = { 0, 10, 20, 30, 60 };
    int minutes = (index >= 0 && index < 5) ? mins[index] : 20;
    if (m_winPowerMgr) {
        m_winPowerMgr->SetSleepAfter(minutes, minutes);
        m_winPowerMgr->CommitActiveScheme();
    }
    if (m_powerMgr) {
        ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
        profile.sleepMinutes = minutes;
    }
    SaveSettings();
}

void UI::OnDisplayTimeoutChange(int index) {
    const int mins[] = { 0, 5, 10, 15, 30 };
    int minutes = (index >= 0 && index < 5) ? mins[index] : 5;
    if (m_winPowerMgr) {
        m_winPowerMgr->SetDisplayTurnOff(minutes, minutes);
        m_winPowerMgr->CommitActiveScheme();
    }
    if (m_powerMgr) {
        ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
        profile.displayTurnOffMinutes = minutes;
    }
    SaveSettings();
}

void UI::OnCpuMinSliderChange(int value) {
    if (m_lblCpuMinVal) SetWindowTextW(m_lblCpuMinVal, (std::to_wstring(value) + L"%").c_str());
    if (m_winPowerMgr) {
        m_winPowerMgr->SetProcessorMinState(value, value);
        m_winPowerMgr->CommitActiveScheme();
    }
    if (m_powerMgr) {
        ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
        profile.cpuMinStatePercent = value;
    }
    SaveSettings();
}

void UI::OnCpuMaxSliderChange(int value) {
    if (m_lblCpuMaxVal) SetWindowTextW(m_lblCpuMaxVal, (std::to_wstring(value) + L"%").c_str());
    if (m_winPowerMgr) {
        m_winPowerMgr->SetProcessorMaxState(value, value);
        m_winPowerMgr->CommitActiveScheme();
    }
    if (m_powerMgr) {
        ProfileSettings& profile = m_isPerformanceMode ?
            m_powerMgr->GetPerformanceProfileMutable() : m_powerMgr->GetBatteryProfileMutable();
        profile.cpuMaxStatePercent = value;
    }
    SaveSettings();
}

void UI::OnThemeSwatchClick(int themeIndex) {
    if (themeIndex >= 0 && themeIndex < 5) {
        ApplyTheme(static_cast<Theme::ThemeId>(themeIndex));
    }
}

void UI::DrawGpuModeCard(HDC, RECT) {}
void UI::DrawFanCard(HDC, RECT) {}
void UI::DrawLedCard(HDC, RECT) {}
void UI::DrawProgressBar(HDC, RECT, int, COLORREF) {}
void UI::DrawSegmentedButton(HDC, RECT, const wchar_t*, bool, bool) {}

void UI::ToggleCompactMode() {
    m_compactMode = !m_compactMode;
    if (m_btnCompact) {
        SendMessage(m_btnCompact, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(m_compactMode ? L"EXPAND" : L"MINI"));
        InvalidateRect(m_btnCompact, nullptr, FALSE);
    }

    if (m_compactMode) {
        m_borderless = true;
        m_scrollY = 0;
        ShowScrollBar(m_hwnd, SB_VERT, FALSE);

        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        SetWindowLongPtr(m_hwnd, GWL_EXSTYLE, WS_EX_TOOLWINDOW | (m_alwaysOnTop ? WS_EX_TOPMOST : 0));

        int newWidth = ScaleX(kCompactLogicalW);
        int newHeight = ScaleY(kCompactLogicalH);
        SetWindowPos(m_hwnd, m_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, newWidth, newHeight,
                     SWP_NOMOVE | SWP_FRAMECHANGED);

        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));

        const auto& metrics = Theme::ScaledMetrics(m_dpiX);
        m_layout = Layout::Compute(newWidth, newHeight, metrics, true, m_dpiX);
        LayoutControls();
        RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    } else {
        m_borderless = false;

        SetWindowLongPtr(m_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_VSCROLL);
        SetWindowLongPtr(m_hwnd, GWL_EXSTYLE, WS_EX_APPWINDOW | (m_alwaysOnTop ? WS_EX_TOPMOST : 0));

        RECT workArea{};
        SystemParametersInfo(SPI_GETWORKAREA, 0, &workArea, 0);
        int screenW = workArea.right - workArea.left;
        int screenH = workArea.bottom - workArea.top;
        int clientW = (screenW >= 1200) ? (std::min)(ScaleX(kWindowLogicalW), screenW - 36) : (std::min)(ScaleX(580), screenW - 36);
        int clientH = (std::min)(ScaleY(kWindowLogicalH), screenH - 56);

        RECT rect = { 0, 0, clientW, clientH };
        AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW | WS_VSCROLL, FALSE, WS_EX_APPWINDOW);
        int winW = rect.right - rect.left;
        int winH = rect.bottom - rect.top;

        SetWindowPos(m_hwnd, m_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, winW, winH, SWP_NOMOVE | SWP_FRAMECHANGED);
        Theme::SetTheme(m_hwnd, Theme::Current());

        const auto& metrics = Theme::ScaledMetrics(m_dpiX);
        m_layout = Layout::Compute(clientW, clientH, metrics, false, m_dpiX);
        m_contentHeight = m_layout.totalContentHeight;
        OnSize(SIZE_RESTORED, clientW, clientH);
    }
    SaveSettings();
}

void UI::ToggleAlwaysOnTop() {
    m_alwaysOnTop = !m_alwaysOnTop;
    SetWindowPos(m_hwnd, m_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (m_btnPin) InvalidateRect(m_btnPin, nullptr, FALSE);
}

void UI::ShowTrayMenu(POINT pt) {
    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, IDC_TRAY_SHOW, L"Open Power Configurator");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING | (!m_isPerformanceMode ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_PROFILE_BATTERY, L"Eco Saver Mode");
    AppendMenuW(hMenu, MF_STRING | (m_isPerformanceMode ? MF_CHECKED : MF_UNCHECKED),  IDC_TRAY_PROFILE_PERF,    L"Performance Mode");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING | (m_activeFanPreset == FanPreset::Silent   ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_FAN_SILENT,   L"Thermal: Silent");
    AppendMenuW(hMenu, MF_STRING | (m_activeFanPreset == FanPreset::Balanced ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_FAN_BALANCED, L"Thermal: Balanced");
    AppendMenuW(hMenu, MF_STRING | (m_activeFanPreset == FanPreset::Cool     ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_FAN_COOL,     L"Thermal: Cool (135W)");
    AppendMenuW(hMenu, MF_STRING | (m_activeFanPreset == FanPreset::Max      ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_FAN_MAX,      L"Thermal: G-Mode (100%)");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING, IDC_TRAY_LEDS_OFF, L"Turn Off All LEDs");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING | (m_compactMode ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_WIDGET_COMPACT, L"Compact Mini-HUD");
    AppendMenuW(hMenu, MF_STRING | (m_alwaysOnTop ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_WIDGET_ALWAYS_ON_TOP, L"Always on Top");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    HMENU hThemeMenu = CreatePopupMenu();
    auto curTheme = Theme::Current();
    AppendMenuW(hThemeMenu, MF_STRING | (curTheme == Theme::ThemeId::Stealth   ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_THEME_STEALTH,   L"Cryo Stealth (Default)");
    AppendMenuW(hThemeMenu, MF_STRING | (curTheme == Theme::ThemeId::Cyberpunk ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_THEME_CYBERPUNK, L"Cyberpunk (Neon District)");
    AppendMenuW(hThemeMenu, MF_STRING | (curTheme == Theme::ThemeId::Spectrum  ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_THEME_SPECTRUM,  L"Vivid Spectrum");
    AppendMenuW(hThemeMenu, MF_STRING | (curTheme == Theme::ThemeId::Phosphor  ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_THEME_PHOSPHOR,  L"Phosphor (Amber CRT)");
    AppendMenuW(hThemeMenu, MF_STRING | (curTheme == Theme::ThemeId::Solarized ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_THEME_SOLARIZED, L"Solarized (Light)");
    AppendMenuW(hThemeMenu, MF_STRING | (curTheme == Theme::ThemeId::Legacy    ? MF_CHECKED : MF_UNCHECKED), IDC_TRAY_THEME_LEGACY,    L"Legacy Obsidian");
    AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hThemeMenu), L"Interface Theme");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING, IDC_TRAY_EXIT, L"Exit");

    SetForegroundWindow(m_hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_NOANIMATION, pt.x, pt.y, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);
}

void UI::ToggleWindowVisibility() {
    if (IsWindowVisible(m_hwnd)) {
        ShowWindow(m_hwnd, SW_HIDE);
        if (m_monitor) m_monitor->SetUiVisible(false);
    } else {
        ShowWindow(m_hwnd, SW_RESTORE);
        SetForegroundWindow(m_hwnd);
        if (m_monitor) m_monitor->SetUiVisible(true);
    }
}

void UI::SaveSettings() {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\PowerConfigurator", 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        auto WriteDword = [&](const wchar_t* name, DWORD v) {
            RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
        };

        WriteDword(L"AutoPower", (m_powerMgr && m_powerMgr->IsAutoSwitchEnabled()) ? 1 : 0);
        WriteDword(L"AutoFan",   (m_fanMgr && m_fanMgr->IsAutoMode()) ? 1 : 0);
        WriteDword(L"AutoLed",   m_autoLedEnabled ? 1 : 0);
        WriteDword(L"GpuMode",   static_cast<DWORD>(m_activeGpuMode));
        WriteDword(L"FanPreset", static_cast<DWORD>(m_activeFanPreset));
        WriteDword(Theme::ThemeRegKey(), static_cast<DWORD>(Theme::Current()));

        if (m_powerMgr) {
            const auto& bat  = m_powerMgr->GetBatteryProfile();
            const auto& perf = m_powerMgr->GetPerformanceProfile();

            WriteDword(L"BatteryCpuWatts", static_cast<DWORD>(bat.cpuPl1Watts));
            WriteDword(L"BatteryGpuWatts", static_cast<DWORD>(bat.gpuPowerLimitMw / 1000));
            WriteDword(L"PerfCpuWatts",    static_cast<DWORD>(perf.cpuPl1Watts));
            WriteDword(L"PerfGpuWatts",    static_cast<DWORD>(perf.gpuPowerLimitMw / 1000));

            WriteDword(L"AutoRefresh",        bat.autoRefreshRate ? 1 : 0);
            WriteDword(L"BatteryRefreshRate", static_cast<DWORD>(bat.refreshRateHz));
            WriteDword(L"PerfRefreshRate",    static_cast<DWORD>(perf.refreshRateHz));

            // Separate Battery vs Performance OS power profile persistence (no cross-clobbering!)
            WriteDword(L"BatPowerMode",    static_cast<DWORD>(bat.powerMode));
            WriteDword(L"BatCpuMinState",  static_cast<DWORD>(bat.cpuMinStatePercent));
            WriteDword(L"BatCpuMaxState",  static_cast<DWORD>(bat.cpuMaxStatePercent));
            WriteDword(L"BatSleepMinutes", static_cast<DWORD>(bat.sleepMinutes));
            WriteDword(L"BatDispMinutes",  static_cast<DWORD>(bat.displayTurnOffMinutes));

            WriteDword(L"PerfPowerMode",    static_cast<DWORD>(perf.powerMode));
            WriteDword(L"PerfCpuMinState",  static_cast<DWORD>(perf.cpuMinStatePercent));
            WriteDword(L"PerfCpuMaxState",  static_cast<DWORD>(perf.cpuMaxStatePercent));
            WriteDword(L"PerfSleepMinutes", static_cast<DWORD>(perf.sleepMinutes));
            WriteDword(L"PerfDispMinutes",  static_cast<DWORD>(perf.displayTurnOffMinutes));
        }

        if (m_comboLedZone)  WriteDword(L"LedZone",  static_cast<DWORD>(SendMessage(m_comboLedZone, CB_GETCURSEL, 0, 0)));
        if (m_comboLedMode)  WriteDword(L"LedMode",  static_cast<DWORD>(SendMessage(m_comboLedMode, CB_GETCURSEL, 0, 0)));
        if (m_comboLedColor) WriteDword(L"LedColor", static_cast<DWORD>(SendMessage(m_comboLedColor, CB_GETCURSEL, 0, 0)));
        WriteDword(L"CustomLedColor", static_cast<DWORD>(m_customLedColor));
        if (m_sliderLedBrightness) WriteDword(L"LedBrightness", static_cast<DWORD>(SendMessage(m_sliderLedBrightness, TBM_GETPOS, 0, 0)));
        if (m_sliderLedSpeed)      WriteDword(L"LedSpeed",      static_cast<DWORD>(SendMessage(m_sliderLedSpeed, TBM_GETPOS, 0, 0)));

        WriteDword(L"WidgetCompact",     m_compactMode ? 1 : 0);
        WriteDword(L"WidgetAlwaysOnTop", m_alwaysOnTop ? 1 : 0);

        RECT wr;
        if (m_hwnd && GetWindowRect(m_hwnd, &wr)) {
            WriteDword(L"WidgetPosX", static_cast<DWORD>(wr.left));
            WriteDword(L"WidgetPosY", static_cast<DWORD>(wr.top));
            if (!m_compactMode) {
                WriteDword(L"WindowSizeW", static_cast<DWORD>(wr.right - wr.left));
                WriteDword(L"WindowSizeH", static_cast<DWORD>(wr.bottom - wr.top));
            }
        }
        RegCloseKey(hKey);
    }
}

void UI::LoadSettings() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\PowerConfigurator", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        auto ReadDword = [&](const wchar_t* name, DWORD& outVal) -> bool {
            DWORD sz = sizeof(DWORD);
            return RegQueryValueExW(hKey, name, nullptr, nullptr, reinterpret_cast<BYTE*>(&outVal), &sz) == ERROR_SUCCESS;
        };

        DWORD val = 0;
        if (ReadDword(L"AutoPower", val)) {
            bool enabled = (val != 0);
            if (m_powerMgr) m_powerMgr->SetAutoSwitchEnabled(enabled);
            if (m_chkAutoPower) SendMessage(m_chkAutoPower, BM_SETCHECK, enabled ? BST_CHECKED : BST_UNCHECKED, 0);
        }

        if (m_powerMgr) {
            auto& bat  = m_powerMgr->GetBatteryProfileMutable();
            auto& perf = m_powerMgr->GetPerformanceProfileMutable();

            if (ReadDword(L"BatteryCpuWatts", val) && val >= 15 && val <= 125) bat.cpuPl1Watts = static_cast<int>(val);
            if (ReadDword(L"BatteryGpuWatts", val) && val >= 25 && val <= 600) bat.gpuPowerLimitMw = static_cast<int>(val) * 1000;
            if (ReadDword(L"PerfCpuWatts", val)    && val >= 15 && val <= 125) perf.cpuPl1Watts = static_cast<int>(val);
            if (ReadDword(L"PerfGpuWatts", val)    && val >= 25 && val <= 600) perf.gpuPowerLimitMw = static_cast<int>(val) * 1000;

            if (ReadDword(L"AutoRefresh", val)) {
                bool autoRef = (val != 0);
                bat.autoRefreshRate = autoRef;
                perf.autoRefreshRate = autoRef;
            }
            if (ReadDword(L"BatteryRefreshRate", val) && val >= 30 && val <= 480) bat.refreshRateHz = static_cast<int>(val);
            if (ReadDword(L"PerfRefreshRate", val)    && val >= 30 && val <= 480) perf.refreshRateHz = static_cast<int>(val);

            if (ReadDword(L"BatPowerMode", val)    && val <= 4)   bat.powerMode = static_cast<PowerMode>(val);
            if (ReadDword(L"BatCpuMinState", val)  && val <= 100) bat.cpuMinStatePercent = static_cast<int>(val);
            if (ReadDword(L"BatCpuMaxState", val)  && val >= 5 && val <= 100) bat.cpuMaxStatePercent = static_cast<int>(val);
            if (ReadDword(L"BatSleepMinutes", val) && val <= 240) bat.sleepMinutes = static_cast<int>(val);
            if (ReadDword(L"BatDispMinutes", val)  && val <= 240) bat.displayTurnOffMinutes = static_cast<int>(val);

            if (ReadDword(L"PerfPowerMode", val)    && val <= 4)   perf.powerMode = static_cast<PowerMode>(val);
            if (ReadDword(L"PerfCpuMinState", val)  && val <= 100) perf.cpuMinStatePercent = static_cast<int>(val);
            if (ReadDword(L"PerfCpuMaxState", val)  && val >= 5 && val <= 100) perf.cpuMaxStatePercent = static_cast<int>(val);
            if (ReadDword(L"PerfSleepMinutes", val) && val <= 240) perf.sleepMinutes = static_cast<int>(val);
            if (ReadDword(L"PerfDispMinutes", val)  && val <= 240) perf.displayTurnOffMinutes = static_cast<int>(val);
        }

        if (ReadDword(L"AutoFan", val)) {
            if (m_fanMgr) m_fanMgr->EnableAutoMode(val != 0);
            if (m_chkAutoFan) SendMessage(m_chkAutoFan, BM_SETCHECK, (val != 0) ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        if (ReadDword(L"FanPreset", val) && val <= 3) {
            m_activeFanPreset = static_cast<FanPreset>(val);
        }
        if (ReadDword(L"AutoLed", val)) {
            m_autoLedEnabled = (val != 0);
            if (m_chkAutoLed) SendMessage(m_chkAutoLed, BM_SETCHECK, m_autoLedEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
        }

        // Theme (refresh fonts safely — never leave dangling HFONTs!)
        if (ReadDword(Theme::ThemeRegKey(), val) && val <= static_cast<DWORD>(Theme::ThemeId::Legacy)) {
            Theme::SetTheme(m_hwnd, static_cast<Theme::ThemeId>(val));
            RefreshFonts();
        }

        // Restore window position safely on visible monitor
        DWORD posX = 0, posY = 0;
        if (ReadDword(L"WidgetPosX", posX) && ReadDword(L"WidgetPosY", posY)) {
            int sx = static_cast<int>(posX);
            int sy = static_cast<int>(posY);
            RECT curWr{};
            GetWindowRect(m_hwnd, &curWr);
            int w = curWr.right - curWr.left;
            int h = curWr.bottom - curWr.top;

            if (!m_compactMode) {
                DWORD sw = 0, sh = 0;
                if (ReadDword(L"WindowSizeW", sw) && ReadDword(L"WindowSizeH", sh) &&
                    sw >= static_cast<DWORD>(ScaleX(520)) && sh >= static_cast<DWORD>(ScaleY(460))) {
                    w = static_cast<int>(sw);
                    h = static_cast<int>(sh);
                }
            } else {
                w = ScaleX(kCompactLogicalW);
                h = ScaleY(kCompactLogicalH);
            }

            RECT testRect = { sx, sy, sx + w, sy + h };
            if (MonitorFromRect(&testRect, MONITOR_DEFAULTTONULL) != nullptr) {
                SetWindowPos(m_hwnd, m_alwaysOnTop ? HWND_TOPMOST : nullptr, sx, sy, w, h,
                             (m_alwaysOnTop ? 0 : SWP_NOZORDER) | SWP_NOACTIVATE);
            }
        }

        if (ReadDword(L"CustomLedColor", val)) m_customLedColor = static_cast<COLORREF>(val);
        if (ReadDword(L"LedZone", val)  && m_comboLedZone)  SendMessage(m_comboLedZone, CB_SETCURSEL, val, 0);
        if (ReadDword(L"LedMode", val)  && m_comboLedMode)  SendMessage(m_comboLedMode, CB_SETCURSEL, val, 0);
        if (ReadDword(L"LedColor", val) && m_comboLedColor) SendMessage(m_comboLedColor, CB_SETCURSEL, val, 0);

        if (ReadDword(L"LedBrightness", val) && val <= 100) {
            m_currentLedBrightness = static_cast<int>(val);
            if (m_sliderLedBrightness) SendMessage(m_sliderLedBrightness, TBM_SETPOS, TRUE, val);
            if (m_lblLedBrightness) SetWindowTextW(m_lblLedBrightness, (L"Brightness: " + std::to_wstring(val) + L"%").c_str());
        }
        if (ReadDword(L"LedSpeed", val) && val >= 1 && val <= 10) {
            m_currentLedSpeed = static_cast<int>(val);
            if (m_sliderLedSpeed) SendMessage(m_sliderLedSpeed, TBM_SETPOS, TRUE, val);
            if (m_lblLedSpeed) {
                std::wstring spdDesc = (val <= 3) ? L" (Slow)" : (val <= 7) ? L" (Med)" : L" (Fast)";
                SetWindowTextW(m_lblLedSpeed, (L"Tempo: " + std::to_wstring(val) + spdDesc).c_str());
            }
        }

        if (ReadDword(L"GpuMode", val)) {
            GpuMode gm = static_cast<GpuMode>(val);
            if (gm >= GpuMode::Auto && gm <= GpuMode::DiscreteOnly) {
                m_activeGpuMode = gm;
                if (m_optimusMgr) m_optimusMgr->SetGpuMode(gm);
                UpdateGpuModeDisplay(gm);
            }
        }

        RegCloseKey(hKey);
    }

    // Check elevated Scheduled Task (or migrate legacy Run registry key)
    bool hasStartup = IsStartupTaskRegistered();
    if (!hasStartup) {
        HKEY hRunKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hRunKey) == ERROR_SUCCESS) {
            if (RegQueryValueExW(hRunKey, L"PowerConfigurator", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
                hasStartup = true;
            }
            RegCloseKey(hRunKey);
        }
        if (hasStartup) {
            OnStartupToggle(true); // Auto-upgrade broken Run key to elevated Scheduled Task!
        }
    }
    if (m_chkStartup) {
        SendMessage(m_chkStartup, BM_SETCHECK, hasStartup ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

std::wstring UI::GetGpuModeStatusString(GpuMode mode) {
    switch (mode) {
        case GpuMode::Auto:           return L"Auto DDS";
        case GpuMode::IntegratedOnly: return L"Eco iGPU";
        case GpuMode::Hybrid:         return L"Hybrid Optimus";
        case GpuMode::DiscreteOnly:   return L"dGPU Direct";
        default:                      return L"Hybrid";
    }
}

void UI::CreateTrayIcon() {
    m_nid.cbSize = sizeof(NOTIFYICONDATA);
    m_nid.hWnd = m_hwnd;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    m_nid.uCallbackMessage = WM_TRAYICON;
    m_nid.hIcon = m_appIconSmall ? m_appIconSmall : LoadIcon(nullptr, IDI_APPLICATION);
    std::wstring tip = L"Power Configurator \u2014 " + m_systemModelName;
    StringCchCopyW(m_nid.szTip, ARRAYSIZE(m_nid.szTip), tip.c_str());
    Shell_NotifyIcon(NIM_ADD, &m_nid);
}

void UI::DestroyTrayIcon() {
    if (m_nid.hWnd) {
        Shell_NotifyIcon(NIM_DELETE, &m_nid);
        m_nid.hWnd = nullptr;
    }
}
