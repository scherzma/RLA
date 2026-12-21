#pragma once

#include <cstdint>
#include <vector>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace RLA {

// Minimal footprint event for 8kHz capture
struct MouseEvent {
    HANDLE deviceHandle;    // 8 bytes
    int64_t timestamp;      // 8 bytes (QPC ticks)
    int32_t deltaX;         // 4 bytes
    int32_t deltaY;         // 4 bytes
};  // Total: 24 bytes

// Velocity data point for analysis
struct VelocityPoint {
    double timeMs;          // Relative to recording start
    double velocity;        // sqrt(dx^2 + dy^2)
    double acceleration;    // Change in velocity
};

// Device information
struct MouseDevice {
    HANDLE handle = nullptr;
    std::wstring name;
    std::wstring path;
    bool assigned = false;
};

// Analysis result from bump detection
struct AnalysisResult {
    bool valid = false;
    double latencyDiffMicroseconds = 0.0;
    int64_t impactTimestampA = 0;
    int64_t impactTimestampB = 0;
    std::vector<VelocityPoint> mouseAData;
    std::vector<VelocityPoint> mouseBData;
    std::string errorMessage;
};

// Application states
enum class AppState {
    Idle,
    AssigningMouseA,
    AssigningMouseB,
    Ready,
    Recording,
    Analyzing,
    ShowingResults
};

// Recording session info
struct CaptureDiagnostics {
    bool available = false;
    uint64_t packets = 0;
    uint64_t groupedPackets = 0;
    uint64_t maxBatch = 0;
    uint64_t readErrors = 0;
    uint64_t droppedEvents = 0;
    uint32_t lastError = 0;
    bool legacySuppressed = false; // Mode at the end of the recording.
};

struct RecordingMouse {
    std::string mouseId, setupId, name, connection, label, devicePath;
    int pollingHz = 0; // Estimated from recorded movement; zero means unspecified.
};

// Optional recording environment (see Environment.h). available=false when not recorded.
struct EnvironmentSnapshot {
    bool available = false;
    std::string windowsVersion, powerPlan;
    double cpuLoadPercent = -1, timerResolutionMs = -1;
    std::vector<std::string> knownPrograms; // Display names of matched programs.
    std::string usbControllerA, usbControllerB, usbControllerIdA, usbControllerIdB;
    int usbHubsA = -1, usbHubsB = -1;
};

struct RecordingSession {
    int64_t startTimestamp = 0;
    int64_t endTimestamp = 0;
    std::vector<MouseEvent> eventsA;
    std::vector<MouseEvent> eventsB;
    double qpcFrequency = 0.0;
    CaptureDiagnostics capture; // Capture totals since application start, if recorded.
    RecordingMouse mouseA, mouseB; // Identity at capture time, independent of current assignments.
    int captureTestMode = 0; // 0: ordinary, 1: live plot, 2: hidden no plot, 3: foreground no plot; schedule v1.
    bool testCursorConfined = false;
    uint64_t testStartDrops = 0, testStartErrors = 0;
    EnvironmentSnapshot environment;
};

} // namespace RLA
