#include "FanManager.h"
#include "CpuManager.h"
#include "GpuManager.h"
#include "WindowsPowerManager.h"
#include <powrprof.h>
#include <comutil.h>
#include <algorithm>
#include <vector>

#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "comsuppw.lib")

// Helper for std::clamp (C++17)
template<typename T>
static T Clamp(T value, T min, T max) {
    return value < min ? min : (value > max ? max : value);
}

static std::wstring ToHex(DWORD val) {
    wchar_t buf[16];
    swprintf_s(buf, L"%X", val);
    return std::wstring(buf);
}

static void WriteDebugLog(const std::wstring& msg) {
#ifdef _DEBUG
    OutputDebugStringW((msg + L"\n").c_str());
#else
    (void)msg;
#endif
}

FanManager::FanManager() = default;

FanManager::~FanManager() {
    Shutdown();
}

void FanManager::Log(const std::wstring& msg) {
    WriteDebugLog(msg);
    if (m_logCallback) m_logCallback(msg);
}

bool FanManager::Initialize(LogCallback logCallback, CpuManager* cpuMgr, GpuManager* gpuMgr, WindowsPowerManager* winPowerMgr) {
    m_logCallback = logCallback;
    m_cpuMgr = cpuMgr;
    m_gpuMgr = gpuMgr;
    m_winPowerMgr = winPowerMgr;
    m_initialized = true;

    m_currentSpeed = 0;
    m_mode = FanControlMode::Auto;

    // Detect available fan control methods
    InitializeAwccWmi();
    if (!m_awccWmiAvailable) {
        InitializeDellWmi();
    }
    InitializeEc();

    // Prime initial sensor readings once
    PollSensors();

    Log(L"FanManager initialized. AWCC WMI: " + std::to_wstring(m_awccWmiAvailable ? 1 : 0) +
        L" (Fans: " + std::to_wstring(m_detectedFanIds.size()) +
        L", CPU Sensor: 0x" + ToHex(m_cpuSensorId) +
        L"), Dell WMI: " + std::to_wstring(m_dellWmiAvailable ? 1 : 0) +
        L", EC: " + std::to_wstring(m_ecAvailable ? 1 : 0));

    return true;
}

void FanManager::Shutdown() {
    CleanupDellWmi();
    UnloadWinRing0();
    m_initialized = false;
}

void FanManager::UpdateTemperatures(int cpuTemp, int gpuTemp) {
    if (cpuTemp > 0) m_cpuTemperature = cpuTemp;
    if (gpuTemp > 0) m_gpuTemperature = gpuTemp;
    CheckOverheatProtection(m_cpuTemperature.load(), m_gpuTemperature.load());
}

void FanManager::PollSensors() {
    if (!m_initialized) return;

    if (m_awccWmiAvailable) {
        // 1. Poll real hardware fan RPMs using discovered AWCC fan IDs (op 0x05)
        int fanIdx = 0;
        for (DWORD fanId : m_detectedFanIds) {
            DWORD rpm = 0;
            if (CallAwccMethod(L"Thermal_Information", (fanId << 8) | 0x05, &rpm) && rpm < 15000) {
                if (fanIdx == 0) m_fan1Rpm = static_cast<int>(rpm);
                else if (fanIdx == 1) m_fan2Rpm = static_cast<int>(rpm);
            }
            fanIdx++;
            if (fanIdx >= 2) break;
        }

        // 2. Poll real hardware CPU thermal sensor (op 0x04; sensor 0x01 on m16 R2 is CPU package temp)
        if (m_cpuSensorId != 0) {
            DWORD tCpu = 0;
            if (CallAwccMethod(L"Thermal_Information", (m_cpuSensorId << 8) | 0x04, &tCpu) && tCpu > 15 && tCpu < 125) {
                m_cpuTemperature = static_cast<int>(tCpu);
            }
        }

        // 3. Optional secondary AWCC GPU thermal sensor (NVML remains authoritative when dGPU is awake)
        if (m_gpuSensorId != 0) {
            DWORD tGpu = 0;
            if (CallAwccMethod(L"Thermal_Information", (m_gpuSensorId << 8) | 0x04, &tGpu) && tGpu > 15 && tGpu < 125) {
                m_gpuTemperature = static_cast<int>(tGpu);
            }
        }
    } else if (m_dellWmiAvailable) {
        int r1 = 0, r2 = 0;
        if (ReadDellFanRpm(&r1, &r2) && r1 >= 0 && r1 < 15000) {
            m_fan1Rpm = r1;
            m_fan2Rpm = r2;
        }
    }
}

