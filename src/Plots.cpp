#include "App.h"
#include "Ui.h"

#include <imgui.h>
#include <implot.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace RLA {
namespace {
float UiScale() { return ImGui::GetFontSize() / 13.0f; }

// Use exactly the selected width. For even widths the extra point precedes the center.
void SmoothSamples(std::vector<double>& values, size_t width) {
    if (width <= 1 || values.empty()) return;
    std::vector<double> result(values.size());
    size_t first = 0, last = 0;
    double sum = 0;
    for (size_t i = 0; i < values.size(); ++i) {
        while (first + width / 2 < i) sum -= values[first++];
        const size_t end = (std::min)(values.size(), i + width - width / 2);
        while (last < end) sum += values[last++];
        result[i] = sum / (last - first);
    }
    values.swap(result);
}
} // namespace

void App::RenderLatencyResults() {
    const float available = ImGui::GetContentRegionAvail().x;
    const bool paired = available >= Ui::Em(28);
    const float width = paired ? std::floor((available - ImGui::GetStyle().ItemSpacing.x) * 0.5f) : available;
    auto card = [&](const char* title, const LatencyFit& fit) {
        ImGui::BeginChild(title, ImVec2(width, 0), ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY);
        const bool compact = width < Ui::Em(22);
        ImGui::TextUnformatted(compact ? (&fit == &dataAgeFit_ ? "Data age" : "Pipeline") : title);
        if (!fit.valid) {
            ImGui::TextWrapped("No result. %s", fit.message.c_str());
        } else {
            const auto stats = compact ? std::format("{:.3f} ms spread / {} cycles", fit.spreadMs, fit.matchedCycles)
                                       : std::format("{:.3f} ms spread   /   {} cycles", fit.spreadMs, fit.matchedCycles);
            const float size = ImGui::CalcTextSize(stats.c_str()).x;
            Ui::ContinueRow(size);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, ImGui::GetContentRegionAvail().x - size));
            ImGui::TextDisabled("%s", stats.c_str());
            const bool tied = std::abs(fit.differenceMs) < 0.0005;
            const bool b = fit.differenceMs < 0;
            const auto color = tied ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : b ? Ui::MouseB : Ui::MouseA;
            Ui::PushHeading();
            const float heading = ImGui::GetFontSize();
            ImGui::TextColored(color, "%+.3f ms", tied ? 0.0 : fit.differenceMs);
            ImGui::PopFont();
            const auto winner = tied ? std::string("Rounded to zero") : GetRecordingMouseName(b) + " is faster";
            Ui::ContinueRow((std::min)(Ui::Em(8), ImGui::CalcTextSize(winner.c_str()).x));
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (heading - ImGui::GetFontSize()) * 0.5f);
            if (!tied && ImGui::CalcTextSize(winner.c_str()).x > ImGui::GetContentRegionAvail().x)
                ImGui::TextUnformatted(b ? "B is faster" : "A is faster");
            else Ui::FitText(winner);
        }
        ImGui::EndChild();
        if (fit.valid && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\n%s\nB minus A. Negative means B is faster. Positive means A is faster.\nSpread measures variation between matches.", title, GetLatencySummary(fit).c_str());
    };
    card("Data age (arrival time)", dataAgeFit_);
    if (paired) ImGui::SameLine();
    card("Pipeline (time-weighted)", latencyFit_);
}

