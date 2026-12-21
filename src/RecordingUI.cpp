#include "App.h"
#include "Ui.h"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace RLA {
namespace {
void Brand() {
    const auto p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetFrameHeight();
    const float unit = Ui::Em() / 16;
    const auto point = [&](float x, float y) { return ImVec2(p.x + unit * x, p.y + h * 0.5f + unit * y); };
    const ImVec2 wave[]{point(0, 0), point(5, 0), point(9, -9), point(15, 9), point(19, 0), point(24, 0)};
    ImGui::GetWindowDrawList()->AddPolyline(wave, 5, ImGui::GetColorU32(Ui::Accent), 0, 2 * unit);
    ImGui::Dummy(ImVec2(unit * 24, h));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("RLA");
    ImGui::Dummy(ImVec2(unit * 10, h));
}

bool PageButton(const char* title, bool selected) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, selected ? Ui::Accent : ImGui::GetStyleColorVec4(ImGuiCol_Text));
    const bool clicked = ImGui::Button(title);
    if (selected) {
        const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(min.x, max.y - Ui::Em(0.15f)), max, ImGui::GetColorU32(Ui::Accent));
    }
    ImGui::PopStyleColor(2);
    return clicked;
}

void MouseIcon(ImVec4 color) {
    const float unit = Ui::Em() / 16;
    const auto p = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    const auto point = [&](float x, float y) { return ImVec2(p.x + unit * x, p.y + unit * y); };
    const auto ink = ImGui::GetColorU32(color);
    draw->AddRect(point(2, 1), point(26, 37), ink, 12 * unit, 0, 2 * unit);
    draw->AddLine(point(14, 1), point(14, 16), ink, 1.5f * unit);
    draw->AddLine(point(2, 16), point(26, 16), ink, 1.5f * unit);
    draw->AddRectFilled(point(12, 6), point(16, 12), ink, 2 * unit);
    ImGui::Dummy(ImVec2(32 * unit, 38 * unit));
}
} // namespace