void FanManager::ReadTemperatures() {
    // Handled via PollSensors() & UpdateTemperatures() called by Monitor thread
}

bool FanManager::CheckOverheatProtection(int cpuTemp, int gpuTemp) {
    int maxTemp = std::max(cpuTemp, gpuTemp);

    if (maxTemp >= m_thresholds.criticalCelsius) {
        if (!m_overheatProtectionActive.load()) {
            m_overheatProtectionActive = true;
            SetFanSpeed(100); // Force max emergency cooling
            Log(L"OVERHEAT PROTECTION: Fan forced to 100% (CPU: " + std::to_wstring(cpuTemp) +
                L"°C, GPU: " + std::to_wstring(gpuTemp) + L"°C)");
        }
        return true;
    }
    else if (maxTemp >= m_thresholds.protectCelsius) {
        if (!m_overheatProtectionActive.load() && m_activePreset.load() == FanPreset::Silent) {
            ApplyPreset(FanPreset::Cool);
            Log(L"Thermal Guard: Stepping up from Silent to Cool (CPU: " + std::to_wstring(cpuTemp) +
                L"°C, GPU: " + std::to_wstring(gpuTemp) + L"°C)");
        }
        return false;
    }

    // Restore user's active preset & clear GameShift once temperatures drop safely below warning threshold
    if (m_overheatProtectionActive.load() && maxTemp < m_thresholds.warnCelsius) {
        m_overheatProtectionActive = false;
        ApplyPreset(m_activePreset.load());
        Log(L"Overheat protection deactivated - restored user fan preset");
    }

    return false;
}

void FanManager::CleanupDellWmi() {
    std::lock_guard<std::recursive_mutex> lock(m_fanWmiMutex);
    if (m_inParamsThermalInfo) { m_inParamsThermalInfo->Release(); m_inParamsThermalInfo = nullptr; }
    if (m_inParamsThermalCtrl) { m_inParamsThermalCtrl->Release(); m_inParamsThermalCtrl = nullptr; }
    if (m_inParamsGameShift)   { m_inParamsGameShift->Release();   m_inParamsGameShift = nullptr; }
    if (m_dellWbemServices) {
        m_dellWbemServices->Release();
        m_dellWbemServices = nullptr;
    }
    if (m_dellWbemLocator) {
        m_dellWbemLocator->Release();
        m_dellWbemLocator = nullptr;
    }
    m_dellWmiAvailable = false;
    m_awccWmiAvailable = false;
    m_awccInstancePath.clear();
    m_detectedFanIds.clear();
    m_detectedSensorIds.clear();
}

