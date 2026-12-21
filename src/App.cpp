#include "App.h"
#include "Text.h"

#include <algorithm>
#include <cmath>
#include <format>

// Windows file dialogs
#include <commdlg.h>
#include <ShlObj.h>

namespace RLA {

App::App() {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    qpcFrequency_ = freq.QuadPart;
}

App::~App() {
    if (state_ == AppState::Recording && inputEngine_ && deviceManager_) StopRecording();
    if (inputEngine_) inputEngine_->SetRawCapture(false);
    ReleaseRecordingCursor();
    while (librarySaveTask_.valid() || libraryDirty_ || !runsToKeep_.empty()) {
        PollLibrarySave();
        if (librarySaveTask_.valid()) librarySaveTask_.wait();
        else break;
    }
    if (libraryLock_) { ReleaseMutex(libraryLock_); CloseHandle(libraryLock_); }
}

bool App::Initialize(HWND hwnd, int width, int height) {
    hwnd_ = hwnd;
    // Create components
    renderer_ = std::make_unique<Renderer>();
    inputEngine_ = std::make_unique<InputEngine>();
    deviceManager_ = std::make_unique<DeviceManager>();
    dataStore_ = std::make_unique<DataStore>();

    // Initialize renderer
    if (!renderer_->Initialize(hwnd, width, height)) {
        statusMessage_ = "Could not initialize Direct3D or the user interface.";
        return false;
    }

    // Initialize input engine (creates its own dedicated thread for accurate timestamps)
    if (!inputEngine_->Initialize()) {
        const auto error = inputEngine_->GetCaptureDiagnostics().lastError;
        statusMessage_ = "Could not initialize mouse capture.";
        if (error) statusMessage_ += std::format(" Windows error {}.", error);
        return false;
    }

    inputEngine_->Start();
    wchar_t localData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localData))) {
        try { autosave_ = std::make_unique<Autosave>(std::filesystem::path(localData) / L"RLA" / L"Autosaves"); }
        catch (const std::exception& error) { autosaveError_ = error.what(); }
        libraryPath_=std::filesystem::path(localData)/L"RLA"/L"mice.json";
        HANDLE lock=CreateMutexW(nullptr,TRUE,L"Local\\RLA_MouseLibrary");
        if (!lock || GetLastError()==ERROR_ALREADY_EXISTS) {
            if (lock) CloseHandle(lock);
            libraryReadOnly_=true; libraryMessage_="Another RLA instance owns the mouse library. This instance is read-only.";
        } else libraryLock_=lock;
        std::string error;
        if (!mouseLibrary_.Load(libraryPath_,error)) { libraryReadOnly_=true; libraryMessage_="Mouse library could not be loaded: "+error+". The file will not be overwritten."; }
    } else {
        autosaveError_ = "The local application data folder is unavailable.";
        libraryReadOnly_=true; libraryMessage_=autosaveError_;
    }
    statusMessage_ = "Assign the reference mouse to begin.";

    return true;
}

