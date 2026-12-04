// Multi-monitor brightness engine for Project Valley Action Center.
// Supports both internal displays (WMI WmiMonitorBrightness) and external monitors (DDC/CI high-level + VCP 0x10 fallback)
// on a dedicated non-blocking background thread so slider drags are always instantaneous.
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <wbemidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace monitors {

enum Method {
    M_NONE = 0,
    M_WMI,
    M_DDC_HL,
    M_DDC_VCP
};

struct Display {
    std::wstring deviceName;    // e.g. \\.\DISPLAY1
    std::wstring friendlyName;  // e.g. "LG ULTRAGEAR" or "Built-in display"
    std::wstring wmiInstance;   // WMI InstanceName when method == M_WMI
    HMONITOR hmon = nullptr;
    RECT rect{};
    bool isPrimary = false;
    bool isInternal = false;
    Method method = M_NONE;
    int brightness = 50;        // 0..100
    DWORD ddcMin = 0;
    DWORD ddcMax = 100;
};

namespace detail {

struct ConfigInfo {
    std::wstring friendlyName;
    bool isInternal = false;
};

inline bool isInternalOutputTech(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech) {
    return tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL
        || tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED
        || tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS
        || tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
}

inline std::map<std::wstring, ConfigInfo> queryDisplayConfigNames() {
    std::map<std::wstring, ConfigInfo> out;
    UINT32 numPaths = 0, numModes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPaths, &numModes) != ERROR_SUCCESS || numPaths == 0)
        return out;

    std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPaths);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPaths, paths.data(), &numModes, modes.data(), nullptr) != ERROR_SUCCESS)
        return out;

    for (UINT32 i = 0; i < numPaths; ++i) {
        const auto& p = paths[i];

        DISPLAYCONFIG_SOURCE_DEVICE_NAME srcName{};
        srcName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        srcName.header.size = sizeof(srcName);
        srcName.header.adapterId = p.sourceInfo.adapterId;
        srcName.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&srcName.header) != ERROR_SUCCESS)
            continue;

        std::wstring gdiName(srcName.viewGdiDeviceName);
        if (gdiName.empty())
            continue;

        ConfigInfo ci;
        ci.isInternal = isInternalOutputTech(p.targetInfo.outputTechnology);

        DISPLAYCONFIG_TARGET_DEVICE_NAME tgtName{};
        tgtName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
        tgtName.header.size = sizeof(tgtName);
        tgtName.header.adapterId = p.targetInfo.adapterId;
        tgtName.header.id = p.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&tgtName.header) == ERROR_SUCCESS && tgtName.monitorFriendlyDeviceName[0] != 0) {
            ci.friendlyName = tgtName.monitorFriendlyDeviceName;
        }

        auto it = out.find(gdiName);
        if (it == out.end() || (!ci.friendlyName.empty() && it->second.friendlyName.empty())) {
            out[gdiName] = std::move(ci);
        }
    }
    return out;
}

using Bstr = std::unique_ptr<OLECHAR, decltype(&SysFreeString)>;
inline Bstr makeBstr(const wchar_t* s) { return Bstr(SysAllocString(s), SysFreeString); }

inline bool connectWmi(Microsoft::WRL::ComPtr<IWbemServices>& wmi) {
    if (wmi) return true;
    Microsoft::WRL::ComPtr<IWbemLocator> locator;
    if (FAILED(CoCreateInstance(__uuidof(WbemLocator), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(locator.GetAddressOf()))))
        return false;
    const auto ns = makeBstr(L"ROOT\\WMI");
    if (FAILED(locator->ConnectServer(ns.get(), nullptr, nullptr, nullptr,
                                      WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, &wmi)))
        return false;
    if (FAILED(CoSetProxyBlanket(wmi.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                                 RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                                 nullptr, EOAC_NONE))) {
        wmi.Reset();
    }
    return bool(wmi);
}

inline std::vector<std::wstring> monitorInterfacePrefixes(const wchar_t* gdiDeviceName) {
    std::vector<std::wstring> prefixes;
    if (!gdiDeviceName || !gdiDeviceName[0]) return prefixes;
    for (DWORD i = 0; ; ++i) {
        DISPLAY_DEVICEW d{};
        d.cb = sizeof(d);
        if (!EnumDisplayDevicesW(gdiDeviceName, i, &d, EDD_GET_DEVICE_INTERFACE_NAME)) break;
        if (!(d.StateFlags & DISPLAY_DEVICE_ACTIVE)) continue;
        std::wstring name(d.DeviceID);
        const auto guidPos = name.rfind(L"#{");
        if (name.rfind(L"\\\\?\\", 0) != 0 || guidPos == std::wstring::npos || guidPos <= 4) continue;
        name = name.substr(4, guidPos - 4);
        std::replace(name.begin(), name.end(), L'#', L'\\');
        prefixes.push_back(name + L"_");
    }
    return prefixes;
}