void App::RenderLatencyControls() {
    if (state_ == AppState::Recording) return;
    const bool anyValid = latencyFit_.valid || dataAgeFit_.valid;
    const bool missing = currentSession_.eventsA.empty() || currentSession_.eventsB.empty();
    if (anyValid) RenderLatencyResults();
    ImGui::BeginDisabled(latencyTask_.valid() || missing);
    if (anyValid ? ImGui::Button("Analyze again") : Ui::Action("Analyze latency")) {
        ApplyAutoScaleB();
        StartLatencyAnalysis();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Compare matching movement. Raw reports keep their own scale.");
    if (latencyTask_.valid() || missing) {
        const char* message = missing ? "Record both mice to compare latency." : "Analyzing movement...";
        Ui::ContinueRow(ImGui::CalcTextSize(message).x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", message);
        return;
    }
    if (!anyValid) {
        // Before the first analysis both messages are empty.
        if (latencyFit_.message==dataAgeFit_.message) { if (!latencyFit_.message.empty()) ImGui::TextWrapped("%s", latencyFit_.message.c_str()); }
        else {
            if (!latencyFit_.message.empty()) ImGui::TextWrapped("Pipeline (time-weighted): %s", latencyFit_.message.c_str());
            if (!dataAgeFit_.message.empty()) ImGui::TextWrapped("Data age (arrival time): %s", dataAgeFit_.message.c_str());
        }
        return;
    }
    Ui::NextButton("Review / save result");
    ImGui::BeginDisabled(deviceManager_ && deviceManager_->IsAssigning());
    if (Ui::Action("Review / save result")) { showLibrary_ = true; libraryPage_ = 1; reviewResult_ = true; }
    ImGui::EndDisabled();
    Ui::NextButton("Latency details");
    if (ImGui::Button("Latency details")) ImGui::OpenPopup("Details");
    const auto& shown = MatchFit();
    const float popupWidth = (std::min)(Ui::Em(43), ImGui::GetIO().DisplaySize.x * 0.92f);
    ImGui::SetNextWindowSize(ImVec2(popupWidth, 0));
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(popupWidth, ImGui::GetIO().DisplaySize.y * 0.86f));
    if (ImGui::BeginPopup("Details")) {
        ImGui::TextWrapped("%s", shown.message.c_str());
        ImGui::TextWrapped("Data age keeps counts at their arrival time: when the movement reaches the PC. Pipeline spreads each report over the time since the previous report, so it leaves out the sampling age of about half an interval per mouse. Matches below are from %s.",
            &shown==&dataAgeFit_ ? "Data age" : "Pipeline");
        ImGui::TextWrapped("Spread describes variation between points. Select a row to view that match.");
        if (ImGui::BeginTable("Matched features", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_BordersOuterH, ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 7.5f))) {
            for (const char* label : {"Feature", "A (ms)", "B (ms)", "B-A (ms)", "Shape match"}) ImGui::TableSetupColumn(label);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(shown.matches.size()));
            while (clipper.Step()) for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& match = shown.matches[i];
                ImGui::PushID(i); ImGui::TableNextRow(); ImGui::TableNextColumn();
                const char* name = match.feature == LatencyFeature::Minimum ? "Minimum" :
                    match.feature == LatencyFeature::Maximum ? "Maximum" :
                    match.feature == LatencyFeature::Rising ? "Rising 50%" : "Falling 50%";
                if (ImGui::Selectable(name, selectedLatencyMatch_ == i, ImGuiSelectableFlags_SpanAllColumns)) {
                    selectedLatencyMatch_ = i; focusLatencyMatch_ = true;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::TableNextColumn(); ImGui::Text("%.3f", match.timeA);
                ImGui::TableNextColumn(); ImGui::Text("%.3f", match.timeB);
                ImGui::TableNextColumn(); ImGui::Text("%+.3f", match.differenceMs);
                ImGui::TableNextColumn(); ImGui::Text("%.1f%%", match.quality * 100);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndPopup();
    }
    if (orientationFit_.valid) {
        const auto angle = std::format("Mouse angle  {:+.1f} deg", orientationFit_.angleDeg);
        Ui::ContinueRow(ImGui::CalcTextSize(angle.c_str()).x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", angle.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rotation of B onto A. Agreement %.2f.\nSee Rankings > Mouse placement.", orientationFit_.coherence);
        const auto note=mouseLibrary_.Placement(currentSession_.mouseA.setupId,currentSession_.mouseB.setupId,
            orientationFit_.angleDeg,orientationKey_);
        if (note.opposite) {
            ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(1.0f,0.6f,0.3f,1));
            ImGui::TextWrapped("Placement differs from %zu earlier run%s of this pair (angle %+.1f deg there, %zu with the same placement). "
                "A different placement can shift results by up to about 1 ms. Compare runs with the same placement or see Corrected result under Rankings > Mouse placement.",
                note.opposite,note.opposite==1 ? "" : "s",note.oppositeAngleDeg,note.same);
            ImGui::PopStyleColor();
        }
    } else if (!orientationFit_.message.empty()) ImGui::TextWrapped("Mouse angle: %s",orientationFit_.message.c_str());
    if (!comparisonMessage_.empty()) ImGui::TextWrapped("%s", comparisonMessage_.c_str());
}

void App::RenderMatchControls() {
    if (!MatchFit().valid) return;
    if (latencyFit_.valid && dataAgeFit_.valid) {
        Ui::ContinueRow(Ui::Em(7));
        ImGui::SetNextItemWidth(Ui::Em(7));
        if (ImGui::Combo("##Matches", &matchView_, "Data age\0Pipeline\0")) {
            SelectClosestMatch();
            focusLatencyMatch_ = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Choose the matches to inspect.");
    }
    const auto& shown = MatchFit();
    if (!shown.matches.empty()) {
        const auto count = std::format("{} / {}", selectedLatencyMatch_ + 1, shown.matches.size());
        Ui::ContinueRow(Ui::ButtonWidth("Previous") + Ui::ButtonWidth("Next") +
            ImGui::CalcTextSize(count.c_str()).x + ImGui::GetStyle().ItemSpacing.x * 2);
        if (ImGui::Button("Previous")) {
            selectedLatencyMatch_ = (selectedLatencyMatch_ <= 0 ? static_cast<int>(shown.matches.size()) : selectedLatencyMatch_) - 1;
            focusLatencyMatch_ = true;
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(count.c_str());
        ImGui::SameLine();
        if (ImGui::Button("Next")) {
            selectedLatencyMatch_ = (selectedLatencyMatch_ + 1) % static_cast<int>(shown.matches.size());
            focusLatencyMatch_ = true;
        }
        Ui::NextButton("Zoom to match");
        if (ImGui::Button("Zoom to match")) {
            if (selectedLatencyMatch_ < 0) selectedLatencyMatch_ = 0;
            focusLatencyMatch_ = true;
        }
    }
    Ui::NextCheckbox("Highlight");
    ImGui::Checkbox("Highlight", &highlightLatencyMatch_);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Highlight the selected match and show its timestamps.");
    Ui::NextCheckbox("All matches");
    ImGui::Checkbox("All matches", &showAllLatencyMarkers_);
}

void App::ApplyAutoScaleB() {
    // A counts/ms scale is not a counts/report scale at different polling rates.
    // Leave the user's raw view and any manual multiplier alone during analysis.
    if (movementView_ == MovementView::Reports) return;
    const auto fit = Analyzer::FitScaleB(currentSession_);
    autoScaleMessage_ = fit.message;
    if (!fit.valid) return;
    yScaleB_ = static_cast<float>(fit.scale);
    enableYScaleB_ = true;
    autoScaleMessage_ = std::format("Auto: x{:.3f}. Used {} of {} sections ({:.0f} ms each).",
        fit.scale, fit.matchedWindows, fit.testedWindows, fit.windowMs);
}

void App::RenderScaleControls() {
    if (ImGui::Checkbox("Scale B", &enableYScaleB_)) autoScaleMessage_.clear();
    if (enableYScaleB_) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f * UiScale());
        if (ImGui::SliderFloat("##YScaleB", &yScaleB_, 0.01f, 100.0f, "x%.3f", ImGuiSliderFlags_Logarithmic))
            autoScaleMessage_.clear();
        Ui::ContinueRow(75.0f * UiScale());
        ImGui::SetNextItemWidth(75.0f * UiScale());
        if (ImGui::InputFloat("##YScaleBInput", &yScaleB_, 0.0f, 0.0f, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
            yScaleB_ = std::isfinite(yScaleB_) ? std::clamp(yScaleB_, 0.01f, 100.0f) : 1.0f;
            autoScaleMessage_.clear();
        }
    }
    if (movementView_ == MovementView::Reports) return;
    Ui::NextButton("Auto Scale B");
    ImGui::BeginDisabled(state_ == AppState::Recording || currentSession_.eventsA.empty() || currentSession_.eventsB.empty());
    if (ImGui::Button("Auto Scale B")) ApplyAutoScaleB();
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Stop recording, then fit B's movement magnitude to A. Direction and shape select matching sections.\n"
            "Rejects idle, conflicting and weak matches. Needs at least three matching sections.\n"
            "Only the height of B changes. Timing and saved counts stay unchanged.");
    }
    if (!autoScaleMessage_.empty()) ImGui::TextWrapped("%s", autoScaleMessage_.c_str());
}