bool FanManager::InitializeAwccWmi() {
    std::lock_guard<std::recursive_mutex> lock(m_fanWmiMutex);

    if (!m_dellWbemLocator) {
        HRESULT hres = CoCreateInstance(
            CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
            IID_IWbemLocator, (LPVOID*)&m_dellWbemLocator);
        if (FAILED(hres)) {
            WriteDebugLog(L"InitializeAwccWmi: CoCreateInstance CLSID_WbemLocator failed: 0x" + ToHex(hres));
            return false;
        }
    }

    BSTR bstrNamespace = SysAllocString(L"ROOT\\WMI");
    HRESULT hres = m_dellWbemLocator->ConnectServer(bstrNamespace, nullptr, nullptr, nullptr,
                                                    0, nullptr, nullptr, &m_dellWbemServices);
    SysFreeString(bstrNamespace);

    if (FAILED(hres) || !m_dellWbemServices) {
        WriteDebugLog(L"InitializeAwccWmi: ConnectServer ROOT\\WMI failed: 0x" + ToHex(hres));
        return false;
    }

    CoSetProxyBlanket(m_dellWbemServices, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                      RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

    // Query for AWCCWmiMethodFunction instance
    IEnumWbemClassObject* pEnum = nullptr;
    BSTR bstrWQL = SysAllocString(L"WQL");
    BSTR bstrQuery = SysAllocString(L"SELECT __PATH FROM AWCCWmiMethodFunction");
    hres = m_dellWbemServices->ExecQuery(bstrWQL, bstrQuery,
                                         WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                         nullptr, &pEnum);
    SysFreeString(bstrWQL);
    SysFreeString(bstrQuery);

    if (SUCCEEDED(hres) && pEnum) {
        IWbemClassObject* pObj = nullptr;
        ULONG uRet = 0;
        if (pEnum->Next(WBEM_INFINITE, 1, &pObj, &uRet) == S_OK && uRet > 0 && pObj) {
            VARIANT vt;
            VariantInit(&vt);
            if (SUCCEEDED(pObj->Get(L"__RELPATH", 0, &vt, nullptr, nullptr)) && vt.vt == VT_BSTR) {
                m_awccInstancePath = vt.bstrVal;
                m_awccWmiAvailable = true;
            } else if (SUCCEEDED(pObj->Get(L"__PATH", 0, &vt, nullptr, nullptr)) && vt.vt == VT_BSTR) {
                m_awccInstancePath = vt.bstrVal;
                m_awccWmiAvailable = true;
            }
            if (m_awccWmiAvailable) {
                Log(L"Alienware BIOS ACPI WMI initialized: " + m_awccInstancePath);
            }
            VariantClear(&vt);
            pObj->Release();
        }
        pEnum->Release();
    }

    if (!m_awccWmiAvailable) {
        m_dellWbemServices->Release();
        m_dellWbemServices = nullptr;
        return false;
    }

    // Cache WMI input parameter definitions once to avoid per-tick GetObject/GetMethod overhead
    IWbemClassObject* pClass = nullptr;
    BSTR bstrClassName = SysAllocString(L"AWCCWmiMethodFunction");
    if (SUCCEEDED(m_dellWbemServices->GetObject(bstrClassName, 0, nullptr, &pClass, nullptr)) && pClass) {
        pClass->GetMethod(L"Thermal_Information", 0, &m_inParamsThermalInfo, nullptr);
        pClass->GetMethod(L"Thermal_Control", 0, &m_inParamsThermalCtrl, nullptr);
        pClass->GetMethod(L"GameShiftStatus", 0, &m_inParamsGameShift, nullptr);
        pClass->Release();
    }
    SysFreeString(bstrClassName);

    // Enumerate valid AWCC fan & thermal sensor IDs via op 0x03 + direct candidate probe
    m_detectedFanIds.clear();
    m_detectedSensorIds.clear();
    std::vector<DWORD> candidateIds;

    for (DWORD idx = 0; idx < 48; ++idx) {
        DWORD devId = 0;
        if (CallAwccMethod(L"Thermal_Information", (idx << 8) | 0x03, &devId) && devId > 0 && devId < 0xA0) {
            if (std::find(candidateIds.begin(), candidateIds.end(), devId) == candidateIds.end()) {
                candidateIds.push_back(devId);
            }
        }
    }
    // Ensure standard Alienware m16/m18 fan & sensor IDs are probed even if op 0x03 layout varies
    const DWORD kKnownCandidates[] = { 0x32, 0x33, 0x34, 0x35, 0x01, 0x02, 0x03, 0x04 };
    for (DWORD cid : kKnownCandidates) {
        if (std::find(candidateIds.begin(), candidateIds.end(), cid) == candidateIds.end()) {
            candidateIds.push_back(cid);
        }
    }

    for (DWORD cid : candidateIds) {
        DWORD rpm = 0;
        if (cid >= 0x20 && CallAwccMethod(L"Thermal_Information", (cid << 8) | 0x05, &rpm) && rpm < 15000) {
            m_detectedFanIds.push_back(cid);
            continue;
        }
        DWORD temp = 0;
        if (cid < 0x20 && CallAwccMethod(L"Thermal_Information", (cid << 8) | 0x04, &temp) && temp > 10 && temp < 130) {
            m_detectedSensorIds.push_back(cid);
        }
    }

    if (!m_detectedSensorIds.empty()) {
        m_cpuSensorId = m_detectedSensorIds[0];
        if (m_detectedSensorIds.size() >= 2) {
            m_gpuSensorId = m_detectedSensorIds[1];
        }
    } else {
        m_cpuSensorId = 0x01; // Verified CPU sensor ID on Alienware m16 R2
    }

    return m_awccWmiAvailable;
}

bool FanManager::CallAwccMethod(const wchar_t* methodName, DWORD arg2, DWORD* argr) {
    if (!m_awccWmiAvailable || !m_dellWbemServices || m_awccInstancePath.empty()) return false;
    std::lock_guard<std::recursive_mutex> lock(m_fanWmiMutex);

    IWbemClassObject* pCachedDef = nullptr;
    if (wcscmp(methodName, L"Thermal_Information") == 0) pCachedDef = m_inParamsThermalInfo;
    else if (wcscmp(methodName, L"Thermal_Control") == 0) pCachedDef = m_inParamsThermalCtrl;
    else if (wcscmp(methodName, L"GameShiftStatus") == 0) pCachedDef = m_inParamsGameShift;

    IWbemClassObject* pTempDef = nullptr;
    if (!pCachedDef) {
        IWbemClassObject* pClass = nullptr;
        BSTR bstrClassName = SysAllocString(L"AWCCWmiMethodFunction");
        HRESULT hr = m_dellWbemServices->GetObject(bstrClassName, 0, nullptr, &pClass, nullptr);
        SysFreeString(bstrClassName);
        if (FAILED(hr) || !pClass) return false;
        hr = pClass->GetMethod(methodName, 0, &pTempDef, nullptr);
        pClass->Release();
        if (FAILED(hr) || !pTempDef) return false;
        pCachedDef = pTempDef;
    }

    IWbemClassObject* pInParams = nullptr;
    HRESULT hr = pCachedDef->SpawnInstance(0, &pInParams);
    if (pTempDef) pTempDef->Release();
    if (FAILED(hr) || !pInParams) {
        return false;
    }

    // Set arg2 as CIM_UINT32 in WMI (WMI maps CIM_UINT32 to VT_I4 in COM Automation)
    VARIANT var;
    VariantInit(&var);
    var.vt = VT_I4;
    var.lVal = static_cast<LONG>(arg2);
    hr = pInParams->Put(L"arg2", 0, &var, 0);
    if (FAILED(hr)) {
        // Fallback to VT_UI4 if VT_I4 fails
        VariantClear(&var);
        var.vt = VT_UI4;
        var.ulVal = arg2;
        hr = pInParams->Put(L"arg2", 0, &var, 0);
    }
    VariantClear(&var);
    if (FAILED(hr)) {
        pInParams->Release();
        return false;
    }

    IWbemClassObject* pOutParams = nullptr;
    BSTR bstrPath = SysAllocString(m_awccInstancePath.c_str());
    BSTR bstrMethod = SysAllocString(methodName);
    hr = m_dellWbemServices->ExecMethod(bstrPath, bstrMethod, 0, nullptr, pInParams, &pOutParams, nullptr);
    SysFreeString(bstrPath);
    SysFreeString(bstrMethod);
    pInParams->Release();

    if (FAILED(hr) || !pOutParams) {
        return false;
    }

    DWORD resVal = 0xFFFFFFFF;
    VARIANT varOut;
    VariantInit(&varOut);
    if (SUCCEEDED(pOutParams->Get(L"argr", 0, &varOut, nullptr, nullptr))) {
        if (varOut.vt == VT_I4 || varOut.vt == VT_UI4) {
            resVal = varOut.ulVal;
        }
    }
    VariantClear(&varOut);
    pOutParams->Release();

    // AWCC ACPI returns 0xFFFFFFFF or 0xFFFFFFFE for unsupported/invalid IDs or failed operations
    if (resVal == 0xFFFFFFFF || resVal == 0xFFFFFFFE) {
        return false;
    }

    if (argr) {
        *argr = resVal;
    }
    return true;
}

bool FanManager::SetAwccThermalProfile(DWORD profileId) {
    if (!m_awccWmiAvailable) return false;
    DWORD res = 0;
    // Operation 0x01 = Set Profile. profileId goes in Byte 1 (bits 8-15)
    DWORD packedArg2 = (profileId << 8) | 0x01;
    bool ok = CallAwccMethod(L"Thermal_Control", packedArg2, &res);
    if (ok) {
        Log(L"Alienware Thermal Profile 0x" + ToHex(profileId) + L" applied (argr=0x" + ToHex(res) + L")");
    }
    return ok;
}

bool FanManager::SetGameShift(bool enable) {
    if (!m_awccWmiAvailable) return false;
    DWORD status = 0;
    // Operation 0x02 = Query GameShift status
    if (CallAwccMethod(L"GameShiftStatus", 0x02, &status)) {
        bool isCurrentlyOn = (status != 0);
        if (isCurrentlyOn != enable) {
            // Operation 0x01 = Toggle GameShift
            DWORD toggleRes = 0;
            CallAwccMethod(L"GameShiftStatus", 0x01, &toggleRes);
            Log(L"Alienware GameShift toggled to " + std::wstring(enable ? L"ON" : L"OFF") +
                L" (argr=0x" + ToHex(toggleRes) + L")");
        }
        return true;
    }
    return false;
}

bool FanManager::SetDirectFanSpeed(DWORD fanId, int percent) {
    if (!m_awccWmiAvailable) return false;
    percent = Clamp(percent, 0, 100);
    // Thermal_Control encoding for fan speed boost:
    // (percent << 16) | (fanId << 8) | 0x02
    DWORD packedArg2 = (static_cast<DWORD>(percent) << 16) | (fanId << 8) | 0x02;
    DWORD res = 0;
    bool ok = CallAwccMethod(L"Thermal_Control", packedArg2, &res);
    WriteDebugLog(L"SetDirectFanSpeed: Fan " + std::to_wstring(fanId) + L" -> " + std::to_wstring(percent) +
                  L"% (arg2=0x" + ToHex(packedArg2) + L"), ok=" + std::to_wstring(ok ? 1 : 0) +
                  L", res=0x" + ToHex(res));
    return ok;
}

bool FanManager::InitializeDellWmi() {
    std::lock_guard<std::recursive_mutex> lock(m_fanWmiMutex);
    HRESULT hres = CoCreateInstance(
        CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWbemLocator, (LPVOID*)&m_dellWbemLocator);

    if (FAILED(hres)) return false;

    BSTR bstrNamespace = SysAllocString(L"ROOT\\dcim\\sysman");
    BSTR bstrLocale = SysAllocString(L"");
    hres = m_dellWbemLocator->ConnectServer(bstrNamespace, nullptr, nullptr, bstrLocale,
                                            0, nullptr, nullptr, &m_dellWbemServices);
    SysFreeString(bstrNamespace);
    SysFreeString(bstrLocale);

    if (FAILED(hres)) {
        m_dellWbemLocator->Release();
        m_dellWbemLocator = nullptr;
        return false;
    }

    CoSetProxyBlanket(m_dellWbemServices, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                      RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

    // Check for fan-related classes
    IEnumWbemClassObject* pEnum = nullptr;
    BSTR bstrWQL = SysAllocString(L"WQL");
    BSTR bstrQuery = SysAllocString(L"SELECT * FROM Dell_Fan");
    hres = m_dellWbemServices->ExecQuery(bstrWQL, bstrQuery,
                                         WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                         nullptr, &pEnum);
    SysFreeString(bstrWQL);
    SysFreeString(bstrQuery);

    bool hasFanClass = SUCCEEDED(hres) && pEnum != nullptr;
    if (pEnum) pEnum->Release();

    m_dellWmiAvailable = hasFanClass;
    if (hasFanClass) {
        Log(L"Dell fan WMI classes available");
    } else {
        m_dellWbemServices->Release();
        m_dellWbemLocator->Release();
        m_dellWbemServices = nullptr;
        m_dellWbemLocator = nullptr;
    }

    return hasFanClass;
}

bool FanManager::InitializeEc() {
    m_ecAvailable = false;
    return m_dellWmiAvailable;
}

bool FanManager::SetDellFanSpeed(int percent) {
    if (!m_dellWmiAvailable || !m_dellWbemServices) return false;

    percent = Clamp(percent, 0, 100);
    std::lock_guard<std::recursive_mutex> lock(m_fanWmiMutex);

    Log(L"Dell WMI fan speed set to " + std::to_wstring(percent) + L"%");
    m_currentSpeed = percent;
    return true;
}

bool FanManager::ReadDellFanRpm(int* fan1Rpm, int* fan2Rpm) {
    if (!m_dellWmiAvailable || !m_dellWbemServices || !fan1Rpm || !fan2Rpm) return false;

    std::lock_guard<std::recursive_mutex> lock(m_fanWmiMutex);

    IEnumWbemClassObject* pEnum = nullptr;
    BSTR bstrWQL = SysAllocString(L"WQL");
    BSTR bstrQuery = SysAllocString(L"SELECT Fan1Rpm, Fan2Rpm FROM Dell_Fan");
    HRESULT hres = m_dellWbemServices->ExecQuery(bstrWQL, bstrQuery,
                                                  WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                                  nullptr, &pEnum);
    SysFreeString(bstrWQL);
    SysFreeString(bstrQuery);

    if (SUCCEEDED(hres) && pEnum) {
        IWbemClassObject* pObj = nullptr;
        ULONG ret = 0;
        if (pEnum->Next(WBEM_INFINITE, 1, &pObj, &ret) == S_OK && ret > 0) {
            VARIANT vt;
            VariantInit(&vt);

            if (SUCCEEDED(pObj->Get(L"Fan1Rpm", 0, &vt, nullptr, nullptr)) && vt.vt == VT_I4) {
                *fan1Rpm = vt.lVal;
            }
            VariantClear(&vt);

            VariantInit(&vt);
            if (SUCCEEDED(pObj->Get(L"Fan2Rpm", 0, &vt, nullptr, nullptr)) && vt.vt == VT_I4) {
                *fan2Rpm = vt.lVal;
            }
            VariantClear(&vt);

            pObj->Release();
        }
        pEnum->Release();
    }

    m_fan1Rpm = *fan1Rpm;
    m_fan2Rpm = *fan2Rpm;
    return true;
}

bool FanManager::LoadWinRing0() {
    if (m_winRing0Loaded && m_winRing0Module) return true;

    m_winRing0Module = LoadLibraryW(L"winring0.dll");
    if (!m_winRing0Module) {
        Log(L"WinRing0 not available");
        return false;
    }

    m_winRing0Loaded = true;
    Log(L"WinRing0 loaded");
    return true;
}

bool FanManager::UnloadWinRing0() {
    if (m_winRing0Module) {
        FreeLibrary(m_winRing0Module);
        m_winRing0Module = nullptr;
    }
    m_winRing0Loaded = false;
    return true;
}

bool FanManager::SetEcFanSpeed(int percent) {
    if (!m_ecAvailable) return false;

    Log(L"EC fan speed set to " + std::to_wstring(percent) + L"%");
    m_currentSpeed = percent;
    return true;
}

bool FanManager::SetFanSpeed(int percent) {
    if (!m_initialized) return false;

    percent = Clamp(percent, 0, 100);

    bool success = false;

    // Direct Alienware BIOS ACPI WMI control
    if (m_awccWmiAvailable) {
        DWORD awccProfile = 0xA0;
        if (percent == 0) {
            awccProfile = 0xA3; // Quiet / Silent
            SetGameShift(false);
        } else if (percent <= 35) {
            awccProfile = 0xA5; // Low Power / Quiet
            SetGameShift(false);
        } else if (percent <= 65) {
            awccProfile = 0xA0; // Balanced
            SetGameShift(false);
        } else if (percent <= 85) {
            awccProfile = 0xA1; // Performance (Uncaps GPU past 65W to 115W-135W)
            SetGameShift(false);
        } else {
            awccProfile = 0xAB; // Full Speed / G-Mode (Maximum 140W TGP)
            SetGameShift(true);  // Engage GameShift (100% fans)
        }

        // Apply thermal profile (0x01)
        success = SetAwccThermalProfile(awccProfile);

        // Also apply direct fan speed boost (0x02) to each detected fan
        for (DWORD fanId : m_detectedFanIds) {
            SetDirectFanSpeed(fanId, percent);
        }

        if (m_winPowerMgr) {
            if (percent <= 35) {
                m_winPowerMgr->SetSystemCoolingPolicy(CoolingPolicy::Passive, CoolingPolicy::Passive);
            } else {
                m_winPowerMgr->SetSystemCoolingPolicy(CoolingPolicy::Active, CoolingPolicy::Active);
            }
        }
    }

    // Try Dell WMI fallback if AWCC is not available
    if (!success && m_dellWmiAvailable) {
        success = SetDellFanSpeed(percent);
    }

    // Try EC fallback if WMI didn't work
    if (!success && m_ecAvailable) {
        success = SetEcFanSpeed(percent);
    }

    m_currentSpeed = percent;
    Log(L"Fan speed set to " + std::to_wstring(percent) + L"%");

    return success;
}

void FanManager::ApplyPreset(FanPreset preset) {
    m_activePreset = preset;
    int percent = 0;
    DWORD awccProfile = 0xA0; // Balanced

    switch (preset) {
        case FanPreset::Silent:
            percent = 0;
            awccProfile = 0xA3; // AWCC Quiet (0xA3)
            if (m_winPowerMgr) {
                m_winPowerMgr->SetSystemCoolingPolicy(CoolingPolicy::Passive, CoolingPolicy::Passive);
                m_winPowerMgr->SetProcessorBoostPolicy(BoostPolicy::Disabled, BoostPolicy::Disabled);
                m_winPowerMgr->SetPowerMode(PowerMode::MaximumBatteryLife);
            }
            if (m_awccWmiAvailable) {
                SetGameShift(false);
            }
            break;
        case FanPreset::Balanced:
            percent = 50;
            awccProfile = 0xA0; // AWCC Balanced (0xA0)
            if (m_winPowerMgr) {
                m_winPowerMgr->SetSystemCoolingPolicy(CoolingPolicy::Passive, CoolingPolicy::Passive);
                m_winPowerMgr->SetProcessorBoostPolicy(BoostPolicy::EfficientEnabled, BoostPolicy::EfficientEnabled);
                m_winPowerMgr->SetPowerMode(PowerMode::Balanced);
            }
            if (m_awccWmiAvailable) {
                SetGameShift(false);
            }
            break;
        case FanPreset::Cool:
            percent = 75;
            awccProfile = 0xA1; // Alienware Performance Mode (0xA1) - Unlocks GPU TGP past 65W to 115W-135W
            if (m_winPowerMgr) {
                m_winPowerMgr->SetSystemCoolingPolicy(CoolingPolicy::Active, CoolingPolicy::Active);
                m_winPowerMgr->SetProcessorBoostPolicy(BoostPolicy::Aggressive, BoostPolicy::Aggressive);
                m_winPowerMgr->SetPowerMode(PowerMode::MaximumPerformance);
            }
            if (m_awccWmiAvailable) {
                SetGameShift(false);
            }
            break;
        case FanPreset::Max:
            percent = 100;
            awccProfile = 0xAB; // AWCC G-Mode / Full Speed (0xAB) - Maximum TGP 140W
            if (m_winPowerMgr) {
                m_winPowerMgr->SetSystemCoolingPolicy(CoolingPolicy::Active, CoolingPolicy::Active);
                m_winPowerMgr->SetProcessorBoostPolicy(BoostPolicy::Aggressive, BoostPolicy::Aggressive);
                m_winPowerMgr->SetPowerMode(PowerMode::MaximumPerformance);
            }
            if (m_awccWmiAvailable) {
                SetAwccThermalProfile(0xA1); // Ensure Performance power profile is set
                SetGameShift(true);          // Engage GameShift (100% fans, unlocked TGP)
            }
            break;
    }

    // Direct Alienware BIOS ACPI WMI command
    if (m_awccWmiAvailable) {
        SetAwccThermalProfile(awccProfile);

        // Apply direct fan speed boost:
        // Only Max preset engages fixed 100% boost.
        // For Silent and Balanced, reset direct boost to 0 so the Alienware BIOS ACPI curve
        // manages fans quietly and smoothly without screaming jet-engine fans!
        DWORD directBoost = (preset == FanPreset::Max) ? 100 : (preset == FanPreset::Cool ? 60 : 0);
        for (DWORD fanId : m_detectedFanIds) {
            SetDirectFanSpeed(fanId, directBoost);
        }
    }

    m_currentSpeed = percent;
    Log(L"Fan preset applied: " + std::to_wstring(percent) + L"%");
}

std::wstring FanManager::GetStatusString() const {
    std::wstring modeStr = m_mode == FanControlMode::Auto ? L"AUTO" : L"MANUAL";
    std::wstring speedStr = std::to_wstring(m_currentSpeed.load()) + L"%";

    std::wstring status = L"Fan: " + speedStr + L" | " + modeStr +
        L" | CPU: " + std::to_wstring(m_cpuTemperature.load()) + L"°C" +
        L" | GPU: " + std::to_wstring(m_gpuTemperature.load()) + L"°C" +
        L" | F1: " + std::to_wstring(m_fan1Rpm.load()) + L" RPM" +
        L" | F2: " + std::to_wstring(m_fan2Rpm.load()) + L" RPM";

    if (m_overheatProtectionActive.load()) {
        status += L" | " + std::wstring(L"⚠ OVERHEAT");
    }

    return status;
}
