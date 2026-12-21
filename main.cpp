// Relative Latency Analyzer (RLA)
// Measures relative input latency by matching movement recorded from two mice.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <Windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include <imgui.h>
#include <imgui_impl_win32.h>
#include "src/App.h"
#include "src/Text.h"
#include "resource.h"
#include "src/WindowMessages.h"
#include "src/ResponsivenessMonitor.h"
#include "src/FramePacer.h"

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

// Forward declare message handler from imgui_impl_win32.cpp
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Global app instance
static std::unique_ptr<RLA::App> g_app;

static void AdjustWindowRectForDpiCompat(RECT* rect, DWORD style, DWORD exStyle, UINT dpi) {
    using AdjustForDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
    if (const HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        if (const auto fn = reinterpret_cast<AdjustForDpiFn>(GetProcAddress(user32, "AdjustWindowRectExForDpi"))) {
            if (fn(rect, style, FALSE, exStyle, dpi)) return;
        }
    }
    AdjustWindowRectEx(rect, style, FALSE, exStyle);
}

static void EnableDarkTitleBar(HWND hwnd) {
    const BOOL dark = TRUE;
    // Attribute 20 is DWMWA_USE_IMMERSIVE_DARK_MODE on Windows 10 20H1+ and Windows 11; 19 is the earlier build ID.
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark)))) {
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // Always keep the raw-capture exit path available, even if ImGui has focus.
    if (g_app && msg == WM_KEYDOWN && wParam == VK_ESCAPE) g_app->OnCaptureEscape();
    if (g_app && msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) g_app->OnCaptureFocusLost();
    // Let ImGui handle input first
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) {
        return true;
    }

    switch (msg) {
        case WM_ENTERSIZEMOVE:
            if (g_app) g_app->ReleaseRecordingCursor();
            break;

        // Note: WM_INPUT is now handled by InputEngine's dedicated thread
        // for accurate timestamps independent of VSync

        case WM_DPICHANGED: {
            const UINT dpi = HIWORD(wParam);
            if (const auto* suggested = reinterpret_cast<const RECT*>(lParam)) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                    suggested->right - suggested->left, suggested->bottom - suggested->top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (g_app && dpi > 0) g_app->OnDpiChanged(static_cast<float>(dpi) / 96.0f);
            return 0;
        }

        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED && g_app) {
                int width = LOWORD(lParam);
                int height = HIWORD(lParam);
                g_app->OnResize(width, height);
            }
            return 0;

        case WM_SYSCOMMAND:
            // Disable ALT key menu activation
            if ((wParam & 0xfff0) == SC_KEYMENU) {
                return 0;
            }
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
    }

    return DefWindowProc(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPSTR lpCmdLine,
    _In_ int nCmdShow)
{
    (void)hPrevInstance;
    (void)lpCmdLine;

    // Render at native display resolution so text and plots stay crisp on scaled displays.
    ImGui_ImplWin32_EnableDpiAwareness();

    // Register window class
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_RLA),
        IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_RLA),
        IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"RLA_WindowClass";

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr, L"Failed to register window class", L"Error", MB_OK | MB_ICONERROR);
        return 1;
    }

    // Create window scaled to the primary monitor DPI, clamped to fit the work area.
    const HMONITOR monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    const float dpiScale = std::clamp(ImGui_ImplWin32_GetDpiScaleForMonitor(monitor), 1.0f, 4.0f);
    int width = static_cast<int>(std::lround(1280.0f * dpiScale));
    int height = static_cast<int>(std::lround(720.0f * dpiScale));
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (GetMonitorInfoW(monitor, &monitorInfo)) {
        const int maxWidth = static_cast<int>((monitorInfo.rcWork.right - monitorInfo.rcWork.left) * 0.9);
        const int maxHeight = static_cast<int>((monitorInfo.rcWork.bottom - monitorInfo.rcWork.top) * 0.9);
        if (maxWidth > 640) width = (std::min)(width, maxWidth);
        if (maxHeight > 480) height = (std::min)(height, maxHeight);
    }

    RECT rect = { 0, 0, width, height };
    AdjustWindowRectForDpiCompat(&rect, WS_OVERLAPPEDWINDOW, 0, static_cast<UINT>(std::lround(96.0f * dpiScale)));

    HWND hwnd = CreateWindowExW(
        0,
        L"RLA_WindowClass",
        L"Relative Latency Analyzer (RLA)",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        rect.right - rect.left, rect.bottom - rect.top,
        nullptr,
        nullptr,
        hInstance,
        nullptr
    );

    if (!hwnd) {
        MessageBoxW(nullptr, L"Failed to create window", L"Error", MB_OK | MB_ICONERROR);
        return 1;
    }

    EnableDarkTitleBar(hwnd);

    // Create and initialize application
    g_app = std::make_unique<RLA::App>();

    if (!g_app->Initialize(hwnd, width, height)) {
        const auto errorMsg = RLA::Utf8ToWide(g_app->StatusMessage());
        MessageBoxW(hwnd, errorMsg.c_str(), L"RLA startup error", MB_OK | MB_ICONERROR);
        g_app.reset();
        DestroyWindow(hwnd);
        return 1;
    }

    // Show window
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Main message loop
    MSG msg{};
    {
        RLA::ResponsivenessMonitor monitor(hwnd);
        RLA::FramePacer pacer;
        while (msg.message != WM_QUIT) {
            monitor.Checkpoint("message dispatch");
            if (!RLA::PumpWindowMessages(msg,
                [](MSG& message, UINT first, UINT last) {
                    return PeekMessageW(&message, nullptr, first, last, PM_REMOVE) != FALSE;
                },
                [](MSG& message) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                })) {
                break;
            }

            if (!pacer.Ready()) {
                monitor.Checkpoint("frame pacing");
                pacer.Wait();
                continue;
            }
            pacer.BeginFrame();
            // Update and render
            monitor.Checkpoint("input and background results");
            g_app->Update();
            monitor.Checkpoint("UI rendering / presentation");
            g_app->Render();
            monitor.Checkpoint("frame complete");

            // Check if app wants to quit
            if (g_app->ShouldQuit()) {
                PostQuitMessage(0);
            }
        }
    }

    // Cleanup
    g_app.reset();
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    UnregisterClassW(L"RLA_WindowClass", hInstance);

    return static_cast<int>(msg.wParam);
}