void App::RenderTimingPanel() {
    Ui::ContinueRow(Ui::Em(9));
    ImGui::SetNextItemWidth(Ui::Em(9));
    const char* graphs[] = { "Both graphs", "Intervals only", "Hz only" };
    if (ImGui::Combo("##TimingGraph", &timingGraph_, graphs, 3)) timingFitPending_ = true;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Show one graph at full height, or drag the divider between both graphs to resize them.");
    Ui::NextCheckbox("Settings");
    ImGui::Checkbox("Settings", &showTimingSettings_);
    Ui::NextCheckbox("Summary");
    ImGui::Checkbox("Summary", &showTimingSummary_);
    Ui::NextCheckbox("Raw points");
    ImGui::Checkbox("Raw points", &showTimingRaw_);
    Ui::NextCheckbox("Follow recording");
    ImGui::Checkbox("Follow recording", &followTiming_);
    Ui::NextButton("Reset timing view");
    if (ImGui::Button("Reset timing view")) timingFitPending_ = true;
    if (showTimingSettings_) {
        ImGui::SetNextItemWidth(180.0f * UiScale());
        if (ImGui::SliderFloat("Rate window", &rateWindowMs_, 10.0f, 500.0f, "%.0f ms")) timingDirty_ = true;
        Ui::NextCheckbox("Show 1000 / interval Hz");
        ImGui::Checkbox("Show 1000 / interval Hz", &showInstantHz_);
        ImGui::SetNextItemWidth(180.0f * UiScale());
        ImGui::SliderFloat("Point opacity", &timingRawOpacity_, 0.05f, 1.0f, "%.2f");
        ImGui::SetNextItemWidth(120.0f * UiScale());
        if (ImGui::SliderFloat("Long gap", &timingGapMs_, 2.0f, 1000.0f, "> %.0f ms", ImGuiSliderFlags_Logarithmic)) {
            timingDirty_ = true;
            timingFitPending_ = true;
        }
        Ui::NextCheckbox("Show long gaps");
        if (ImGui::Checkbox("Show long gaps", &showTimingGaps_)) timingFitPending_ = true;
        ImGui::TextWrapped("Recorded movement events only. Long gaps break the mean curve; the event rate still includes idle time.");
    }

    const double now = ImGui::GetTime();
    if (timingDirty_ || (state_ == AppState::Recording && now - lastTimingUpdate_ >= 0.1)) {
        int64_t end = currentSession_.endTimestamp;
        if (state_ == AppState::Recording) {
            LARGE_INTEGER counter;
            QueryPerformanceCounter(&counter);
            end = counter.QuadPart;
        }
        const double endMs = currentSession_.qpcFrequency > 0 ?
            (end - currentSession_.startTimestamp) * 1000.0 / currentSession_.qpcFrequency : 0;
        timingEndMs_ = (std::max)(1.0, endMs);
        timingA_ = Analyzer::BuildEventTiming(currentSession_.eventsA, currentSession_.startTimestamp,
            currentSession_.qpcFrequency, endMs, rateWindowMs_, timingGapMs_);
        timingB_ = Analyzer::BuildEventTiming(currentSession_.eventsB, currentSession_.startTimestamp,
            currentSession_.qpcFrequency, endMs, rateWindowMs_, timingGapMs_);
        timingDirty_ = false;
        lastTimingUpdate_ = now;
    }
    if (showTimingSummary_) {
        if (ImGui::BeginTable("Timing summary", 7, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg)) {
            for (const char* label : { "Mouse", "Events", "Median ms", "P95 ms", "Max gap ms", "Long gaps", "Intervals <= 0" })
                ImGui::TableSetupColumn(label);
            ImGui::TableHeadersRow();
            auto row = [](const char* label, size_t count, const EventTiming& data) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(label);
                ImGui::TableNextColumn(); ImGui::Text("%zu", count);
                for (double value : { data.medianMs, data.p95Ms, data.maxMs }) {
                    ImGui::TableNextColumn();
                    if (value > 0) ImGui::Text("%.3f", value); else ImGui::TextUnformatted("--");
                }
                ImGui::TableNextColumn(); ImGui::Text("%zu", data.longGapCount);
                ImGui::TableNextColumn(); ImGui::Text("%zu", data.nonPositiveIntervals);
            };
            row(GetRecordingMouseName(false).c_str(), currentSession_.eventsA.size(), timingA_);
            row(GetRecordingMouseName(true).c_str(), currentSession_.eventsB.size(), timingB_);
            ImGui::EndTable();
        }
        ImGui::TextWrapped("Statistics include long gaps. RLA measures arrival times in the application.");
        const auto& capture = currentSession_.capture;
        if (capture.available) {
            ImGui::TextWrapped("Buffered capture totals since app start: %llu mouse reports, %llu read in groups, largest batch %llu. Queue drops: %llu. Capture errors: %llu (last code %u).",
                capture.packets, capture.groupedPackets, capture.maxBatch, capture.droppedEvents, capture.readErrors, capture.lastError);
            ImGui::TextWrapped("Reports in one batch share a read timestamp. Their individual arrival intervals are unknown; the window rate still counts each movement event.");
            ImGui::TextWrapped("Raw capture (ordinary mouse messages disabled): %s", capture.legacySuppressed ? "On" : "Off");
        }
    }
    if (currentSession_.eventsA.empty() && currentSession_.eventsB.empty()) {
        ImGui::TextUnformatted("Record movement or load a session to see event timing.");
        return;
    }
    const float height = (std::max)(Ui::Em(timingGraph_ == 0 ? 14.5f : 9.0f), ImGui::GetContentRegionAvail().y);
    const bool compact = height < Ui::Em(timingGraph_ == 0 ? 27.0f : 14.0f) || ImGui::GetContentRegionAvail().x < Ui::Em(36);
    const auto nameA = compact ? "A" : GetRecordingMouseName(false);
    const auto nameB = compact ? "B" : GetRecordingMouseName(true);
    const auto flags = compact ? ImPlotFlags_NoTitle : ImPlotFlags_None;
    const ImPlotAxisFlags axisFlags = state_ == AppState::Recording && followTiming_ ? ImPlotAxisFlags_AutoFit : ImPlotAxisFlags_None;
    auto setupAxes = [&](const char* yLabel, bool upper) {
        const bool sharedAxis = compact && timingGraph_ == 0 && upper;
        ImPlot::SetupAxes(sharedAxis ? nullptr : "Time (ms)", yLabel,
            sharedAxis ? ImPlotAxisFlags_NoTickLabels : ImPlotAxisFlags_None, axisFlags);
        if (compact) ImPlot::SetupLegend(ImPlotLocation_North, ImPlotLegendFlags_Horizontal | ImPlotLegendFlags_Outside);
        if (timingFitPending_ || (state_ == AppState::Recording && followTiming_))
            ImPlot::SetupAxisLimits(ImAxis_X1, -timingEndMs_ * 0.03, timingEndMs_ * (compact ? 1.06 : 1.03), ImPlotCond_Always);
    };
    if (ImPlot::BeginSubplots("Event timing", timingGraph_ == 0 ? 2 : 1, 1, ImVec2(-1, height),
        ImPlotSubplotFlags_LinkCols | ImPlotSubplotFlags_NoTitle)) {
        const ImVec4 colorA = Ui::MouseA, colorB = Ui::MouseB;
        const ImVec4 meanA(0.55f, 0.85f, 1.0f, 1.0f), meanB(1.0f, 0.85f, 0.45f, 1.0f);
        auto scatter = [&](const char* label, const EventTiming& data, const std::vector<double>& values, ImVec4 color) {
            if (!showTimingRaw_ || data.timesMs.empty()) return;
            color.w = timingRawOpacity_;
            ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, 1.5f, color, 0.0f, color);
            ImPlot::PlotScatter(label, data.timesMs.data(), values.data(), static_cast<int>(data.timesMs.size()));
        };
        if (timingGraph_ != 2) {
            if (timingFitPending_) ImPlot::SetNextAxisToFit(ImAxis_Y1);
            if (ImPlot::BeginPlot("Time between events", ImVec2(-1, 0), flags)) {
                setupAxes("Interval (ms)", true);
                // Draw both point clouds first so neither can cover the mean curves.
                scatter((nameA+" - raw###mouse-A-raw").c_str(), timingA_, showTimingGaps_ ? timingA_.intervalsMs : timingA_.shortIntervalsMs, colorA);
                scatter((nameB+" - raw###mouse-B-raw").c_str(), timingB_, showTimingGaps_ ? timingB_.intervalsMs : timingB_.shortIntervalsMs, colorB);
                auto plot = [&](const char* meanLabel, const EventTiming& data, ImVec4 color) {
                    if (data.timesMs.empty()) return;
                    ImPlot::SetNextLineStyle(color, 3.0f);
                    ImPlot::PlotLine(meanLabel, data.timesMs.data(), data.meanIntervalsMs.data(), static_cast<int>(data.timesMs.size()));
                };
                plot((nameA+" - mean###mouse-A-mean").c_str(), timingA_, meanA);
                plot((nameB+" - mean###mouse-B-mean").c_str(), timingB_, meanB);
                ImPlot::EndPlot();
            }
        }
        if (timingGraph_ != 1) {
            if (timingFitPending_) ImPlot::SetNextAxisToFit(ImAxis_Y1);
            if (ImPlot::BeginPlot("Movement event rate", ImVec2(-1, 0), flags)) {
                setupAxes("Rate (Hz)", false);
                if (showInstantHz_) {
                    scatter((nameA+" - interval Hz###mouse-A-interval Hz").c_str(), timingA_, timingA_.instantHz, colorA);
                    scatter((nameB+" - interval Hz###mouse-B-interval Hz").c_str(), timingB_, timingB_.instantHz, colorB);
                }
                auto plot = [&](const char* label, const EventTiming& data, ImVec4 color) {
                    if (!data.rateTimesMs.empty()) {
                        ImPlot::SetNextLineStyle(color, 3.0f);
                        ImPlot::PlotLine(label, data.rateTimesMs.data(), data.ratesHz.data(), static_cast<int>(data.rateTimesMs.size()));
                    }
                };
                plot((nameA+" - window rate###mouse-A-window rate").c_str(), timingA_, meanA);
                plot((nameB+" - window rate###mouse-B-window rate").c_str(), timingB_, meanB);
                ImPlot::EndPlot();
            }
        }
        ImPlot::EndSubplots();
        timingFitPending_ = false;
    }
}

