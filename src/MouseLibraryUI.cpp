#include "App.h"
#include "Ui.h"
#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <shellapi.h>
#include <set>
#include <tuple>

namespace RLA {
namespace {
std::string PersistLibrary(const MouseLibrary& library, const std::filesystem::path& path, const std::deque<RecordingSession>& runs) {
    // Keep every referenced recording before publishing this library snapshot.
    for (const auto& run : runs) {
        try {
            const auto target=path.parent_path()/L"Runs"/(MouseLibrary::RecordingKey(run)+".json");
            std::filesystem::create_directories(target.parent_path());
            DataStore store;
            if (!store.SaveToJson(target,run,{},L"Reference",L"Test")) return store.GetLastError();
        } catch (const std::exception& e) { return e.what(); }
    }
    return library.Save(path);
}
void FillText(char* buffer, size_t capacity, const std::string& text) {
    const auto count=(std::min)(capacity-1,text.size()); std::copy_n(text.data(),count,buffer); buffer[count]='\0';
}

// Library view state. Hover is applied one frame later, so every table can
// highlight all setups of the hovered mouse (same mouse, other settings) at once.
struct LibraryView {
    std::string hoverMouse, hoverSetup, pinnedMouse;
    std::string nextMouse, nextSetup;
    char filter[128]{};
    bool keepReference = true;
    int lastFrame = -1;
} libraryView;

float UiScale() { return ImGui::GetFontSize() / 13.0f; }
float ColumnWidth(const char* header, float minBasePx, const char* sampleText = nullptr) {
    const float scale = UiScale();
    const float pad = 4.0f * scale;
    float width = (std::max)(minBasePx * Ui::Em() / 16.0f, ImGui::CalcTextSize(header).x + pad);
    if (sampleText) width = (std::max)(width, ImGui::CalcTextSize(sampleText).x + ImGui::GetStyle().FramePadding.x * 2.0f + pad);
    return width;
}
bool SmallDeleteButton(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.26f, 0.19f, 0.20f, 0.85f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.68f, 0.22f, 0.22f, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.55f, 0.15f, 0.15f, 1.00f));
    const bool pressed = ImGui::SmallButton(label);
    ImGui::PopStyleColor(3);
    return pressed;
}
std::string MouseOf(const MouseLibrary& library, const std::string& setupId) {
    const auto* setup=library.FindSetup(setupId);
    return setup ? setup->mouseId : std::string();
}
std::string HighlightMouse(const MouseLibrary& library) {
    if (!libraryView.hoverMouse.empty()) return libraryView.hoverMouse;
    return library.FindMouse(libraryView.pinnedMouse) ? libraryView.pinnedMouse : std::string();
}
size_t SetupCountOf(const MouseLibrary& library, const std::string& mouseId) {
    size_t count=0;
    for (const auto& setup : library.Setups()) if (setup.mouseId==mouseId) ++count;
    return count;
}
void WatchHover(const MouseLibrary& library, const std::string& setupId) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return;
    libraryView.nextSetup=setupId; libraryView.nextMouse=MouseOf(library,setupId);
}
void WatchMouseHover(const std::string& mouseId) {
    if (!mouseId.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        libraryView.nextMouse=mouseId; libraryView.nextSetup.clear();
    }
}
// Call after TableNextRow. Setups of the hovered (or pinned) mouse are lit;
// the row under the cursor is lit stronger.
void PaintRow(const MouseLibrary& library, const std::string& setupA, const std::string& setupB={}) {
    const auto mouse=HighlightMouse(library);
    if (mouse.empty()) return;
    if (MouseOf(library,setupA)!=mouse && (setupB.empty() || MouseOf(library,setupB)!=mouse)) return;
    const bool own=!libraryView.hoverSetup.empty() &&
        (setupA==libraryView.hoverSetup || (!setupB.empty() && setupB==libraryView.hoverSetup));
    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,own ? IM_COL32(70,115,195,110) : IM_COL32(70,115,195,52));
}
bool FilterActive() {
    for (const char* p=libraryView.filter; *p; ++p)
        if (!std::isspace(static_cast<unsigned char>(*p))) return true;
    return false;
}
std::string LowerCopy(std::string value) {
    for (char& c : value) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
// Case-insensitive multi-term match: every space-separated word must appear in text.
bool MatchesFilter(const std::string& text, const char* query) {
    const auto haystack=LowerCopy(text);
    const char* p=query;
    while (*p) {
        while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
        const char* start=p;
        while (*p && !std::isspace(static_cast<unsigned char>(*p))) ++p;
        if (p==start) break;
        if (haystack.find(LowerCopy(std::string(start,p)))==std::string::npos) return false;
    }
    return true;
}
bool SetupMatches(const MouseLibrary& library, const std::string& setupId) {
    return MatchesFilter(library.Label(setupId),libraryView.filter);
}
void TogglePin(const MouseLibrary& library, const std::string& setupId) {
    const auto mouse=MouseOf(library,setupId);
    if (mouse.empty()) return;
    libraryView.pinnedMouse=libraryView.pinnedMouse==mouse ? std::string() : mouse;
}
void BeginLibraryView() {
    if (ImGui::GetFrameCount()!=libraryView.lastFrame+1) {
        libraryView.hoverMouse.clear(); libraryView.hoverSetup.clear();
    }
    libraryView.nextMouse.clear(); libraryView.nextSetup.clear();
}
void FinishLibraryView(const MouseLibrary& library) {
    libraryView.hoverMouse=std::move(libraryView.nextMouse); libraryView.nextMouse.clear();
    libraryView.hoverSetup=std::move(libraryView.nextSetup); libraryView.nextSetup.clear();
    if (!library.FindMouse(libraryView.pinnedMouse)) libraryView.pinnedMouse.clear();
    libraryView.lastFrame=ImGui::GetFrameCount();
}
const ImVec4 HighlightText{0.55f,0.78f,1.0f,1.0f};

void RenderLibraryFilterBar(const MouseLibrary& library, bool ranking = false) {
    ImGui::SetNextItemWidth((std::min)(Ui::Em(19), ImGui::GetContentRegionAvail().x - Ui::Em(4)));
    ImGui::InputTextWithHint("##Library filter","Filter by mouse, connection, Hz or notes",libraryView.filter,sizeof(libraryView.filter));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Match all words in a setup, for example wireless 2000.");
    if (FilterActive()) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) libraryView.filter[0]='\0';
        if (ranking) {
            Ui::NextCheckbox("Keep reference row");
            ImGui::Checkbox("Keep reference row", &libraryView.keepReference);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show the reference even when it does not match the filter.\nHiding the row keeps the same reference and places.");
        }
    }
    const auto totals = std::format("{} mice    /    {} setups    /    {} saved results",
        library.Mice().size(), library.Setups().size(), library.Comparisons().size());
    Ui::ContinueRow(ImGui::CalcTextSize(totals.c_str()).x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", totals.c_str());
    if (const auto* pinned=library.FindMouse(libraryView.pinnedMouse)) {
        ImGui::TextColored(HighlightText,"Pinned: %s (%zu setups)",pinned->name.c_str(),SetupCountOf(library,pinned->id));
        ImGui::SameLine();
        if (ImGui::SmallButton("Unpin")) libraryView.pinnedMouse.clear();
    }
}
}

