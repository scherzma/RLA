#include "Environment.h"
#include "Text.h"

#include <tlhelp32.h>
#include <powrprof.h>
#include <cfgmgr32.h>
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <format>
#include <set>

#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "cfgmgr32.lib")

namespace RLA::Environment {
namespace {
uint64_t Ticks(const FILETIME& time) { return (static_cast<uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime; }
std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}
std::wstring Upper(std::wstring text) {
    for (auto& c : text) c = static_cast<wchar_t>(std::towupper(c));
    return text;
}
} // namespace

CpuTimes ReadCpuTimes() {
    FILETIME idle{}, kernel{}, user{};
    if (!GetSystemTimes(&idle, &kernel, &user)) return {};
    return {Ticks(idle), Ticks(kernel), Ticks(user), true};
}

double CpuLoadPercent(const CpuTimes& start, const CpuTimes& end) {
    if (!start.valid || !end.valid || end.idle < start.idle || end.kernel < start.kernel || end.user < start.user) return -1;
    // Kernel time includes idle time.
    const double total = static_cast<double>(end.kernel - start.kernel) + static_cast<double>(end.user - start.user);
    if (total <= 0) return -1;
    const double busy = total - static_cast<double>(end.idle - start.idle);
    return std::clamp(100.0 * busy / total, 0.0, 100.0);
}

const std::vector<KnownProgram>& KnownPrograms() {
    static const std::vector<KnownProgram> programs = {
        {"synergy.exe", "Synergy", "Input sharing. Can lower the observed report rate."},
        {"synergy-core.exe", "Synergy", "Input sharing. Can lower the observed report rate."},
        {"synergys.exe", "Synergy", "Input sharing. Can lower the observed report rate."},
        {"synergyc.exe", "Synergy", "Input sharing. Can lower the observed report rate."},
        {"barrier.exe", "Barrier", "Input sharing."},
        {"barriers.exe", "Barrier", "Input sharing."},
        {"barrierc.exe", "Barrier", "Input sharing."},
        {"input-leap.exe", "Input Leap", "Input sharing."},
        {"input-leaps.exe", "Input Leap", "Input sharing."},
        {"input-leapc.exe", "Input Leap", "Input sharing."},
        {"powertoys.mousewithoutborders.exe", "Mouse Without Borders", "Input sharing."},
        {"autohotkey.exe", "AutoHotkey", "Input hooks."},
        {"autohotkey32.exe", "AutoHotkey", "Input hooks."},
        {"autohotkey64.exe", "AutoHotkey", "Input hooks."},
        {"autohotkeyu32.exe", "AutoHotkey", "Input hooks."},
        {"autohotkeyu64.exe", "AutoHotkey", "Input hooks."},
        {"xmousebuttoncontrol.exe", "X-Mouse Button Control", "Input hooks."},
        {"rawaccel.exe", "Raw Accel", "Changes mouse input."},
        {"teamviewer.exe", "TeamViewer", "Remote control."},
        {"anydesk.exe", "AnyDesk", "Remote control."},
        {"parsecd.exe", "Parsec", "Remote control."},
        {"rustdesk.exe", "RustDesk", "Remote control."},
        {"lghub.exe", "Logitech G HUB", "Mouse software. May poll devices."},
        {"lghub_agent.exe", "Logitech G HUB", "Mouse software. May poll devices."},
        {"razer synapse 3.exe", "Razer Synapse", "Mouse software. May poll devices."},
        {"razer synapse service.exe", "Razer Synapse", "Mouse software. May poll devices."},
        {"rzsynapse.exe", "Razer Synapse", "Mouse software. May poll devices."},
        {"steelseriesgg.exe", "SteelSeries GG", "Mouse software. May poll devices."},
        {"steelseriesengine.exe", "SteelSeries Engine", "Mouse software. May poll devices."},
        {"icue.exe", "Corsair iCUE", "Mouse software. May poll devices."},
        {"obs64.exe", "OBS Studio", "Screen capture. Adds CPU and GPU load."},
    };
    return programs;
}

std::vector<std::string> MatchKnownPrograms(const std::vector<std::string>& executables) {
    std::set<std::string> names;
    for (const auto& executable : executables) {
        const auto lower = Lower(executable);
        for (const auto& program : KnownPrograms()) if (lower == program.executable) names.insert(program.name);
    }
    return {names.begin(), names.end()};
}

std::vector<std::string> RunningKnownPrograms() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return {};
    std::vector<std::string> executables;
    PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
        executables.push_back(WideToUtf8(entry.szExeFile));
    CloseHandle(snapshot);
    return MatchKnownPrograms(executables);
}

std::string PowerPlan() {
    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS || !scheme) return {};
    std::string result;
    DWORD size = 0;
    if (PowerReadFriendlyName(nullptr, scheme, nullptr, nullptr, nullptr, &size) == ERROR_SUCCESS && size >= sizeof(wchar_t)) {
        std::vector<UCHAR> buffer(size + sizeof(wchar_t));
        if (PowerReadFriendlyName(nullptr, scheme, nullptr, nullptr, buffer.data(), &size) == ERROR_SUCCESS)
            result = WideToUtf8(std::wstring(reinterpret_cast<const wchar_t*>(buffer.data())));
    }
    LocalFree(scheme);
    return result;
}