void App::SetMovementView(MovementView view) {
    const bool resetScale = movementView_ == MovementView::Reports || view == MovementView::Reports;
    movementView_ = view;
    enableSmoothing_ = false;
    enableGapInterpolation_ = view != MovementView::Reports;
    if (resetScale) {
        enableYScaleB_ = false;
        yScaleB_ = 1.0f;
        autoScaleMessage_.clear();
        if (view != MovementView::Reports && MatchFit().valid) ApplyAutoScaleB();
    }
    fitMovementHeight_ = true;
}

const char* App::MovementUnits() const {
    switch (movementView_) {
    case MovementView::Smooth: return "Counts / ms";
    case MovementView::Bins: return "Counts / bin";
    default: return "Counts / event";
    }
}

void App::RenderDisplayControls() {
    RenderScaleControls();
    if (movementView_ == MovementView::Smooth) {
        ImGui::TextWrapped("Centered motion in counts/ms, using %s timing. Select Raw reports to see individual events.",
            MatchFit().valid && MatchFit().binning == LatencyBinning::TimeWeighted ? "Pipeline" : "Data age");
    } else {
        ImGui::Checkbox("Smoothing", &enableSmoothing_);
        if (enableSmoothing_) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100.0f * UiScale());
            const char* modes[] = { "Samples", "Time (ms)" };
            ImGui::Combo("##SmoothMode", &smoothingMode_, modes, 2);
            Ui::ContinueRow(80.0f * UiScale());
            ImGui::SetNextItemWidth(80.0f * UiScale());
            if (smoothingMode_ == 0) {
                ImGui::SliderInt("##SmoothSamples", &smoothingSamples_, 2, 50, "%d pts", ImGuiSliderFlags_AlwaysClamp);
            } else {
                ImGui::SliderFloat("##SmoothTime", &smoothingTimeMs_, 0.1f, 10.0f, "%.1f ms", ImGuiSliderFlags_AlwaysClamp);
            }
        }
    }

    if (movementView_ == MovementView::Bins) {
        ImGui::TextUnformatted("Bin width");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f * UiScale());
        ImGui::SliderFloat("##BinSize", &timeBinMs_, 0.1f, 50.0f, "%.1f ms", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        Ui::NextCheckbox("Weight by time");
        if (ImGui::Checkbox("Weight by time", &timeWeightedBins_)) autoScaleMessage_.clear();
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Weight by time estimates uniform movement between nearby reports and splits counts across bin boundaries.\n"
                "First reports and reports after long gaps stay at arrival time. Turn off to sum whole events.\n"
                "Binning changes the plotted time resolution. Use raw events to inspect exact arrival timing.");
        }
    }

    if (movementView_ != MovementView::Smooth) ImGui::Checkbox("Fill Gaps", &enableGapInterpolation_);
    if (movementView_ != MovementView::Smooth && enableGapInterpolation_) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f * UiScale());
        ImGui::SliderFloat("##GapThreshold", &gapThresholdMs_, 1.0f, 20.0f, "%.1f ms", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Fills time gaps with zero-velocity points.\nShows stationary periods as velocity=0 instead of gaps.");
        }
    }

    Ui::NextCheckbox("Show Markers");
    ImGui::Checkbox("Show Markers", &showDataPointMarkers_);
    if (showDataPointMarkers_) {
        Ui::ContinueRow(60.0f * UiScale());
        ImGui::SetNextItemWidth(60.0f * UiScale());
        ImGui::SliderFloat("##MarkerSize", &markerSize_, 1.0f, 8.0f, "%.0f px");
    }
}

