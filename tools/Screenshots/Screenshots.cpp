// Render the local library read-only, or use --sample from the repository root.
// The sample runs entirely in memory. No input thread is started.
#include "src/App.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <ShlObj.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace RLA {
struct RendererRegressionAccess {
    static void Snapshot(Renderer& r, const std::filesystem::path& path) {
        ImGui::Render();
        r.deviceContext_->OMSetRenderTargets(1, &r.renderTargetView_, nullptr);
        const float clear[4] = {0.06f, 0.06f, 0.06f, 1};
        r.deviceContext_->ClearRenderTargetView(r.renderTargetView_, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        ID3D11Texture2D* buffer = nullptr;
        r.swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buffer));
        D3D11_TEXTURE2D_DESC desc{};
        buffer->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; desc.MiscFlags = 0;
        ID3D11Texture2D* stage = nullptr;
        r.device_->CreateTexture2D(&desc, nullptr, &stage);
        r.deviceContext_->CopyResource(stage, buffer);
        D3D11_MAPPED_SUBRESOURCE map{};
        r.deviceContext_->Map(stage, 0, D3D11_MAP_READ, 0, &map);
        BITMAPFILEHEADER head{};
        head.bfType = 0x4d42; head.bfOffBits = sizeof(head) + sizeof(BITMAPINFOHEADER);
        head.bfSize = head.bfOffBits + desc.Width * desc.Height * 4;
        BITMAPINFOHEADER info{};
        info.biSize = sizeof(info); info.biWidth = desc.Width; info.biHeight = -static_cast<int>(desc.Height);
        info.biPlanes = 1; info.biBitCount = 32;
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<char*>(&head), sizeof(head));
        out.write(reinterpret_cast<char*>(&info), sizeof(info));
        for (UINT y = 0; y < desc.Height; ++y) {
            const auto* row = static_cast<unsigned char*>(map.pData) + y * map.RowPitch;
            for (UINT x = 0; x < desc.Width; ++x) {
                const char pixel[4] = {static_cast<char>(row[x * 4 + 2]), static_cast<char>(row[x * 4 + 1]),
                                       static_cast<char>(row[x * 4]), static_cast<char>(255)};
                out.write(pixel, 4);
            }
        }
        r.deviceContext_->Unmap(stage, 0);
        stage->Release(); buffer->Release();
        if (!out) throw std::runtime_error("Could not write " + path.string());
    }
};