void App::Update() {
    PollLatencyAnalysis();
    PollLibrarySave();
    if (autoRankPending_ && state_!=AppState::Recording && !latencyTask_.valid()) {
        autoRankPending_=false; ApplyAutoScaleB(); StartLatencyAnalysis();
    }
    UpdateRecordingCursor();
    const bool stopClick = inputEngine_->TakeStopClick();
    // Process input events
    inputEngine_->ProcessEvents([this](const MouseEvent& event) {
        // Handle device assignment
        if (deviceManager_->IsAssigning()) {
            if (deviceManager_->ProcessEvent(event)) {
                // Assignment completed
                if (deviceManager_->IsMouseAAssigned() && !deviceManager_->IsMouseBAssigned() &&
                    state_ == AppState::AssigningMouseA) {
                    statusMessage_ = "Move only the test mouse to assign B.";
                    TransitionTo(AppState::AssigningMouseB);
                    deviceManager_->StartAssigningMouseB();
                }
                else if (deviceManager_->IsMouseAAssigned() && deviceManager_->IsMouseBAssigned()) {
                    statusMessage_ = "Both mice assigned. Move them together during recording.";
                    TransitionTo(AppState::Ready);
                }
            }
        }
        // Recording
        else if (state_ == AppState::Recording &&
                 event.timestamp >= currentSession_.startTimestamp &&
                 (currentSession_.endTimestamp == 0 || event.timestamp <= currentSession_.endTimestamp)) {
            double timeMs = (event.timestamp - currentSession_.startTimestamp) * 1000.0 / currentSession_.qpcFrequency;
            const bool preparePlot=currentSession_.captureTestMode<2;
            double velocity = preparePlot ? CalculateVelocity(event.deltaX, event.deltaY) : 0;

            if (deviceManager_->IsMouseA(event.deviceHandle)) {
                currentSession_.eventsA.push_back(event);
                if (preparePlot) { liveTimesA_.push_back(timeMs); liveVelocitiesA_.push_back(velocity); }
            }
            else if (deviceManager_->IsMouseB(event.deviceHandle)) {
                currentSession_.eventsB.push_back(event);
                if (preparePlot) { liveTimesB_.push_back(timeMs); liveVelocitiesB_.push_back(velocity); }
            }
        }
    }, stoppingRecording_ ? inputEngine_->GetBufferSize() : 8192);
    if (state_ == AppState::Recording && !stoppingRecording_ && !currentSession_.captureTestMode) DetectLiveRates();
    if (state_ == AppState::Recording) currentSession_.capture = inputEngine_->GetCaptureDiagnostics();
    const HWND captureWindow=inputEngine_->ForegroundTestWindow() ? inputEngine_->ForegroundTestWindow() : hwnd_;
    if (state_ == AppState::Recording && (inputEngine_->IsRawCapture() || inputEngine_->ForegroundTestWindow()) && !stoppingRecording_ &&
        (stopClick || (captureWindow && GetForegroundWindow() != captureWindow)))
        StopRecording();
    if (state_==AppState::Recording && currentSession_.captureTestMode && !stoppingRecording_) {
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        if ((now.QuadPart-currentSession_.startTimestamp)*1000.0/currentSession_.qpcFrequency>=18000) StopRecording();
    }
}

void App::Render() {
    renderer_->BeginFrame();

    RenderMainWindow();

    renderer_->EndFrame();
}

void App::ResetLatencyAnalysis() {
    ++sessionRevision_;
    latencyFit_ = {};
    dataAgeFit_ = {};
    orientationFit_ = {};
    comparisonMessage_.clear();
    selectedLatencyMatch_ = -1;
    focusLatencyMatch_ = false;
}

void App::StartLatencyAnalysis() {
    if (state_ == AppState::Recording || latencyTask_.valid()) return;
    latencyFit_ = {};
    dataAgeFit_ = {};
    orientationFit_ = {};
    selectedLatencyMatch_ = -1;
    latencyRevision_ = sessionRevision_;
    try {
        latencyTask_ = std::async(std::launch::async, [session = currentSession_] {
            return LatencyResults{Analyzer::FitLatency(session, 4, LatencyBinning::TimeWeighted),
                                  Analyzer::FitLatency(session, 4, LatencyBinning::Arrival),
                                  Analyzer::FitOrientation(session)};
        });
    } catch (const std::exception& error) {
        latencyFit_.message = dataAgeFit_.message = std::string("Analysis failed: ") + error.what();
    }
}

const LatencyFit& App::MatchFit() const {
    if (latencyFit_.valid && dataAgeFit_.valid) return matchView_ == 0 ? dataAgeFit_ : latencyFit_;
    return dataAgeFit_.valid ? dataAgeFit_ : latencyFit_;
}

void App::SelectClosestMatch() {
    const auto& fit=MatchFit();
    selectedLatencyMatch_=-1;
    if (!fit.valid || fit.matches.empty()) return;
    const auto closest=std::min_element(fit.matches.begin(),fit.matches.end(),[&](const auto& a,const auto& b) {
        return std::abs(a.differenceMs-fit.differenceMs)<std::abs(b.differenceMs-fit.differenceMs);
    });
    selectedLatencyMatch_=static_cast<int>(closest-fit.matches.begin());
}