void App::LibraryChanged() { libraryDirty_=true; rankingDirty_=true; }
void App::PollLibrarySave() {
    if (librarySaveTask_.valid()) {
        if (librarySaveTask_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        std::string error;
        try { error=librarySaveTask_.get(); } catch (const std::exception& e) { error=e.what(); }
        librarySaveFailed_=!error.empty();
        if (librarySaveFailed_) { libraryMessage_="Library save failed: "+error; libraryDirty_=true; }
        else {
            for (size_t i=0;i<savingRuns_;++i) runsToKeep_.pop_front();
            libraryMessage_="Mouse library saved.";
        }
        savingRuns_=0;
    }
    if (libraryReadOnly_ || librarySaveFailed_ || libraryPath_.empty() || (!libraryDirty_ && runsToKeep_.empty())) return;
    try {
        savingRuns_=runsToKeep_.size();
        librarySaveTask_=std::async(std::launch::async,[library=mouseLibrary_,path=libraryPath_,runs=runsToKeep_] {
            return PersistLibrary(library,path,runs);
        });
        libraryDirty_=false;
        libraryMessage_="Saving mouse library...";
    } catch (const std::exception& e) { librarySaveFailed_=true; libraryMessage_=e.what(); }
}

void App::CaptureMouseIdentity() {
    auto identity=[&](const MouseDevice* device) {
        const auto path=device ? MouseLibrary::DeviceKey(device->path) : "";
        auto mouse=mouseLibrary_.Identity(mouseLibrary_.BoundSetup(path),path);
        mouse.pollingHz=0; // A previous recording is not evidence for this recording.
        return mouse;
    };
    lastRateDetection_=0;
    currentSession_.mouseA=identity(deviceManager_->GetMouseADevice());
    currentSession_.mouseB=identity(deviceManager_->GetMouseBDevice());
}
void App::DetectLiveRates() {
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    const double frequency=currentSession_.qpcFrequency;
    if (frequency<=0 || now.QuadPart-lastRateDetection_<frequency) return;
    lastRateDetection_=now.QuadPart;
    auto detect=[&](RecordingMouse& mouse,const std::vector<MouseEvent>& events) {
        const auto cutoff=now.QuadPart-static_cast<int64_t>(frequency*2);
        auto begin=std::lower_bound(events.begin(),events.end(),cutoff,
            [](const MouseEvent& event,int64_t time) { return event.timestamp<time; });
        // Bounded work, once per second. Never create library entries during capture.
        if (events.end()-begin>64000) begin=events.end()-64000;
        const std::span<const MouseEvent> recent(begin, events.end());
        mouse.pollingHz = (std::max)(mouse.pollingHz, MouseLibrary::DetectRate(recent, frequency));
    };
    detect(currentSession_.mouseA,currentSession_.eventsA);
    detect(currentSession_.mouseB,currentSession_.eventsB);
}
void App::DetectSessionRates(bool bindDevices) {
    auto detect=[&](RecordingMouse& mouse,const std::vector<MouseEvent>& events) {
        const auto* known=mouseLibrary_.FindSetup(mouse.setupId);
        const int hz=MouseLibrary::DetectRate(events,currentSession_.qpcFrequency);
        mouse.pollingHz=hz;
        if (!known || libraryReadOnly_) return;
        const auto setup=*known;
        const auto id=mouseLibrary_.AddSetup(setup.mouseId,setup.connection,hz,setup.label);
        mouse=mouseLibrary_.Identity(id,mouse.devicePath);
        if (bindDevices && !mouse.devicePath.empty()) mouseLibrary_.Bind(mouse.devicePath,id);
        LibraryChanged();
    };
    try { detect(currentSession_.mouseA,currentSession_.eventsA); detect(currentSession_.mouseB,currentSession_.eventsB); }
    catch (const std::exception& e) { libraryMessage_=e.what(); }
}
void App::SaveComparison() {
    if (currentSession_.captureTestMode) { comparisonMessage_="Capture tests are diagnostic recordings and are not added to rankings."; return; }
    if (libraryReadOnly_ || libraryPath_.empty()) { comparisonMessage_="Mouse library is unavailable."; return; }
    try {
        DetectSessionRates();
        // Each result has its own method id, so re-analysing a saved run fills both.
        const bool pipeline=latencyFit_.valid && mouseLibrary_.AddComparison(currentSession_,latencyFit_,LatencyMethod::Pipeline,&orientationFit_);
        const bool dataAge=dataAgeFit_.valid && mouseLibrary_.AddComparison(currentSession_,dataAgeFit_,LatencyMethod::DataAge,&orientationFit_);
        if (!pipeline && !dataAge) {
            comparisonMessage_="Link both mice and record steady movement to detect Hz. A valid latency result is also required."; return;
        }
        runsToKeep_.push_back(currentSession_);
        LibraryChanged();
        comparisonMessage_=pipeline && dataAge ? "Pipeline and Data age results added. Repeating this analysis updates the same run." :
            std::string(pipeline ? "Pipeline" : "Data age")+" result added; "+(pipeline ? "Data age" : "Pipeline")+
            " failed its checks. Repeating this analysis updates the same run.";
    } catch (const std::exception& e) { comparisonMessage_=e.what(); }
}
bool App::SetupCombo(const char* label,std::string& selection,bool identityOnly) {
    auto display=[&](const std::string& id) {
        if (!identityOnly) return mouseLibrary_.Label(id);
        const auto* setup=mouseLibrary_.FindSetup(id);
        if (!setup) return std::string("Not linked");
        const auto* mouse=mouseLibrary_.FindMouse(setup->mouseId);
        return (mouse ? mouse->name : std::string("Unknown"))+" / "+setup->connection+(setup->label.empty() ? "" : " / "+setup->label);
    };
    bool changed=false;
    const float room = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(label).x - ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(std::clamp(room, Ui::Em(5), Ui::Em(25)));
    if (ImGui::BeginCombo(label,display(selection).c_str())) {
        if (ImGui::Selectable("Not linked",selection.empty())) { selection.clear(); changed=true; }
        std::set<std::tuple<std::string,std::string,std::string>> identities;
        for (const auto& setup : mouseLibrary_.Setups()) {
            if (identityOnly && !identities.emplace(setup.mouseId,setup.connection,setup.label).second) continue;
            ImGui::PushID(setup.id.c_str());
            const auto* selected=mouseLibrary_.FindSetup(selection);
            const bool isSelected=selection==setup.id || (identityOnly && selected &&
                selected->mouseId==setup.mouseId && selected->connection==setup.connection && selected->label==setup.label);
            if (ImGui::Selectable(display(setup.id).c_str(),isSelected)) { selection=setup.id; changed=true; }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}
void App::RenderDeviceBinding(const char* label,const MouseDevice* device) {
    ImGui::PushID(label);
    ImGui::TextWrapped("%s: %s",label,device ? GetMouseDisplayName(device).c_str() : "Not assigned");
    const auto key=device ? MouseLibrary::DeviceKey(device->path) : "";
    auto selected=mouseLibrary_.BoundSetup(key);
    ImGui::BeginDisabled(key.empty() || state_==AppState::Recording || libraryReadOnly_);
    if (SetupCombo("Mouse and connection",selected,true)) {
        try { mouseLibrary_.Bind(key,selected); LibraryChanged(); } catch (const std::exception& e) { libraryMessage_=e.what(); }
    }
    if (ImGui::Button("New mouse or connection...")) {
        editMouse_.clear(); mouseName_[0]='\0'; setupLabel_[0]='\0';
        ImGui::OpenPopup("Link this device");
    }
    ImGui::SetNextWindowSize(ImVec2((std::min)(Ui::Em(32), ImGui::GetIO().DisplaySize.x * 0.94f), 0));
    if (ImGui::BeginPopup("Link this device")) {
        ImGui::TextUnformatted("Save this device as");
        const auto* mouse=mouseLibrary_.FindMouse(editMouse_);
        ImGui::SetNextItemWidth((std::min)(Ui::Em(21), ImGui::GetContentRegionAvail().x * 0.75f));
        if (ImGui::BeginCombo("Mouse",mouse ? mouse->name.c_str() : "New mouse")) {
            if (ImGui::Selectable("New mouse",editMouse_.empty())) editMouse_.clear();
            for (const auto& entry : mouseLibrary_.Mice()) {
                ImGui::PushID(entry.id.c_str());
                if (ImGui::Selectable(entry.name.c_str(),editMouse_==entry.id)) editMouse_=entry.id;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (editMouse_.empty()) { ImGui::SetNextItemWidth((std::min)(Ui::Em(21), ImGui::GetContentRegionAvail().x * 0.75f)); ImGui::InputText("Name",mouseName_,sizeof(mouseName_)); }
        const char* connections[]={"Wired","Wireless","Bluetooth","Other"};
        ImGui::SetNextItemWidth(180.0f * UiScale()); ImGui::Combo("Connection",&connectionIndex_,connections,4);
        ImGui::TextUnformatted("Polling rate: detected automatically during recording");
        if (ImGui::TreeNode("Optional settings")) {
            ImGui::SetNextItemWidth((std::min)(Ui::Em(21), ImGui::GetContentRegionAvail().x * 0.75f)); ImGui::InputText("Notes",setupLabel_,sizeof(setupLabel_));
            ImGui::TreePop();
        }
        ImGui::TextWrapped("For another connection, select the same mouse name above.");
        ImGui::BeginDisabled((editMouse_.empty() && mouseName_[0]=='\0'));
        if (ImGui::Button("Save and link device")) {
            try {
                if (editMouse_.empty()) editMouse_=mouseLibrary_.AddMouse(mouseName_);
                const auto setup=mouseLibrary_.AddSetup(editMouse_,connections[connectionIndex_],0,setupLabel_);
                mouseLibrary_.Bind(key,setup); LibraryChanged(); ImGui::CloseCurrentPopup();
            } catch (const std::exception& e) { libraryMessage_=e.what(); }
        }
        ImGui::EndDisabled(); ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    ImGui::PopID();
}
void App::OpenRankedRun(const std::string& key) {
    if (state_==AppState::Recording || key.size()!=64) return;
    auto session=dataStore_->LoadFromJson(libraryPath_.parent_path()/L"Runs"/(key+".json"));
    if (!session) { libraryMessage_="Could not open run: "+dataStore_->GetLastError(); return; }
    ShowRecording(std::move(*session));
    statusMessage_="Saved comparison loaded.";
}

void App::StepAngleBackfill() {
    if (angleQueue_.empty() || state_==AppState::Recording) return;
    const auto key=angleQueue_.back(); angleQueue_.pop_back();
    bool measured=false;
    try {
        if (key.size()==64) if (auto session=dataStore_->LoadFromJson(libraryPath_.parent_path()/L"Runs"/(key+".json"))) {
            const auto fit=Analyzer::FitOrientation(*session);
            measured=fit.valid && mouseLibrary_.SetAngle(key,fit.angleDeg)>0;
        }
    } catch (const std::exception&) {}
    if (!measured) ++angleQueueFailed_;
    // Save progress now and then, so leaving the page keeps finished work.
    if (angleQueue_.empty() || (angleQueueTotal_-angleQueue_.size())%20==0) LibraryChanged();
}
void App::RenderPlacement(bool dataAgeView) {
    StepAngleBackfill();
    if (!ImGui::CollapsingHeader("Mouse placement")) return;
    const bool limited = rankingFilter_.mode != RankingFilter::All;
    if (limited) ImGui::TextWrapped("This table shows all enabled runs. The run limit applies only to the ranking.");
    ImGui::TextWrapped("How the two mice sit in your hand shifts the result a little: the hand also rotates, so two mice side by side "
        "do not turn around at exactly the same moment. RLA tells placements apart by the angle between the two sensors. "
        "When a pair has runs in both placements, the corrected result is the average of the two, which cancels the shift. "
        "Tip: swap the two mice halfway through a session.");
    const auto missing=mouseLibrary_.KeysWithoutAngle();
    if (!angleQueue_.empty()) ImGui::Text("Measuring angles of saved runs: %zu / %zu",angleQueueTotal_-angleQueue_.size(),angleQueueTotal_);
    else if (!missing.empty()) {
        ImGui::BeginDisabled(libraryReadOnly_ || state_==AppState::Recording);
        if (ImGui::Button(std::format("Measure angles of {} saved runs",missing.size()).c_str())) {
            angleQueue_=missing; angleQueueTotal_=missing.size(); angleQueueFailed_=0;
        }
        ImGui::EndDisabled();
    }
    if (angleQueueFailed_) ImGui::TextDisabled("%zu runs could not be measured (no saved file or too little shared movement).",angleQueueFailed_);
    const auto rows=mouseLibrary_.Placements(dataAgeView);
    if (rows.empty()) { ImGui::TextDisabled("No enabled runs with a measured angle yet."); return; }

    // Short names: the mouse name, plus connection and rate only where needed.
    auto mouseName=[&](const std::string& setupId) {
        const auto* setup=mouseLibrary_.FindSetup(setupId);
        const auto* mouse=setup ? mouseLibrary_.FindMouse(setup->mouseId) : nullptr;
        return mouse ? mouse->name : mouseLibrary_.Label(setupId);
    };
    auto setupName=[&](const std::string& setupId,bool detailed) {
        const auto* setup=mouseLibrary_.FindSetup(setupId);
        if (!setup || !detailed) return mouseName(setupId);
        return mouseName(setupId)+" "+(setup->connection=="Wireless" ? "wireless" : "wired")+
            (setup->pollingHz>=1000 && setup->pollingHz%1000==0 ? std::format(" {} kHz",setup->pollingHz/1000) :
             setup->pollingHz ? std::format(" {} Hz",setup->pollingHz) : std::string());
    };
    // value = second - first; positive means the second mouse is later.
    auto verdict=[](const std::string& first,const std::string& second,double value) {
        if (std::abs(value)<0.0005) return std::string("equal");
        return std::format("{} faster by {:.2f} ms",value>0 ? first : second,std::abs(value));
    };
    size_t single=0;
    for (const auto& row : rows) if (!row.balanced) ++single;
    ImGui::Checkbox(std::format("Show pairs with only one placement ({})",single).c_str(),&showSinglePlacement_);
    ImGui::TextDisabled("%s results. Each placement shows its median, the number of runs, and the angle. Shift: how far the two placements differ; the correction removes it.",dataAgeView ? "Data age" : "Pipeline");
    if (ImGui::BeginTable("Mouse placement",5,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerV|ImGuiTableFlags_BordersOuterH)) {
        ImGui::TableSetupColumn("Mouse pair",ImGuiTableColumnFlags_WidthStretch,1.3f);
        ImGui::TableSetupColumn("Placement 1",ImGuiTableColumnFlags_WidthStretch,1.0f);
        ImGui::TableSetupColumn("Placement 2",ImGuiTableColumnFlags_WidthStretch,1.0f);
        ImGui::TableSetupColumn("Shift",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Shift",70.0f,"0.00 ms"));
        ImGui::TableSetupColumn("Corrected result",ImGuiTableColumnFlags_WidthStretch,1.0f);
        ImGui::TableHeadersRow();
        // Pairs with both placements first, largest shift first.
        std::vector<const PlacementBalance*> order;
        for (const auto& row : rows) if ((row.balanced || showSinglePlacement_) &&
            (!FilterActive() || SetupMatches(mouseLibrary_,row.first) || SetupMatches(mouseLibrary_,row.second))) order.push_back(&row);
        std::stable_sort(order.begin(),order.end(),[](const PlacementBalance* a,const PlacementBalance* b) {
            if (a->balanced!=b->balanced) return a->balanced;
            return a->balanced && std::abs(a->positive.medianMs-a->negative.medianMs)>std::abs(b->positive.medianMs-b->negative.medianMs);
        });
        for (const auto* row : order) {
            const bool sameMouse=mouseName(row->first)==mouseName(row->second);
            const auto* setupA=mouseLibrary_.FindSetup(row->first); const auto* setupB=mouseLibrary_.FindSetup(row->second);
            const bool detailed=sameMouse || !setupA || !setupB || setupA->connection!=setupB->connection || setupA->pollingHz!=setupB->pollingHz;
            const auto first=setupName(row->first,detailed), second=setupName(row->second,detailed);
            ImGui::PushID(row->first.c_str()); ImGui::PushID(row->second.c_str());
            ImGui::TableNextRow(); PaintRow(mouseLibrary_,row->first,row->second); ImGui::TableNextColumn();
            const auto pairLabel=std::format("{} vs {}",first,second);
            if (sameMouse) {
                if (ImGui::Selectable(pairLabel.c_str(),false)) TogglePin(mouseLibrary_,row->first);
                WatchMouseHover(MouseOf(mouseLibrary_,row->first));
            } else {
                ImGui::TextUnformatted(pairLabel.c_str());
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nvs\n%s%s",mouseLibrary_.Label(row->first).c_str(),mouseLibrary_.Label(row->second).c_str(),
                sameMouse ? "\n\nClick to pin or unpin this mouse." : "");
            for (const auto* group : {&row->positive,&row->negative}) {
                ImGui::TableNextColumn();
                if (!group->runs) { ImGui::TextDisabled("no runs yet"); continue; }
                ImGui::TextUnformatted(verdict(first,second,group->medianMs).c_str());
                ImGui::TextDisabled("%zu run%s, angle %+.0f deg",group->runs,group->runs==1 ? "" : "s",group->meanAngleDeg);
            }
            ImGui::TableNextColumn();
            if (row->balanced) ImGui::Text("%.2f ms",std::abs(row->positive.medianMs-row->negative.medianMs));
            else ImGui::TextDisabled("--");
            ImGui::TableNextColumn();
            if (row->balanced) {
                ImGui::TextUnformatted(verdict(first,second,row->balancedMs).c_str());
                if (!limited) ImGui::TextDisabled(placementCorrection_ ? "used in the ranking" : "ranking uses all runs");
            } else {
                ImGui::TextDisabled("needs runs in both placements");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Swap the positions of the two mice and record again.");
            }
            if (row->aligned.runs) ImGui::TextDisabled("+%zu run%s nearly parallel (not used)",row->aligned.runs,row->aligned.runs==1 ? "" : "s");
            ImGui::PopID(); ImGui::PopID();
        }
        ImGui::EndTable();
        if (FilterActive() && order.empty()) ImGui::TextDisabled("No placement pairs match the filter.");
    }
}

void App::RenderLibraryDelete() {
    if (deleteKind_.empty()) return;
    ImGui::OpenPopup("Delete from library?");
    if (ImGui::BeginPopupModal("Delete from library?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos((std::min)(Ui::Em(35), ImGui::GetIO().DisplaySize.x * 0.85f));
        ImGui::TextWrapped("Delete %s: %s?",deleteKind_.c_str(),deleteLabel_.c_str());
        if (deleteKind_=="mouse") ImGui::TextWrapped("This removes all setups, device links, and ranking results for this mouse.");
        else if (deleteKind_=="setup") ImGui::TextWrapped("This also removes its device links and related ranking results.");
        ImGui::TextUnformatted("Recording files and autosaves are kept.");
        ImGui::PopTextWrapPos();
        ImGui::BeginDisabled(libraryReadOnly_ || state_==AppState::Recording || latencyTask_.valid());
        if (ImGui::Button("Delete")) {
            if (deleteKind_=="mouse") mouseLibrary_.DeleteMouse(deleteId_);
            else if (deleteKind_=="setup") mouseLibrary_.DeleteSetup(deleteId_);
            else mouseLibrary_.DeleteComparison(deleteId_,deleteMethod_);
            for (auto* mouse : {&currentSession_.mouseA,&currentSession_.mouseB}) {
                if (!mouse->setupId.empty() && !mouseLibrary_.FindSetup(mouse->setupId)) {
                    mouse->setupId.clear(); mouse->mouseId.clear();
                }
            }
            autoRankPending_=false;
            LibraryChanged(); deleteKind_.clear(); ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled(); ImGui::SameLine();
        if (ImGui::Button("Cancel")) { deleteKind_.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

void App::RenderMouseLibrary() {
    BeginLibraryView();
    RenderLibraryDelete();
    Ui::PushHeading();
    ImGui::TextUnformatted(libraryPage_ == 0 ? "Mouse library" : "Relative latency ranking");
    ImGui::PopFont();
    if (!libraryMessage_.empty() && libraryMessage_!="Mouse library saved." && libraryMessage_!="Saving mouse library...")
        ImGui::TextWrapped("%s",libraryMessage_.c_str());
    if (librarySaveFailed_ && ImGui::Button("Retry saving")) librarySaveFailed_=false;
    if (libraryPage_ == 0) RenderProfiles();
    else RenderRankings();
    FinishLibraryView(mouseLibrary_);
}

void App::RenderProfiles() {
    ImGui::TextWrapped("Keep one profile per mouse. Add a setup for each connection. RLA detects the polling rate as you record.");
    ImGui::BeginDisabled(libraryReadOnly_);
    const auto* deviceA = deviceManager_->GetMouseADevice();
    const auto* deviceB = deviceManager_->GetMouseBDevice();
    if (deviceA || deviceB) {
        if (ImGui::CollapsingHeader("Link assigned mice", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (deviceA) RenderDeviceBinding("Reference A", deviceA);
            if (deviceB) RenderDeviceBinding("Test B", deviceB);
        }
    } else {
        if (ImGui::Button("Assign mice")) { showDevices_ = true; showLibrary_ = false; }
        Ui::ContinueRow(Ui::Em(18));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Assign a mouse to link it to a profile.");
    }
    if (ImGui::CollapsingHeader("Create or edit a mouse profile")) {
        auto edit=[&](auto action) {
            try { action(); LibraryChanged(); } catch (const std::exception& e) { libraryMessage_=e.what(); }
        };
        {
            const auto* selected=mouseLibrary_.FindMouse(editMouse_);
            ImGui::SetNextItemWidth((std::min)(Ui::Em(20), ImGui::GetContentRegionAvail().x * 0.62f));
            if (ImGui::BeginCombo("Mouse profile",selected ? selected->name.c_str() : "Select or create")) {
                for (const auto& mouse : mouseLibrary_.Mice()) {
                    ImGui::PushID(mouse.id.c_str());
                    if (ImGui::Selectable(mouse.name.c_str(),editMouse_==mouse.id)) { editMouse_=mouse.id; FillText(mouseName_,sizeof(mouseName_),mouse.name); }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth((std::min)(Ui::Em(20), ImGui::GetContentRegionAvail().x * 0.62f)); ImGui::InputText("Mouse name",mouseName_,sizeof(mouseName_));
            ImGui::BeginDisabled(mouseName_[0]=='\0');
            if (ImGui::Button("Add mouse")) edit([&] { editMouse_=mouseLibrary_.AddMouse(mouseName_); });
            Ui::NextButton("Rename mouse"); ImGui::BeginDisabled(!mouseLibrary_.FindMouse(editMouse_));
            if (ImGui::Button("Rename mouse")) edit([&] { mouseLibrary_.RenameMouse(editMouse_,mouseName_); });
            ImGui::EndDisabled(); ImGui::EndDisabled();
            const char* connections[]={"Wired","Wireless","Bluetooth","Other"};
            ImGui::SetNextItemWidth(130.0f * UiScale()); ImGui::Combo("Connection",&connectionIndex_,connections,4);
            ImGui::TextDisabled("Hz is detected from movement during recording.");
            ImGui::SetNextItemWidth((std::min)(Ui::Em(25), ImGui::GetContentRegionAvail().x * 0.7f)); ImGui::InputText("Setup notes",setupLabel_,sizeof(setupLabel_));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("For example: performance mode, firmware, or receiver placement.\nUse a separate setup label when you want to compare these settings.");
            ImGui::BeginDisabled(!mouseLibrary_.FindMouse(editMouse_));
            if (ImGui::Button("Add setup to selected mouse")) {
                edit([&] { editSetup_=mouseLibrary_.AddSetup(editMouse_,connections[connectionIndex_],0,setupLabel_); setupParent_=editMouse_; });
            }
            ImGui::EndDisabled();
            if (ImGui::TreeNode("Move an existing setup to another mouse")) {
            if (SetupCombo("Existing setup",editSetup_)) {
                if (const auto* setup=mouseLibrary_.FindSetup(editSetup_)) { setupParent_=setup->mouseId; FillText(setupLabel_,sizeof(setupLabel_),setup->label); }
            }
            const auto* parent=mouseLibrary_.FindMouse(setupParent_);
            ImGui::SetNextItemWidth((std::min)(Ui::Em(20), ImGui::GetContentRegionAvail().x * 0.62f));
            if (ImGui::BeginCombo("Link setup to mouse",parent ? parent->name.c_str() : "Select mouse")) {
                for (const auto& mouse : mouseLibrary_.Mice()) {
                    ImGui::PushID(mouse.id.c_str());
                    if (ImGui::Selectable(mouse.name.c_str(),setupParent_==mouse.id)) setupParent_=mouse.id;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::BeginDisabled(!mouseLibrary_.FindSetup(editSetup_) || !mouseLibrary_.FindMouse(setupParent_));
            if (ImGui::Button("Apply link and notes")) edit([&] { mouseLibrary_.LinkSetup(editSetup_,setupParent_,setupLabel_); });
            ImGui::EndDisabled();
            ImGui::TextWrapped("Use this to link wired and wireless setups to the same mouse name. Their results stay separate.");
            ImGui::TreePop();
            }
        }
    }
    ImGui::EndDisabled();
    ImGui::SeparatorText("Saved mice and setups");
    RenderLibraryFilterBar(mouseLibrary_);
    if (mouseLibrary_.Mice().empty()) ImGui::TextWrapped("No profiles yet. Assign a mouse or create a profile above.");
    else ImGui::TextDisabled("Select a connection to highlight its mouse in both tabs.");
    size_t shownMice = 0;
    const auto tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuterH;
    if (!mouseLibrary_.Mice().empty() && ImGui::BeginTable("Profiles", 4, tableFlags)) {
        ImGui::TableSetupColumn("Mouse / connection", ImGuiTableColumnFlags_WidthStretch, 1.25f);
        ImGui::TableSetupColumn("Rate", ImGuiTableColumnFlags_WidthFixed, Ui::Em(5));
        ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Manage", ImGuiTableColumnFlags_WidthFixed, Ui::ButtonWidth("Delete mouse"));
        ImGui::TableHeadersRow();
        for (const auto& mouse : mouseLibrary_.Mice()) {
            const bool mouseMatches = MatchesFilter(mouse.name, libraryView.filter);
            const auto matches = [&](const auto& setup) {
                return setup.mouseId == mouse.id && (mouseMatches || SetupMatches(mouseLibrary_, setup.id));
            };
            const auto& setups = mouseLibrary_.Setups();
            if (FilterActive() && !mouseMatches && std::none_of(setups.begin(), setups.end(), matches)) continue;
            ++shownMice;
            const bool lit = HighlightMouse(mouseLibrary_) == mouse.id;
            ImGui::PushID(mouse.id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (lit) ImGui::PushStyleColor(ImGuiCol_Text, HighlightText);
            const bool expanded = ImGui::TreeNodeEx("Setups", ImGuiTreeNodeFlags_DefaultOpen, "%s", mouse.name.c_str());
            if (lit) ImGui::PopStyleColor();
            WatchMouseHover(mouse.id);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", mouse.name.c_str());
            ImGui::TableSetColumnIndex(3);
            ImGui::BeginDisabled(libraryReadOnly_ || state_ == AppState::Recording);
            if (SmallDeleteButton("Delete mouse")) { deleteKind_ = "mouse"; deleteId_ = mouse.id; deleteLabel_ = mouse.name; }
            ImGui::EndDisabled();
            if (expanded) {
                for (const auto& setup : setups) {
                    if (!matches(setup)) continue;
                    ImGui::PushID(setup.id.c_str());
                    ImGui::TableNextRow();
                    PaintRow(mouseLibrary_, setup.id);
                    ImGui::TableNextColumn();
                    if (ImGui::Selectable(setup.connection.c_str())) TogglePin(mouseLibrary_, setup.id);
                    WatchHover(mouseLibrary_, setup.id);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", mouseLibrary_.Label(setup.id).c_str());
                    ImGui::TableNextColumn();
                    if (setup.pollingHz) ImGui::Text("%d Hz", setup.pollingHz);
                    else ImGui::TextDisabled("Unknown");
                    WatchHover(mouseLibrary_, setup.id);
                    ImGui::TableNextColumn();
                    Ui::FitText(setup.label);
                    WatchHover(mouseLibrary_, setup.id);
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(libraryReadOnly_ || state_ == AppState::Recording);
                    if (SmallDeleteButton("Delete setup")) {
                        deleteKind_ = "setup";
                        deleteId_ = setup.id;
                        deleteLabel_ = mouseLibrary_.Label(setup.id);
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (FilterActive() && !shownMice) ImGui::TextDisabled("No mice or setups match the filter.");
    ImGui::SeparatorText("After recording");
    ImGui::BeginDisabled(libraryReadOnly_);
    if (ImGui::Checkbox("Analyze and rank valid results automatically",&mouseLibrary_.autoRank)) LibraryChanged();
    ImGui::EndDisabled();
    ImGui::TextWrapped("RLA saves each completed recording automatically.");
}

void App::RenderRankings() {
    const bool hasRecording = !currentSession_.eventsA.empty() || !currentSession_.eventsB.empty();
    const bool hasResult = latencyFit_.valid || dataAgeFit_.valid;
    if (hasResult) RenderLatencyResults();
    if (reviewResult_ && hasRecording) ImGui::SetNextItemOpen(true);
    if (hasRecording && ImGui::CollapsingHeader("Check recording labels and save result")) {
        if (reviewResult_) ImGui::SetScrollHereY(0.0f);
        if (!hasResult && ImGui::Button("Go to analysis")) {
            showLibrary_ = false;
            showPlotWindow_ = true;
            plotMode_ = 0;
        }
        ImGui::BeginDisabled(libraryReadOnly_ || state_==AppState::Recording);
        auto a=currentSession_.mouseA.setupId,b=currentSession_.mouseB.setupId;
        if (SetupCombo("Recorded A",a,true)) { currentSession_.mouseA=mouseLibrary_.Identity(a,currentSession_.mouseA.devicePath); DetectSessionRates(); }
        if (SetupCombo("Recorded B",b,true)) { currentSession_.mouseB=mouseLibrary_.Identity(b,currentSession_.mouseB.devicePath); DetectSessionRates(); }
        ImGui::Text("Highest detected Hz: A %s | B %s", currentSession_.mouseA.pollingHz ? std::to_string(currentSession_.mouseA.pollingHz).c_str() : "unknown", currentSession_.mouseB.pollingHz ? std::to_string(currentSession_.mouseB.pollingHz).c_str() : "unknown");
        ImGui::TextWrapped("These labels apply only to this recording.");
        ImGui::BeginDisabled(!latencyFit_.valid && !dataAgeFit_.valid);
        if (Ui::Action("Save result to rankings")) SaveComparison();
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (!comparisonMessage_.empty()) ImGui::TextWrapped("%s",comparisonMessage_.c_str());
    }
    reviewResult_ = false;
    ImGui::Spacing();
    ImGui::SetNextItemWidth((std::min)(Ui::Em(14), ImGui::GetContentRegionAvail().x * 0.77f));
    if (ImGui::Combo("Result",&rankingView_,"Data age (arrival time)\0Pipeline (time-weighted)\0")) rankingDirty_=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Data age: when the movement reaches the PC, including the sampling delay of the polling interval.\nPipeline: the same without the sampling delay, about half an interval per mouse (1 ms at 500 Hz).");
    Ui::NextCheckbox("Correct for mouse placement");
    if (ImGui::Checkbox("Correct for mouse placement",&placementCorrection_)) rankingDirty_=true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("RLA estimates the placement shift from both angle signs for the same two setups.\nBest pairs opposite placements first. Single runs use half the measured shift.\nFastest and Latest show the original individual results.");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Runs per setup");
    auto runMode = [&](const char* label, RankingFilter::Mode mode, const char* help) {
        Ui::NextCheckbox(label);
        if (ImGui::RadioButton(label, rankingFilter_.mode == mode)) {
            rankingFilter_.mode = mode;
            rankingDirty_ = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", help);
    };
    runMode("All", RankingFilter::All, "Use all enabled runs.");
    runMode("Latest", RankingFilter::Latest, "Use the most recently saved results for each setup.");
    runMode("Best", RankingFilter::Best, placementCorrection_
        ? "Match the fastest runs from opposite placements against the same setup.\nBest 4 takes two from each side when possible. Extra slots use corrected latency."
        : "Use the lowest latencies for each setup. Ties favor newer results.");
    const bool limited = rankingFilter_.mode != RankingFilter::All;
    if (limited) {
        Ui::ContinueRow(Ui::Em(8));
        ImGui::SetNextItemWidth(Ui::Em(8));
        if (ImGui::InputInt("##Run count", &rankingFilter_.count)) {
            rankingFilter_.count = (std::max)(1, rankingFilter_.count);
            rankingDirty_ = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Maximum number of enabled runs per setup, across all comparison mice.");
    }
    RenderLibraryFilterBar(mouseLibrary_, true);
    const bool dataAgeView=rankingView_==0;
    const int rankingMethod=dataAgeView ? LatencyMethod::DataAge : LatencyMethod::PipelineRanking;
    if (rankingDirty_) {
        try { ranking_=mouseLibrary_.Ranking(rankingMethod,placementCorrection_,rankingFilter_); }
        catch (const std::exception& e) { ranking_.clear(); libraryMessage_=e.what(); }
        const auto& comparisons = mouseLibrary_.Comparisons();
        countedFor_.assign(comparisons.size(), 0);
        for (const auto& row : ranking_) for (size_t index : row.selectedIndices)
            countedFor_[index] |= comparisons[index].setupA == row.setupId ? 1 : 2;
        savedRuns_ = mouseLibrary_.ResultRows(dataAgeView);
        std::map<std::pair<std::string,std::string>,size_t> bestRuns;
        for (size_t i=0;i<savedRuns_.size();++i) {
            const auto& run=savedRuns_[i].run;
            if (!run.enabled) continue;
            const auto [entry,inserted]=bestRuns.emplace(std::make_pair(run.setupA,run.setupB),i);
            const auto& previous=savedRuns_[entry->second].run;
            if (!inserted && (run.spreadMs<previous.spreadMs || (run.spreadMs==previous.spreadMs && run.cycles>previous.cycles))) entry->second=i;
        }
        mostStable_.assign(savedRuns_.size(), false);
        for (const auto& entry : bestRuns) mostStable_[entry.second] = true;
        rankingDirty_=false;
    }
    ImGui::TextWrapped("Sorted by Typical. Negative values are faster than the reference. Select a setup to highlight its mouse.");
    std::map<int,const MouseRank*> references;
    for (const auto& row : ranking_) if (row.reference) references[row.group] = &row;
    if (references.size()>1) ImGui::TextWrapped("These tables have no shared comparison. Their places cannot be compared with each other.");
    if (references.empty()) ImGui::TextWrapped("No enabled comparisons. Analyze a recording with both mice and save the result here.");
    else if (limited && placementCorrection_) {
        size_t setups=0, corrected=0;
        for (const auto& row : ranking_) if (row.recordings) {
            ++setups;
            if (row.correctedPairs==row.pairs) ++corrected;
        }
        ImGui::TextWrapped("%s    %zu / %zu setups corrected.%s",
            rankingFilter_.mode==RankingFilter::Best ? "Best pairs opposite placements first." : "Latest keeps the original time order.",
            corrected, setups, corrected<setups ? "    * Includes uncorrected runs." : "");
    } else if (placementCorrection_) {
        size_t pairs=0,corrected=0;
        for (const auto& row : ranking_) { pairs+=row.pairs; corrected+=row.correctedPairs; }
        ImGui::TextDisabled("Pairs with both placements    %zu / %zu",corrected/2,pairs/2);
    }
    std::string openRankingKey;
    for (const auto& [group,reference] : references) {
        ImGui::PushID(group);
        ImGui::SeparatorText(("Difference from "+mouseLibrary_.Label(reference->setupId)).c_str());
        const bool narrow = ImGui::GetContentRegionAvail().x < Ui::Em(43);
        float tableHeight = 0;
        if (narrow) {
            const auto groupSize = std::count_if(ranking_.begin(), ranking_.end(), [group](const auto& row) { return row.group == group; });
            tableHeight = (std::min)(10.0f, groupSize + 1.0f) * (ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().CellPadding.y) +
                ImGui::GetStyle().ScrollbarSize + 2;
        }
        const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuterH;
        if (ImGui::BeginTable("Mouse ranking", 6, flags | (narrow ? ImGuiTableFlags_ScrollX : 0),
                ImVec2(0, tableHeight), narrow ? Ui::Em(43) : 0)) {
            ImGui::TableSetupColumn("Place",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Place",45.0f));
            ImGui::TableSetupColumn("Mouse setup",ImGuiTableColumnFlags_WidthStretch);
            for (const char* title : {"Typical ms","Fastest run ms","Latest run ms"})
                ImGui::TableSetupColumn(title,ImGuiTableColumnFlags_WidthFixed,ColumnWidth(title,105.0f,"Reference"));
            ImGui::TableSetupColumn("Runs",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Runs",55.0f));
            if (narrow) ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            size_t matchedRows=0;
            for (const auto& row : ranking_) {
                if (row.group!=group) continue;
                const bool matches=!FilterActive() || SetupMatches(mouseLibrary_,row.setupId);
                if (!matches && !(row.reference && libraryView.keepReference)) continue;
                if (matches) ++matchedRows;
                ImGui::PushID(row.setupId.c_str());
                ImGui::TableNextRow(); PaintRow(mouseLibrary_,row.setupId);
                ImGui::TableNextColumn(); ImGui::Text("%d",row.place); WatchHover(mouseLibrary_,row.setupId);
                ImGui::TableNextColumn();
                if (ImGui::Selectable(mouseLibrary_.Label(row.setupId).c_str(),false)) TogglePin(mouseLibrary_,row.setupId);
                WatchHover(mouseLibrary_,row.setupId);
                if (ImGui::IsItemHovered()) {
                    const auto mouse=MouseOf(mouseLibrary_,row.setupId);
                    std::string tip;
                    for (const auto& other : ranking_) {
                        if (other.group!=group || other.setupId==row.setupId || MouseOf(mouseLibrary_,other.setupId)!=mouse) continue;
                        tip+=std::format("{}: {:+.3f} ms Typical vs this setup\n",mouseLibrary_.Label(other.setupId),other.relativeMs-row.relativeMs);
                    }
                    if (tip.empty()) tip="Only setup of this mouse in this table.\n";
                    if (!mouse.empty()) tip+=libraryView.pinnedMouse==mouse ? "\nClick to unpin this mouse." : "\nClick to pin the highlight for this mouse.";
                    ImGui::SetTooltip("%s\n%s",mouseLibrary_.Label(row.setupId).c_str(),tip.c_str());
                }
                ImGui::TableNextColumn();
                const double typical=row.relativeMs-reference->relativeMs;
                if (typical<-0.005) ImGui::TextColored(ImVec4(0.45f,0.85f,0.45f,1.0f),"%+.3f",typical);
                else if (typical>0.005) ImGui::TextColored(ImVec4(1.0f,0.55f,0.4f,1.0f),"%+.3f",typical);
                else ImGui::Text("%+.3f",typical);
                WatchHover(mouseLibrary_,row.setupId);
                const bool isReference=row.setupId==reference->setupId;
                const auto& direct = row.direct;
                auto resultCell=[&](const char* id,double value,const std::string& key) {
                    ImGui::TableNextColumn();
                    if (isReference) { ImGui::TextDisabled("Reference"); WatchHover(mouseLibrary_,row.setupId); return; }
                    if (!direct.recordings) {
                        ImGui::TextDisabled("--");
                        WatchHover(mouseLibrary_,row.setupId);
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("No selected run against this reference. Typical uses linked comparisons.");
                        return;
                    }
                    ImGui::PushID(id); ImGui::BeginDisabled(state_==AppState::Recording);
                    if (ImGui::Selectable(std::format("{:+.3f}",value).c_str(),false)) openRankingKey=key;
                    WatchHover(mouseLibrary_,row.setupId);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to open this recording.");
                    ImGui::EndDisabled(); ImGui::PopID();
                };
                resultCell("fastest",direct.fastestMs,direct.fastestKey);
                resultCell("latest",direct.latestMs,direct.latestKey);
                ImGui::TableNextColumn();
                if (limited && isReference) ImGui::TextDisabled("--");
                else if (limited && placementCorrection_ && row.correctedPairs<row.pairs)
                    ImGui::TextColored(Ui::MouseB,"%zu *",row.recordings);
                else ImGui::Text("%zu",row.recordings);
                WatchHover(mouseLibrary_,row.setupId);
                if (ImGui::IsItemHovered()) {
                    if (limited && isReference) ImGui::SetTooltip("The reference defines zero. Each other setup has its own run limit.");
                    else ImGui::SetTooltip("Selected runs: %zu. Direct runs against this table's reference: %zu.\nMouse pairs: %zu, placement-corrected: %zu.%s",
                        row.recordings,direct.recordings,row.pairs,row.correctedPairs,
                        limited && placementCorrection_ && row.correctedPairs<row.pairs
                            ? "\nCheck Mouse placement. Record the same pair with the mice on opposite sides." : "");
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
            if (FilterActive() && matchedRows==0) ImGui::TextDisabled("No setups match the filter in this table.");
        }
        ImGui::PopID();
    }
    if (!openRankingKey.empty()) OpenRankedRun(openRankingKey);
    if (ImGui::TreeNode("How rankings work")) {
        if (limited) ImGui::TextWrapped("The reference stays fixed. For indirect runs, RLA uses the other setup's Typical from All runs.");
        if (limited && placementCorrection_) ImGui::TextWrapped("For each pair, RLA uses all enabled runs to estimate the difference between placements. It shifts each side halfway toward the other. Best uses only correctable runs when available. It takes opposite placements in pairs, then fills remaining slots by corrected latency. Latest selects by time.");
        ImGui::TextWrapped("Typical uses the median for each mouse pair and combines linked comparisons. A single fast run can differ from Typical. Fastest means the lowest measured difference, not the most repeatable result. Separate tables are needed only when no comparison connects their mice. Data age and Pipeline are ranked separately; select one under Result. Recordings saved before Data age existed use a calculated Data age: Pipeline + (T_B - T_A)/2.");
        ImGui::TreePop();
    }
    RenderPlacement(dataAgeView);
    if (!savedRuns_.empty() && ImGui::CollapsingHeader("Saved runs",ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextWrapped("%s",dataAgeView ?
            "All accepted runs are retained. Showing Data age results; calc. means calculated from the Pipeline result. Most stable marks the smallest spread against the same reference; ties favor more cycles." :
            "All accepted runs are retained. Showing Pipeline results. Most stable marks the smallest spread against the same reference; ties favor more cycles. A recording counts once in rankings, with the All result preferred.");
        const auto& rows = savedRuns_;
        std::string openKey;
        const auto flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
            ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuterH;
        const float height = ImGui::GetFrameHeightWithSpacing() * (std::min)(13.0f, 2.0f + rows.size());
        if (limited) ImGui::TextWrapped("Counts for shows which setup uses the run in this ranking. The Use box enables a run for selection.");
        if (ImGui::BeginTable(limited ? "Limited comparison history" : "Comparison history", limited ? 11 : 10, flags, ImVec2(0, height),
                (std::max)(Ui::Em(limited ? 78 : 72), ImGui::GetContentRegionAvail().x))) {
            ImGui::TableSetupColumn("Use",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Use",35.0f));
            if (limited) ImGui::TableSetupColumn("Counts for",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Counts for",75.0f));
            ImGui::TableSetupColumn("Reference A",ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Test B",ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Method",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Method",85.0f,"Data age calc."));
            ImGui::TableSetupColumn("B-A ms",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("B-A ms",70.0f,"+00.000"));
            ImGui::TableSetupColumn("Spread ms",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Spread ms",75.0f));
            ImGui::TableSetupColumn("Cycles",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Cycles",55.0f));
            ImGui::TableSetupColumn("Angle deg",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Angle deg",75.0f));
            ImGui::TableSetupColumn("Run",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Run",85.0f,"Most stable"));
            ImGui::TableSetupColumn("Remove",ImGuiTableColumnFlags_WidthFixed,ColumnWidth("Remove",70.0f,"Delete"));
            ImGui::TableSetupScrollFreeze(0,1); ImGui::TableHeadersRow();
            size_t shownRuns=0;
            for (size_t i=0;i<rows.size();++i) {
                const auto& [run,index,calculated]=rows[i];
                if (FilterActive() && !SetupMatches(mouseLibrary_,run.setupA) && !SetupMatches(mouseLibrary_,run.setupB)) continue;
                ++shownRuns;
                const bool best = mostStable_[i];
                ImGui::PushID(static_cast<int>(i)); ImGui::TableNextRow(); PaintRow(mouseLibrary_,run.setupA,run.setupB); ImGui::TableNextColumn();
                bool enabled=run.enabled; ImGui::BeginDisabled(libraryReadOnly_);
                if (ImGui::Checkbox("##Use run",&enabled)) { mouseLibrary_.SetEnabled(index,enabled); LibraryChanged(); }
                if (calculated && ImGui::IsItemHovered()) ImGui::SetTooltip("Uses the Pipeline result of this recording, so this also changes the Pipeline ranking.");
                ImGui::EndDisabled();
                if (limited) {
                    ImGui::TableNextColumn();
                    constexpr const char* labels[] = {"--", "A", "B", "A + B"};
                    ImGui::TextUnformatted(labels[countedFor_[index]]);
                }
                auto setupCell=[&](const std::string& setupId,const char* idSuffix) {
                    ImGui::TableNextColumn();
                    const auto mouse=MouseOf(mouseLibrary_,setupId);
                    const bool lit=!mouse.empty() && mouse==HighlightMouse(mouseLibrary_);
                    if (lit) ImGui::PushStyleColor(ImGuiCol_Text,HighlightText);
                    if (ImGui::Selectable(std::format("{}{}",mouseLibrary_.Label(setupId),idSuffix).c_str(),false)) TogglePin(mouseLibrary_,setupId);
                    if (lit) ImGui::PopStyleColor();
                    WatchHover(mouseLibrary_,setupId);
                    if (ImGui::IsItemHovered() && !mouse.empty()) ImGui::SetTooltip("%s\nAll setups of this mouse are highlighted.\n%s",mouseLibrary_.Label(setupId).c_str(),
                        libraryView.pinnedMouse==mouse ? "Click to unpin this mouse." : "Click to pin the highlight for this mouse.");
                };
                setupCell(run.setupA,"##A");
                setupCell(run.setupB,"##B");
                ImGui::TableNextColumn(); ImGui::TextUnformatted(calculated ? "Data age calc." : run.method==LatencyMethod::DataAge ? "Data age" : run.method==4 ? "All" : run.method==2 ? "Min + half" : run.method==1 ? "Half-height" : run.method==0 ? "Minima" : "Maxima");
                if (calculated && ImGui::IsItemHovered()) ImGui::SetTooltip("Calculated: Pipeline result + (T_B - T_A)/2 from the detected Hz.\nOpen and analyze the run to measure it.");
                ImGui::TableNextColumn(); ImGui::Text("%+.3f",run.differenceMs);
                ImGui::TableNextColumn(); ImGui::Text("%.3f",run.spreadMs);
                ImGui::TableNextColumn(); ImGui::Text("%zu",run.cycles);
                ImGui::TableNextColumn();
                if (std::isfinite(run.angleDeg)) ImGui::Text("%+.1f",run.angleDeg); else ImGui::TextDisabled("--");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mouse angle, B onto A. The sign shows the placement of the mice.");
                ImGui::TableNextColumn(); ImGui::BeginDisabled(state_==AppState::Recording);
                if (ImGui::SmallButton(best ? "Most stable" : "Open")) openKey=run.recordingKey;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s",run.savedAt.c_str());
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                if (calculated) ImGui::TextDisabled("--");
                else {
                    ImGui::BeginDisabled(libraryReadOnly_ || state_==AppState::Recording);
                    if (SmallDeleteButton("Delete")) {
                        deleteKind_="result"; deleteId_=run.recordingKey; deleteMethod_=run.method;
                        deleteLabel_=mouseLibrary_.Label(run.setupA)+" vs "+mouseLibrary_.Label(run.setupB)+" ("+run.savedAt+")";
                    }
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
            if (FilterActive()) ImGui::TextDisabled("%zu of %zu runs match the filter.",shownRuns,rows.size());
        }
        if (!openKey.empty()) OpenRankedRun(openKey);
    }
}
}