struct AppRegressionAccess {
    static void Run(const std::filesystem::path& output, std::string key, int width, int height, float scale) {
        const bool sample = key == "--sample";
        wchar_t localData[MAX_PATH]{};
        if (!sample && FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localData)))
            throw std::runtime_error("Local application data folder not found.");
        const auto root = std::filesystem::path(localData) / L"RLA";
        WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"RLA_Screenshots";
        RegisterClassW(&wc);
        HWND window = CreateWindowW(wc.lpszClassName, L"RLA screenshots", WS_POPUP, 0, 0, width, height, nullptr, nullptr, wc.hInstance, nullptr);
        if (!window) throw std::runtime_error("Could not create the screenshot window.");
        {
            App app;
            app.deviceManager_ = std::make_unique<DeviceManager>();
            app.inputEngine_ = std::make_unique<InputEngine>(); // Not started: no capture.
            app.dataStore_ = std::make_unique<DataStore>();
            app.renderer_ = std::make_unique<Renderer>();
            if (!app.renderer_->Initialize(window, width, height)) throw std::runtime_error("Renderer failed.");
            ImGui::GetIO().IniFilename = nullptr;
            app.renderer_->OnDpiChanged(1.0f);
            app.renderer_->SetFontScale(scale);
            auto capture = [&](const char* name) {
                for (int frame = 0; frame < 6; ++frame) {
                    app.renderer_->BeginFrame();
                    app.RenderMainWindow();
                    if (frame < 5) ImGui::Render();
                    else RendererRegressionAccess::Snapshot(*app.renderer_, output / (std::string(name) + ".bmp"));
                }
            };
            app.statusMessage_ = "Assign the reference mouse to begin.";
            capture("start");
            std::string error;
            if (!sample && !app.mouseLibrary_.Load(root / L"mice.json", error)) throw std::runtime_error("Library: " + error);
            const bool autoRank = app.mouseLibrary_.autoRank;
            app.mouseLibrary_.autoRank = false; // libraryPath_ stays empty: nothing is saved.
            if (key.empty()) {
                const SavedComparison* latest = nullptr;
                for (const auto& run : app.mouseLibrary_.Comparisons())
                    if (run.enabled && run.method == LatencyMethod::Pipeline && (!latest || run.savedAt >= latest->savedAt)) latest = &run;
                if (!latest) throw std::runtime_error("No saved pipeline result.");
                key = latest->recordingKey;
            }
            const auto file = sample ? std::filesystem::path("tests/data/latency-500hz-8000hz.json") : root / L"Runs" / (key + ".json");
            const auto session = app.dataStore_->LoadFromJson(file);
            if (!session) throw std::runtime_error("Recording: " + app.dataStore_->GetLastError());
            app.ShowRecording(*session);
            app.statusMessage_ = "Recording loaded.";
            app.ApplyAutoScaleB();
            app.StartLatencyAnalysis();
            if (!app.latencyTask_.valid()) throw std::runtime_error("Could not start latency analysis.");
            app.latencyTask_.wait();
            app.PollLatencyAnalysis();
            app.mouseLibrary_.autoRank = autoRank;
            app.rankingDirty_ = true;
            if (sample) {
                app.mouseLibrary_.ImportIdentity(session->mouseA);
                app.mouseLibrary_.ImportIdentity(session->mouseB);
                app.mouseLibrary_.AddComparison(*session, app.latencyFit_, LatencyMethod::Pipeline, &app.orientationFit_);
                app.mouseLibrary_.AddComparison(*session, app.dataAgeFit_, LatencyMethod::DataAge, &app.orientationFit_);
            }
            capture("movement");
            app.plotMode_ = 1;
            app.fitMovementView_ = true;
            capture("deltas");
            app.plotMode_ = 2;
            capture("timing");
            app.showLibrary_ = true;
            capture("library");
            app.libraryPage_ = 1;
            capture("rankings");
            std::cout << "Recording " << key << "\n"
                      << "Pipeline: " << (app.latencyFit_.valid ? std::to_string(app.latencyFit_.differenceMs) : app.latencyFit_.message) << "\n"
                      << "Data age: " << (app.dataAgeFit_.valid ? std::to_string(app.dataAgeFit_.differenceMs) : app.dataAgeFit_.message) << "\n";
            app.libraryDirty_ = false;
            app.runsToKeep_.clear();
        }
        DestroyWindow(window);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
    }
};
}

int main(int argc, char** argv) {
    try {
        if (argc < 2 || argc == 4 || argc > 6) { std::cerr << "Usage: RLAScreenshots <output-folder> [recording-key|--sample] [width height [text-scale]]\n"; return 2; }
        const std::filesystem::path output(argv[1]);
        std::filesystem::create_directories(output);
        const int width = argc >= 5 ? std::stoi(argv[3]) : 1500;
        const int height = argc >= 5 ? std::stoi(argv[4]) : 1000;
        const float scale = argc >= 6 ? std::stof(argv[5]) : 1.0f;
        if (width < 320 || width > 4096 || height < 240 || height > 4096 || !(scale >= 0.8f && scale <= 1.6f))
            throw std::runtime_error("Invalid screenshot size or scale.");
        RLA::AppRegressionAccess::Run(output, argc > 2 ? argv[2] : "", width, height, scale);
        std::cout << "Screenshots written to " << std::filesystem::absolute(output).string() << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