void App::RenderPlotPanel() {
    if (plotMode_ == 0) RenderLatencyControls();
    ImGui::Separator();
    ImGui::SetNextItemWidth(Ui::Em(11.5f));
    const char* plotModes[] = { "Movement magnitude", "X/Y movement", "Event timing / Hz" };
    if (ImGui::Combo("##PlotMode", &plotMode_, plotModes, 3) && plotMode_ != 2)
        fitMovementView_ = true;
    if (plotMode_ == 2) {
        RenderTimingPanel();
        return;
    }

    const char* mode = movementView_ == MovementView::Smooth ? "Smooth" :
        movementView_ == MovementView::Bins ? "Time bins" : enableSmoothing_ ? "Averaged reports" : "Raw reports";
    const auto display = std::format("Display: {}###Display", mode);
    Ui::NextButton(display.c_str());
    if (ImGui::Button(display.c_str())) ImGui::OpenPopup("Display settings");
    const auto width = (std::min)(Ui::Em(31), ImGui::GetIO().DisplaySize.x * 0.94f);
    ImGui::SetNextWindowSize(ImVec2(width, 0));
    if (ImGui::BeginPopup("Display settings")) {
        auto preset = [&](const char* label, MovementView view) {
            if (ImGui::RadioButton(label, movementView_ == view)) SetMovementView(view);
        };
        preset("Smooth comparison", MovementView::Smooth);
        Ui::ContinueRow(Ui::Em(6));
        preset("Time bins", MovementView::Bins);
        Ui::ContinueRow(Ui::Em(7));
        preset("Raw reports", MovementView::Reports);
        ImGui::SeparatorText("Display settings");
        RenderDisplayControls();
        ImGui::TextWrapped("These settings change the graph only. The saved events and latency results stay the same.");
        ImGui::EndPopup();
    }
    Ui::NextButton("Fit view");
    if (ImGui::Button("Fit view")) { fitMovementView_=true; focusLatencyMatch_=false; }
    if (plotMode_ == 0 && MatchFit().valid) {
        if (ImGui::GetContentRegionAvail().x >= Ui::Em(46)) RenderMatchControls();
        else {
            Ui::NextButton("Matches");
            if (ImGui::Button("Matches")) ImGui::OpenPopup("Match controls");
            ImGui::SetNextWindowSize(ImVec2((std::min)(Ui::Em(24), ImGui::GetIO().DisplaySize.x * 0.95f), 0));
            if (ImGui::BeginPopup("Match controls")) {
                ImGui::TextUnformatted("Inspect matches");
                RenderMatchControls();
                ImGui::EndPopup();
            }
        }
    }
    auto plotSize = []() { return ImVec2(-1, (std::max)(Ui::Em(9), ImGui::GetContentRegionAvail().y)); };
    const auto flags = ImGui::GetContentRegionAvail().y < Ui::Em(14) ? ImPlotFlags_NoTitle : ImPlotFlags_None;
    if (fitMovementView_) ImPlot::SetNextAxesToFit();
    else if (fitMovementHeight_) ImPlot::SetNextAxisToFit(ImAxis_Y1);
    fitMovementHeight_ = false;
    if (plotMode_ == 0) {
        // Velocity plot
        if (ImPlot::BeginPlot("Movement magnitude vs Time", plotSize(), flags)) {
            fitMovementView_=false;
            ImPlot::SetupAxes("Time (ms)", MovementUnits());

            double maxTime = 100.0;
            if (state_ == AppState::Recording) {
                if (!liveTimesA_.empty()) maxTime = (std::max)(maxTime, liveTimesA_.back());
                if (!liveTimesB_.empty()) maxTime = (std::max)(maxTime, liveTimesB_.back());
                ImPlot::SetupAxisLimits(ImAxis_X1, 0, maxTime * 1.1, ImPlotCond_Always);
                ImPlot::SetupAxisLimits(ImAxis_Y1, 0, 100, ImGuiCond_Once);
            } else {
                ImPlot::SetupAxisLimits(ImAxis_X1, 0, 1000, ImGuiCond_Once);
                ImPlot::SetupAxisLimits(ImAxis_Y1, 0, 100, ImGuiCond_Once);
            }

            const auto& shownFit = MatchFit();
            if (focusLatencyMatch_ && selectedLatencyMatch_ >= 0 && selectedLatencyMatch_ < static_cast<int>(shownFit.matches.size())) {
                const auto& match = shownFit.matches[selectedLatencyMatch_];
                ImPlot::SetupAxisLimits(ImAxis_X1, (std::min)(match.timeA, match.timeB) - 15, (std::max)(match.timeA, match.timeB) + 15, ImPlotCond_Always);
                double peak=0;
                for (bool mouseB : {false,true}) {
                    const auto& curve=PrepareMovementPlot(mouseB);
                    auto first=std::lower_bound(curve.times.begin(),curve.times.end(),(std::min)(match.timeA,match.timeB)-15);
                    for (size_t i=static_cast<size_t>(first-curve.times.begin()); i<curve.times.size() && curve.times[i]<(std::max)(match.timeA,match.timeB)+15; ++i)
                        peak=(std::max)(peak,curve.values[i]);
                }
                if (peak>0) ImPlot::SetupAxisLimits(ImAxis_Y1,-0.08*peak,peak*1.45,ImPlotCond_Always);
                focusLatencyMatch_ = false;
            }

            // Preparation is cached independently of zoom and pan.
            for (bool mouseB : {false,true}) {
                const auto& curve=PrepareMovementPlot(mouseB);
                if (curve.times.empty()) continue;
                const ImVec4 color = mouseB ? Ui::MouseB : Ui::MouseA;
                ImPlot::SetNextLineStyle(color,2.0f);
                if (showDataPointMarkers_) ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle,markerSize_,color,1.0f);
                ImPlot::PlotLine((GetRecordingMouseName(mouseB)+(mouseB ? "###movement-B" : "###movement-A")).c_str(),curve.times.data(),curve.values.data(),static_cast<int>(curve.times.size()));
            }

            if ((highlightLatencyMatch_ || showAllLatencyMarkers_) && shownFit.valid) {
                if (showAllLatencyMarkers_) {
                    std::vector<double> marksA,marksB;
                    for (const auto& match : shownFit.matches) { marksA.push_back(match.timeA); marksB.push_back(match.timeB); }
                    ImPlot::SetNextLineStyle(ImVec4(0.3f,0.7f,1,0.65f),1.5f);
                    ImPlot::PlotInfLines("A matches",marksA.data(),static_cast<int>(marksA.size()));
                    ImPlot::SetNextLineStyle(ImVec4(1,0.55f,0.25f,0.65f),1.5f);
                    ImPlot::PlotInfLines("B matches",marksB.data(),static_cast<int>(marksB.size()));
                }
                if (highlightLatencyMatch_ && selectedLatencyMatch_>=0 && selectedLatencyMatch_<static_cast<int>(shownFit.matches.size())) {
                    const auto& match=shownFit.matches[selectedLatencyMatch_];
                    const ImVec4 aColor(0.35f,0.8f,1,1),bColor(1,0.65f,0.25f,1);
                    ImPlot::SetNextLineStyle(aColor,3.0f);
                    ImPlot::PlotInfLines("A selected",&match.timeA,1);
                    ImPlot::SetNextLineStyle(bColor,3.0f);
                    ImPlot::PlotInfLines("B selected",&match.timeB,1);
                    const auto limits=ImPlot::GetPlotLimits();
                    const double y=limits.Y.Max-0.18*limits.Y.Size();
                    if (match.timeA>=limits.X.Min && match.timeA<=limits.X.Max && match.timeB>=limits.X.Min && match.timeB<=limits.X.Max) {
                        const float s = UiScale();
                        ImPlot::Annotation(match.timeA,y,aColor,ImVec2(-65*s,-30*s),true,"A %.3f ms",match.timeA);
                        ImPlot::Annotation(match.timeB,y,bColor,ImVec2(65*s,-30*s),true,"B %.3f ms",match.timeB);
                        ImPlot::Annotation((match.timeA+match.timeB)*0.5,y,ImVec4(1,0.9f,0.45f,1),ImVec2(0,20*s),true,"B-A %+.3f ms",match.differenceMs);
                        auto* draw=ImPlot::GetPlotDrawList();
                        draw->AddLine(ImPlot::PlotToPixels(match.timeA,y),ImPlot::PlotToPixels(match.timeB,y),IM_COL32(255,230,115,255),3.0f);
                    }
                }
            }
            ImPlot::EndPlot();
        }
    }
    else {
        if (ImPlot::BeginPlot("X/Y movement vs Time", plotSize(), flags)) {
            fitMovementView_ = false;
            ImPlot::SetupAxes("Time (ms)", MovementUnits());

            double maxTime = 100.0;
            if (state_ == AppState::Recording) {
                if (!liveTimesA_.empty()) maxTime = (std::max)(maxTime, liveTimesA_.back());
                if (!liveTimesB_.empty()) maxTime = (std::max)(maxTime, liveTimesB_.back());
                ImPlot::SetupAxisLimits(ImAxis_X1, 0, maxTime * 1.1, ImPlotCond_Always);
            } else {
                ImPlot::SetupAxisLimits(ImAxis_X1, 0, 1000, ImGuiCond_Once);
            }
            ImPlot::SetupAxisLimits(ImAxis_Y1, -50, 50, ImGuiCond_Once);

            for (bool mouseB : {false, true}) {
                const auto& curve = PrepareMovementPlot(mouseB);
                if (curve.times.empty()) continue;
                auto plot = [&](const char* suffix, const std::vector<double>& values, ImVec4 color) {
                    ImPlot::SetNextLineStyle(color, 1.5f);
                    if (showDataPointMarkers_)
                        ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle, markerSize_, color, 1.0f);
                    ImPlot::PlotLine((GetRecordingMouseName(mouseB) + suffix).c_str(),
                        curve.times.data(), values.data(), static_cast<int>(curve.times.size()));
                };
                if (mouseB) {
                    plot(" - X###mouse-B-X", curve.values, Ui::MouseB);
                    plot(" - Y###mouse-B-Y", curve.y, ImVec4(1, 0.7f, 0.2f, 1));
                } else {
                    plot(" - X###mouse-A-X", curve.values, Ui::MouseA);
                    plot(" - Y###mouse-A-Y", curve.y, ImVec4(0.2f, 0.9f, 0.9f, 1));
                }
            }
            ImPlot::EndPlot();
        }
    }
}