struct WmiEntry {
    std::wstring instanceName;
    int brightness = -1;
};

inline std::vector<WmiEntry> readAllWmiEntries(Microsoft::WRL::ComPtr<IWbemServices>& wmi) {
    std::vector<WmiEntry> entries;
    if (!connectWmi(wmi)) return entries;
    const auto cls = makeBstr(L"WmiMonitorBrightness");
    Microsoft::WRL::ComPtr<IEnumWbemClassObject> en;
    if (FAILED(wmi->CreateInstanceEnum(cls.get(), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en))) {
        wmi.Reset();
        return entries;
    }
    for (;;) {
        Microsoft::WRL::ComPtr<IWbemClassObject> row;
        ULONG got = 0;
        if (FAILED(en->Next(1000, 1, &row, &got)) || !got) break;
        VARIANT active{}, inst{}, val{};
        row->Get(L"Active", 0, &active, nullptr, nullptr);
        row->Get(L"InstanceName", 0, &inst, nullptr, nullptr);
        row->Get(L"CurrentBrightness", 0, &val, nullptr, nullptr);
        if (active.vt == VT_BOOL && active.boolVal && inst.vt == VT_BSTR && inst.bstrVal) {
            int cur = (val.vt == VT_UI1) ? val.bVal : (val.vt == VT_I4 ? val.lVal : -1);
            if (cur >= 0 && cur <= 100) {
                entries.push_back({inst.bstrVal, cur});
            }
        }
        VariantClear(&active);
        VariantClear(&inst);
        VariantClear(&val);
    }
    return entries;
}

inline bool writeWmiBrightness(Microsoft::WRL::ComPtr<IWbemServices>& wmi, const std::wstring& instanceName, int pct) {
    if (!connectWmi(wmi) || instanceName.empty()) return false;
    std::wstring path = L"WmiMonitorBrightnessMethods.InstanceName=\"";
    for (wchar_t c : instanceName) {
        if (c == L'\\' || c == L'"') path += L'\\';
        path += c;
    }
    path += L'"';

    const auto cls = makeBstr(L"WmiMonitorBrightnessMethods");
    const auto inst = makeBstr(path.c_str());
    const auto meth = makeBstr(L"WmiSetBrightness");

    Microsoft::WRL::ComPtr<IWbemClassObject> def, params, inObj;
    if (FAILED(wmi->GetObject(cls.get(), 0, nullptr, &def, nullptr)) ||
        FAILED(def->GetMethod(meth.get(), 0, &params, nullptr)) ||
        FAILED(params->SpawnInstance(0, &inObj))) {
        return false;
    }
    VARIANT v{};
    v.vt = VT_I4;
    v.lVal = 0;
    if (FAILED(inObj->Put(L"Timeout", 0, &v, 0))) return false;
    v.vt = VT_UI1;
    v.bVal = (BYTE)std::clamp(pct, 0, 100);
    if (FAILED(inObj->Put(L"Brightness", 0, &v, 0))) return false;
    return SUCCEEDED(wmi->ExecMethod(inst.get(), meth.get(), 0, nullptr, inObj.Get(), nullptr, nullptr));
}

inline bool probeDdc(HMONITOR hmon, Display& disp) {
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hmon, &count) || count == 0)
        return false;

    std::vector<PHYSICAL_MONITOR> pms(count);
    if (!GetPhysicalMonitorsFromHMONITOR(hmon, count, pms.data()))
        return false;

    bool found = false;
    for (const auto& pm : pms) {
        DWORD mi = 0, cur = 0, ma = 0;
        if (GetMonitorBrightness(pm.hPhysicalMonitor, &mi, &cur, &ma) && ma > mi) {
            disp.method = M_DDC_HL;
            disp.ddcMin = mi;
            disp.ddcMax = ma;
            disp.brightness = (int)((std::clamp(cur, mi, ma) - mi) * 100 / (ma - mi));
            found = true;
            break;
        }
        DWORD vcpCur = 0, vcpMax = 0;
        if (GetVCPFeatureAndVCPFeatureReply(pm.hPhysicalMonitor, 0x10, nullptr, &vcpCur, &vcpMax) && vcpMax > 0) {
            disp.method = M_DDC_VCP;
            disp.ddcMin = 0;
            disp.ddcMax = vcpMax;
            disp.brightness = (int)(std::min(vcpCur, vcpMax) * 100 / vcpMax);
            found = true;
            break;
        }
    }

    DestroyPhysicalMonitors(count, pms.data());
    return found;
}

