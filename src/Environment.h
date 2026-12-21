#pragma once

#include "Types.h"

#include <string>
#include <vector>

namespace RLA {

// Optional snapshot of the PC around one recording (Capture options > Record
// environment, off by default). Taken just before and just after capture,
// never during it. Stores only matches from a fixed list of programs that are
// known to affect mouse input, not a full process list.
namespace Environment {

struct CpuTimes { uint64_t idle = 0, kernel = 0, user = 0; bool valid = false; };
CpuTimes ReadCpuTimes();
// Average load of all cores between two readings, 0-100, or -1 if unknown.
double CpuLoadPercent(const CpuTimes& start, const CpuTimes& end);

struct KnownProgram { const char* executable; const char* name; const char* effect; };
const std::vector<KnownProgram>& KnownPrograms();
// Display names of running programs from KnownPrograms, sorted, without duplicates.
std::vector<std::string> RunningKnownPrograms();
// Same matching on a given list of executable names (case-insensitive); used by the checks.
std::vector<std::string> MatchKnownPrograms(const std::vector<std::string>& executables);

std::string PowerPlan();      // Friendly name of the active power plan, empty if unknown.
double TimerResolutionMs();   // Current system timer resolution, -1 if unknown.
std::string WindowsVersion(); // For example "10.0.26100".

// USB host controller of a Raw Input device path, from the device tree.
struct UsbPath { std::string controllerId, controllerName; int hubs = 0; bool valid = false; };
UsbPath UsbControllerOf(const std::string& devicePath);
// Converts \\?\HID#VID_1&PID_2#3&4#{guid} into the instance ID HID\VID_1&PID_2\3&4.
std::wstring InstanceIdFromPath(const std::wstring& devicePath);

// Before capture: everything except the end of the CPU reading.
void Begin(RecordingSession& session, CpuTimes& cpuStart);
// After capture: CPU load over the recording and programs seen at either end.
void End(RecordingSession& session, const CpuTimes& cpuStart);
// One line for the UI.
std::string Summary(const EnvironmentSnapshot& environment);

} // namespace Environment
} // namespace RLA
