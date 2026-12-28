#include "Monitor.h"
#include "PowerManager.h"
#include "GpuManager.h"
#include "CpuManager.h"
#include "DisplayManager.h"
#include "WindowsPowerManager.h"
#include "OptimusManager.h"
#include "LedManager.h"
#include "FanManager.h"

Monitor::Monitor() = default;

Monitor::~Monitor() {
    Stop();
}

bool Monitor::Initialize(PowerManager* powerMgr, GpuManager* gpuMgr, CpuManager* cpuMgr,
                         DisplayManager* displayMgr, WindowsPowerManager* winPowerMgr,
                         OptimusManager* optimusMgr, LedManager* ledMgr, FanManager* fanMgr,
                         MetricsCallback metricsCallback, LogCallback logCallback) {
    m_powerMgr = powerMgr;
    m_gpuMgr = gpuMgr;
    m_cpuMgr = cpuMgr;
    m_displayMgr = displayMgr;
    m_winPowerMgr = winPowerMgr;
    m_optimusMgr = optimusMgr;
    m_ledMgr = ledMgr;
    m_fanMgr = fanMgr;
    m_metricsCallback = metricsCallback;
    m_logCallback = logCallback;
    return true;
}

void Monitor::Start() {
    if (m_running.exchange(true)) return;
    m_thread = std::thread(&Monitor::Run, this);
}

void Monitor::Stop() {
    if (!m_running.exchange(false)) return;
    {
        std::lock_guard<std::mutex> lock(m_cvMutex);
        m_wakeRequested = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

SystemMetrics Monitor::GetLatestMetrics() const {
    std::lock_guard<std::mutex> lock(m_metricsMutex);
    return m_lastMetrics;
}

void Monitor::UpdateOnce() {
    {
        std::lock_guard<std::mutex> lock(m_cvMutex);
        m_wakeRequested = true;
    }
    m_cv.notify_one();
}

void Monitor::SetUiVisible(bool visible) {
    bool prev = m_uiVisible.exchange(visible);
    if (!prev && visible) {
        m_staticDirty.store(true);
        UpdateOnce();
    }
}

void Monitor::Run() {
    HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    // Initial collection
    CollectMetrics();

    while (m_running.load()) {
        auto waitTime = m_uiVisible.load() ? m_interval : std::chrono::milliseconds(5000);
        {
            std::unique_lock<std::mutex> lock(m_cvMutex);
            m_cv.wait_for(lock, waitTime, [this]() {
                return !m_running.load() || m_wakeRequested.load();
            });
            m_wakeRequested = false;
        }
        if (m_running.load()) {
            CollectMetrics();
        }
    }

    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
}

void Monitor::CollectMetrics() {
    SystemMetrics metrics;
    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        metrics.activePowerPlanName = m_lastMetrics.activePowerPlanName;
        metrics.currentRefreshRateHz = m_lastMetrics.currentRefreshRateHz;
        metrics.currentWidth = m_lastMetrics.currentWidth;
        metrics.currentHeight = m_lastMetrics.currentHeight;
        metrics.currentPowerMode = m_lastMetrics.currentPowerMode;
    }
    metrics.timestamp = std::chrono::steady_clock::now();

    bool uiVis = m_uiVisible.load();
    bool refreshStatic = m_staticDirty.exchange(false) || metrics.currentRefreshRateHz <= 0;

    // Power status
    SYSTEM_POWER_STATUS status{};
    if (GetSystemPowerStatus(&status)) {
        metrics.batteryPercent = status.BatteryLifePercent;
        metrics.isCharging = (status.BatteryFlag & 8) != 0 || (status.ACLineStatus == 1 && status.BatteryLifePercent < 100);
        metrics.isOnAc = (status.ACLineStatus == 1);

        if (status.BatteryLifeTime != (DWORD)-1) {
            metrics.estimatedMinutesRemaining = status.BatteryLifeTime / 60;
        } else {
            metrics.estimatedMinutesRemaining = -1;
        }
    }

    // GPU mode status
    if (m_optimusMgr) {
        metrics.gpuMode = m_optimusMgr->GetGpuMode();
    }

    // Static OS/Display config — queried only when dirty or first run (zero wasted 1Hz GDI/Registry polls)
    if (refreshStatic && uiVis) {
        if (m_winPowerMgr) {
            metrics.activePowerPlanName = m_winPowerMgr->GetActivePowerPlanName();
            metrics.currentPowerMode = m_winPowerMgr->GetCurrentPowerMode();
        }
        if (m_displayMgr) {
            metrics.currentRefreshRateHz = m_displayMgr->GetCurrentRefreshRate();
            m_displayMgr->GetCurrentResolution(&metrics.currentWidth, &metrics.currentHeight);
        }
    }

    // CPU metrics (only sample PDH when visible)
    if (m_cpuMgr && uiVis) {
        m_cpuMgr->UpdateMetrics(metrics);
    }

    // GPU metrics — skip NVML polling when hidden in tray or on battery in iGPU-only mode
    // so we never wake the NVIDIA dGPU from PCIe D3cold and waste 8-15W battery power!
    if (m_gpuMgr && uiVis) {
        bool allowNvml = metrics.isOnAc || (metrics.gpuMode != GpuMode::IntegratedOnly);
        if (allowNvml) {
            m_gpuMgr->UpdateMetrics(metrics);
        }
    }

    // Single-threaded AWCC WMI hardware fan tachometer & CPU package sensor poll
    if (m_fanMgr) {
        m_fanMgr->PollSensors();

        if (metrics.cpuTemperatureC <= 0.0 && m_fanMgr->GetCpuTemperature() > 0) {
            metrics.cpuTemperatureC = static_cast<double>(m_fanMgr->GetCpuTemperature());
        }
        if (metrics.gpuTemperatureC <= 0 && m_fanMgr->GetGpuTemperature() > 0 && metrics.isOnAc) {
            metrics.gpuTemperatureC = m_fanMgr->GetGpuTemperature();
        }

        if (metrics.cpuTemperatureC > 0.0 || metrics.gpuTemperatureC > 0) {
            m_fanMgr->UpdateTemperatures(static_cast<int>(metrics.cpuTemperatureC), metrics.gpuTemperatureC);
        }

        metrics.fanSpeedPercent = m_fanMgr->GetFanSpeed();
        metrics.fan1Rpm = m_fanMgr->GetFan1Rpm();
        metrics.fan2Rpm = m_fanMgr->GetFan2Rpm();
    }

    // LED status
    if (m_ledMgr) {
        metrics.ledAvailable = m_ledMgr->IsAvailable();
    }

    {
        std::lock_guard<std::mutex> lock(m_metricsMutex);
        m_lastMetrics = metrics;
    }

    // Notify UI only when visible
    if (uiVis && m_metricsCallback) {
        m_metricsCallback(metrics);
    }
}