inline bool writeDdc(const Display& disp, int pct) {
    if (!disp.hmon) return false;
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(disp.hmon, &count) || count == 0)
        return false;

    std::vector<PHYSICAL_MONITOR> pms(count);
    if (!GetPhysicalMonitorsFromHMONITOR(disp.hmon, count, pms.data()))
        return false;

    bool ok = false;
    pct = std::clamp(pct, 0, 100);
    for (const auto& pm : pms) {
        if (disp.method == M_DDC_HL && disp.ddcMax > disp.ddcMin) {
            const DWORD target = disp.ddcMin + (disp.ddcMax - disp.ddcMin) * (DWORD)pct / 100;
            if (SetMonitorBrightness(pm.hPhysicalMonitor, target)) {
                ok = true;
                break;
            }
        } else if (disp.method == M_DDC_VCP && disp.ddcMax > 0) {
            const DWORD target = disp.ddcMax * (DWORD)pct / 100;
            if (SetVCPFeature(pm.hPhysicalMonitor, 0x10, target)) {
                ok = true;
                break;
            }
        }
    }

    DestroyPhysicalMonitors(count, pms.data());
    return ok;
}

} // namespace detail

class Manager {
public:
    ~Manager() {
        stop();
    }

    void start() {
        if (thread) return;
        stopFlag = false;
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        thread = CreateThread(nullptr, 0, workerProc, this, 0, nullptr);
    }

    void stop() {
        stopFlag = true;
        if (event) SetEvent(event);
        if (thread) {
            WaitForSingleObject(thread, 500);
            CloseHandle(thread);
            thread = nullptr;
        }
        if (event) {
            CloseHandle(event);
            event = nullptr;
        }
    }

    void requestRefresh(bool dutch, HWND notifyHwnd, UINT notifyMsg) {
        start();
        {
            std::lock_guard<std::mutex> lk(mtx);
            refreshDutch = dutch;
            notifyTarget = notifyHwnd;
            notifyMessage = notifyMsg;
            refreshRequested = true;
        }
        if (event) SetEvent(event);
    }

    std::vector<Display> snapshot() const {
        std::lock_guard<std::mutex> lk(mtx);
        return displays;
    }

    void setBrightness(const std::wstring& deviceName, int pct) {
        start();
        pct = std::clamp(pct, 0, 100);
        {
            std::lock_guard<std::mutex> lk(mtx);
            for (auto& d : displays) {
                if (d.deviceName == deviceName) {
                    d.brightness = pct;
                    break;
                }
            }
            pendingWrites[deviceName] = pct;
        }
        if (event) SetEvent(event);
    }

    void setAllBrightness(int pct) {
        start();
        pct = std::clamp(pct, 0, 100);
        {
            std::lock_guard<std::mutex> lk(mtx);
            for (auto& d : displays) {
                d.brightness = pct;
                pendingWrites[d.deviceName] = pct;
            }
        }
        if (event) SetEvent(event);
    }

private:
    mutable std::mutex mtx;
    std::vector<Display> displays;
    std::map<std::wstring, int> pendingWrites;
    bool refreshRequested = false;
    bool refreshDutch = false;
    HWND notifyTarget = nullptr;
    UINT notifyMessage = 0;

    HANDLE thread = nullptr;
    HANDLE event = nullptr;
    std::atomic<bool> stopFlag{false};

