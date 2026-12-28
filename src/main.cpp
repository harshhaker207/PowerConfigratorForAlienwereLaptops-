#include "UI.h"
#include "PowerManager.h"
#include "GpuManager.h"
#include "CpuManager.h"
#include "DisplayManager.h"
#include "WindowsPowerManager.h"
#include "OptimusManager.h"
#include "LedManager.h"
#include "FanManager.h"
#include "Monitor.h"
#include <shellapi.h>
#include <algorithm>

// Forward declarations
LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
void OnProfileChanged(ProfileType type);

// Global managers (for callback access)
static PowerManager* g_powerMgr = nullptr;
static GpuManager* g_gpuMgr = nullptr;
static CpuManager* g_cpuMgr = nullptr;
static DisplayManager* g_displayMgr = nullptr;
static WindowsPowerManager* g_winPowerMgr = nullptr;
static OptimusManager* g_optimusMgr = nullptr;
static LedManager* g_ledMgr = nullptr;
static FanManager* g_fanMgr = nullptr;
static Monitor* g_monitor = nullptr;
static UI* g_uiPtr = nullptr;

// Window state
static bool g_isPerformanceMode = false;

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;

    std::wstring cmd = lpCmdLine ? lpCmdLine : L"";
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), ::towlower);
    bool isCliLedCmd = (cmd.find(L"leds-off") != std::wstring::npos || cmd.find(L"ledsoff") != std::wstring::npos ||
                        cmd.find(L"leds-on") != std::wstring::npos || cmd.find(L"ledson") != std::wstring::npos ||
                        cmd.find(L"leds-restore") != std::wstring::npos ||
                        cmd.find(L"leds-rainbow") != std::wstring::npos || cmd.find(L"rainbow") != std::wstring::npos ||
                        cmd.find(L"leds-breathing") != std::wstring::npos || cmd.find(L"breathing") != std::wstring::npos);
    bool startMinimized = (cmd.find(L"--minimized") != std::wstring::npos || cmd.find(L"-minimized") != std::wstring::npos);

    // Check for admin rights
    if (!IsAdmin()) {
        wchar_t szExePath[MAX_PATH];
        if (GetModuleFileNameW(nullptr, szExePath, MAX_PATH)) {
            SHELLEXECUTEINFO sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask = 0;
            sei.lpVerb = L"runas";
            sei.lpFile = szExePath;
            sei.lpParameters = lpCmdLine;
            sei.nShow = startMinimized ? SW_HIDE : nCmdShow;
            if (ShellExecuteEx(&sei)) {
                return 0;
            }
        }
        MessageBoxW(nullptr, L"Administrator privileges required to modify power settings.", L"Power Configurator", MB_ICONERROR | MB_OK);
        return 1;
    }

    // Graceful single-instance activation (never TerminateProcess, which leaves ghost tray icons!)
    HANDLE hMutex = nullptr;
    if (!isCliLedCmd) {
        hMutex = CreateMutexW(nullptr, TRUE, L"Global\\PowerConfiguratorMutex");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existing = FindWindowW(L"PowerConfiguratorWindow", nullptr);
            if (existing) {
                PostMessageW(existing, WM_APP + 2 /* WM_APP_SHOW_EXISTING */, 0, 0);
                SetForegroundWindow(existing);
            }
            if (hMutex) CloseHandle(hMutex);
            return 0;
        }
    }

    // Initialize COM (STA on UI thread for Shell/Common Dialogs; Monitor runs its own MTA worker thread)
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        if (hMutex) CloseHandle(hMutex);
        MessageBoxW(nullptr, L"Failed to initialize COM.", L"Power Configurator", MB_ICONERROR | MB_OK);
        return 1;
    }

    CoInitializeSecurity(
        nullptr,
        -1,
        nullptr,
        nullptr,
        RPC_C_AUTHN_LEVEL_DEFAULT,
        RPC_C_IMP_LEVEL_IMPERSONATE,
        nullptr,
        EOAC_NONE,
        nullptr
    );

    auto logCallback = [](const std::wstring& msg) {
#ifdef _DEBUG
        OutputDebugStringW((msg + L"\n").c_str());
#else
        (void)msg;
#endif
    };

    // Headless CLI LED commands — fast path without touching or killing any running tray daemon
    if (isCliLedCmd) {
        WindowsPowerManager winPowerMgr;
        LedManager ledMgr;
        winPowerMgr.Initialize(logCallback);
        ledMgr.Initialize(logCallback, &winPowerMgr);

        if (cmd.find(L"leds-off") != std::wstring::npos || cmd.find(L"ledsoff") != std::wstring::npos) {
            ledMgr.TurnOffAllLeds();
        } else if (cmd.find(L"leds-on") != std::wstring::npos || cmd.find(L"ledson") != std::wstring::npos || cmd.find(L"leds-restore") != std::wstring::npos) {
            ledMgr.TurnOnAllLeds(LedColor(0, 180, 255), LedEffect::Static);
        } else if (cmd.find(L"leds-rainbow") != std::wstring::npos || cmd.find(L"rainbow") != std::wstring::npos) {
            ledMgr.SetZoneEffect(LightingZone::All, LedEffect::Rainbow, LedColor(0, 180, 255));
        } else if (cmd.find(L"leds-breathing") != std::wstring::npos || cmd.find(L"breathing") != std::wstring::npos) {
            ledMgr.SetZoneEffect(LightingZone::All, LedEffect::Breathing, LedColor(0, 180, 255));
        }

        ledMgr.Shutdown();
        CoUninitialize();
        return 0;
    }

    // Create managers
    PowerManager powerMgr;
    GpuManager gpuMgr;
    CpuManager cpuMgr;
    DisplayManager displayMgr;
    WindowsPowerManager winPowerMgr;
    OptimusManager optimusMgr;
    LedManager ledMgr;
    FanManager fanMgr;
    Monitor monitor;

    g_powerMgr = &powerMgr;
    g_gpuMgr = &gpuMgr;
    g_cpuMgr = &cpuMgr;
    g_displayMgr = &displayMgr;
    g_winPowerMgr = &winPowerMgr;
    g_optimusMgr = &optimusMgr;
    g_ledMgr = &ledMgr;
    g_fanMgr = &fanMgr;
    g_monitor = &monitor;

    powerMgr.Initialize(logCallback);
    gpuMgr.Initialize(logCallback);
    cpuMgr.Initialize(logCallback);
    displayMgr.Initialize(logCallback);
    winPowerMgr.Initialize(logCallback);
    optimusMgr.Initialize(logCallback);
    ledMgr.Initialize(logCallback, &winPowerMgr);
    fanMgr.Initialize(logCallback, &cpuMgr, &gpuMgr, &winPowerMgr);

    // Create UI
    UI ui;
    g_uiPtr = &ui;

    // Set up profile change callback (UI::OnProfileChanged coordinates single-pass hardware application)
    powerMgr.SetProfileChangedCallback([](ProfileType type) {
        ProfileSettings& profile = (type == ProfileType::Performance) ?
            g_powerMgr->GetPerformanceProfileMutable() : g_powerMgr->GetBatteryProfileMutable();

        g_winPowerMgr->ApplyProfileSettings(profile);

        if (g_gpuMgr->IsAvailable()) {
            g_gpuMgr->SetPowerLimitMw(profile.gpuPowerLimitMw);
        }

        if (profile.autoRefreshRate) {
            g_displayMgr->ApplyRefreshRateForProfile(profile.isBatteryProfile, profile.refreshRateHz);
        } else {
            g_displayMgr->SetRefreshRate(profile.refreshRateHz);
        }

        if (g_uiPtr) {
            g_uiPtr->OnProfileChanged(type);
        }
        if (g_monitor) {
            g_monitor->NotifyDisplayOrPowerChanged();
        }
    });

    // Detect initial power source state before UI loads persisted user settings
    powerMgr.RefreshAcStatus();

    // Create monitor with UI message notification
    monitor.Initialize(&powerMgr, &gpuMgr, &cpuMgr, &displayMgr, &winPowerMgr,
                       &optimusMgr, &ledMgr, &fanMgr,
        [&ui](const SystemMetrics&) {
            if (ui.GetWindowHandle()) {
                PostMessage(ui.GetWindowHandle(), WM_APP_METRICS_UPDATED, 0, 0);
            }
        },
        logCallback);

    int initialShow = startMinimized ? SW_HIDE : nCmdShow;
    if (!ui.Initialize(hInstance, initialShow, &powerMgr, &gpuMgr, &cpuMgr, &displayMgr,
                       &winPowerMgr, &optimusMgr, &ledMgr, &fanMgr, &monitor)) {
        if (hMutex) CloseHandle(hMutex);
        CoUninitialize();
        MessageBoxW(nullptr, L"Failed to create UI.", L"Power Configurator", MB_ICONERROR | MB_OK);
        return 1;
    }

    // Register for OS power setting notifications
    HPOWERNOTIFY hPwrSrc = RegisterPowerSettingNotification(ui.GetWindowHandle(), &GUID_ACDC_POWER_SOURCE, DEVICE_NOTIFY_WINDOW_HANDLE);
    HPOWERNOTIFY hBatPct = RegisterPowerSettingNotification(ui.GetWindowHandle(), &GUID_BATTERY_PERCENTAGE_REMAINING, DEVICE_NOTIFY_WINDOW_HANDLE);
    HPOWERNOTIFY hPwrMode = RegisterPowerSettingNotification(ui.GetWindowHandle(), &GUID_POWER_MODE_SLIDER, DEVICE_NOTIFY_WINDOW_HANDLE);

    // Run message loop
    int result = ui.RunMessageLoop();

    // Unregister power notifications
    if (hPwrSrc) UnregisterPowerSettingNotification(hPwrSrc);
    if (hBatPct) UnregisterPowerSettingNotification(hBatPct);
    if (hPwrMode) UnregisterPowerSettingNotification(hPwrMode);

    // Cleanup
    ui.Shutdown();
    monitor.Stop();
    gpuMgr.Shutdown();
    cpuMgr.Shutdown();
    fanMgr.Shutdown();
    ledMgr.Shutdown();
    optimusMgr.Shutdown();
    powerMgr.Shutdown();
    CoUninitialize();
    if (hMutex) CloseHandle(hMutex);

    // Clear globals
    g_powerMgr = nullptr;
    g_gpuMgr = nullptr;
    g_cpuMgr = nullptr;
    g_displayMgr = nullptr;
    g_winPowerMgr = nullptr;
    g_optimusMgr = nullptr;
    g_ledMgr = nullptr;
    g_fanMgr = nullptr;
    g_monitor = nullptr;
    g_uiPtr = nullptr;

    return result;
}