void App::PollLatencyAnalysis() {
    if (!latencyTask_.valid() || latencyTask_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        auto results = latencyTask_.get();
        if (latencyRevision_ == sessionRevision_) {
            latencyFit_ = std::move(results.pipeline);
            dataAgeFit_ = std::move(results.dataAge);
            orientationFit_ = std::move(results.orientation);
            orientationKey_.clear();
            if (orientationFit_.valid) {
                try { orientationKey_ = MouseLibrary::RecordingKey(currentSession_); } catch (const std::exception&) {}
            }
            SelectClosestMatch();
            if ((latencyFit_.valid || dataAgeFit_.valid) && mouseLibrary_.autoRank &&
                !currentSession_.mouseA.setupId.empty() && !currentSession_.mouseB.setupId.empty()) SaveComparison();
        }
    } catch (const std::exception& error) {
        if (latencyRevision_ == sessionRevision_) latencyFit_.message = dataAgeFit_.message = std::string("Analysis failed: ") + error.what();
    }
}

double App::CalculateVelocity(int32_t dx, int32_t dy) {
    return std::hypot(static_cast<double>(dx), static_cast<double>(dy));
}

void App::TransitionTo(AppState newState) {
    state_ = newState;
}

void App::StartRecording() {
    if (hwnd_ && !inputEngine_->SetRawCapture(rawCaptureMode_)) {
        statusMessage_ = "Could not change mouse capture mode. Recording was not started.";
        return;
    }
    deviceManager_->CancelAssignment();
    showLibrary_ = false;
    showDevices_ = false;
    showPlotWindow_ = true;
    currentSession_ = RecordingSession{};
    autoRankPending_=false;
    CaptureMouseIdentity();
    // Before the start timestamp, so the snapshot itself is not part of the recording.
    if (mouseLibrary_.recordEnvironment) Environment::Begin(currentSession_, environmentCpu_);
    ResetLatencyAnalysis();
    enableYScaleB_ = false;
    yScaleB_ = 1.0f;
    autoScaleMessage_.clear();
    timingDirty_ = true;
    timingFitPending_ = true;
    analysisResult_ = AnalysisResult{};
    inputEngine_->ResetEventRates();

    LARGE_INTEGER timestamp;
    QueryPerformanceCounter(&timestamp);
    currentSession_.startTimestamp = timestamp.QuadPart;
    currentSession_.qpcFrequency = static_cast<double>(qpcFrequency_);

    // Clear live plotting data
    liveTimesA_.clear();
    liveVelocitiesA_.clear();
    liveTimesB_.clear();
    liveVelocitiesB_.clear();

    TransitionTo(AppState::Recording);
    UpdateRecordingCursor();
    statusMessage_ = inputEngine_->IsRawCapture() ?
        "Recording... Move both mice, then click or press Esc to stop" :
        "Recording... Move both mice simultaneously, then click Stop";
    if (!currentSession_.environment.knownPrograms.empty()) {
        std::string names;
        for (const auto& name : currentSession_.environment.knownPrograms) names += (names.empty() ? "" : ", ") + name;
        statusMessage_ += " Running: " + names + ". These can affect mouse input.";
    }
}

void App::StopRecording() {
    if (state_ != AppState::Recording || stoppingRecording_) return;
    stoppingRecording_ = true;
    LARGE_INTEGER timestamp;
    QueryPerformanceCounter(&timestamp);
    currentSession_.endTimestamp = timestamp.QuadPart;
    // Include queued events up to the stop timestamp.
    Update();
    if (currentSession_.environment.available) Environment::End(currentSession_, environmentCpu_);
    timingDirty_ = true;

    statusMessage_ = std::format("Recording stopped. A={} events, B={} events",
                                 currentSession_.eventsA.size(),
                                 currentSession_.eventsB.size());

    TransitionTo(AppState::Ready);
    ReleaseRecordingCursor();
    if ((currentSession_.captureTestMode==3 || inputEngine_->ForegroundTestWindow()) && !inputEngine_->EndForegroundTest(hwnd_))
        statusMessage_ += " Could not restore the hidden capture window.";
    if (!inputEngine_->SetRawCapture(false))
        statusMessage_ += " Could not restore mouse controls. Press Esc to retry or Alt+F4 to close.";
    ReleaseRecordingCursor();
    stoppingRecording_ = false;
    if (!currentSession_.captureTestMode) DetectSessionRates(true);
    if (currentSession_.captureTestMode>=2) RebuildPlotData();
    if (autosave_) {
        const auto* a = deviceManager_->GetMouseADevice();
        const auto* b = deviceManager_->GetMouseBDevice();
        try { autosave_->Save(currentSession_, a ? a->name : L"Unknown", b ? b->name : L"Unknown"); }
        catch (const std::exception& error) { statusMessage_ += std::string(" Autosave failed: ") + error.what(); }
    }
    autoRankPending_=!currentSession_.captureTestMode && mouseLibrary_.autoRank && !libraryReadOnly_ &&
        !currentSession_.mouseA.setupId.empty() && !currentSession_.mouseB.setupId.empty() &&
        currentSession_.mouseA.pollingHz>0 && currentSession_.mouseB.pollingHz>0 &&
        currentSession_.mouseA.setupId!=currentSession_.mouseB.setupId &&
        !currentSession_.eventsA.empty() && !currentSession_.eventsB.empty();
}