void App::RenderMainWindow() {
    // Setup main window to fill viewport
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);

    ImGuiWindowFlags windowFlags =
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_MenuBar;

    const bool recording = state_ == AppState::Recording;
    const bool compact = viewport->WorkSize.x < Ui::Em(32);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Ui::Em(compact ? 0.32f : 0.85f), Ui::Em(0.75f)));
    ImGui::Begin("RLA Main", nullptr, windowFlags | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (ImGui::BeginMenuBar()) {
        if (!compact) Brand();
        if (PageButton("Recording", !showLibrary_)) showLibrary_ = false;
        ImGui::BeginDisabled(recording || deviceManager_->IsAssigning());
        if (PageButton(compact ? "Library" : "Mouse library", showLibrary_ && libraryPage_ == 0)) {
            showLibrary_ = true;
            libraryPage_ = 0;
        }
        if (PageButton("Rankings", showLibrary_ && libraryPage_ == 1)) {
            showLibrary_ = true;
            libraryPage_ = 1;
        }
        ImGui::EndDisabled();
        const float menuWidth = ImGui::CalcTextSize("File").x + ImGui::CalcTextSize("View").x + Ui::Em(4);
        ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(), viewport->WorkSize.x - menuWidth));
        ImGui::PopStyleVar();
        if (ImGui::BeginMenu("File")) {
            const bool hasData = !currentSession_.eventsA.empty() || !currentSession_.eventsB.empty();
            ImGui::BeginDisabled(recording);
            if (ImGui::MenuItem("Save Session...", nullptr, false, hasData)) {
                SaveSession();
            }
            if (ImGui::MenuItem("Load Session...")) {
                LoadSession();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Export CSV...", nullptr, false, hasData)) {
                ExportCsv();
            }
            ImGui::EndDisabled();
            ImGui::Separator();
            if (ImGui::MenuItem("Exit", "Alt+F4")) {
                shouldQuit_ = true;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Show Plot", nullptr, &showPlotWindow_);
            if (renderer_ && ImGui::BeginMenu("Text size")) {
                const float current = renderer_->GetFontScale();
                for (const auto [label, scale] : {
                    std::pair{"Compact (90%)", 0.90f},
                    std::pair{"Default (100%)", 1.00f},
                    std::pair{"Large (115%)", 1.15f},
                    std::pair{"Larger (130%)", 1.30f},
                }) {
                    if (ImGui::MenuItem(label, nullptr, std::abs(current - scale) < 0.02f)) {
                        renderer_->SetFontScale(scale);
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    } else ImGui::PopStyleVar();

    // Separate scroll positions for each page. The navigation and status stay visible.
    const char* page = !showLibrary_ ? "Recording page" : libraryPage_ ? "Rankings page" : "Library page";
    const float footer = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y + 1;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    ImGui::BeginChild(page, ImVec2(0, -footer));
    ImGui::PopStyleColor();
    if (showLibrary_) {
        RenderMouseLibrary();
    } else {
        const bool welcome = !recording && currentSession_.eventsA.empty() && currentSession_.eventsB.empty() && !currentSession_.captureTestMode;
        if (welcome) {
            const float width = (std::min)(Ui::Em(49), ImGui::GetContentRegionAvail().x);
            const float setupHeight = Ui::Em(width >= Ui::Em(32) ? 14.0f : 22.0f);
            const float top = (std::max)(0.0f, (ImGui::GetContentRegionAvail().y - setupHeight) * 0.46f);
            ImGui::SetCursorPos(ImVec2((ImGui::GetContentRegionAvail().x - width) * 0.5f, top));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
            ImGui::BeginChild("Setup", ImVec2(width, 0), ImGuiChildFlags_AutoResizeY);
            ImGui::PopStyleColor();
            Ui::PushHeading();
            ImGui::TextUnformatted("Compare two mice");
            ImGui::PopFont();
            ImGui::TextWrapped("Assign each mouse by moving it. Then record both mice moving together.");
            ImGui::Spacing();
        }
        if (welcome || (showDevices_ && !recording)) RenderDevicePanel();
        RenderControlPanel();
        if (welcome) ImGui::EndChild();
        else if (state_ == AppState::Recording && currentSession_.captureTestMode >= 2)
            ImGui::TextWrapped("Capture test in progress. The graph is off. RLA is recording all movement reports.");
        else if (showPlotWindow_) RenderPlotPanel();
        else if (ImGui::Button("Show plot")) showPlotWindow_ = true;
    }
    ImGui::EndChild();
    RenderStatusBar();
    ImGui::End();
}

void App::RenderDevicePanel() {
    const auto& style = ImGui::GetStyle();
    const float available = ImGui::GetContentRegionAvail().x;
    const bool paired = available >= Ui::Em(32);
    const float width = paired ? std::floor((available - style.ItemSpacing.x) * 0.5f) : available;
    for (bool b : {false, true}) {
        if (b && paired) ImGui::SameLine();
        const auto* device = b ? deviceManager_->GetMouseBDevice() : deviceManager_->GetMouseADevice();
        const bool assigning = state_ == (b ? AppState::AssigningMouseB : AppState::AssigningMouseA);
        const auto color = b ? Ui::MouseB : Ui::MouseA;
        ImGui::BeginChild(b ? "DeviceB" : "DeviceA", ImVec2(width, 0), ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        MouseIcon(color);
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextColored(color, "%s", b ? "B    Test mouse" : "A    Reference mouse");
        if (assigning) ImGui::TextUnformatted("Move only this mouse...");
        else if (device) Ui::FitText(GetMouseDisplayName(device));
        else ImGui::TextDisabled("%s", b && !deviceManager_->IsMouseAAssigned() ? "Assign A first" : "Not assigned");
        ImGui::EndGroup();
        ImGui::Spacing();
        if (assigning) {
            if (ImGui::Button("Cancel")) {
                deviceManager_->CancelAssignment();
                TransitionTo(deviceManager_->IsMouseAAssigned() ? AppState::Ready : AppState::Idle);
                statusMessage_ = "Assignment cancelled.";
            }
        } else {
            const bool enabled = !b || deviceManager_->IsMouseAAssigned();
            ImGui::BeginDisabled(!enabled);
            const bool clicked = device ? ImGui::Button("Reassign") :
                enabled ? Ui::Action(b ? "Assign B" : "Assign A") : ImGui::Button("Assign B");
            ImGui::EndDisabled();
            if (clicked) {
                if (b) deviceManager_->StartAssigningMouseB();
                else deviceManager_->StartAssigningMouseA();
                TransitionTo(b ? AppState::AssigningMouseB : AppState::AssigningMouseA);
                statusMessage_ = b ? "Move only the test mouse." : "Move only the reference mouse.";
            }
        }
        Ui::NextButton("Mouse settings");
        ImGui::BeginDisabled(!device || assigning);
        if (ImGui::Button("Mouse settings")) ImGui::OpenPopup("Settings");
        ImGui::EndDisabled();
        ImGui::SetNextWindowSize(ImVec2((std::min)(Ui::Em(34), ImGui::GetIO().DisplaySize.x * 0.94f), 0));
        if (ImGui::BeginPopup("Settings")) {
            RenderDeviceBinding(b ? "Test B" : "Reference A", device);
            ImGui::EndPopup();
        }
        ImGui::EndChild();
    }
    ImGui::Spacing();
}

void App::RenderControlPanel() {
    const bool assigned = deviceManager_->IsMouseAAssigned() || deviceManager_->IsMouseBAssigned();
    const bool recording = state_ == AppState::Recording;
    const bool hasData = !currentSession_.eventsA.empty() || !currentSession_.eventsB.empty();
    if (recording) {
        if (Ui::Action("Stop recording", true)) {
            StopRecording();
            return;
        }
        if (inputEngine_->IsRawCapture()) {
            Ui::ContinueRow(ImGui::CalcTextSize("Click or press Esc to stop").x);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Click or press Esc to stop");
        }
        inputEngine_->UpdateEventRates(currentSession_.eventsA.size(), currentSession_.eventsB.size());
        for (bool b : {false, true}) {
            const auto hz = (b ? currentSession_.mouseB : currentSession_.mouseA).pollingHz;
            const auto info = std::format("{}   {} events   {:.0f}/s   Peak {}", b ? "B" : "A",
                b ? currentSession_.eventsB.size() : currentSession_.eventsA.size(),
                b ? inputEngine_->GetEventRateB() : inputEngine_->GetEventRateA(),
                hz ? std::to_string(hz) + " Hz" : "detecting");
            Ui::ContinueRow(ImGui::CalcTextSize(info.c_str()).x);
            ImGui::TextColored(b ? Ui::MouseB : Ui::MouseA, "%s", info.c_str());
        }
    } else {
        if (assigned || !hasData || showDevices_) {
            ImGui::BeginDisabled(!assigned);
            const bool start = assigned ? Ui::Action("Start recording") : ImGui::Button("Start recording");
            if (start) StartRecording();
            ImGui::EndDisabled();
        }
        if (hasData) {
            const char* label = showDevices_ ? "Hide devices" : assigned ? "Devices" : "Set up mice";
            if (assigned || showDevices_) Ui::NextButton(label);
            ImGui::BeginDisabled(deviceManager_->IsAssigning());
            if (ImGui::Button(label)) showDevices_ = !showDevices_;
            ImGui::EndDisabled();
        } else {
            Ui::NextButton("Load session...");
            if (ImGui::Button("Load session...")) LoadSession();
        }
        if (assigned && (!hasData || showDevices_)) {
            Ui::NextButton("Reset devices");
            if (ImGui::Button("Reset devices")) {
                deviceManager_->ResetAssignments();
                TransitionTo(AppState::Idle);
                statusMessage_ = "Assignments reset.";
            }
        }
    }
    Ui::NextButton("Autosaves");
    RenderAutosaveControls();
    Ui::NextButton("Capture options");
    if (ImGui::Button("Capture options")) ImGui::OpenPopup("Capture options");
    if (ImGui::BeginPopup("Capture options")) {
        ImGui::BeginDisabled(recording);
        ImGui::Checkbox("Raw capture (recommended)", &rawCaptureMode_);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(recording && currentSession_.captureTestMode!=0);
        if (ImGui::Checkbox("Keep cursor in window", &keepCursorInWindow_)) UpdateRecordingCursor();
        ImGui::EndDisabled();
        ImGui::BeginDisabled(recording || libraryReadOnly_);
        if (ImGui::Checkbox("Record environment", &mouseLibrary_.recordEnvironment)) LibraryChanged();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off by default. Saves with each recording: Windows version, power plan, CPU load during the recording,\n"
            "timer resolution, the USB controller of each mouse, and which of a fixed list of programs that can affect\n"
            "mouse input were running (input sharing, input hooks, remote control, mouse software, screen capture).\n"
            "Read just before and after capture, not during it. No full process list is stored.");
        ImGui::Text("Buffer: %.1f%%", inputEngine_->GetBufferUtilization()*100.0f);
        ImGui::TextUnformatted("Raw capture: click or press Esc to stop.");
        ImGui::EndPopup();
    }

    RenderCaptureTest();
    if (state_ != AppState::Recording && (!currentSession_.eventsA.empty() || !currentSession_.eventsB.empty())) {
        const auto recordedRate=[](const RecordingMouse& mouse, bool hasEvents) {
            if (!hasEvents) return std::string("--");
            return mouse.pollingHz > 0 ? std::to_string(mouse.pollingHz) + " Hz" : std::string("Unknown");
        };
        const auto rates = std::format("A  {}    B  {}",
            recordedRate(currentSession_.mouseA, !currentSession_.eventsA.empty()),
            recordedRate(currentSession_.mouseB, !currentSession_.eventsB.empty()));
        const auto label = ImGui::GetContentRegionAvail().x > Ui::Em(43) ? "Recorded rate    " + rates : rates;
        const float width = ImGui::CalcTextSize(label.c_str()).x;
        if (!currentSession_.captureTestMode) Ui::ContinueRow(width);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, ImGui::GetContentRegionAvail().x - width));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rates saved with this recording.");
        if (const auto& environment=currentSession_.environment; environment.available) {
            ImGui::TextWrapped("Environment: %s",Environment::Summary(environment).c_str());
            if (ImGui::IsItemHovered()) {
                auto usb=[](const std::string& name,int hubs) { return name.empty() ? std::string("unknown") : std::format("{} ({} hub{})",name,hubs,hubs==1 ? "" : "s"); };
                ImGui::SetTooltip("USB A: %s\nUSB B: %s\nRecorded with Capture options > Record environment.",
                    usb(environment.usbControllerA,environment.usbHubsA).c_str(),usb(environment.usbControllerB,environment.usbHubsB).c_str());
            }
            if (!environment.knownPrograms.empty()) {
                std::string names;
                for (const auto& name : environment.knownPrograms) names += (names.empty() ? "" : ", ") + name;
                ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(1.0f,0.6f,0.3f,1));
                ImGui::TextWrapped("Running during this recording: %s. These programs can affect mouse input.",names.c_str());
                ImGui::PopStyleColor();
            }
        }
    }
}