double TimerResolutionMs() {
    using Query = LONG(NTAPI*)(PULONG, PULONG, PULONG);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto query = ntdll ? reinterpret_cast<Query>(GetProcAddress(ntdll, "NtQueryTimerResolution")) : nullptr;
    ULONG minimum = 0, maximum = 0, current = 0;
    if (!query || query(&minimum, &maximum, &current) < 0 || current == 0) return -1;
    return current / 10000.0; // 100 ns units.
}

std::string WindowsVersion() {
    using Get = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto get = ntdll ? reinterpret_cast<Get>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    OSVERSIONINFOW info{}; info.dwOSVersionInfoSize = sizeof(info);
    if (!get || get(&info) < 0) return {};
    return std::format("{}.{}.{}", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
}

std::wstring InstanceIdFromPath(const std::wstring& devicePath) {
    std::wstring id = devicePath;
    for (const std::wstring prefix : {std::wstring(L"\\\\?\\"), std::wstring(L"\\?") + L"?\\"})
        if (id.rfind(prefix, 0) == 0) { id.erase(0, prefix.size()); break; }
    const auto guid = id.rfind(L"#{");
    if (guid != std::wstring::npos) id.resize(guid);
    std::replace(id.begin(), id.end(), L'#', L'\\');
    return id;
}

UsbPath UsbControllerOf(const std::string& devicePath) {
    UsbPath result;
    auto id = InstanceIdFromPath(Utf8ToWide(devicePath));
    if (id.empty()) return result;
    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, id.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return result;
    auto property = [&](ULONG which) {
        wchar_t buffer[512]{}; ULONG size = sizeof(buffer) - sizeof(wchar_t); ULONG type = 0;
        return CM_Get_DevNode_Registry_PropertyW(node, which, &type, buffer, &size, 0) == CR_SUCCESS ? std::wstring(buffer) : std::wstring();
    };
    for (int depth = 0; depth < 32; ++depth) {
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) break;
        node = parent;
        wchar_t buffer[MAX_DEVICE_ID_LEN + 1]{};
        if (CM_Get_Device_IDW(node, buffer, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) break;
        const auto current = Upper(buffer);
        if (Upper(property(CM_DRP_SERVICE)).find(L"HUB") != std::wstring::npos) ++result.hubs;
        if (current.rfind(L"PCI\\", 0) == 0) {
            auto name = property(CM_DRP_FRIENDLYNAME);
            if (name.empty()) name = property(CM_DRP_DEVICEDESC);
            result.controllerId = WideToUtf8(current);
            result.controllerName = WideToUtf8(name);
            result.valid = true;
            break;
        }
    }
    return result;
}

void Begin(RecordingSession& session, CpuTimes& cpuStart) {
    auto& environment = session.environment;
    environment = EnvironmentSnapshot{};
    environment.available = true;
    environment.windowsVersion = WindowsVersion();
    environment.powerPlan = PowerPlan();
    environment.timerResolutionMs = TimerResolutionMs();
    environment.knownPrograms = RunningKnownPrograms();
    const auto a = UsbControllerOf(session.mouseA.devicePath), b = UsbControllerOf(session.mouseB.devicePath);
    environment.usbControllerA = a.controllerName; environment.usbControllerIdA = a.controllerId; environment.usbHubsA = a.valid ? a.hubs : -1;
    environment.usbControllerB = b.controllerName; environment.usbControllerIdB = b.controllerId; environment.usbHubsB = b.valid ? b.hubs : -1;
    cpuStart = ReadCpuTimes();
}

void End(RecordingSession& session, const CpuTimes& cpuStart) {
    auto& environment = session.environment;
    if (!environment.available) return;
    environment.cpuLoadPercent = CpuLoadPercent(cpuStart, ReadCpuTimes());
    std::set<std::string> names(environment.knownPrograms.begin(), environment.knownPrograms.end());
    for (auto& name : RunningKnownPrograms()) names.insert(std::move(name));
    environment.knownPrograms.assign(names.begin(), names.end());
}

std::string Summary(const EnvironmentSnapshot& environment) {
    if (!environment.available) return {};
    std::string text = "Windows " + (environment.windowsVersion.empty() ? std::string("unknown") : environment.windowsVersion);
    if (!environment.powerPlan.empty()) text += " | " + environment.powerPlan;
    if (environment.cpuLoadPercent >= 0) text += std::format(" | CPU {:.0f} %", environment.cpuLoadPercent);
    if (environment.timerResolutionMs > 0) text += std::format(" | timer {:.2f} ms", environment.timerResolutionMs);
    if (!environment.usbControllerIdA.empty() && !environment.usbControllerIdB.empty())
        text += environment.usbControllerIdA == environment.usbControllerIdB ? " | A and B share a USB controller" : " | A and B on separate USB controllers";
    return text;
}

} // namespace RLA::Environment