void App::OnCaptureEscape() {
    if (state_ == AppState::Recording) StopRecording();
    else if (inputEngine_) inputEngine_->SetRawCapture(false);
}

void App::OnCaptureFocusLost() {
    if (inputEngine_ && inputEngine_->ForegroundTestWindow()) { ReleaseRecordingCursor(); return; }
    if (inputEngine_ && inputEngine_->IsRawCapture()) OnCaptureEscape();
    ReleaseRecordingCursor();
}

void App::UpdateRecordingCursor() {
    const HWND target=inputEngine_ && inputEngine_->ForegroundTestWindow() ? inputEngine_->ForegroundTestWindow() : hwnd_;
    if (!target || state_ != AppState::Recording || !keepCursorInWindow_ || GetForegroundWindow() != target) {
        ReleaseRecordingCursor();
        return;
    }
    RECT client{};
    POINT origin{};
    if (!GetClientRect(target, &client) || !ClientToScreen(target, &origin) ||
        client.right <= client.left || client.bottom <= client.top) {
        ReleaseRecordingCursor();
        return;
    }
    OffsetRect(&client, origin.x, origin.y);
    if ((!cursorConfined_ || !EqualRect(&client, &cursorClip_)) && ClipCursor(&client)) {
        cursorClip_ = client;
        cursorConfined_ = true;
    }
}

void App::ReleaseRecordingCursor() {
    if (!cursorConfined_) return;
    RECT current{};
    // Do not remove a newer restriction installed by another application.
    if (GetClipCursor(&current) && EqualRect(&current, &cursorClip_)) ClipCursor(nullptr);
    cursorConfined_ = false;
}

void App::OnResize(int width, int height) {
    if (renderer_) {
        renderer_->OnResize(width, height);
    }
}

void App::OnDpiChanged(float dpiScale) {
    if (renderer_) {
        renderer_->OnDpiChanged(dpiScale);
    }
}

std::string App::GetLatencySummary(const LatencyFit& fit) const {
    const double difference=fit.differenceMs;
    if (std::abs(difference)<0.0005)
        return GetRecordingMouseName(false)+" and "+GetRecordingMouseName(true)+": difference rounds to 0.000 ms.";
    const bool bFaster=difference<0;
    return std::format("{} is {:.3f} ms faster than {}",GetRecordingMouseName(bFaster),
        std::abs(difference),GetRecordingMouseName(!bFaster));
}

std::string App::GetRecordingMouseName(bool mouseB) const {
    const auto& mouse=mouseB ? currentSession_.mouseB : currentSession_.mouseA;
    if (mouse.name.empty()) return mouseB ? "Mouse B (Test)" : "Mouse A (Reference)";
    auto name=mouse.name;
    // ImGui reserves ## for hidden IDs. Keep user names visible in legends.
    for (auto& c : name) if (c=='#') c=' ';
    return name+(mouseB ? " (B)" : " (A)");
}

std::string App::GetMouseDisplayName(const MouseDevice* device) const {
    if (!device) return "Unknown";
    const auto saved=mouseLibrary_.BoundSetup(MouseLibrary::DeviceKey(device->path));
    if (const auto* setup=mouseLibrary_.FindSetup(saved)) {
        const auto* mouse=mouseLibrary_.FindMouse(setup->mouseId);
        return (mouse ? mouse->name : std::string("Unknown"))+" / "+setup->connection+
            (setup->label.empty() ? "" : " / "+setup->label);
    }

    const auto name = WideToUtf8(device->name);
    return name.empty() ? "Mouse Device" : name;
}