const App::MovementCache& App::PrepareMovementPlot(bool mouseB) {
    auto& cache = mouseB ? movementB_ : movementA_;
    const auto& events = mouseB ? currentSession_.eventsB : currentSession_.eventsA;
    const bool xy = plotMode_ == 1;
    const bool weighted = movementView_ == MovementView::Smooth ?
        MatchFit().valid && MatchFit().binning == LatencyBinning::TimeWeighted : timeWeightedBins_;
    const MovementKey key{sessionRevision_, events.size(), movementView_, xy, weighted,
        enableGapInterpolation_, enableSmoothing_, timeBinMs_, gapThresholdMs_, gapSampleIntervalMs_,
        smoothingTimeMs_, mouseB && enableYScaleB_ ? yScaleB_ : 1.0f, smoothingMode_, smoothingSamples_};
    if (cache.valid && cache.key == key) return cache;

    // Throttle live updates only. New settings and the final frame bypass this limit.
    const auto now = std::chrono::steady_clock::now();
    auto previousSettings = cache.key;
    previousSettings.events = key.events;
    if (state_ == AppState::Recording && cache.valid && previousSettings == key &&
        now - cache.updatedAt < std::chrono::milliseconds(33)) return cache;
    cache.updatedAt = now;
    cache.valid = false;
    cache.times.clear();
    cache.values.clear();
    cache.y.clear();

    const double threshold = key.view == MovementView::Bins ? (std::max)(key.gapMs, key.binMs * 1.5f) : key.gapMs;
    const double step = key.view == MovementView::Bins ? key.binMs : key.gapStep;
    const bool fill = key.view != MovementView::Smooth && key.fillGaps && std::isfinite(step) && step > 0;
    auto append = [&](double time, double value, double y) {
        if (fill && !cache.times.empty() && time - cache.times.back() > threshold) {
            // The middle of a long pause is a flat line. Only its ends need samples.
            const double start = cache.times.back();
            const size_t count = static_cast<size_t>((std::min)(100.0, std::ceil((time - start) / step)));
            for (size_t i = 1; i <= count; ++i) {
                const double t = i <= count / 2 ? start + i * step : time - (count - i + 1) * step;
                if (t <= cache.times.back() || t >= time) continue;
                cache.times.push_back(t);
                cache.values.push_back(0);
                if (xy) cache.y.push_back(0);
            }
        }
        cache.times.push_back(time);
        cache.values.push_back(value);
        if (xy) cache.y.push_back(y);
    };

    if (key.view == MovementView::Smooth && !events.empty()) {
        // Evaluate the same centered curve as the fit at half-ms spacing.
        // No report is rounded to a display bin, even for mixed polling rates.
        constexpr double spacing = 0.5;
        const double origin = (events.front().timestamp - currentSession_.startTimestamp) *
                              1000.0 / currentSession_.qpcFrequency;
        const double duration = (events.back().timestamp - events.front().timestamp) *
                                1000.0 / currentSession_.qpcFrequency;
        const auto mode = weighted ? LatencyBinning::TimeWeighted : LatencyBinning::Arrival;
        for (const auto& point : Analyzer::SmoothMotion(events, currentSession_.qpcFrequency, spacing, mode)) {
            const double time = point.index * spacing;
            if (time >= 0 && time <= duration)
                append(origin + time, xy ? point.x : std::hypot(point.x, point.y), point.y);
        }
    } else if (key.view == MovementView::Bins) {
        for (const auto& bin : Analyzer::BinMovement(events, currentSession_.startTimestamp,
                 currentSession_.qpcFrequency, key.binMs, key.weighted)) {
            append((bin.index + 0.5) * key.binMs, xy ? bin.x : std::hypot(bin.x, bin.y), bin.y);
        }
    } else {
        const auto& times = mouseB ? liveTimesB_ : liveTimesA_;
        const auto& magnitudes = mouseB ? liveVelocitiesB_ : liveVelocitiesA_;
        cache.times.reserve(times.size());
        cache.values.reserve(times.size());
        if (xy) cache.y.reserve(times.size());
        for (size_t i = 0; i < times.size(); ++i)
            append(times[i], xy ? events[i].deltaX : magnitudes[i], events[i].deltaY);
    }

    if (key.smoothing && key.smoothMode == 0 && key.samples > 1) {
        SmoothSamples(cache.values, key.samples);
        if (xy) SmoothSamples(cache.y, key.samples);
    } else if (key.smoothing && key.smoothMode == 1 && key.smoothMs > 0) {
        // Compact both axes in place. Each window contains at least its first report.
        size_t out = 0;
        for (size_t first = 0; first < cache.times.size();) {
            const double end = cache.times[first] + key.smoothMs;
            double time = 0, value = 0, y = 0;
            size_t last = first;
            do {
                time += cache.times[last];
                value += cache.values[last];
                if (xy) y += cache.y[last];
                ++last;
            } while (last < cache.times.size() && cache.times[last] < end);
            const size_t n = last - first;
            cache.times[out] = time / n;
            cache.values[out] = value / n;
            if (xy) cache.y[out] = y / n;
            ++out;
            first = last;
        }
        cache.times.resize(out);
        cache.values.resize(out);
        if (xy) cache.y.resize(out);
    }
    if (key.scale != 1.0f) {
        for (auto& value : cache.values) value *= key.scale;
        for (auto& value : cache.y) value *= key.scale;
    }
    cache.key = key;
    cache.valid = true;
    ++cache.builds;
    return cache;
}

} // namespace RLA
