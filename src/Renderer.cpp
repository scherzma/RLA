#include "Renderer.h"
#include "Ui.h"

#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>
#include <implot.h>

#include <ShlObj.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace RLA {
namespace {
constexpr float kBaseUiFontSize = 17.0f;
constexpr ImWchar kGlyphRanges[] = {
    0x0020, 0x00FF, // Basic Latin + Latin-1 Supplement (includes ±, °, µ, ×, accents)
    0x2010, 0x2026, // Hyphens, dashes, quotes, ellipsis
    0x2190, 0x2193, // Basic arrows
    0,
};

std::filesystem::path SystemFontsDirectory() {
    wchar_t fontsDir[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_FONTS, nullptr, SHGFP_TYPE_CURRENT, fontsDir))) {
        return std::filesystem::path(fontsDir);
    }
    wchar_t windowsDir[MAX_PATH]{};
    if (GetWindowsDirectoryW(windowsDir, MAX_PATH) > 0) {
        return std::filesystem::path(windowsDir) / L"Fonts";
    }
    return {};
}

bool LoadFontFile(ImFontAtlas& atlas, const std::filesystem::path& path, float pixelSize,
                  const ImFontConfig& config, const ImWchar* ranges) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return false;
    const auto end = input.tellg();
    if (end <= 0 || end > 32 * 1024 * 1024) return false;
    const auto size = static_cast<size_t>(end);
    void* buffer = IM_ALLOC(size);
    if (!buffer) return false;
    input.seekg(0, std::ios::beg);
    if (!input.read(static_cast<char*>(buffer), static_cast<std::streamsize>(size))) {
        IM_FREE(buffer);
        return false;
    }
    ImFontConfig owned = config;
    owned.FontDataOwnedByAtlas = true;
    return atlas.AddFontFromMemoryTTF(buffer, static_cast<int>(size), pixelSize, &owned, ranges) != nullptr;
}

void SetupBaseStyle(float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowPadding = ImVec2(16.0f, 12.0f);
    style.FramePadding = ImVec2(11.0f, 6.0f);
    style.CellPadding = ImVec2(8.0f, 5.0f);
    style.ItemSpacing = ImVec2(8.0f, 7.0f);
    style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    style.IndentSpacing = 18.0f;
    style.ScrollbarSize = 14.0f;
    style.GrabMinSize = 10.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.WindowRounding = 0.0f;
    style.ChildRounding = 7.0f;
    style.FrameRounding = 5.0f;
    style.PopupRounding = 4.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 4.0f;

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = ImVec4(0.92f, 0.94f, 0.96f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.63f, 0.70f, 0.78f, 1);
    c[ImGuiCol_WindowBg] = ImVec4(0.052f, 0.072f, 0.10f, 1);
    c[ImGuiCol_ChildBg] = ImVec4(0.090f, 0.122f, 0.165f, 1);
    c[ImGuiCol_PopupBg] = ImVec4(0.115f, 0.125f, 0.148f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.24f, 0.27f, 0.34f, 0.55f);
    c[ImGuiCol_FrameBg] = ImVec4(0.145f, 0.165f, 0.205f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.20f, 0.24f, 0.31f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.24f, 0.30f, 0.40f, 1.00f);
    c[ImGuiCol_TitleBg] = ImVec4(0.09f, 0.10f, 0.12f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.12f, 0.14f, 0.18f, 1.00f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.080f, 0.107f, 0.145f, 1);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.07f, 0.075f, 0.09f, 0.60f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.28f, 0.31f, 0.38f, 0.85f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.36f, 0.41f, 0.50f, 0.95f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.42f, 0.49f, 0.60f, 1.00f);
    c[ImGuiCol_CheckMark] = Ui::Accent;
    c[ImGuiCol_SliderGrab] = ImVec4(0.32f, 0.58f, 0.88f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.42f, 0.68f, 0.96f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.15f, 0.205f, 0.27f, 1);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.20f, 0.30f, 0.40f, 1);
    c[ImGuiCol_ButtonActive] = ImVec4(0.17f, 0.27f, 0.34f, 1);
    c[ImGuiCol_Header] = ImVec4(0.11f, 0.165f, 0.22f, 1);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.17f, 0.26f, 0.34f, 1);
    c[ImGuiCol_HeaderActive] = ImVec4(0.18f, 0.30f, 0.36f, 1);
    c[ImGuiCol_Separator] = ImVec4(0.24f, 0.27f, 0.34f, 0.70f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.105f, 0.15f, 0.205f, 1);
    c[ImGuiCol_TableBorderStrong] = ImVec4(0.25f, 0.28f, 0.35f, 0.80f);
    c[ImGuiCol_TableBorderLight] = ImVec4(0.20f, 0.23f, 0.29f, 0.45f);
    c[ImGuiCol_TableRowBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.035f);
    style.ScaleAllSizes(scale);

    ImPlotStyle& plot = ImPlot::GetStyle();
    plot = ImPlotStyle();
    ImPlot::StyleColorsDark(&plot);
    plot.Colors[ImPlotCol_FrameBg] = ImVec4(0.090f, 0.122f, 0.165f, 1.00f);
    plot.Colors[ImPlotCol_PlotBg] = ImVec4(0.055f, 0.078f, 0.11f, 1.00f);
    plot.Colors[ImPlotCol_PlotBorder] = ImVec4(0.24f, 0.27f, 0.34f, 0.65f);
    plot.Colors[ImPlotCol_LegendBg] = ImVec4(0.10f, 0.11f, 0.135f, 0.92f);
    plot.Colors[ImPlotCol_LegendBorder] = ImVec4(0.25f, 0.28f, 0.35f, 0.70f);
    plot.PlotPadding = ImVec2(10.0f * scale, 10.0f * scale);
    plot.LabelPadding = ImVec2(5.0f * scale, 5.0f * scale);
    plot.LegendPadding = ImVec2(10.0f * scale, 10.0f * scale);
    plot.LegendInnerPadding = ImVec2(6.0f * scale, 5.0f * scale);
    plot.LegendSpacing = ImVec2(5.0f * scale, 2.0f * scale);
    plot.AnnotationPadding = ImVec2(4.0f * scale, 3.0f * scale);
}
} // namespace