    static DWORD WINAPI workerProc(LPVOID param) {
        Manager* self = (Manager*)param;
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Microsoft::WRL::ComPtr<IWbemServices> wmi;

        while (!self->stopFlag) {
            if (WaitForSingleObject(self->event, INFINITE) != WAIT_OBJECT_0 || self->stopFlag)
                break;

            for (;;) {
                if (self->stopFlag) break;

                // 1. Drain pending brightness writes first (coalesced per monitor)
                std::map<std::wstring, int> writes;
                std::vector<Display> localDisplays;
                bool doRefresh = false;
                bool dutch = false;
                HWND hwndNotify = nullptr;
                UINT msgNotify = 0;

                {
                    std::lock_guard<std::mutex> lk(self->mtx);
                    if (!self->pendingWrites.empty()) {
                        writes.swap(self->pendingWrites);
                        localDisplays = self->displays;
                    } else if (self->refreshRequested) {
                        self->refreshRequested = false;
                        doRefresh = true;
                        dutch = self->refreshDutch;
                        hwndNotify = self->notifyTarget;
                        msgNotify = self->notifyMessage;
                    }
                }

                if (!writes.empty()) {
                    for (const auto& kv : writes) {
                        for (const auto& d : localDisplays) {
                            if (d.deviceName == kv.first) {
                                if (d.method == M_WMI) {
                                    detail::writeWmiBrightness(wmi, d.wmiInstance, kv.second);
                                } else if (d.method == M_DDC_HL || d.method == M_DDC_VCP) {
                                    detail::writeDdc(d, kv.second);
                                }
                                break;
                            }
                        }
                    }
                    continue; // re-check immediately if more drags arrived while writing
                }

                if (doRefresh) {
                    std::vector<Display> probed = self->enumerateAll(wmi, dutch);
                    {
                        std::lock_guard<std::mutex> lk(self->mtx);
                        // Preserve any in-flight slider values queued during enumeration
                        for (auto& d : probed) {
                            auto it = self->pendingWrites.find(d.deviceName);
                            if (it != self->pendingWrites.end()) {
                                d.brightness = it->second;
                            }
                        }
                        self->displays = std::move(probed);
                    }
                    if (hwndNotify && msgNotify && IsWindow(hwndNotify)) {
                        PostMessageW(hwndNotify, msgNotify, 0, 0);
                    }
                    continue;
                }

                break;
            }
        }

        wmi.Reset();
        if (SUCCEEDED(hr)) CoUninitialize();
        return 0;
    }

    std::vector<Display> enumerateAll(Microsoft::WRL::ComPtr<IWbemServices>& wmi, bool dutch) {
        struct RawMon { HMONITOR hmon; RECT rect; };
        std::vector<RawMon> rawMons;
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hm, HDC, LPRECT r, LPARAM lp) -> BOOL {
            auto* vec = (std::vector<RawMon>*)lp;
            vec->push_back({hm, *r});
            return TRUE;
        }, (LPARAM)&rawMons);

        const auto cfgNames = detail::queryDisplayConfigNames();
        const auto wmiEntries = detail::readAllWmiEntries(wmi);

        std::vector<Display> out;
        int fallbackIdx = 1;

        for (const auto& rm : rawMons) {
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(rm.hmon, &mi)) continue;

            Display d;
            d.deviceName = mi.szDevice;
            d.hmon = rm.hmon;
            d.rect = mi.rcMonitor;
            d.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;

            auto cfgIt = cfgNames.find(d.deviceName);
            if (cfgIt != cfgNames.end()) {
                d.isInternal = cfgIt->second.isInternal;
                d.friendlyName = cfgIt->second.friendlyName;
            }

            // 1. Try WMI first (internal laptop panel / eDP)
            const auto prefixes = detail::monitorInterfacePrefixes(mi.szDevice);
            for (const auto& we : wmiEntries) {
                bool match = std::any_of(prefixes.begin(), prefixes.end(), [&](const std::wstring& p) {
                    return !_wcsnicmp(we.instanceName.c_str(), p.c_str(), p.size());
                });
                if (match) {
                    d.method = M_WMI;
                    d.wmiInstance = we.instanceName;
                    d.brightness = we.brightness;
                    d.isInternal = true;
                    break;
                }
            }

            // 2. Fallback to DDC/CI (high-level then VCP 0x10)
            if (d.method == M_NONE) {
                detail::probeDdc(rm.hmon, d);
            }

            if (d.method == M_NONE) {
                continue;
            }

            if (d.friendlyName.empty()) {
                if (d.isInternal) {
                    d.friendlyName = dutch ? L"Ingebouwd beeldscherm" : L"Built-in display";
                } else {
                    d.friendlyName = (dutch ? L"Beeldscherm " : L"Display ") + std::to_wstring(fallbackIdx++);
                }
            } else {
                fallbackIdx++;
            }

            out.push_back(std::move(d));
        }

        std::sort(out.begin(), out.end(), [](const Display& a, const Display& b) {
            if (a.isPrimary != b.isPrimary) return a.isPrimary > b.isPrimary;
            return a.rect.left < b.rect.left;
        });

        return out;
    }
};

} // namespace monitors