void App::RenderCaptureTest() {
    Ui::NextButton("Capture test");
    ImGui::BeginDisabled(state_==AppState::Recording || latencyTask_.valid());
    if (ImGui::Button("Capture test")) ImGui::OpenPopup("Capture test settings");
    ImGui::EndDisabled();
    ImGui::SetNextWindowSize(ImVec2((std::min)(Ui::Em(33), ImGui::GetIO().DisplaySize.x * 0.94f), 0));
    if (ImGui::BeginPopup("Capture test settings")) {
        ImGui::TextWrapped("Compare the same motion with and without live plotting.");
        ImGui::RadioButton("Live plot (baseline)",&captureTestChoice_,1);
        ImGui::RadioButton("Hidden window / capture only",&captureTestChoice_,2);
        ImGui::RadioButton("Foreground window / capture only",&captureTestChoice_,3);
        ImGui::TextWrapped("Foreground mode opens a separate window with the stage instructions.");
        ImGui::TextWrapped("18 seconds: prepare 3s, A only 5s, both 5s, A only 5s.");
        ImGui::TextWrapped("Keep polling rates, DPI, USB ports and movement speed unchanged.");
        ImGui::TextWrapped("Repeat once in each mode. Keep RLA in the foreground.");
        ImGui::TextWrapped("Run only ONE RLA instance. Close other RLA windows first.");
        ImGui::TextWrapped("Each test autosaves. Tests do not change mouse rates or rankings.");
        ImGui::BeginDisabled(!deviceManager_->IsMouseAAssigned() || !deviceManager_->IsMouseBAssigned());
        if (ImGui::Button("Start timed test")) {
            StartRecording();
            if (state_==AppState::Recording) {
                currentSession_.captureTestMode=captureTestChoice_;
                currentSession_.testCursorConfined=keepCursorInWindow_;
                const auto capture=inputEngine_->GetCaptureDiagnostics();
                currentSession_.testStartDrops=capture.droppedEvents;
                currentSession_.testStartErrors=capture.readErrors;
                showLibrary_=false; plotMode_=0;
                ImGui::CloseCurrentPopup();
                if (captureTestChoice_==3) {
                    ReleaseRecordingCursor();
                    if (!inputEngine_->BeginForegroundTest(currentSession_.startTimestamp)) {
                        StopRecording();
                        statusMessage_="Foreground test could not start. Capture window activation or registration failed; this is not a valid test.";
                    } else UpdateRecordingCursor();
                }
            }
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    if (!currentSession_.captureTestMode) return;
    const bool recording=state_==AppState::Recording;
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    const double elapsed=((recording ? now.QuadPart : currentSession_.endTimestamp)-currentSession_.startTimestamp)*1000.0/currentSession_.qpcFrequency;
    const char* mode=currentSession_.captureTestMode==3 ? "Foreground capture only" : currentSession_.captureTestMode==2 ? "Hidden capture only" : "Live plot";
    if (recording) {
        const char* instruction=elapsed<3000 ? "Get ready" : elapsed<8000 ? "Move A only" : elapsed<13000 ? "Move BOTH mice" : "Move A only again";
        const double next=elapsed<3000 ? 3000 : elapsed<8000 ? 8000 : elapsed<13000 ? 13000 : 18000;
        ImGui::TextColored(ImVec4(1,0.85f,0.3f,1),"TEST: %s | %s | %.1f s remaining",mode,instruction,(std::max)(0.0,(next-elapsed)/1000.0));
        return;
    }
    ImGui::Text("Capture test: %s | %s",mode,elapsed>=18000 ? "Complete" : "Stopped early");
    if (ImGui::BeginTable("Capture test rates",4,ImGuiTableFlags_RowBg)) {
        for (const char* label : {"Stage","A events/s","B events/s","Total events/s"}) ImGui::TableSetupColumn(label);
        ImGui::TableHeadersRow();
        const char* stages[]={"A only","Both mice","A only again"};
        for (int stage=0;stage<3;++stage) {
            const double begin=4000+stage*5000,end=7500+stage*5000;
            ImGui::TableNextRow(); ImGui::TableNextColumn(); ImGui::TextUnformatted(stages[stage]);
            if (elapsed<end) {
                for (int col=0;col<3;++col) { ImGui::TableNextColumn(); ImGui::TextUnformatted("Incomplete"); }
                continue;
            }
            const double a=Analyzer::EventRateInRange(currentSession_.eventsA,currentSession_.startTimestamp,currentSession_.qpcFrequency,begin,end);
            const double b=Analyzer::EventRateInRange(currentSession_.eventsB,currentSession_.startTimestamp,currentSession_.qpcFrequency,begin,end);
            for (double rate : {a,b,a+b}) { ImGui::TableNextColumn(); ImGui::Text("%.0f",rate); }
        }
        ImGui::EndTable();
    }
    const auto& c=currentSession_.capture;
    ImGui::TextWrapped("During test: %llu buffer drops, %llu read errors | Raw capture: %s | Cursor confined: %s",
        static_cast<unsigned long long>(c.droppedEvents>=currentSession_.testStartDrops ? c.droppedEvents-currentSession_.testStartDrops : 0),
        static_cast<unsigned long long>(c.readErrors>=currentSession_.testStartErrors ? c.readErrors-currentSession_.testStartErrors : 0),
        c.legacySuppressed ? "on" : "off",currentSession_.testCursorConfined ? "on" : "off");
    ImGui::TextWrapped("Rates exclude stage transitions. Movement events measured by RLA, not USB polling. Test runs are not ranked.");
}

void App::RenderAutosaveControls() {
    if (ImGui::Button("Autosaves")) ImGui::OpenPopup("Autosave settings");
    bool confirmClear = false;
    ImGui::SetNextWindowSize(ImVec2((std::min)(Ui::Em(32), ImGui::GetIO().DisplaySize.x * 0.94f), 0));
    if (ImGui::BeginPopup("Autosave settings")) {
        ImGui::TextUnformatted("Each completed recording is saved automatically.");
        if (autosave_) {
            const auto status = autosave_->GetStatus();
            const auto path = autosave_->Directory().u8string();
            ImGui::TextWrapped("%s", reinterpret_cast<const char*>(path.c_str()));
            ImGui::TextWrapped("%s", status.message.c_str());
            if (ImGui::Button("Open folder")) {
                std::error_code error;
                std::filesystem::create_directories(autosave_->Directory(), error);
                if (error || reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd_, L"open", autosave_->Directory().c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                    statusMessage_ = "Could not open the autosave folder.";
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(status.busy || state_ == AppState::Recording);
            if (ImGui::Button("Clear autosaves")) { confirmClear = true; ImGui::CloseCurrentPopup(); }
            ImGui::EndDisabled();
        } else ImGui::Text("Autosave unavailable: %s", autosaveError_.c_str());
        ImGui::EndPopup();
    }
    if (confirmClear) ImGui::OpenPopup("Clear autosaves?");
    if (ImGui::BeginPopupModal("Clear autosaves?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Delete all files with generated autosave names?\nOther files and the current recording will remain.");
        ImGui::BeginDisabled(!autosave_ || autosave_->GetStatus().busy || state_ == AppState::Recording);
        if (ImGui::Button("Delete autosaves")) { autosave_->Clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void App::RenderStatusBar() {
    ImGui::Separator();
    const char* label = "Idle";
    ImVec4 color = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
    switch (state_) {
        case AppState::AssigningMouseA: label = "Assigning A"; color = Ui::MouseA; break;
        case AppState::AssigningMouseB: label = "Assigning B"; color = Ui::MouseB; break;
        case AppState::Ready: label = "Ready"; color = Ui::Accent; break;
        case AppState::Recording: label = "Recording"; color = Ui::Danger; break;
        case AppState::Analyzing: label = "Analyzing"; color = Ui::MouseA; break;
        case AppState::ShowingResults: label = "Results"; color = Ui::Accent; break;
        case AppState::Idle: break;
    }
    ImGui::TextColored(color, "%s", label);
    ImGui::SameLine(0, Ui::Em());
    if (librarySaveFailed_) {
        ImGui::PushStyleColor(ImGuiCol_Text, Ui::Danger);
        Ui::FitText("Library save failed. Open Mouse library or Rankings to retry.");
        ImGui::PopStyleColor();
        return;
    }
    std::string message = statusMessage_;
    if (state_ != AppState::Recording) {
        const auto autosave = autosave_ ? autosave_->GetStatus().message : autosaveError_;
        if (!autosave.empty()) message += "    " + autosave;
    }
    Ui::FitText(message);
}
} // namespace RLA