Renderer::Renderer() = default;

Renderer::~Renderer() {
    Shutdown();
}

bool Renderer::Initialize(HWND hwnd, int width, int height) {
    if (initialized_) return true;

    hwnd_ = hwnd;
    width_ = width;
    height_ = height;

    if (!CreateDeviceAndSwapChain(hwnd, width, height) || !CreateRenderTarget() || !InitializeImGui(hwnd)) {
        Shutdown();
        return false;
    }

    initialized_ = true;
    return true;
}

bool Renderer::CreateDeviceAndSwapChain(HWND hwnd, int width, int height) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = width;
    sd.BufferDesc.Height = height;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 0;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL featureLevel;
    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };

    // Try with debug layer first in debug builds
    UINT createDeviceFlags = 0;
#ifdef _DEBUG
    createDeviceFlags = D3D11_CREATE_DEVICE_DEBUG;
#endif

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr,                    // Adapter
        D3D_DRIVER_TYPE_HARDWARE,   // Driver type
        nullptr,                    // Software rasterizer
        createDeviceFlags,          // Flags
        featureLevels,              // Feature levels
        ARRAYSIZE(featureLevels),   // Num feature levels
        D3D11_SDK_VERSION,          // SDK version
        &sd,                        // Swap chain desc
        &swapChain_,                // Swap chain
        &device_,                   // Device
        &featureLevel,              // Actual feature level
        &deviceContext_             // Device context
    );

    // If debug layer failed, try without it
    if (FAILED(hr) && createDeviceFlags != 0) {
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            0,  // No debug flag
            featureLevels,
            ARRAYSIZE(featureLevels),
            D3D11_SDK_VERSION,
            &sd,
            &swapChain_,
            &device_,
            &featureLevel,
            &deviceContext_
        );
    }

    return SUCCEEDED(hr);
}

bool Renderer::CreateRenderTarget() {
    ID3D11Texture2D* backBuffer = nullptr;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer));

    if (FAILED(hr)) {
        return false;
    }

    hr = device_->CreateRenderTargetView(backBuffer, nullptr, &renderTargetView_);
    backBuffer->Release();

    return SUCCEEDED(hr);
}

void Renderer::CleanupRenderTarget() {
    if (renderTargetView_) {
        renderTargetView_->Release();
        renderTargetView_ = nullptr;
    }
}