namespace {
enum class FileAction { Open, Save, Export };

std::filesystem::path SelectFile(HWND owner, FileAction action, std::string& status) {
    const bool open = action == FileAction::Open;
    const bool csv = action == FileAction::Export;
    wchar_t filename[32768]{};
    if (!open) wcscpy_s(filename, csv ? L"session.csv" : L"session.json");
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = csv ? L"CSV files (*.csv)\0*.csv\0All files (*.*)\0*.*\0"
                             : L"JSON files (*.json)\0*.json\0All files (*.*)\0*.*\0";
    dialog.lpstrFile = filename;
    dialog.nMaxFile = static_cast<DWORD>(std::size(filename));
    dialog.lpstrDefExt = csv ? L"csv" : L"json";
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST |
                   (open ? OFN_FILEMUSTEXIST : OFN_OVERWRITEPROMPT);
    if (open ? GetOpenFileNameW(&dialog) : GetSaveFileNameW(&dialog)) return filename;
    if (const auto error = CommDlgExtendedError())
        status = std::format("File dialog failed (Windows error 0x{:X}).", error);
    return {};
}
} // namespace

void App::SaveSession() {
    if (currentSession_.eventsA.empty() && currentSession_.eventsB.empty()) {
        statusMessage_ = "No data to save";
        return;
    }

    const auto path = SelectFile(hwnd_, FileAction::Save, statusMessage_);
    if (path.empty()) return;
    const auto* a = deviceManager_->GetMouseADevice();
    const auto* b = deviceManager_->GetMouseBDevice();
    if (dataStore_->SaveToJson(path, currentSession_, analysisResult_, a ? a->name : L"Unknown", b ? b->name : L"Unknown"))
        statusMessage_ = "Session saved successfully";
    else
        statusMessage_ = "Save failed: " + dataStore_->GetLastError();
}

void App::LoadSession() {
    const auto path = SelectFile(hwnd_, FileAction::Open, statusMessage_);
    if (path.empty()) return;
    auto session = dataStore_->LoadFromJson(path);
    if (!session) {
        statusMessage_ = "Load failed: " + dataStore_->GetLastError();
        return;
    }
    if (!libraryReadOnly_ && (!session->mouseA.setupId.empty() || !session->mouseB.setupId.empty())) {
        try {
            auto imported = mouseLibrary_;
            imported.ImportIdentity(session->mouseA);
            imported.ImportIdentity(session->mouseB);
            mouseLibrary_ = std::move(imported);
            LibraryChanged();
        } catch (const std::exception& error) { libraryMessage_ = error.what(); }
    }
    ShowRecording(std::move(*session));
    statusMessage_ = std::format("Session loaded. A={} events, B={} events",
                                currentSession_.eventsA.size(), currentSession_.eventsB.size());
}

void App::ShowRecording(RecordingSession session) {
    deviceManager_->CancelAssignment();
    currentSession_ = std::move(session);
    RebuildPlotData();
    analysisResult_ = {};
    TransitionTo(AppState::Ready);
    showLibrary_ = false;
    showDevices_ = false;
    showPlotWindow_ = true;
    fitMovementView_ = true;
}

void App::RebuildPlotData() {
    autoRankPending_=false;
    ResetLatencyAnalysis();
    enableYScaleB_ = false;
    yScaleB_ = 1.0f;
    autoScaleMessage_.clear();
    timingDirty_ = true;
    timingFitPending_ = true;
    auto rebuild = [this](const std::vector<MouseEvent>& events,
                          std::vector<double>& times, std::vector<double>& values) {
        times.clear();
        values.clear();
        times.reserve(events.size());
        values.reserve(events.size());
        for (const auto& event : events) {
            times.push_back((event.timestamp - currentSession_.startTimestamp) *
                            1000.0 / currentSession_.qpcFrequency);
            values.push_back(CalculateVelocity(event.deltaX, event.deltaY));
        }
    };
    rebuild(currentSession_.eventsA, liveTimesA_, liveVelocitiesA_);
    rebuild(currentSession_.eventsB, liveTimesB_, liveVelocitiesB_);
}

void App::ExportCsv() {
    if (currentSession_.eventsA.empty() && currentSession_.eventsB.empty()) {
        statusMessage_ = "No data to export";
        return;
    }

    const auto path = SelectFile(hwnd_, FileAction::Export, statusMessage_);
    if (path.empty()) return;
    if (dataStore_->ExportToCsv(path, currentSession_))
        statusMessage_ = "CSV exported successfully";
    else
        statusMessage_ = "Export failed: " + dataStore_->GetLastError();
}

} // namespace RLA