void Renderer::ApplyStyleAndFont(float dpiScale, float fontScale, bool rebuildBackend) {
    dpiScale_ = std::clamp(dpiScale, 1.0f, 4.0f);
    fontScale_ = std::clamp(fontScale, 0.8f, 1.6f);
    const float effectiveScale = dpiScale_ * fontScale_;

    SetupBaseStyle(effectiveScale);

    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    io.FontDefault = nullptr;

    ImFontConfig config;
    config.OversampleH = 3;
    config.OversampleV = 2;
    config.PixelSnapH = true;

    const float pixelSize = std::round(kBaseUiFontSize * effectiveScale);
    hasCustomFont_ = false;
    if (const auto fontsDir = SystemFontsDirectory(); !fontsDir.empty()) {
        for (const wchar_t* filename : {L"segoeui.ttf", L"arial.ttf", L"tahoma.ttf"}) {
            if (LoadFontFile(*io.Fonts, fontsDir / filename, pixelSize, config, kGlyphRanges)) {
                hasCustomFont_ = true;
                LoadFontFile(*io.Fonts, fontsDir / L"seguisb.ttf", std::round(25.0f * effectiveScale), config, kGlyphRanges);
                break;
            }
        }
    }
    if (!hasCustomFont_) {
        ImFontConfig fallback;
        fallback.SizePixels = std::round(13.0f * effectiveScale);
        io.Fonts->AddFontDefault(&fallback);
    }
    io.Fonts->Build();

    if (rebuildBackend) {
        ImGui_ImplDX11_InvalidateDeviceObjects();
    }
}

bool Renderer::InitializeImGui(HWND hwnd) {
    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    const float initialDpi = ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    ApplyStyleAndFont(initialDpi > 0.0f ? initialDpi : 1.0f, fontScale_, false);

    // Setup Platform/Renderer backends
    if (ImGui_ImplWin32_Init(hwnd)) {
        if (ImGui_ImplDX11_Init(device_, deviceContext_)) return true;
        ImGui_ImplWin32_Shutdown();
    }
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    return false;
}

void Renderer::Shutdown() {
    if (initialized_) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
    }
    pendingWidth_ = pendingHeight_ = 0;
    pendingDpiScale_ = pendingFontScale_ = 0;

    CleanupRenderTarget();

    if (swapChain_) {
        swapChain_->Release();
        swapChain_ = nullptr;
    }

    if (deviceContext_) {
        deviceContext_->Release();
        deviceContext_ = nullptr;
    }

    if (device_) {
        device_->Release();
        device_ = nullptr;
    }

    initialized_ = false;
}

void Renderer::BeginFrame() {
    // DXGI can dispatch window messages inside Present. Never resize buffers
    // from that reentrant message handler; apply the request between frames.
    if (pendingWidth_ > 0 && pendingHeight_ > 0) {
        const int width = pendingWidth_, height = pendingHeight_;
        pendingWidth_ = pendingHeight_ = 0;
        deviceContext_->OMSetRenderTargets(0, nullptr, nullptr);
        CleanupRenderTarget();
        const HRESULT result = swapChain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
        if (SUCCEEDED(result)) { width_ = width; height_ = height; }
        CreateRenderTarget();
    }
    if (pendingDpiScale_ > 0.0f || pendingFontScale_ > 0.0f) {
        const float nextDpi = pendingDpiScale_ > 0.0f ? pendingDpiScale_ : dpiScale_;
        const float nextFont = pendingFontScale_ > 0.0f ? pendingFontScale_ : fontScale_;
        pendingDpiScale_ = 0.0f;
        pendingFontScale_ = 0.0f;
        ApplyStyleAndFont(nextDpi, nextFont, true);
    }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
}

void Renderer::EndFrame() {
    ImGui::Render();

    if (!renderTargetView_) return;

    const float clearColor[4] = { 0.085f, 0.092f, 0.108f, 1.0f };
    deviceContext_->OMSetRenderTargets(1, &renderTargetView_, nullptr);
    deviceContext_->ClearRenderTargetView(renderTargetView_, clearColor);

    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    // Keep the window thread available when the presentation queue is full.
    // The main loop limits frame rate independently of this graphics call.
    lastPresent_ = swapChain_->Present(1, DXGI_PRESENT_DO_NOT_WAIT);
}

void Renderer::OnResize(int width, int height) {
    if (!initialized_ || width <= 0 || height <= 0) return;

    pendingWidth_ = width;
    pendingHeight_ = height;
}

void Renderer::OnDpiChanged(float dpiScale) {
    if (!initialized_ || !std::isfinite(dpiScale) || dpiScale <= 0.0f) return;
    pendingDpiScale_ = std::clamp(dpiScale, 1.0f, 4.0f);
}

void Renderer::SetFontScale(float fontScale) {
    if (!initialized_ || !std::isfinite(fontScale) || fontScale <= 0.0f) return;
    pendingFontScale_ = std::clamp(fontScale, 0.8f, 1.6f);
}

} // namespace RLA
