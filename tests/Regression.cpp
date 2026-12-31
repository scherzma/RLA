#include "src/App.h"
#include "src/WindowMessages.h"
#include "src/ResponsivenessMonitor.h"
#include "src/FramePacer.h"
#include <nlohmann/json.hpp>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>
#include <implot_internal.h>
#include <string_view>
#include <cstring>
#include <climits>

static void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static const auto testData = std::filesystem::path(__FILE__).parent_path() / "data";

static void RunFramePacingChecks() {
    using Clock=std::chrono::steady_clock;
    const auto oldStart=Clock::now();
    for (int i=0;i<24;++i) {
        const auto deadline=GetTickCount64()+16;
        for (;;) {
            const auto now=GetTickCount64();
            if (now>=deadline) break;
            MsgWaitForMultipleObjectsEx(0,nullptr,static_cast<DWORD>(deadline-now),QS_ALLINPUT,MWMO_INPUTAVAILABLE);
            MSG msg{}; while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
        }
    }
    const double oldMs=std::chrono::duration<double,std::milli>(Clock::now()-oldStart).count()/24;
    RLA::FramePacer pacer; const auto start=Clock::now();
    for (int i=0;i<24;++i) {
        pacer.BeginFrame();
        while (!pacer.Ready()) {
            pacer.Wait();
            MSG msg{}; while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
        }
    }
    const double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count()/24;
    Check(ms>=8,"Frame pacing must not run before its deadline");
    std::cout<<"UI pacing mean interval: old="<<oldMs<<" ms, new="<<ms<<" ms.\n";
}

namespace RLA {
struct RendererRegressionAccess {
    static void Run() {
        WNDCLASSW wc{}; wc.lpfnWndProc=DefWindowProcW; wc.hInstance=GetModuleHandleW(nullptr); wc.lpszClassName=L"RLA_RenderCheck";
        RegisterClassW(&wc);
        HWND window=CreateWindowW(wc.lpszClassName,L"Render test",WS_OVERLAPPEDWINDOW,0,0,640,480,nullptr,nullptr,wc.hInstance,nullptr);
        Check(window!=nullptr,"Renderer test window must initialize");
        {
            Renderer renderer; Check(renderer.Initialize(window,640,480),"Native renderer must initialize");
            Check(renderer.HasCustomFont(),"Renderer must load a smooth TrueType UI font on Windows");
            ImGui::GetIO().IniFilename=nullptr;
            for (int frame=0;frame<12;++frame) {
                const int previous=renderer.width_, width=frame%2 ? 800 : 640;
                renderer.OnResize(width+20,480); renderer.OnResize(width,480);
                Check(renderer.width_==previous && renderer.pendingWidth_==width,"Resize notifications must defer and coalesce graphics work");
                if (frame==4) renderer.OnDpiChanged(1.5f);
                if (frame==6) renderer.SetFontScale(1.15f);
                if (frame==8) { renderer.OnDpiChanged(1.0f); renderer.SetFontScale(1.0f); }
                renderer.BeginFrame();
                Check(renderer.width_==width && renderer.renderTargetView_,"Frame boundary must apply the pending resize");
                if (frame==4) Check(std::abs(renderer.GetDpiScale()-1.5f)<1e-3f && ImGui::GetFontSize()>20.0f,"DPI change must rebuild scaled UI font cleanly");
                if (frame==6) Check(std::abs(renderer.GetFontScale()-1.15f)<1e-3f,"Text size scale must apply between frames");
                ImGui::Begin("Render check"); ImGui::TextUnformatted("Frame"); ImGui::End(); renderer.EndFrame();
                Check(SUCCEEDED(renderer.lastPresent_) || renderer.lastPresent_==DXGI_ERROR_WAS_STILL_DRAWING,"Nonblocking presentation must be supported by the swap chain");
            }
        }
        const auto directory=std::filesystem::temp_directory_path()/(L"RLA-monitor-test-"+std::to_wstring(GetCurrentProcessId()));
        {
            ResponsivenessMonitor monitor(window,directory,250);
            monitor.Checkpoint("nested message loop test");
            // Emulate a driver/modal loop that answers messages but produces no frames.
            const auto end=GetTickCount64()+2200;
            while (GetTickCount64()<end) {
                MSG msg{}; while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
                Sleep(5);
            }
        }
        const auto log=directory/(L"hang-"+std::to_wstring(GetCurrentProcessId())+L".txt");
        std::ifstream input(log); std::string contents((std::istreambuf_iterator<char>(input)),{}); input.close();
        Check(contents.find("nested message loop test")!=std::string::npos && contents.find("window answers messages")!=std::string::npos,
              "Stalled frames must be logged even while the window responds to messages");
        std::filesystem::remove(log); std::filesystem::remove(directory);
        DestroyWindow(window); UnregisterClassW(wc.lpszClassName,wc.hInstance);
        std::cout<<"Native deferred resize, nonblocking presentation and stalled-frame diagnostics passed.\n";
    }
};
}

static void RunWindowMessageChecks() {
    // Simulate continuously available cursor motion. An unfiltered drain
    // would never reach rendering; only one of each motion type may dispatch.
    std::vector<UINT> queued = {WM_KEYDOWN, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_MOUSEWHEEL, WM_SIZE};
    unsigned clientMoves = 0, frameMoves = 0, otherMessages = 0, calls = 0;
    MSG message{};
    auto peek = [&](MSG& out, UINT first, UINT last) {
        Check(++calls < 100, "Cursor motion must not keep the UI drain running");
        for (UINT motion : {UINT(WM_MOUSEMOVE), UINT(WM_NCMOUSEMOVE)}) {
            if (motion >= first && motion <= last) { out.message = motion; return true; }
        }
        for (auto it = queued.begin(); it != queued.end(); ++it) {
            if (*it >= first && *it <= last) {
                out.message = *it; queued.erase(it); return true;
            }
        }
        return false;
    };
    auto dispatch = [&](MSG& msg) {
        if (msg.message == WM_MOUSEMOVE) ++clientMoves;
        else if (msg.message == WM_NCMOUSEMOVE) ++frameMoves;
        else ++otherMessages;
    };
    Check(RLA::PumpWindowMessages(message, peek, dispatch), "Motion must not stop the app");
    Check(clientMoves == 1 && frameMoves == 1 && otherMessages == 5 && queued.empty(),
          "Motion must be bounded while clicks, keys, wheel and resize still dispatch");
    calls = 0;
    Check(RLA::PumpWindowMessages(message, peek, dispatch) && clientMoves == 2 && frameMoves == 2,
          "Cursor motion must resume on the next frame");
    Check(!RLA::PumpWindowMessages(message,
        [](MSG& msg, UINT, UINT) { msg.message = WM_QUIT; return true; },
        [](MSG&) { Check(false, "WM_QUIT must not dispatch"); }), "Quit must stop the message pump");
    std::cout << "UI message checks passed with continuous cursor motion.\n";
    unsigned dispatched = 0;
    Check(RLA::PumpWindowMessages(message,
        [](MSG& msg, UINT first, UINT last) {
            if (WM_KEYDOWN < first || WM_KEYDOWN > last) return false;
            msg.message = WM_KEYDOWN; return true;
        }, [&](MSG&) { Check(++dispatched <= 256, "A non-motion flood must not block rendering"); }), "Message flood must continue next frame");
    Check(dispatched == 256, "Non-motion messages need a finite frame budget");
}

static RLA::RecordingSession PauseSession() {
    RLA::RecordingSession session;
    session.startTimestamp = 987654321;
    session.qpcFrequency = 1000000;
    session.endTimestamp = session.startTimestamp + 1450000;
    for (int i = 0; i <= 200; ++i)
        session.eventsA.push_back({nullptr, session.startTimestamp + i * 500, 1, 0});
    for (int i = 0; i <= 200; ++i)
        session.eventsA.push_back({nullptr, session.startTimestamp + 1100000 + i * 500, 1, 0});
    session.eventsB = session.eventsA;
    return session;
}

namespace RLA {
struct InputEngineRegressionAccess {
    static void Push(InputEngine& engine, const MouseEvent& event) {
        Check(engine.eventBuffer_.push(event), "Test event could not be queued");
    }

    inline static std::vector<std::vector<BYTE>> batches;
    inline static std::vector<UINT> counts;
    inline static size_t nextBatch = 0;
    inline static DWORD forcedError = 0;
    inline static DWORD registrationFlags = 0;
    inline static bool failRegistration = false;
    inline static RAWINPUT primary{};
    inline static HWND testForeground=nullptr;
    static BOOL WINAPI SetTestForeground(HWND hwnd) { testForeground=hwnd; return TRUE; }
    static HWND WINAPI GetTestForeground() { return testForeground; }
    static BOOL WINAPI DoNotShowWindow(HWND,int) { return TRUE; }
    static BOOL WINAPI DenyForeground(HWND) { return FALSE; }

    static UINT WINAPI ReadOne(HRAWINPUT, UINT command, LPVOID output, PUINT size, UINT headerSize) {
        Check(command == RID_INPUT && headerSize == sizeof(RAWINPUTHEADER) && *size >= sizeof(RAWINPUT), "Primary report read must use the native layout");
        std::memcpy(output, &primary, sizeof(primary)); *size = sizeof(primary); return sizeof(primary);
    }
    static bool Responsive(InputEngine& engine) {
        DWORD_PTR result = 0;
        return SendMessageTimeoutW(engine.inputHwnd_, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &result) != 0;
    }
    static BOOL WINAPI Register(PCRAWINPUTDEVICE devices, UINT count, UINT size) {
        Check(count == 1 && size == sizeof(RAWINPUTDEVICE) && devices[0].usUsagePage == 1 && devices[0].usUsage == 2,
              "Capture mode must only change mouse registration");
        if (failRegistration) { SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
        registrationFlags = devices[0].dwFlags;
        return TRUE;
    }

    static void EnableTestCapture(InputEngine& engine) {
        engine.initialized_ = true;
        engine.rawDeviceRegistrar_ = &Register;
        failRegistration = false;
        Check(engine.SetRawCapture(true), "Test raw capture must enable");
    }
    static UINT WINAPI Read(PRAWINPUT output, PUINT size, UINT headerSize) {
        Check(headerSize == sizeof(RAWINPUTHEADER), "Buffered read header size is incorrect");
        if (forcedError) { SetLastError(forcedError); return UINT_MAX; }
        if (nextBatch == batches.size()) return 0;
        const auto& bytes = batches[nextBatch];
        if (*size < bytes.size()) {
            *size = static_cast<UINT>(bytes.size());
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return UINT_MAX;
        }
        std::memcpy(output, bytes.data(), bytes.size());
        *size = static_cast<UINT>(bytes.size());
        return counts[nextBatch++];
    }

    static void Run() {
        auto engine = std::make_unique<InputEngine>();
        engine->running_ = true;
        engine->rawBufferReader_ = &Read;
        batches.clear(); counts.clear(); nextBatch = 0; forcedError = 0;
        // One second of two 8 kHz mice, in 250 batches of 64 reports.
        for (int batch = 0; batch < 250; ++batch) {
            std::vector<BYTE> bytes(64 * sizeof(RAWINPUT));
            for (int i = 0; i < 64; ++i) {
                RAWINPUT raw{};
                raw.header.dwType = RIM_TYPEMOUSE;
                raw.header.dwSize = sizeof(raw);
                raw.header.hDevice = reinterpret_cast<HANDLE>(uintptr_t(1 + i % 2));
                raw.data.mouse.lLastX = batch * 64 + i + 1;
                raw.data.mouse.lLastY = -raw.data.mouse.lLastX;
                std::memcpy(bytes.data() + i * sizeof(raw), &raw, sizeof(raw));
            }
            batches.push_back(std::move(bytes)); counts.push_back(64);
        }
        while (nextBatch != batches.size()) Check(engine->DrainRawInput(), "Buffered drain failed");
        Check(engine->DrainRawInput(), "Empty queue must succeed");
        size_t received = 0;
        int64_t previous = 0;
        engine->ProcessEvents([&](const MouseEvent& e) {
            Check(e.deltaX == received + 1 && e.deltaY == -e.deltaX, "Buffered reports must not be summed, lost or duplicated");
            Check(e.deviceHandle == reinterpret_cast<HANDLE>(uintptr_t(1 + received % 2)), "Mouse identity must be preserved");
            Check(e.timestamp >= previous && (received % 64 == 0 || e.timestamp == previous),
                  "A batch must share a read timestamp, with ordered batches");
            previous = e.timestamp; ++received;
        }, engine->GetBufferSize());
        const auto stats = engine->GetCaptureDiagnostics();
        Check(received == 16000 && stats.packets == 16000 && stats.groupedPackets == 16000 &&
              stats.maxBatch == 64 && stats.droppedEvents == 0 && stats.readErrors == 0,
              "Buffered diagnostics must account for every report");
        Push(*engine, {nullptr, 0, 1, 0});
        const auto drained = engine->ProcessEvents([&](const MouseEvent& e) { Push(*engine, e); });
        Check(drained == 1 && engine->GetBufferSize() == 1, "Newly queued events must not extend the current UI drain");
        engine->ProcessEvents([](const MouseEvent&) {});
        primary = {}; primary.header.dwType = RIM_TYPEMOUSE; primary.header.dwSize = sizeof(primary);
        primary.data.mouse.lLastX = 42; primary.header.hDevice = reinterpret_cast<HANDLE>(uintptr_t(2));
        engine->rawDataReader_ = &ReadOne;
        Check(engine->ReadRawInput(nullptr), "The report removed by GetMessage must be read separately");
        Check(engine->ProcessEvents([](const MouseEvent& e) { Check(e.deltaX == 42 && e.deviceHandle == reinterpret_cast<HANDLE>(uintptr_t(2)), "Primary report must preserve data"); }) == 1,
              "The primary report must appear exactly once");

        // A larger variable-size non-mouse record requires a retry and must be skipped.
        batches = {std::vector<BYTE>(70000)}; counts = {1}; nextBatch = 0;
        RAWINPUTHEADER header{}; header.dwType = RIM_TYPEHID; header.dwSize = 70000;
        std::memcpy(batches[0].data(), &header, sizeof(header));
        Check(engine->DrainRawInput() && nextBatch == 1 && engine->eventBuffer_.empty(),
              "The buffer must grow and retry without treating HID data as mouse movement");
        Check(engine->GetCaptureDiagnostics().readErrors == 0, "A successful resize is not a read failure");

        forcedError = ERROR_ACCESS_DENIED;
        Check(!engine->DrainRawInput(), "Read failures must be reported");
        Check(engine->GetCaptureDiagnostics().readErrors == 1 &&
              engine->GetCaptureDiagnostics().lastError == ERROR_ACCESS_DENIED, "Read errors must be counted");
        forcedError = 0;
        batches = {std::vector<BYTE>(sizeof(RAWINPUTHEADER))}; counts = {1}; nextBatch = 0;
        header.dwType = RIM_TYPEMOUSE; header.dwSize = sizeof(RAWINPUTHEADER);
        std::memcpy(batches[0].data(), &header, sizeof(header));
        Check(!engine->DrainRawInput(), "Truncated mouse records must be rejected");
        Check(engine->GetCaptureDiagnostics().lastError == ERROR_INVALID_DATA, "Malformed batches must be diagnosed");

        RAWINPUT raw{}; raw.header.dwType = RIM_TYPEMOUSE; raw.header.dwSize = sizeof(raw);
        Check(engine->ProcessRawBatch(reinterpret_cast<BYTE*>(&raw), sizeof(raw), 1, 100), "Zero movement is valid");
        Check(engine->eventBuffer_.empty(), "Zero movement must not change the saved movement stream");
        raw.data.mouse.lLastX = 7;
        engine->running_ = false;
        Check(engine->ProcessRawBatch(reinterpret_cast<BYTE*>(&raw), sizeof(raw), 1, 101), "Stopped input must drain");
        Check(engine->eventBuffer_.empty(), "Stopped input must not queue events");
        engine->running_ = true;
        EnableTestCapture(*engine);
        Check(registrationFlags == (RIDEV_INPUTSINK | RIDEV_NOLEGACY) && engine->GetCaptureDiagnostics().legacySuppressed,
              "Raw capture must suppress only legacy mouse input and record the mode");
        raw.data.mouse.lLastX = 0;
        raw.data.mouse.usButtonFlags = RI_MOUSE_LEFT_BUTTON_DOWN;
        Check(engine->ProcessRawBatch(reinterpret_cast<BYTE*>(&raw), sizeof(raw), 1, 102), "Stationary stop click must parse");
        Check(engine->eventBuffer_.empty() && engine->TakeStopClick() && !engine->TakeStopClick(),
              "A stop click must be delivered once without a movement event");
        failRegistration = true;
        Check(!engine->SetRawCapture(false) && engine->IsRawCapture(), "Failed restoration must not report success");
        failRegistration = false;
        Check(engine->SetRawCapture(false) && registrationFlags == RIDEV_INPUTSINK && !engine->IsRawCapture(),
              "Stopping must restore ordinary mouse controls");
        Check(engine->ProcessRawBatch(reinterpret_cast<BYTE*>(&raw), sizeof(raw), 1, 103) && !engine->TakeStopClick(),
              "Ordinary UI clicks must not request a capture stop");
        raw.data.mouse.lLastX = 7;
        raw.data.mouse.usButtonFlags = 0;
        while (engine->eventBuffer_.push({nullptr, 0, 1, 0})) {}
        Check(engine->ProcessRawBatch(reinterpret_cast<BYTE*>(&raw), sizeof(raw), 1, 102), "A full ring must not block capture");
        Check(engine->GetCaptureDiagnostics().droppedEvents == 1, "Ring overflow must be counted");
        engine.reset();
        // Exercise actual registration, idle waiting and shutdown without a visible window.
        engine = std::make_unique<InputEngine>();
        engine->rawDeviceRegistrar_ = &Register;
        failRegistration = true;
        Check(!engine->Initialize() && engine->GetCaptureDiagnostics().lastError == ERROR_ACCESS_DENIED &&
              !engine->inputThread_.joinable(), "Startup failure must preserve the Windows error and join the worker");
        failRegistration = false;
        engine->rawDeviceRegistrar_ = &RegisterRawInputDevices;
        Check(engine->Initialize() && engine->Start(), "Buffered input thread must initialize");
        auto registeredFlags = []() {
            RAWINPUTDEVICE devices[4]{};
            UINT count = 4;
            const UINT found = GetRegisteredRawInputDevices(devices, &count, sizeof(RAWINPUTDEVICE));
            Check(found != UINT_MAX, "Windows registration query failed");
            for (UINT i = 0; i < found; ++i)
                if (devices[i].usUsagePage == 1 && devices[i].usUsage == 2) return devices[i].dwFlags;
            throw std::runtime_error("Mouse registration not found");
        };
        Check(engine->SetRawCapture(true) && registeredFlags() == (RIDEV_INPUTSINK | RIDEV_NOLEGACY),
              "Windows must accept raw-only mouse registration");
        Check(engine->SetRawCapture(false) && registeredFlags() == RIDEV_INPUTSINK,
              "Windows must restore ordinary mouse registration");
        // Exercise the real input-thread target switch without showing a window
        // or taking focus from the user's active application.
        engine->windowShower_=&DoNotShowWindow;
        engine->foregroundGetter_=&GetTestForeground;
        engine->foregroundSetter_=&SetTestForeground;
        LARGE_INTEGER start; QueryPerformanceCounter(&start);
        Check(engine->BeginForegroundTest(start.QuadPart),"Foreground target switch must succeed");
        const HWND target=engine->ForegroundTestWindow();
        Check(target && target!=engine->inputHwnd_ &&
            GetWindowThreadProcessId(target,nullptr)==GetWindowThreadProcessId(engine->inputHwnd_,nullptr),
            "Both capture targets must retain the same input thread");
        auto registeredTarget=[]() {
            RAWINPUTDEVICE devices[4]{}; UINT count=4;
            Check(GetRegisteredRawInputDevices(devices,&count,sizeof(RAWINPUTDEVICE))!=UINT_MAX,"Read registration target");
            for (UINT i=0;i<count;++i) if (devices[i].usUsagePage==1 && devices[i].usUsage==2) return devices[i].hwndTarget;
            return HWND(nullptr);
        };
        Check(registeredTarget()==target && registeredFlags()==RIDEV_INPUTSINK,"Foreground test must change only the registration target");
        Check(engine->SetRawCapture(true) && registeredTarget()==target,"Raw capture changes must retain the test target");
        SendMessageW(target,WM_KEYDOWN,VK_ESCAPE,0);
        Check(engine->TakeStopClick(),"Escape in the test window must request stop");
        SendMessageW(target,WM_ACTIVATE,WA_INACTIVE,0);
        Check(engine->TakeStopClick(),"Leaving the test window must request stop");
        SendMessageW(target,WM_CLOSE,0,0);
        Check(engine->TakeStopClick() && IsWindow(target),"Closing the test window must request stop without destroying the input thread");
        Check(engine->EndForegroundTest() && !engine->ForegroundTestWindow() && registeredTarget()==engine->inputHwnd_,"Stop must restore the hidden target");
        engine->foregroundSetter_=&DenyForeground; testForeground=nullptr;
        Check(!engine->BeginForegroundTest(start.QuadPart) && !engine->ForegroundTestWindow() && registeredTarget()==engine->inputHwnd_,
            "Denied activation must roll back capture registration");
        Check(engine->SetRawCapture(false),"Tests must restore normal mouse controls");
        Sleep(20);
        engine.reset();
        std::cout << "Buffered capture: 16000 reports preserved; resize, errors, overflow and shutdown passed.\n";
    }
};

struct AppRegressionAccess {
    static void RunCaptureTest() {
        App app; app.inputEngine_=std::make_unique<InputEngine>(); app.deviceManager_=std::make_unique<DeviceManager>();
        app.StartRecording(); app.currentSession_.captureTestMode=2;
        app.currentSession_.startTimestamp-=19*app.qpcFrequency_;
        app.currentSession_.eventsA.push_back({nullptr,app.currentSession_.startTimestamp+100,3,4});
        Check(app.liveTimesA_.empty(),"Capture-only test starts without plot data");
        app.Update();
        Check(app.state_==AppState::Ready && !app.autoRankPending_,"Timed test must stop and skip ranking");
        Check(app.currentSession_.captureTestMode==2 && app.currentSession_.eventsA.size()==1 && app.liveVelocitiesA_.front()==5,
              "Stopping capture-only mode must rebuild plots without changing saved events");
        std::vector<MouseEvent> events={{nullptr,1000,1,0},{nullptr,2000,1,0},{nullptr,2000,1,0},{nullptr,3000,1,0}};
        Check(Analyzer::EventRateInRange(events,0,1000,1000,2000)==2,"Test rates count duplicate timestamps and exclude the starting boundary");
        Check(Analyzer::EventRateInRange(events,0,1000,1000,1000)==0,"Empty rate windows must be safe");
        ImGui::CreateContext(); auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize=ImVec2(1280,900); io.DeltaTime=1.f/60;
        unsigned char* pixels; int w,h; io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
        for (int i=0;i<2;++i) {
            ImGui::NewFrame(); ImGui::SetNextWindowSize(ImVec2(1200,600)); ImGui::Begin("Capture test summary"); ImGui::TextUnformatted("Controls"); app.RenderCaptureTest(); ImGui::End(); ImGui::Render();
            Check(ImGui::GetDrawData()->TotalVtxCount>0,"Capture test summary must render");
        }
        ImGui::DestroyContext();
    }

    static void CheckPlotProcessing() {
        App app;
        auto& session = app.currentSession_;
        session.qpcFrequency = 1000;
        session.endTimestamp = 1000000000000;
        session.eventsA = {{nullptr, 0, 2, 0}, {nullptr, session.endTimestamp, 0, -4}};
        app.RebuildPlotData();
        app.SetMovementView(App::MovementView::Reports);
        app.enableGapInterpolation_ = true;
        for (int mode : {0, 1}) {
            app.plotMode_ = mode;
            const auto& curve = app.PrepareMovementPlot(false);
            const auto& times = curve.times;
            Check(times.size() > 2 && times.size() <= 102 && times.front() == 0 && times.back() == 1e12 &&
                  std::is_sorted(times.begin(), times.end()), "Long gaps must use bounded, ordered plot points");
            Check(curve.values.front() == 2 && curve.values[1] == 0, "Gap filling must preserve event values");
            if (mode == 0) Check(curve.values.back() == 4 && curve.y.empty(), "Expected magnitude after gap");
            else Check(curve.values.back() == 0 && curve.y.size() == times.size() && curve.y.back() == -4 &&
                       curve.y[1] == 0, "Both axes must use the same gap boundaries");
            const auto builds = curve.builds;
            Check(app.PrepareMovementPlot(false).builds == builds, "Both plot modes must reuse cached data");
            app.gapSampleIntervalMs_ = 0;
            Check(app.PrepareMovementPlot(false).times.size() == 2, "Invalid gap spacing must skip interpolation");
            app.gapSampleIntervalMs_ = 1;
        }

        session.eventsB = {{nullptr, 0, 1, -3}, {nullptr, 1, 3, 5}, {nullptr, 2, 8, 7}};
        app.RebuildPlotData();
        app.enableYScaleB_ = true;
        app.yScaleB_ = 2;
        app.enableSmoothing_ = true;
        app.smoothingSamples_ = 2;
        const auto& samples = app.PrepareMovementPlot(true);
        Check(samples.values == std::vector<double>{2, 4, 11} && samples.y == std::vector<double>{-6, 2, 12},
              "An even sample window must use exactly its width on both scaled axes");
        app.smoothingMode_ = 1;
        app.smoothingTimeMs_ = 2;
        const auto& timed = app.PrepareMovementPlot(true);
        Check(timed.times == std::vector<double>{0.5, 2} && timed.values == std::vector<double>{4, 16} &&
              timed.y == std::vector<double>{2, 14}, "Both axes must use identical time windows");
        app.plotMode_ = 0;
        Check(app.PrepareMovementPlot(true).y.empty(), "Changing plot mode must invalidate the cache");
    }

    static void CheckMovementCache(const RecordingSession& session) {
        App app; app.currentSession_=session; app.RebuildPlotData();
        Check(!app.showLibrary_ && !app.highlightLatencyMatch_,"Startup must show recording with highlights off");
        const auto original=MouseLibrary::RecordingKey(app.currentSession_);
        const auto& curve=app.PrepareMovementPlot(false);
        Check(!curve.times.empty() && curve.times.size()<session.eventsA.size(),"Default comparison must draw a smooth rate curve");
        const auto builds=curve.builds;
        for (int i=0;i<100;++i) app.PrepareMovementPlot(false);
        Check(app.movementA_.builds==builds,"Unchanged movement curves must not be rebuilt while panning");
        // The default graph must track the result being inspected and preserve
        // the time of each mouse on the original common clock.
        app.latencyFit_ = Analyzer::FitLatency(session);
        app.dataAgeFit_ = Analyzer::FitLatency(session, 4, LatencyBinning::Arrival);
        Check(app.latencyFit_.valid && app.dataAgeFit_.valid, "Expected two fits for the plot test");
        const auto& arrival = app.PrepareMovementPlot(true);
        const double originalFirst = arrival.values.front();
        const auto firstTime = (session.eventsB.front().timestamp - session.startTimestamp) * 1000.0 / session.qpcFrequency;
        Check(std::abs(arrival.times.front() - firstTime) < 1e-9 && !arrival.key.weighted,
              "Smooth display must retain B's original time and default to Data age");
        app.matchView_ = 1;
        const auto& pipeline = app.PrepareMovementPlot(true);
        Check(pipeline.key.weighted && pipeline.values.front() != originalFirst,
              "Selecting Pipeline must rebuild the curve with interval weighting");
        app.SetMovementView(App::MovementView::Reports);
        app.ApplyAutoScaleB();
        Check(app.movementView_ == App::MovementView::Reports && !app.enableYScaleB_,
              "Analyzing raw reports must preserve timestamps and raw amplitudes");
        const auto& raw=app.PrepareMovementPlot(false);
        Check(raw.times==app.liveTimesA_ && raw.values==app.liveVelocitiesA_,"Raw reports must remain available without smoothing");
        app.enableYScaleB_=true; app.yScaleB_=2;
        const auto& b=app.PrepareMovementPlot(true);
        Check(b.values.front()==2*app.liveVelocitiesB_.front(),"Cached B must use the current scale");
        app.yScaleB_=3;
        Check(app.PrepareMovementPlot(true).values.front()==3*app.liveVelocitiesB_.front(),"Scale changes must invalidate cached B");
        Check(MouseLibrary::RecordingKey(app.currentSession_)==original,"Display preparation must preserve recorded events");
        auto changed=session; changed.eventsA[0].deltaX+=100;
        app.currentSession_=changed; app.RebuildPlotData();
        Check(app.PrepareMovementPlot(false).values.front()==app.liveVelocitiesA_.front(),"Loading an equal-length recording must invalidate the cache");
        app.state_=AppState::Recording;
        app.movementA_.updatedAt=std::chrono::steady_clock::now();
        const auto liveBuilds=app.movementA_.builds;
        auto extra=app.currentSession_.eventsA.back(); ++extra.timestamp;
        app.currentSession_.eventsA.push_back(extra);
        app.liveTimesA_.push_back(app.liveTimesA_.back()+0.001); app.liveVelocitiesA_.push_back(123);
        app.PrepareMovementPlot(false);
        Check(app.movementA_.builds==liveBuilds,"Live event changes must reuse a recent display cache");
        app.enableSmoothing_=true; app.PrepareMovementPlot(false);
        Check(app.movementA_.builds==liveBuilds+1,"Display setting changes must bypass the live throttle");
        ++extra.timestamp; app.currentSession_.eventsA.push_back(extra);
        app.liveTimesA_.push_back(app.liveTimesA_.back()+0.001); app.liveVelocitiesA_.push_back(124);
        app.state_=AppState::Ready; app.PrepareMovementPlot(false);
        Check(app.movementA_.key.events==app.currentSession_.eventsA.size(),"Stopping must display every final event immediately");
    }
    static void RunLibrary(RecordingSession session, const std::filesystem::path& directory) {
        App app;
        app.deviceManager_=std::make_unique<DeviceManager>(); app.dataStore_=std::make_unique<DataStore>();
        app.libraryPath_=directory/L"mice.json";
        const auto a=app.mouseLibrary_.AddMouse("Reference"), b=app.mouseLibrary_.AddMouse("Test");
        const auto sa=app.mouseLibrary_.AddSetup(a,"Wired",0,"Default"), sb=app.mouseLibrary_.AddSetup(b,"Wireless",0,"Performance mode");
        session.mouseA=app.mouseLibrary_.Identity(sa,"reference-interface"); session.mouseB=app.mouseLibrary_.Identity(sb,"test-interface");
        // Use real QPC coordinates to exercise bounded detection while recording.
        auto live=session; LARGE_INTEGER now, frequency; QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&now);
        const auto last=(std::max)(live.eventsA.back().timestamp,live.eventsB.back().timestamp);
        for (auto* events : {&live.eventsA,&live.eventsB}) for (auto& event : *events)
            event.timestamp=now.QuadPart+static_cast<int64_t>((event.timestamp-last)*frequency.QuadPart/live.qpcFrequency);
        live.qpcFrequency=static_cast<double>(frequency.QuadPart);
        app.currentSession_=live;
        const auto setupsBefore=app.mouseLibrary_.Setups().size();
        app.DetectLiveRates();
        Check(app.currentSession_.mouseA.pollingHz==8000 && app.currentSession_.mouseB.pollingHz==4000,
              "Live recording must detect each mouse rate independently");
        Check(app.mouseLibrary_.Setups().size()==setupsBefore,"Live detection must not create library entries");
        app.currentSession_.eventsA.clear(); app.currentSession_.eventsB.clear(); app.lastRateDetection_=0;
        app.DetectLiveRates();
        Check(app.currentSession_.mouseA.pollingHz==8000 && app.currentSession_.mouseB.pollingHz==4000,
              "Pauses must retain the highest rate detected in this recording");
        app.CaptureMouseIdentity();
        Check(app.currentSession_.mouseA.pollingHz==0 && app.currentSession_.mouseB.pollingHz==0,
              "A new recording must reset the previous rate");
        app.currentSession_=session; app.RebuildPlotData(); app.DetectSessionRates();
        Check(app.currentSession_.mouseA.pollingHz==8000 && app.currentSession_.mouseB.pollingHz==4000,
              "Recording completion must split detected rates into separate setups");
        const auto detectedA=app.currentSession_.mouseA.setupId;
        app.currentSession_.mouseA=app.mouseLibrary_.Identity(app.currentSession_.mouseB.setupId,"reference-interface");
        app.DetectSessionRates();
        Check(app.currentSession_.mouseA.pollingHz==8000,
              "Choosing a saved identity must not override this recording's measured Hz");
        Check(app.mouseLibrary_.BoundSetup("reference-interface").empty(),
              "Relabeling an old recording must not change live device bindings");
        app.currentSession_.mouseA=app.mouseLibrary_.Identity(detectedA,"reference-interface");
        app.StartLatencyAnalysis();
        Check(app.latencyTask_.wait_for(std::chrono::seconds(5))==std::future_status::ready,"Library analysis must finish");
        app.PollLatencyAnalysis();
        Check(app.latencyFit_.valid && app.dataAgeFit_.valid,"Library analysis must produce both latency results");
        Check(app.mouseLibrary_.Comparisons().size()==2 && app.runsToKeep_.size()==1 &&
              app.mouseLibrary_.Comparisons()[0].method==LatencyMethod::Pipeline && app.mouseLibrary_.Comparisons()[1].method==LatencyMethod::DataAge,
              "Valid named analysis must queue the pipeline and data age results with one recording");
        app.StartLatencyAnalysis();
        Check(app.latencyTask_.wait_for(std::chrono::seconds(5))==std::future_status::ready,"Repeated library analysis must finish");
        app.PollLatencyAnalysis();
        Check(app.mouseLibrary_.Comparisons().size()==2 && app.runsToKeep_.size()==2 &&
              MouseLibrary::RecordingKey(app.runsToKeep_.back())==MouseLibrary::RecordingKey(app.runsToKeep_.front()),
              "Re-analysing a saved run must update both results without adding weight");
        app.runsToKeep_.pop_back(); // Same recording queued twice; keep the counts below unchanged.
        const auto key=MouseLibrary::RecordingKey(app.currentSession_);
        // A second accepted run can arrive before the first save finishes.
        ++app.currentSession_.endTimestamp;
        app.SaveComparison();
        const auto secondKey=MouseLibrary::RecordingKey(app.currentSession_);
        const auto blocked=directory/L"blocked";
        { std::ofstream output(blocked); output<<"Not a directory"; }
        app.libraryPath_=blocked/L"mice.json";
        app.PollLibrarySave(); app.librarySaveTask_.wait(); app.PollLibrarySave();
        Check(app.librarySaveFailed_ && app.runsToKeep_.size()==2 && !std::filesystem::exists(directory/L"mice.json"),
              "A failed save must keep pending recordings and must not publish a library that refers to unsaved files");
        app.libraryPath_=directory/L"mice.json"; app.librarySaveFailed_=false;
        for (int attempt=0;attempt<5 && (app.libraryDirty_ || !app.runsToKeep_.empty() || app.librarySaveTask_.valid());++attempt) {
            app.PollLibrarySave(); if (app.librarySaveTask_.valid()) app.librarySaveTask_.wait();
        }
        Check(!app.librarySaveFailed_ && app.runsToKeep_.empty(),"Background library persistence must complete");
        Check(std::filesystem::exists(directory/L"Runs"/(key+".json")),"Ranked run must survive outside the autosave folder");
        Check(std::filesystem::exists(directory/L"Runs"/(secondKey+".json")),"All pending comparison recordings must be saved before the library");
        app.deviceManager_->StartAssigningMouseA();
        app.showPlotWindow_ = false;
        app.OpenRankedRun(key);
        Check(!app.deviceManager_->IsAssigning() && app.showPlotWindow_ && app.fitMovementView_,
              "Opening a retained run must cancel assignment and show the plot");
        Check(app.currentSession_.mouseB.name=="Test" && app.currentSession_.mouseB.pollingHz==4000,"Opening a retained run must restore identities");
        ImGui::CreateContext(); ImPlot::CreateContext();
        auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.DisplaySize=ImVec2(1280,1000); io.DeltaTime=1.f/60;
        unsigned char* pixels; int width,height; io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
        for (int frame=0;frame<4;++frame) {
            app.libraryPage_=frame/2;
            ImGui::NewFrame(); ImGui::SetNextWindowSize(ImVec2(1280,1000)); ImGui::Begin("Library UI");
            app.RenderMouseLibrary(); ImGui::End(); ImGui::Render();
            Check(ImGui::GetDrawData()->TotalVtxCount>0,"Mouse library page must render without a GPU");
        }
        auto* rankingWindow=ImGui::FindWindowByName("Library UI");
        auto renderRankings=[&](const char* activate) {
            if (activate) ImGui::ActivateItemByID(rankingWindow->GetID(activate));
            ImGui::NewFrame(); ImGui::Begin("Library UI"); app.RenderMouseLibrary(); ImGui::End(); ImGui::Render();
        };
        app.rankingFilter_.count=1;
        renderRankings("Latest");
        Check(app.rankingFilter_.mode==RankingFilter::Latest && app.savedRuns_.size()==2 &&
              std::count_if(app.countedFor_.begin(),app.countedFor_.end(),[](auto mask){return mask!=0;})==1,
              "Latest must limit the ranking and preserve the full history");
        renderRankings("Best");
        Check(app.rankingFilter_.mode==RankingFilter::Best && !app.libraryDirty_,"Best is a view setting only");
        renderRankings("All");
        Check(app.rankingFilter_.mode==RankingFilter::All && app.ranking_.front().recordings==2,
              "All must restore the full ranking");
        renderRankings("##Library filter");
        io.AddInputCharactersUTF8("wireless");
        renderRankings(nullptr);
        const auto tableId=ImGui::GetIDWithSeed("Mouse ranking",nullptr,rankingWindow->GetID(1));
        auto* table=ImGui::TableFindByID(tableId);
        Check(table && table->CurrentRow==2,"The filter initially keeps the reference row");
        renderRankings("Keep reference row");
        Check(table->CurrentRow==1,"Filtering for wireless must allow hiding the wired row");
        renderRankings("Keep reference row");
        renderRankings("Clear");
        app.deleteKind_="mouse"; app.deleteId_=a; app.deleteLabel_="Reference";
        ImGui::NewFrame(); ImGui::Begin("Delete UI"); app.RenderLibraryDelete(); ImGui::End(); ImGui::Render();
        Check(app.mouseLibrary_.FindMouse(a)!=nullptr,"Opening delete confirmation must not delete data");
        app.deleteKind_.clear();
        MouseDevice previewDevice{}; previewDevice.path=L"test-interface"; previewDevice.name=L"Test device";
        for (int frame=0;frame<2;++frame) {
            ImGui::NewFrame(); ImGui::SetNextWindowSize(ImVec2(1280,1000)); ImGui::Begin("Link UI");
            ImGui::PushID("Reference A"); ImGui::OpenPopup("Link this device"); ImGui::PopID();
            app.RenderDeviceBinding("Reference A",&previewDevice);
            ImGui::End(); ImGui::Render();
            Check(ImGui::GetDrawData()->TotalVtxCount>0,"Device link dialog must render");
        }
        ImPlot::DestroyContext(); ImGui::DestroyContext();
        std::filesystem::remove(directory/L"Runs"/(key+".json")); std::filesystem::remove(directory/L"Runs"/(secondKey+".json"));
        std::filesystem::remove(directory/L"Runs"); std::filesystem::remove(blocked);
        std::filesystem::remove(directory/L"mice.json");
    }
    static void RunSoak(const RecordingSession& session, int seconds) {
        WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"RLA_SoakWindow";
        RegisterClassW(&wc);
        HWND window = CreateWindowW(wc.lpszClassName,L"RLA regression",WS_OVERLAPPEDWINDOW,0,0,1280,900,nullptr,nullptr,wc.hInstance,nullptr);
        Check(window != nullptr, "Soak window must initialize");
        {
            App app; Check(app.Initialize(window,1280,900), "Soak app must initialize");
            if (app.libraryLock_) { ReleaseMutex(app.libraryLock_); CloseHandle(app.libraryLock_); app.libraryLock_=nullptr; }
            app.libraryReadOnly_=true;
            ImGui::GetIO().IniFilename=nullptr;
            app.currentSession_=session; app.RebuildPlotData(); app.state_=AppState::Ready; app.showLibrary_=false;
            app.mouseLibrary_.autoRank=false; // Soak tests must not change the user's library.
            app.ApplyAutoScaleB(); app.StartLatencyAnalysis();
            const auto start=std::chrono::steady_clock::now(); int reported=-1; size_t frames=0;
            while (std::chrono::steady_clock::now()-start<std::chrono::seconds(seconds)) {
                MSG message{};
                PumpWindowMessages(message,[](MSG& msg,UINT first,UINT last){return PeekMessageW(&msg,nullptr,first,last,PM_REMOVE)!=0;},
                    [](MSG& msg){TranslateMessage(&msg); DispatchMessageW(&msg);});
                app.Update(); app.Render(); ++frames;
                const int elapsed=static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-start).count());
                if (elapsed/30 != reported) {
                    reported=elapsed/30;
                    app.OnResize(reported%2 ? 1200 : 1280,900);
                    Check(app.latencyFit_.valid || app.latencyTask_.valid(),"Replay latency analysis must produce a result");
                    Check(InputEngineRegressionAccess::Responsive(*app.inputEngine_), "Capture thread stopped responding during soak");
                    std::cout << "Soak " << elapsed << " s, " << frames << " frames, input responsive.\n" << std::flush;
                }
                Sleep(16); // UI test pacing only; the capture thread has no sleep.
            }
        }
        DestroyWindow(window); UnregisterClassW(wc.lpszClassName,wc.hInstance);
        std::cout << "Soak completed successfully.\n";
    }
    static void RunLatency(const RecordingSession& session) {
        App app;
        app.currentSession_ = session;
        app.RebuildPlotData();
        app.StartLatencyAnalysis();
        Check(app.latencyTask_.valid(), "Latency analysis must start in the background");
        Check(app.latencyTask_.wait_for(std::chrono::seconds(5)) == std::future_status::ready, "Latency worker must finish");
        app.PollLatencyAnalysis();
        Check(app.latencyFit_.valid && app.dataAgeFit_.valid, "Completed latency analysis must reach the UI with both results");
        Check(app.latencyFit_.binning==LatencyBinning::TimeWeighted && app.dataAgeFit_.binning==LatencyBinning::Arrival,
              "Pipeline and data age must use their own bin rules");
        ImGui::CreateContext(); ImPlot::CreateContext();
        auto& io = ImGui::GetIO(); io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 1000); io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels; int width, height; io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        Check(app.selectedLatencyMatch_>=0,"Analysis must select a match for inspection");
        app.selectedLatencyMatch_ = 0; app.focusLatencyMatch_ = true; app.highlightLatencyMatch_=true;
        const auto match = app.MatchFit().matches.front();
        for (int frame=0; frame<2; ++frame) {
            ImGui::NewFrame(); ImGui::SetNextWindowSize(ImVec2(1280, 1000)); ImGui::Begin("Latency UI");
            app.RenderPlotPanel(); ImGui::End(); ImGui::Render();
            Check(ImGui::GetDrawData()->TotalVtxCount > 0, "Latency markers must render");
        }
        auto& plots = ImPlot::GetCurrentContext()->Plots;
        Check(plots.GetBufSize() == 1, "Latency uses the movement plot");
        const auto* plot = plots.GetByIndex(0);
        Check(plot->Axes[ImAxis_X1].Range.Contains(match.timeA) && plot->Axes[ImAxis_X1].Range.Contains(match.timeB) &&
              plot->Axes[ImAxis_X1].Range.Size() < 50, "Selected match must center the movement plot");

        // Exercise the real page controls without a desktop, GPU, or input thread.
        app.deviceManager_ = std::make_unique<DeviceManager>();
        app.inputEngine_ = std::make_unique<InputEngine>();
        app.state_ = AppState::Ready;
        const auto key = MouseLibrary::RecordingKey(app.currentSession_);
        auto renderPage = [&](const char* title) {
            for (int frame = 0; frame < 5; ++frame) {
                ImGui::NewFrame();
                app.RenderMainWindow();
                ImGui::Render();
            }
            auto* root = ImGui::FindWindowByName("RLA Main");
            Check(root && root->Active && root->ScrollMax.y == 0, "Navigation and status must stay fixed");
            for (auto* child : root->DC.ChildWindows)
                if (child->Active && child->ChildId == root->GetID(title)) return child;
            throw std::runtime_error(std::string("Page not rendered: ") + title);
        };
        for (auto size : {ImVec2(1280,720), ImVec2(640,480)}) {
            io.DisplaySize = size;
            auto* page = renderPage("Recording page");
            Check(page->ScrollMax.y == 0 && page->ScrollMax.x == 0, "Results and graph must fit the recording page");
        }
        auto* recording = renderPage("Recording page");
        ImGui::ActivateItemByID(recording->GetID("Review / save result"));
        auto* rankings = renderPage("Rankings page");
        Check(app.showLibrary_ && app.libraryPage_ == 1 && !app.reviewResult_ &&
              rankings->StateStorage.GetInt(rankings->GetID("Check recording labels and save result")) != 0,
              "Review must open the recording labels on the rankings page");
        app.libraryPage_ = 0;
        auto* library = renderPage("Library page");
        ImGui::ActivateItemByID(library->GetID("Assign mice"));
        renderPage("Recording page");
        Check(!app.showLibrary_ && app.showDevices_ && MouseLibrary::RecordingKey(app.currentSession_) == key,
              "Returning to device setup must preserve the open recording");
        app.ShowRecording(session);
        Check(!app.showDevices_ && app.showPlotWindow_, "Opening a recording must make space for the plot");
        app.ShowRecording({});
        auto* welcome = renderPage("Recording page");
        Check(welcome->ScrollMax.y == 0 && !welcome->DC.ChildWindows.empty(), "Initial setup must fit a small window");
        auto* setup = welcome->DC.ChildWindows.front();
        Check(setup->DC.ChildWindows.Size == 2, "Setup must show both device controls");
        auto* reference = setup->DC.ChildWindows.front();
        ImGui::ActivateItemByID(reference->GetID("Assign A"));
        renderPage("Recording page");
        Check(app.deviceManager_->IsAssigningMouseA(), "Assign A must start reference assignment");
        ImGui::ActivateItemByID(reference->GetID("Cancel"));
        renderPage("Recording page");
        Check(!app.deviceManager_->IsAssigning() && app.state_ == AppState::Idle, "Cancel must stop assignment");
        ImPlot::DestroyContext(); ImGui::DestroyContext();
        app.StartLatencyAnalysis();
        app.RebuildPlotData(); // Simulate loading a new recording while the worker runs.
        Check(app.latencyTask_.wait_for(std::chrono::seconds(5)) == std::future_status::ready, "Second latency worker must finish");
        app.PollLatencyAnalysis();
        Check(!app.latencyFit_.valid && app.latencyFit_.matches.empty() && !app.dataAgeFit_.valid && app.dataAgeFit_.matches.empty(),
              "Stale results must not reach a different recording");
        app.state_ = AppState::Recording;
        app.StartLatencyAnalysis();
        Check(!app.latencyTask_.valid(), "Analysis must not read a live recording");
        app.state_ = AppState::Ready;
    }

    static void RunComparison(const RecordingSession& session) {
        App app;
        app.currentSession_ = session;
        app.RebuildPlotData();
        app.ApplyAutoScaleB();
        Check(app.enableYScaleB_ && app.movementView_ == App::MovementView::Smooth,
              "Auto scale must preserve smooth comparison");
        Check(std::abs(app.yScaleB_ - 2.0f) < 0.08f, "Auto scale must reach the plot controls");
        app.SetMovementView(App::MovementView::Bins);
        app.timeWeightedBins_ = false;
        app.timeBinMs_ = 1.25f;
        app.ApplyAutoScaleB();
        Check(app.movementView_ == App::MovementView::Bins && !app.timeWeightedBins_ && app.timeBinMs_ == 1.25f,
              "Analysis must leave custom bins alone");
        app.SetMovementView(App::MovementView::Smooth);
        const float previous = app.yScaleB_;
        app.currentSession_.eventsB.clear();
        app.ApplyAutoScaleB();
        Check(app.yScaleB_ == previous, "A failed fit must preserve the previous scale");
        app.currentSession_ = session;

        // Exercise all plot modes without a GPU or real mouse input.
        ImGui::CreateContext();
        ImPlot::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280, 1000);
        io.DeltaTime = 1.0f / 60.0f;
        unsigned char* pixels; int width, height;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        for (int mode = 0; mode < 3; ++mode) {
            for (int frame = 0; frame < 2; ++frame) {
                ImGui::NewFrame();
                ImGui::SetNextWindowSize(ImVec2(1280, 1000));
                ImGui::Begin("Regression UI");
                app.plotMode_ = mode;
                app.SetMovementView(frame == 0 ? App::MovementView::Smooth : App::MovementView::Bins);
                app.timeWeightedBins_ = frame == 0;
                app.showInstantHz_ = true;
                app.RenderPlotPanel();
                ImGui::End();
                ImGui::Render();
                Check(ImGui::GetDrawData()->TotalVtxCount > 0, "Plot mode must produce UI geometry");
            }
        }
        app.currentSession_ = PauseSession();
        app.RebuildPlotData();
        app.plotMode_ = 2;
        auto findPlot = [](const char* title) -> ImPlotPlot* {
            auto& plots = ImPlot::GetCurrentContext()->Plots;
            // A single-rate view has a new cell ID. Prefer its newly created
            // plot over the inactive rate plot from the two-row layout.
            for (int i = plots.GetBufSize() - 1; i >= 0; --i) {
                auto* plot = plots.GetByIndex(i);
                if (std::string_view(plot->GetTitle()) == title) return plot;
            }
            return nullptr;
        };
        // Check the actual axes after drawing, including hiding a gap that
        // previously expanded the Y axis and resetting an excessively wide view.
        for (int variant = 0; variant < 3; ++variant) {
            app.showTimingGaps_ = variant == 0;
            app.timingFitPending_ = true;
            if (variant == 2) {
                auto* plot = findPlot("Time between events");
                Check(plot != nullptr, "Timing plot must exist");
                plot->Axes[ImAxis_X1].Range = ImPlotRange(-13000, 23000);
                plot->Axes[ImAxis_Y1].Range = ImPlotRange(-500, 1500);
            }
            for (int frame = 0; frame < 2; ++frame) {
                ImGui::NewFrame();
                ImGui::SetNextWindowSize(ImVec2(1280, 1000));
                ImGui::Begin("Regression UI");
                app.RenderPlotPanel();
                ImGui::End();
                ImGui::Render();
            }
            const auto* intervals = findPlot("Time between events");
            const auto* rates = findPlot("Movement event rate");
            Check(intervals && rates, "Both timing plots must render");
            for (const auto* plot : {intervals, rates}) {
                Check(plot->Axes[ImAxis_X1].Range.Min < 0 && plot->Axes[ImAxis_X1].Range.Max > 1450,
                      "Reset view must leave space around the recording");
            }
            Check(variant == 0 ? intervals->Axes[ImAxis_Y1].Range.Max >= 1000 : intervals->Axes[ImAxis_Y1].Range.Max < 20,
                  "Gap visibility and view reset must control interval axis fitting");
        }
        auto drawTiming = [&]() {
            for (int frame = 0; frame < 2; ++frame) {
                ImGui::NewFrame();
                ImGui::SetNextWindowSize(ImVec2(1280, 1000));
                ImGui::Begin("Regression UI");
                app.RenderPlotPanel();
                ImGui::End();
                ImGui::Render();
            }
        };
        // User panning must remain free on both axes, including below zero.
        for (const char* title : {"Time between events", "Movement event rate"}) {
            auto* plot = findPlot(title);
            plot->Axes[ImAxis_X1].SetRange(-500, 1800);
            plot->Axes[ImAxis_X1].PushLinks();
            plot->Axes[ImAxis_Y1].SetRange(-100, 2200);
        }
        drawTiming();
        for (const char* title : {"Time between events", "Movement event rate"}) {
            const auto* plot = findPlot(title);
            Check(plot->Axes[ImAxis_X1].Range.Min == -500 && plot->Axes[ImAxis_Y1].Range.Min == -100,
                  "Rendering must preserve manual panning below zero");
        }
        const float compactHeight = findPlot("Time between events")->PlotRect.GetHeight();
        app.showTimingSettings_ = app.showTimingSummary_ = true;
        drawTiming();
        Check(findPlot("Time between events")->PlotRect.GetHeight() < compactHeight - 30,
              "Hiding settings and summary must return space to the graphs");
        app.showTimingSettings_ = app.showTimingSummary_ = false;
        for (int graph : {1, 2, 0}) {
            app.timingGraph_ = graph;
            app.timingFitPending_ = true;
            drawTiming();
            if (graph != 0) {
                const auto* plot = findPlot(graph == 1 ? "Time between events" : "Movement event rate");
                std::cout << "Timing graph " << graph << ": compact=" << compactHeight << ", single=" << plot->PlotRect.GetHeight() << '\n';
                Check(plot->PlotRect.GetHeight() > compactHeight * 1.5f,
                      "A single timing graph must use the available height");
            }
        }
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
        app.RebuildPlotData();
        Check(!app.enableYScaleB_ && app.yScaleB_ == 1.0f && app.autoScaleMessage_.empty() && app.timingDirty_,
              "Loading a recording must clear old scale and timing state");
    }

    static void Run(const RecordingSession& session) {
        App app;
        app.currentSession_ = session;
        app.qpcFrequency_ = 10000000; // Deliberately differs from the imported recording.
        app.liveTimesA_ = { -123.0 };
        app.liveTimesB_ = { -123.0 };
        app.RebuildPlotData();
        Check(app.liveTimesA_.size() == 2 && app.liveTimesA_[0] == 1.0,
              "Loaded plot must replace stale data and use the saved frequency");
        Check(app.liveTimesB_.empty(), "Loading must clear stale Mouse B data");
        Check(std::abs(app.liveVelocitiesA_[0] - 500000.0) < 0.01,
              "Movement magnitude must not overflow");

        app.SetMovementView(App::MovementView::Bins);
        app.timeWeightedBins_ = false;
        app.enableSmoothing_ = false;
        app.timeBinMs_ = 1;
        const auto& bins = app.PrepareMovementPlot(false);
        Check(bins.times == std::vector<double>{1.5, 2.5}, "Time binning must use the saved frequency");
        Check(std::abs(bins.values[0] - 500000.0) < 0.01, "Binned magnitude must not overflow");

        app.deviceManager_ = std::make_unique<DeviceManager>();
        app.inputEngine_ = std::make_unique<InputEngine>();
        const auto mouse = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1));
        app.deviceManager_->StartAssigningMouseA();
        Check(!app.deviceManager_->ProcessEvent({nullptr, 0, 1000, 0}) && app.deviceManager_->IsAssigning(),
              "A missing device handle must not finish assignment");
        app.deviceManager_->ProcessEvent({mouse, 0, 1000, 0});
        app.deviceManager_->StartAssigningMouseB();
        app.analysisResult_.valid = true;
        app.StartRecording();
        Check(!app.deviceManager_->IsAssigning(), "Recording must cancel device assignment");
        Check(!app.analysisResult_.valid && app.currentSession_.eventsA.empty(),
              "Recording must reset previous results and events");
        Check(app.currentSession_.qpcFrequency == 10000000,
              "A new recording must use the local clock");
        Check(app.keepCursorInWindow_ && !app.cursorConfined_,
              "Cursor confinement must default on but must not apply without an active app window");
        const auto start = app.currentSession_.startTimestamp;
        InputEngineRegressionAccess::Push(*app.inputEngine_, {mouse, start - 1, 10, 0});
        InputEngineRegressionAccess::Push(*app.inputEngine_, {mouse, start, 20, 0});
        InputEngineRegressionAccess::Push(*app.inputEngine_, {mouse, start + 1000000000, 30, 0});
        app.StopRecording();
        Check(app.currentSession_.eventsA.size() == 1 && app.currentSession_.eventsA[0].deltaX == 20,
              "Stopping must drain queued input and exclude events outside the recording");
        app.StartRecording();
        InputEngineRegressionAccess::EnableTestCapture(*app.inputEngine_);
        app.OnCaptureFocusLost();
        Check(app.state_ == AppState::Ready && !app.inputEngine_->IsRawCapture() && app.currentSession_.capture.legacySuppressed,
              "Focus loss must stop raw recording, restore controls and retain capture mode metadata");
        app.StartRecording();
        InputEngineRegressionAccess::EnableTestCapture(*app.inputEngine_);
        app.OnCaptureEscape();
        Check(app.state_ == AppState::Ready && !app.inputEngine_->IsRawCapture(), "Esc must stop raw capture");

        app.inputEngine_->UpdateEventRates(100, 200);
        Sleep(120);
        app.inputEngine_->UpdateEventRates(110, 210);
        Check(app.inputEngine_->GetEventRateA() > 0, "Event rates must update");
        app.inputEngine_->UpdateEventRates(0, 0);
        Check(app.inputEngine_->GetEventRateA() == 0 && app.inputEngine_->GetEventRateB() == 0,
              "Reset counts must not underflow");
        app.inputEngine_->ResetEventRates();
        Check(app.inputEngine_->GetEventRateA() == 0, "Explicit rate reset must clear the display");
    }
};
}

static RLA::RecordingSession ComparisonSession(int rateB = 1000, int delayMs = 4) {
    RLA::RecordingSession session;
    session.startTimestamp = 123456789;
    session.qpcFrequency = 1000000;
    session.endTimestamp = session.startTimestamp + 1200000;
    // Vary both direction and magnitude. Integral values allow exact splitting
    // of the same movement into 1 kHz and 8 kHz reports.
    for (int ms = 0; ms < 1000; ++ms) {
        const int x = 8 * static_cast<int>(std::round(20 + 12 * std::sin(ms * 0.065)));
        const int y = 8 * static_cast<int>(std::round(12 * std::cos(ms * 0.047)));
        session.eventsA.push_back({nullptr, session.startTimestamp + ms * 1000 + 100, 2 * x, 2 * y});
        const int reports = rateB / 1000;
        for (int k = 0; k < reports; ++k) {
            // Last 300 ms: mouse B moves independently in the opposite direction.
            session.eventsB.push_back({nullptr, session.startTimestamp + (ms + delayMs) * 1000 + k * (1000 / reports) + 100,
                ms < 700 ? x / reports : -3 * x / reports, ms < 700 ? y / reports : -3 * y / reports});
        }
    }
    return session;
}

static void RunBinningChecks() {
    using namespace RLA;
    std::vector<MouseEvent> events;
    constexpr int64_t start = 987654321;
    for (int i = 0; i < 1000; ++i)
        events.push_back({nullptr, start + i * 1000 + (i % 4 == 0 ? 100 : -100), 100, -50});
    const auto raw = Analyzer::BinMovement(events, start, 1000000, 2.0, false);
    const auto weighted = Analyzer::BinMovement(events, start, 1000000, 2.0, true);
    auto rms = [](const std::vector<MovementBin>& bins, double target) {
        double error = 0; size_t count = 0;
        for (const auto& bin : bins) {
            if (bin.index < 3 || bin.index > 490) continue;
            error += (bin.x - target) * (bin.x - target); ++count;
        }
        Check(count > 0, "Binning must produce interior samples");
        return std::sqrt(error / count);
    };
    const double rawError = rms(raw, 200), weightedError = rms(weighted, 200);
    Check(rawError > 50 && weightedError < rawError * 0.25,
          "Time weighting must reduce bin-boundary spikes in steady motion with arrival jitter");
    std::cout << "Steady-motion bin RMS error: event totals=" << rawError
              << ", time-weighted=" << weightedError << " counts (target 200).\n";

    for (const auto mode : {LatencyBinning::Arrival, LatencyBinning::TimeWeighted}) {
        // Alternating arrival jitter used to produce sharp steps for steady motion.
        const auto curve = Analyzer::SmoothMotion(events, 1000000, 0.5, mode);
        double worst = 0;
        for (const auto& p : curve) if (p.index >= 20 && p.index < 1980)
            worst = (std::max)(worst, std::abs(p.x - 100));
        Check(curve.size() > 1900 && worst < 0.05, "Steady movement must stay smooth across jittered arrivals");

        // A single report displaced from the grid must preserve both signed
        // counts and center of mass, even when a read contains two packets.
        const std::vector<MouseEvent> pulse{{nullptr, 100, 0, 0}, {nullptr, 1237, 42, -7}, {nullptr, 1237, 0, 5}};
        const auto points = Analyzer::SmoothMotion(pulse, 1000000, 0.25, mode);
        double x = 0, y = 0, moment = 0;
        for (const auto& p : points) {
            x += p.x * 0.25; y += p.y * 0.25;
            moment += p.x * 0.25 * (p.index * 0.25);
        }
        Check(std::abs(x - 42) < 1e-8 && std::abs(y + 2) < 1e-8 &&
              std::abs(moment / x - (mode == LatencyBinning::Arrival ? 1.137 : 0.5685)) < 1e-8,
              "Smoothing must preserve signed motion and the chosen report timing model");
        const auto sparse = Analyzer::SmoothMotion({{nullptr, 0, 3, 0}, {nullptr, 3600000000LL, 9, 0}}, 1000000, 0.25, mode);
        Check(!sparse.empty() && sparse.size() <= 132 && sparse.front().index < 0 && sparse.back().index > 14000000,
              "Long idle gaps must stay sparse");
        Check(Analyzer::SmoothMotion(pulse, 0, 0.25, mode).empty() &&
              Analyzer::SmoothMotion(pulse, 1000000, 0, mode).empty() &&
              Analyzer::SmoothMotion({{nullptr, 2, 1, 0}, {nullptr, 1, 3, 0}}, 1000000, 0.25, mode).empty(),
              "Smooth motion rejects invalid clocks, spacing and unordered events");
    }

    auto conserved = [&](const std::vector<MouseEvent>& input, double binMs, bool useTime) {
        const auto bins = Analyzer::BinMovement(input, start, 1000000, binMs, useTime);
        double x = 0, y = 0, expectedX = 0, expectedY = 0;
        int64_t previous = -1;
        for (const auto& event : input) { expectedX += event.deltaX; expectedY += event.deltaY; }
        for (const auto& bin : bins) {
            Check(bin.index > previous, "Binning must produce ordered, unique bins");
            previous = bin.index; x += bin.x; y += bin.y;
        }
        Check(std::abs(x - expectedX) < 1e-7 && std::abs(y - expectedY) < 1e-7,
              "Binning must preserve signed X/Y counts");
        return bins;
    };
    for (double binMs : {0.1, 0.3, 1.0, 2.0, 7.5}) {
        conserved(events, binMs, false);
        conserved(events, binMs, true);
    }
    // Report period is not a divisor of the destination bin. Interior weighted
    // bins must still show a constant rate, independent of report/bin phase.
    for (size_t i = 0; i < events.size(); ++i) events[i].timestamp = start + 500 + i * 1001;
    const auto drift = conserved(events, 2.0, true);
    Check(rms(drift, 200000.0 / 1001) < 1e-8, "Clock drift must not cause whole-report spikes");

    std::vector<MouseEvent> gaps = {{nullptr, start + 1000, 10, -10}, {nullptr, start + 2000, 20, -20},
        {nullptr, start + 2000, -5, 5}, {nullptr, start + 3000, 10, -10},
        {nullptr, start + 3600000000LL, 40, -40}, {nullptr, start + 3600001000LL, 10, -10}};
    const auto sparse = conserved(gaps, 0.1, true);
    Check(sparse.size() < 50, "Long idle gaps must not generate interpolated movement or large allocations");
    for (const auto& bin : sparse)
        Check(bin.index < 31 || bin.index >= 36000000, "Movement must not spread into the idle gap");
    conserved({{nullptr, start, (std::numeric_limits<int32_t>::min)(), 0}}, 0.1, true);
    Check(Analyzer::BinMovement(events, start, 0, 1, true).empty(), "Invalid binning clocks must be rejected");
    Check(Analyzer::BinMovement(events, start, 1000000, 0, true).empty(), "Zero bin width must be rejected");
}

static void RunTimingPauseChecks() {
    using namespace RLA;
    const auto session = PauseSession();
    for (double window : {10.0, 100.0, 500.0}) {
        const auto timing = Analyzer::BuildEventTiming(session.eventsA, session.startTimestamp,
            session.qpcFrequency, 1450, window);
        Check(timing.longGapCount == 1 && timing.maxMs == 1000,
              "The pause must remain in raw statistics and the gap count");
        Check(timing.intervalsMs[200] == 1000 && std::isnan(timing.shortIntervalsMs[200]) &&
              std::isnan(timing.meanIntervalsMs[200]), "A pause must break the interval line and remain available as raw data");
        Check(timing.meanIntervalsMs[201] == 0.5 && timing.meanIntervalsMs.back() == 0.5,
              "The first regular report after a pause must restart the mean without the pause");
        for (double value : timing.meanIntervalsMs)
            Check(std::isnan(value) || std::abs(value - 0.5) < 1e-10, "The pause must not create a mean-interval ramp");
        bool zeroInPause = false;
        for (size_t i = 0; i < timing.ratesHz.size(); ++i) {
            if (timing.rateTimesMs[i] > 650 && timing.rateTimesMs[i] < 1000 && timing.ratesHz[i] == 0)
                zeroInPause = true;
        }
        Check(zeroInPause, "Window rates must still show zero during a pause");
    }
    const auto beforeResume = Analyzer::BuildEventTiming(
        std::vector<MouseEvent>(session.eventsA.begin(), session.eventsA.begin() + 201),
        session.startTimestamp, session.qpcFrequency, 1050, 100);
    Check(beforeResume.ratesHz.back() == 0 && beforeResume.meanIntervalsMs.back() == 0.5,
          "Live idle time must show zero rate without inventing intervals");
    const auto allIntervals = Analyzer::BuildEventTiming(session.eventsA, session.startTimestamp,
        session.qpcFrequency, 1450, 100, 2000);
    Check(allIntervals.longGapCount == 0 && allIntervals.shortIntervalsMs[200] == 1000,
          "The configurable threshold must control long-gap classification");
    std::cout << "Stop/restart timing checks passed.\n";
}

static void RunComparisonChecks() {
    using namespace RLA;
    for (int rate : {1000, 8000}) {
        const auto session = ComparisonSession(rate);
        const auto fit = Analyzer::FitScaleB(session);
        Check(fit.valid && std::abs(fit.scale - 2.0) < 0.08,
              "Fit must recover the scale with delay, mismatched sections and different event rates");
        Check(fit.matchedWindows < fit.testedWindows && fit.matchedWindows >= 3,
              "Fit must exclude independent movement");
    }
    auto session = ComparisonSession();
    AppRegressionAccess::RunComparison(session);
    // Small axis differences must not reject the dominant matching motion and
    // leave only a minority of aligned sections with a different scale.
    auto rotated = ComparisonSession(1000, 0);
    const double angle = 14.0 * 3.14159265358979323846 / 180.0;
    for (size_t i = 0; i < 700; ++i) {
        const double x = rotated.eventsA[i].deltaX, y = rotated.eventsA[i].deltaY;
        if (i < 200) {
            rotated.eventsB[i].deltaX = static_cast<int32_t>(std::round(x / 1.85));
            rotated.eventsB[i].deltaY = static_cast<int32_t>(std::round(y / 1.85));
        } else {
            rotated.eventsB[i].deltaX = static_cast<int32_t>(std::round((x * std::cos(angle) - y * std::sin(angle)) / 2));
            rotated.eventsB[i].deltaY = static_cast<int32_t>(std::round((x * std::sin(angle) + y * std::cos(angle)) / 2));
        }
    }
    const auto rotatedFit = Analyzer::FitScaleB(rotated);
    Check(rotatedFit.valid && std::abs(rotatedFit.scale - 2.0) < 0.03 && rotatedFit.matchedWindows >= 8,
          "Magnitude fitting must retain matching movement with small axis differences");
    // Aggregate both streams to 125 Hz to check adaptive bins for slower mice.
    auto slow = session;
    auto aggregate = [](const std::vector<MouseEvent>& input) {
        std::vector<MouseEvent> output;
        for (size_t i = 0; i + 7 < input.size(); i += 8) {
            auto event = input[i + 7]; event.deltaX = 0; event.deltaY = 0;
            for (size_t k = i; k < i + 8; ++k) { event.deltaX += input[k].deltaX; event.deltaY += input[k].deltaY; }
            output.push_back(event);
        }
        return output;
    };
    slow.eventsA = aggregate(session.eventsA); slow.eventsB = aggregate(session.eventsB);
    const auto slowFit = Analyzer::FitScaleB(slow);
    Check(slowFit.valid && slowFit.binMs == 8 && std::abs(slowFit.scale - 2.0) < 0.1,
          "Slow mice need larger common bins");
    auto conflicting = ComparisonSession(1000, 0);
    for (size_t i = 0; i < conflicting.eventsB.size(); ++i) {
        conflicting.eventsB[i].deltaX = conflicting.eventsA[i].deltaX / (i < 500 ? 2 : 4);
        conflicting.eventsB[i].deltaY = conflicting.eventsA[i].deltaY / (i < 500 ? 2 : 4);
    }
    Check(!Analyzer::FitScaleB(conflicting).valid, "Equally supported scales must be rejected");
    auto outliers = ComparisonSession(1000, 0);
    for (size_t i = 100; i < 200; ++i) {
        outliers.eventsB[i].deltaX *= 20; outliers.eventsB[i].deltaY *= 20;
    }
    const auto outlierFit = Analyzer::FitScaleB(outliers);
    Check(outlierFit.valid && std::abs(outlierFit.scale - 2.0) < 0.08,
          "Large collision amplitudes must not dominate the fit");
    for (auto& event : session.eventsB) { event.deltaX = -std::abs(event.deltaX); event.deltaY = 0; }
    Check(!Analyzer::FitScaleB(session).valid, "Opposite movement must not fit");
    session = ComparisonSession();
    for (auto& event : session.eventsA) { event.deltaX = 100; event.deltaY = 0; }
    for (auto& event : session.eventsB) { event.deltaX = 50; event.deltaY = 0; }
    Check(!Analyzer::FitScaleB(session).valid, "Constant movement has insufficient shape evidence");
    session.eventsA.resize(20); session.eventsB.resize(20);
    Check(!Analyzer::FitScaleB(session).valid, "Short recordings must not fit");
    session.eventsB.clear();
    Check(!Analyzer::FitScaleB(session).valid, "One mouse must not fit");
    session.qpcFrequency = 0;
    Check(!Analyzer::FitScaleB(session).valid, "Invalid clocks must not fit");

    std::vector<MouseEvent> events;
    for (int i = 0; i <= 1000; ++i) events.push_back({nullptr, 5000000 + i * 125, 1, 0});
    auto timing = Analyzer::BuildEventTiming(events, 5000000, 1000000, 250, 100);
    Check(timing.intervalsMs.size() == 1000 && timing.medianMs == 0.125 && timing.p95Ms == 0.125,
          "Intervals must use the recording clock and omit the first event");
    Check(timing.instantHz[0] == 8000 && timing.ratesHz[0] == 8000,
          "Both interval and window rates must report an exact 8 kHz stream");
    Check(timing.meanIntervalsMs.back() == 0.125, "Mean intervals must preserve a stable report stream");
    Check(timing.ratesHz.back() == 0, "Window rates must show idle time as zero");
    events = {{nullptr, 100, 1, 0}, {nullptr, 100, 1, 0}, {nullptr, 101, 1, 0}, {nullptr, 111, 1, 0}};
    timing = Analyzer::BuildEventTiming(events, 100, 1000, 20, 10);
    Check(timing.nonPositiveIntervals == 1 && std::isnan(timing.instantHz[0]),
          "Equal timestamps must not produce infinite Hz");
    Check(timing.medianMs == 5.5 && timing.p95Ms == 10 && timing.maxMs == 10,
          "Positive interval statistics must retain long gaps");
    Check(Analyzer::BuildEventTiming({}, 0, 1000, 100, 10).intervalsMs.empty(), "Empty input has no intervals");
    Check(Analyzer::BuildEventTiming(events, 100, 0, 20, 10).timesMs.empty(), "Invalid clocks have no timing");
    std::cout << "Scale, timing and plot-mode checks passed.\n";
}

static RLA::RecordingSession LatencySession(double delayMs = 2.75, int rateA = 8000, int rateB = 4000) {
    RLA::RecordingSession session;
    session.startTimestamp = 3000000;
    session.qpcFrequency = 1000000;
    session.endTimestamp = session.startTimestamp + 1300000;
    auto make = [&](std::vector<RLA::MouseEvent>& events, int rate, double scale, double delay) {
        const double step = 1000.0 / rate;
        auto position = [&](double t) { return std::llround(scale * 20000 * std::sin(t * 6.283185307179586 / 120)); };
        for (double t = step; t <= 1200; t += step) {
            const int dx = static_cast<int>(position(t) - position(t-step));
            if (dx) events.push_back({nullptr, session.startTimestamp + std::llround((50 + t + delay) * 1000), dx, 0});
        }
    };
    make(session.eventsA, rateA, 1, 0);
    make(session.eventsB, rateB, 0.45, delayMs);
    return session;
}

static void RunLatencyChecks() {
    using namespace RLA;
    AppRegressionAccess::RunLatency(LatencySession());
    for (double delay : {2.75, -1.625, 0.0}) for (int mode : {0, 1, 2, 3, 4}) {
        auto session = LatencySession(delay);
        const auto fit = Analyzer::FitLatency(session, mode);
        std::cout << "Latency mode=" << mode << " expected=" << delay << " fit=" << fit.differenceMs
                  << " cycles=" << fit.matchedCycles << " features=" << fit.matches.size() << " " << fit.message << '\n';
        Check(fit.valid && fit.matchedCycles >= 10 && std::abs(fit.differenceMs - delay) < 0.12,
              "Latency must recover signed delay across different report rates and amplitudes");
        for (const auto& match : fit.matches) {
            Check(mode != 0 || match.feature == LatencyFeature::Minimum, "Minima mode must contain only minima");
            Check(mode != 1 || match.feature == LatencyFeature::Rising || match.feature == LatencyFeature::Falling,
                  "Half-height mode must contain only slopes");
            Check(mode != 2 || match.feature != LatencyFeature::Maximum, "Legacy combined mode must exclude maxima");
            Check(mode != 3 || match.feature == LatencyFeature::Maximum, "Maxima mode must contain only maxima");
        }
        if (mode==4) Check(std::any_of(fit.matches.begin(),fit.matches.end(),[](const auto& match) {
            return match.feature==LatencyFeature::Maximum;
        }),"All-features mode must include maxima");
    }
    auto session = LatencySession();
    // Reject separate motion and collisions but retain clean shared cycles.
    for (auto& e : session.eventsB) {
        const auto t = e.timestamp - session.startTimestamp;
        if (t > 300000 && t < 600000) e.deltaX *= -1;
        if (t > 900000 && t < 902000) e.deltaX *= 20;
    }
    auto fit = Analyzer::FitLatency(session);
    Check(fit.valid && std::abs(fit.differenceMs - 2.75) < 0.15 && fit.matchedCycles < 20,
          "Mismatched motion must not bias the accepted cycles");
    for (auto* events : {&session.eventsA, &session.eventsB}) {
        std::erase_if(*events, [&](const MouseEvent& e) {
            const auto t = e.timestamp-session.startTimestamp; return t > 700000 && t < 1000000;
        });
    }
    fit = Analyzer::FitLatency(session);
    Check(fit.valid && std::abs(fit.differenceMs - 2.75) < 0.15, "Idle gaps must not become fitted movement minima");
    session = LatencySession();
    for (auto& e : session.eventsB) e.deltaX *= -1;
    Check(!Analyzer::FitLatency(session).valid, "Opposite movement must not produce a latency estimate");
    session = LatencySession();
    for (auto* events : {&session.eventsA, &session.eventsB}) for (auto& e : *events) { e.deltaX = 100; e.deltaY = 0; }
    Check(!Analyzer::FitLatency(session).valid, "Flat curves must not produce a latency estimate");
    session.eventsB.clear();
    Check(!Analyzer::FitLatency(session).valid, "Latency requires two mice");
    session = LatencySession(); session.eventsB[5].timestamp = 0;
    Check(!Analyzer::FitLatency(session).valid, "Unordered events must not be fitted");
    for (double delay : {-1.625,0.0,2.75}) {
        auto noisy=LatencySession(delay);
        for (auto* events : {&noisy.eventsA,&noisy.eventsB}) {
            std::vector<MouseEvent> reports;
            int64_t previous=noisy.startTimestamp;
            for (size_t i=0;i<events->size();++i) {
                auto e=(*events)[i];
                e.deltaX=static_cast<int32_t>(std::llround(e.deltaX*0.12));
                // Small counts, arrival jitter and occasional combined reports.
                if (i%13==0 && i+1<events->size()) {
                    const auto next=(*events)[++i]; e.deltaX+=static_cast<int32_t>(std::llround(next.deltaX*0.12)); e.timestamp=next.timestamp;
                }
                e.timestamp+=static_cast<int64_t>(i*37%151)-75;
                e.timestamp=(std::max)(e.timestamp,previous+1); previous=e.timestamp;
                if (e.deltaX) reports.push_back(e);
            }
            *events=std::move(reports);
        }
        for (int mode : {0,1,2,4}) {
            const auto result=Analyzer::FitLatency(noisy,mode);
            std::cout << "Noisy latency mode=" << mode << " expected=" << delay << " fit=" << result.differenceMs
                      << " cycles=" << result.matchedCycles << " " << result.message << '\n';
            Check(result.valid && result.matchedCycles>=3 && std::abs(result.differenceMs-delay)<0.3,
                  "Quantized, jittered reports must retain a known latency without removing real shifts");
            if (mode==4) {
                const auto minima=std::count_if(result.matches.begin(),result.matches.end(),[](const auto& match) {
                    return match.feature==LatencyFeature::Minimum;
                });
                const auto maxima=std::count_if(result.matches.begin(),result.matches.end(),[](const auto& match) {
                    return match.feature==LatencyFeature::Maximum;
                });
                Check(maxima*2>=minima,"Noisy shared cycles must retain a useful number of maxima");
            }
        }
    }
}

// Each mouse samples a smooth motion every T ms and sends the movement since its
// previous sample. The report arrives after a fixed pipeline delay.
static RLA::RecordingSession SampledSession(int rateA, double pipelineA, int rateB, double pipelineB, double phaseB) {
    RLA::RecordingSession session;
    session.startTimestamp = 3000000;
    session.qpcFrequency = 1000000;
    session.endTimestamp = session.startTimestamp + 1300000;
    auto make = [&](std::vector<RLA::MouseEvent>& events, int rate, double scale, double pipeline, double phase) {
        const double period = 1000.0 / rate;
        auto position = [&](double t) { return std::llround(scale * 20000 * std::sin(t * 6.283185307179586 / 120)); };
        for (int k = 1; k * period + phase <= 1200; ++k) {
            const double sample = k * period + phase;
            const int dx = static_cast<int>(position(sample) - position(sample - period));
            if (dx) events.push_back({nullptr, session.startTimestamp + std::llround((50 + sample + pipeline) * 1000), dx, 0});
        }
    };
    make(session.eventsA, rateA, 1, pipelineA, 0);
    make(session.eventsB, rateB, 0.45, pipelineB, phaseB);
    return session;
}

static void RunDataAgeChecks() {
    using namespace RLA;
    // A: 8 kHz, 0.5 ms pipeline. B: 1.0 ms pipeline. Pipeline B-A stays +0.5 ms.
    // Data age adds half of each report interval: +0.5 + (T_B - T_A) / 2.
    for (double phase : {0.0, 0.37, 1.13}) for (int rate : {500, 1000, 2000, 4000, 8000}) {
        const double periodB = 1000.0 / rate, periodA = 1000.0 / 8000;
        const auto session = SampledSession(8000, 0.5, rate, 1.0, std::fmod(phase, periodB));
        const auto pipeline = Analyzer::FitLatency(session, 4, LatencyBinning::TimeWeighted);
        const auto dataAge = Analyzer::FitLatency(session, 4, LatencyBinning::Arrival);
        const double expectedAge = 0.5 + (periodB - periodA) / 2;
        std::cout << "Data age B=" << rate << " Hz phase=" << std::fmod(phase, periodB) << " pipeline=" << pipeline.differenceMs
                  << " (expected 0.5) data age=" << dataAge.differenceMs << " (expected " << expectedAge << ") cycles="
                  << pipeline.matchedCycles << "/" << dataAge.matchedCycles << '\n';
        Check(pipeline.valid && pipeline.matchedCycles >= 10 && std::abs(pipeline.differenceMs - 0.5) < 0.05,
              "Time-weighted fit must measure the pipeline difference at every report rate");
        Check(dataAge.valid && dataAge.matchedCycles >= 10 && std::abs(dataAge.differenceMs - expectedAge) < 0.05,
              "Arrival-time fit must add half of each report interval to the pipeline difference");
    }
    // Binning at arrival must not depend on where reports fall in the bin grid.
    std::vector<MouseEvent> events{{nullptr, 1000 + 1600, 10, -4}, {nullptr, 1000 + 1700, 10, 0}, {nullptr, 1000 + 4000, 5, 0}};
    const auto bins = Analyzer::BinArrival(events, 1000, 1000000, 1.0);
    double total = 0, moment = 0, y = 0;
    for (const auto& bin : bins) { total += bin.x; moment += bin.x * (bin.index + 0.5); y += bin.y; }
    Check(bins.size() == 4 && std::abs(total - 25) < 1e-12 && std::abs(y + 4) < 1e-12 &&
          std::abs(moment - (10 * 1.6 + 10 * 1.7 + 5 * 4.0)) < 1e-12,
          "Arrival bins must keep total counts and each report's arrival time");
    for (size_t i = 1; i < bins.size(); ++i) Check(bins[i].index > bins[i - 1].index, "Arrival bins must be unique and ordered");
    Check(Analyzer::BinArrival(events, 1000, 0, 1).empty() && Analyzer::BinArrival(events, 1000, 1000000, 0).empty(),
          "Arrival binning must reject invalid clocks and widths");

    // Saved hardware recording: 500 Hz A, 8 kHz B. Check the centered fit
    // against its replay baseline and independent timing invariants below.
    DataStore store;
    const auto sample = store.LoadFromJson(testData / "latency-500hz-8000hz.json");
    Check(sample.has_value(), "The saved latency sample must load");
    const auto saved = Analyzer::FitLatency(*sample);
    const auto savedAge = Analyzer::FitLatency(*sample, 4, LatencyBinning::Arrival);
    std::cout << std::setprecision(17) << "Saved sample pipeline=" << saved.differenceMs << " spread=" << saved.spreadMs
              << " cycles=" << saved.matchedCycles << " data age=" << savedAge.differenceMs << " cycles=" << savedAge.matchedCycles
              << std::setprecision(6) << '\n';
    Check(saved.valid && saved.matchedCycles == 20 && saved.matches.size() == 64 &&
          std::abs(saved.differenceMs - 0.16585271899151621) < 1e-9 && std::abs(saved.spreadMs - 0.2462972474364733) < 1e-9,
          "The time-weighted result of a saved recording must not change");
    // A at 500 Hz carries (2 - 0.125) / 2 ms more sampling age than B at 8 kHz.
    Check(savedAge.valid && std::abs(saved.differenceMs - savedAge.differenceMs - 0.9375) < 0.25,
          "The saved 500 Hz recording must show the expected data age offset");
    // Change the record button time without moving a single event. Then
    // change B alone by a known, non-grid delay. Both checks must hold for
    // individual feature times and the overall estimate, including swapped A/B.
    for (const auto& reference : {saved, savedAge}) {
        auto shifted = *sample;
        for (const int64_t pad : {1, 347, 8000, 15731, 19999}) {
            shifted.startTimestamp = sample->startTimestamp - pad;
            const auto result = Analyzer::FitLatency(shifted, 4, reference.binning);
            Check(result.valid && result.matches.size() == reference.matches.size() &&
                  result.matchedCycles == reference.matchedCycles &&
                  std::abs(result.differenceMs - reference.differenceMs) < 1e-9 &&
                  std::abs(result.spreadMs - reference.spreadMs) < 1e-9,
                  "Leading idle time must not change accepted features, spread or latency");
            for (size_t i = 0; i < result.matches.size(); ++i) {
                const auto& original = reference.matches[i];
                const auto& match = result.matches[i];
                const double elapsed = pad * 1000.0 / shifted.qpcFrequency;
                Check(match.feature == original.feature &&
                      std::abs(match.timeA - original.timeA - elapsed) < 1e-9 &&
                      std::abs(match.timeB - original.timeB - elapsed) < 1e-9,
                      "Markers must stay on the original reports when session time changes");
            }
        }
        constexpr int64_t ticks = 1739;
        for (auto& event : shifted.eventsB) event.timestamp += ticks;
        shifted.endTimestamp += ticks;
        const double delay = ticks * 1000.0 / shifted.qpcFrequency;
        const auto result = Analyzer::FitLatency(shifted, 4, reference.binning);
        Check(result.valid && std::abs(result.differenceMs - reference.differenceMs - delay) < 1e-9,
              "B's added delay must survive smoothing");
        std::swap(shifted.eventsA, shifted.eventsB);
        const auto reverse = Analyzer::FitLatency(shifted, 4, reference.binning);
        Check(reverse.valid && std::abs(result.differenceMs + reverse.differenceMs) < 1e-9,
              "Swapping mice must negate the measured delay");
    }
    std::cout << "Pipeline and data age checks passed.\n";
}

static void RunRankingFilterChecks() {
    using namespace RLA;
    MouseLibrary library;
    const auto ref=library.AddSetup(library.AddMouse("Reference"),"Wired",1000,"");
    const auto mouse=library.AddMouse("Test");
    const auto test=library.AddSetup(mouse,"Wireless",1000,"");
    const auto other=library.AddSetup(mouse,"Wired",1000,"");
    auto session=LatencySession();
    LatencyFit fit; fit.valid=true; fit.binMs=.25; fit.matchedCycles=20;
    auto add=[&](const std::string& a,const std::string& b,double delta,double angleDeg=10) {
        ++session.endTimestamp;
        session.mouseA=library.Identity(a); session.mouseB=library.Identity(b);
        fit.differenceMs=delta;
        const OrientationFit angle{std::isfinite(angleDeg),angleDeg};
        Check(library.AddComparison(session,fit,LatencyMethod::Pipeline,&angle),"Store ranking filter sample");
    };
    // Test minus reference is 2, -1, 4 in one placement, 3 in the other.
    add(ref,test,2); add(test,ref,1,-10); add(ref,test,4); add(test,ref,-3);
    add(ref,test,-10); library.SetEnabled(4,false);
    add(ref,other,8);
    auto rank=[&](RankingFilter filter,int method=LatencyMethod::PipelineRanking) {
        return library.Ranking(method,true,filter);
    };
    auto row=[](const auto& rows,const std::string& id) -> const MouseRank& {
        for (const auto& r : rows) if (r.setupId==id) return r;
        throw std::runtime_error("Missing filtered setup");
    };
    const auto all=rank({}), latest=rank({RankingFilter::Latest,2}), best=rank({RankingFilter::Best,2});
    Check(row(all,ref).reference && row(all,test).recordings==4 && row(all,test).relativeMs==2.5,
          "All must use every enabled run");
    const auto& l=row(latest,test);
    Check(l.recordings==2 && l.relativeMs==3.5 && l.direct.fastestMs==3 && l.direct.latestMs==3 &&
          l.direct.latestKey==library.Comparisons()[3].recordingKey && l.correctedPairs==1,
          "Latest must use save order, signed results and only the selected placements");
    const auto& b=row(best,test);
    Check(b.recordings==2 && b.relativeMs==1 && b.direct.fastestMs==-1 && b.direct.latestMs==3 && b.correctedPairs==1 &&
          row(best,other).recordings==1 && row(best,other).relativeMs==8 && row(best,other).correctedPairs==0,
          "Best must match opposite placements after A/B reversal and flag an uncorrectable setup");
    const auto one=rank({RankingFilter::Best,1},LatencyMethod::DataAge);
    Check(row(one,test).place==1 && row(one,ref).relativeMs==.5 && row(one,test).correctedPairs==1 &&
          row(one,test).selectedIndices==std::vector<size_t>{1},
          "Best 1 must correct calculated data age with the enabled placement medians");
    add(ref,other,8); add(ref,other,8); add(test,other,5.5);
    const auto linked=rank({RankingFilter::Latest,1});
    Check(row(linked,test).recordings==1 && row(linked,test).direct.recordings==0 &&
          std::abs(row(linked,test).relativeMs-2.5)<1e-8 && std::abs(row(linked,other).relativeMs-8)<1e-8,
          "A single limit must span all opponents and preserve the common reference");
    const auto normalized=library.Ranking(LatencyMethod::PipelineRanking,false,{RankingFilter::Best,2});
    Check(std::abs(row(normalized,test).relativeMs-.5)<1e-8 && row(normalized,test).direct.recordings==2,
          "A large lead over a slow opponent must not outrank a faster result against the reference");
    const auto unlimited=rank({RankingFilter::Latest,100});
    Check(row(unlimited,test).recordings==5 && library.Comparisons().size()==9 && !library.Comparisons()[4].enabled,
          "A large limit must use all available runs without changing history");

    // All four fastest raw results favor the same placement. The placement
    // medians are 2.5 and 10, so each side moves 3.75 ms towards the center.
    const auto tilted=library.AddSetup(library.AddMouse("Tilted"),"Wireless",1000,"");
    auto typical=[&](const auto& rows) { return row(rows,tilted).relativeMs-row(rows,ref).relativeMs; };
    add(ref,tilted,1); add(tilted,ref,-2,-10); add(ref,tilted,3); add(ref,tilted,4);
    add(tilted,ref,-6,10); add(ref,tilted,10,-10); add(ref,tilted,10,-10); add(ref,tilted,12,-10);
    const auto four=rank({RankingFilter::Best,4});
    const auto& balanced=row(four,tilted);
    Check(balanced.recordings==4 && balanced.correctedPairs==1 && std::abs(typical(four)-4.75)<1e-8 &&
          balanced.direct.fastestMs==1 && balanced.direct.latestMs==10,
          "Best 4 must take two runs of each placement and keep direct values raw");
    const auto three=rank({RankingFilter::Best,3});
    Check(row(three,tilted).recordings==3 && std::abs(typical(three)-3.75)<1e-8,
          "Best 3 must fill the odd slot by corrected latency");
    const auto single=rank({RankingFilter::Best,1});
    Check(row(single,tilted).direct.fastestMs==6 && std::abs(typical(single)-2.25)<1e-8,
          "Best 1 must select by corrected latency even when a different raw result is faster");
    const auto recent=rank({RankingFilter::Latest,1});
    Check(row(recent,tilted).direct.latestMs==12 && std::abs(typical(recent)-8.25)<1e-8,
          "Latest must keep the newest recording and correct its placement");
    const auto raw=library.Ranking(LatencyMethod::PipelineRanking,false,{RankingFilter::Best,4});
    Check(row(raw,tilted).correctedPairs==0 && std::abs(typical(raw)-2.5)<1e-8,
          "Disabling placement correction must restore selection by raw latency");
    add(ref,tilted,-100,2); add(ref,tilted,-200,std::numeric_limits<double>::quiet_NaN());
    const auto missing=rank({RankingFilter::Best,4});
    Check(std::abs(typical(missing)-4.75)<1e-8 && row(missing,tilted).direct.fastestMs==1,
          "Unassigned angles must not displace runs with known opposite placements");
    add(other,tilted,-20); add(tilted,other,20);
    const auto opponents=rank({RankingFilter::Best,2});
    Check(row(opponents,tilted).recordings==2 && row(opponents,tilted).direct.recordings==0 &&
          row(opponents,tilted).correctedPairs==1,
          "Best must compare complete matches across opponents, including a match with zero shift");
    const auto sparse=rank({RankingFilter::Best,4});
    Check(row(sparse,other).recordings==2 && row(sparse,other).correctedPairs==1,
          "Uncorrectable opponents must not fill a corrected setup's remaining slots");
}

static void RunMouseLibraryChecks() {
    using namespace RLA;
    MouseLibrary library;
    const auto a=library.AddMouse("Reference"), b=library.AddMouse("Test mouse"), c=library.AddMouse("Third");
    const auto sa=library.AddSetup(a,"Wired",8000,""), sb=library.AddSetup(b,"Wireless",4000,"Performance"), sc=library.AddSetup(c,"Wired",1000,"");
    const auto wiredB=library.AddSetup(b,"Wired",1000,""), slowerB=library.AddSetup(b,"Wireless",2000,"Performance");
    Check(wiredB!=sb && slowerB!=sb && library.FindSetup(wiredB)->mouseId==library.FindSetup(sb)->mouseId,
          "Connection and rate setups must share a physical profile without mixing results");
    Check(library.AddSetup(b,"Wireless",4000,"Performance")==sb,"Identical setup detection must reuse its ID");
    library.Bind("hid-a",sa); library.Bind("hid-b",sb);
    Check(library.BoundSetup("hid-b")==sb && library.BoundSetup("other-port").empty(),"Only known interfaces may be linked automatically");
    Check(MouseLibrary::DeviceKey(std::wstring(L"HID#DEVICE\0ignored",18))=="hid#device","Device keys must ignore trailing terminators and letter case");
    library.LinkSetup(wiredB,a,"Relinked");
    Check(library.FindSetup(wiredB)->mouseId==a && library.FindSetup(sb)->mouseId==b,"Relinking must move only the selected setup");
    library.RenameMouse(b,"Renamed test"); Check(library.Label(sb).starts_with("Renamed test"),"Renaming must update setup labels");
    auto session=LatencySession(); session.mouseA=library.Identity(sa); session.mouseB=library.Identity(sb);
    auto fit=Analyzer::FitLatency(session);
    {
        MouseLibrary history=library;
        auto sample=session; auto result=fit;
        for (double value : {0.764,0.825,0.706,0.651,-0.330}) {
            ++sample.endTimestamp; result.differenceMs=value;
            Check(history.AddComparison(sample,result,2),"Mixed results must be accepted");
        }
        auto summary=history.DirectRuns(sb,sa,2);
        Check(summary.recordings==5 && std::abs(summary.fastestMs+0.330)<1e-9 && std::abs(summary.latestMs+0.330)<1e-9,
              "Fastest and latest must show a winning run even when the typical result is slower");
        const auto typical=history.Ranking(2);
        double referenceMs=0,testMs=0;
        for (const auto& row : typical) { if (row.setupId==sa) referenceMs=row.relativeMs; if (row.setupId==sb) testMs=row.relativeMs; }
        Check(std::abs(testMs-referenceMs-0.706)<1e-9,"Displaying a fastest run must preserve the typical median");
        ++sample.endTimestamp; std::swap(sample.mouseA,sample.mouseB); result.differenceMs=0.2;
        history.AddComparison(sample,result,2);
        summary=history.DirectRuns(sb,sa,2);
        Check(summary.recordings==6 && std::abs(summary.latestMs+0.2)<1e-9 && std::abs(summary.fastestMs+0.330)<1e-9,
              "Reversed A/B assignments must preserve fastest and latest signs");
        history.SetEnabled(5,false);
        result.differenceMs=8; history.AddComparison(sample,result,0);
        summary=history.DirectRuns(sb,sa,2);
        Check(summary.recordings==5 && std::abs(summary.latestMs+0.330)<1e-9,
              "Disabled runs and other methods must not affect direct summaries");
        Check(history.DirectRuns(sc,sa,2).recordings==0,"Indirect or absent comparisons must not invent fastest runs");
    }
    auto diagnostic=session; diagnostic.captureTestMode=2;
    Check(!library.AddComparison(diagnostic,fit,2),"Capture tests must not enter rankings");
    Check(library.AddComparison(session,fit,2),"Valid identified comparison must be stored");
    Check(library.AddComparison(session,fit,2) && library.Comparisons().size()==1,"Rerunning one recording must not add weight");
    library.SetEnabled(0,false); library.AddComparison(session,fit,2);
    Check(!library.Comparisons()[0].enabled,"Reanalysis must preserve an excluded run");
    library.SetEnabled(0,true);
    auto copied=session; copied.eventsA[0].deviceHandle=reinterpret_cast<HANDLE>(1);
    Check(MouseLibrary::RecordingKey(copied)==MouseLibrary::RecordingKey(session),"Process-local handles must not change recording identity");
    copied.eventsA[0].deltaX++;
    Check(MouseLibrary::RecordingKey(copied)!=MouseLibrary::RecordingKey(session),"Different recorded counts must have different identities");
    auto mislabeled=session; mislabeled.mouseB.pollingHz=8000;
    Check(!library.AddComparison(mislabeled,fit,2),"Conflicting saved settings must not enter the ranking");
    const auto unknownRate=library.AddSetup(b,"Wireless",0,"");
    mislabeled.mouseB=library.Identity(unknownRate);
    Check(!library.AddComparison(mislabeled,fit,2),"An unknown rate must not mix different polling settings in the ranking");
    fit.valid=false; Check(!library.AddComparison(session,fit,2),"Failed fits must not enter the ranking");
    fit.valid=true; fit.binMs=.25; fit.spreadMs=.1; fit.matchedCycles=20;
    // Replace the first result with a known constraint, then add a connected graph.
    fit.differenceMs=2; library.AddComparison(session,fit,2);
    int run=0;
    auto add=[&](const std::string& left,const std::string& right,double difference,int method=2) {
        auto sample=LatencySession(); const int64_t shift=++run*2000000;
        sample.startTimestamp+=shift; sample.endTimestamp+=shift;
        for (auto* events : {&sample.eventsA,&sample.eventsB}) for (auto& e : *events) e.timestamp+=shift;
        sample.mouseA=library.Identity(left); sample.mouseB=library.Identity(right); fit.differenceMs=difference;
        Check(library.AddComparison(sample,fit,method),"Test graph comparison must be stored");
    };
    add(sa,sb,2); add(sa,sb,9); // Pair median remains two despite one bad run.
    add(sb,sc,3); add(sc,sa,-5); // Reverse orientation must preserve the sign.
    add(wiredB,slowerB,-1); // No common reference: separate group.
    add(sa,sb,-7,0); // A different analysis method must remain separate.
    const auto ranks=library.Ranking(2);
    auto row=[&](const std::string& id)->const MouseRank& { for (const auto& r:ranks) if (r.setupId==id) return r; throw std::runtime_error("Rank missing"); };
    Check(std::abs(row(sa).relativeMs)<1e-8 && std::abs(row(sb).relativeMs-2)<1e-8 && std::abs(row(sc).relativeMs-5)<1e-8,
          "Relative ranking must solve consistent comparison paths and resist a pair outlier");
    Check(std::count_if(ranks.begin(), ranks.end(), [](const auto& r) { return r.reference; }) == 2,
          "Each connected group must have exactly one reference");
    for (const auto& reference : ranks) {
        if (!reference.reference) continue;
        for (const auto& r : ranks) if (r.group == reference.group) {
            const auto direct = library.DirectRuns(r.setupId, reference.setupId, 2);
            Check(r.direct.recordings == direct.recordings && r.direct.fastestKey == direct.fastestKey &&
                  r.direct.latestKey == direct.latestKey && r.direct.fastestMs == direct.fastestMs &&
                  r.direct.latestMs == direct.latestMs, "Cached summaries must agree with direct runs for each group");
        }
    }
    Check(row(sa).group==row(sc).group && row(wiredB).group!=row(sa).group && std::abs(row(slowerB).relativeMs)<1e-8,
          "Disconnected comparison groups must never receive a shared rank");
    fit.differenceMs=8;
    Check(library.AddComparison(session,fit,4),"All-feature results must be saved beside legacy results");
    const auto allRanks=library.Ranking(-1);
    const auto allRow=std::find_if(allRanks.begin(),allRanks.end(),[&](const auto& value){return value.setupId==sa;});
    Check(allRow!=allRanks.end() && allRow->recordings==5 && library.DirectRuns(sb,sa,-1).recordings==4,
          "Combined ranking must keep legacy data and count each recording once");
    {
        // Data age is its own result id. It must not change pipeline rankings.
        const auto pipelineBefore=library.DirectRuns(sb,sa,LatencyMethod::PipelineRanking);
        auto ageFit=Analyzer::FitLatency(session,4,LatencyBinning::Arrival);
        Check(ageFit.valid,"The shared test recording must have a data age result");
        Check(!library.AddComparison(session,fit,LatencyMethod::DataAge) && !library.AddComparison(session,ageFit,LatencyMethod::Pipeline),
              "A saved method id must match the bin rule of its fit");
        const auto count=library.Comparisons().size();
        ageFit.differenceMs=-3;
        Check(library.AddComparison(session,ageFit,LatencyMethod::DataAge) && library.Comparisons().size()==count+1,
              "Data age must be saved beside the pipeline result of the same recording");
        ageFit.differenceMs=-4;
        Check(library.AddComparison(session,ageFit,LatencyMethod::DataAge) && library.Comparisons().size()==count+1,
              "Re-analysing must replace the saved data age result");
        const auto pipelineAfter=library.DirectRuns(sb,sa,LatencyMethod::PipelineRanking);
        const auto pipelineRanks=library.Ranking(LatencyMethod::PipelineRanking);
        const auto pipelineRow=std::find_if(pipelineRanks.begin(),pipelineRanks.end(),[&](const auto& value){return value.setupId==sa;});
        Check(pipelineAfter.recordings==pipelineBefore.recordings && pipelineAfter.latestMs==pipelineBefore.latestMs &&
              pipelineAfter.fastestMs==pipelineBefore.fastestMs && pipelineRow!=pipelineRanks.end() && pipelineRow->recordings==5,
              "Pipeline rankings must ignore data age results");
        // Data age rows: measured where saved, otherwise pipeline + (T_B - T_A) / 2.
        const auto key=MouseLibrary::RecordingKey(session);
        const auto rows=library.ResultRows(true);
        std::set<std::string> rowKeys;
        size_t measured=0, calculated=0, measuredIndex=0;
        for (const auto& row : rows) {
            Check(rowKeys.insert(row.run.recordingKey+row.run.setupA+row.run.setupB).second,"Each recording must have one data age row");
            Check(row.run.method==LatencyMethod::DataAge,"Data age rows must carry the data age id");
            if (!row.calculated) {
                ++measured; measuredIndex=row.index;
                Check(row.run.recordingKey==key && row.run.differenceMs==-4,"A measured data age must be used as saved");
                continue;
            }
            ++calculated;
            const auto& source=library.Comparisons()[row.index];
            for (const auto& other : library.Comparisons())
                Check(other.recordingKey!=source.recordingKey || other.setupA!=source.setupA || other.setupB!=source.setupB ||
                      LatencyMethod::IsDataAge(other.method) || other.method<=source.method,"A calculated data age must use the newest pipeline result");
            const double expected=source.differenceMs+(library.ReportIntervalMs(source.setupB)-library.ReportIntervalMs(source.setupA))/2;
            Check(row.run.recordingKey!=key && std::abs(row.run.differenceMs-expected)<1e-12 && row.run.spreadMs==source.spreadMs,
                  "A missing data age must be calculated as pipeline + (T_B - T_A) / 2");
        }
        Check(measured==1 && calculated>0,"Data age must combine measured and calculated results");
        const auto ageRanks=library.Ranking(LatencyMethod::DataAge);
        const auto ageRow=std::find_if(ageRanks.begin(),ageRanks.end(),[&](const auto& value){return value.setupId==sa;});
        Check(ageRow!=ageRanks.end() && ageRow->recordings==pipelineRow->recordings &&
              library.DirectRuns(sb,sa,LatencyMethod::DataAge).recordings==pipelineAfter.recordings,
              "The data age ranking must cover the same recordings as the pipeline ranking");
        library.SetEnabled(measuredIndex,false);
        Check(library.DirectRuns(sb,sa,LatencyMethod::DataAge).recordings+1==pipelineAfter.recordings,
              "An excluded measured data age must not be replaced by a calculated one");
        library.SetEnabled(measuredIndex,true);
    }
    for (int rate : {125,250,500,1000,2000,4000,8000}) {
        const auto recording=LatencySession(0,rate,rate);
        std::cout << "Rate expected=" << rate << " detected=" << MouseLibrary::DetectRate(recording.eventsA,recording.qpcFrequency) << '\n';
        Check(MouseLibrary::DetectRate(recording.eventsA,recording.qpcFrequency)==rate,"Steady movement must detect the nominal rate");
    }
    auto mixed=LatencySession(0,1000,1000);
    auto fast=LatencySession(0,8000,8000);
    const auto offset=mixed.eventsA.back().timestamp-fast.eventsA.front().timestamp+125;
    for (auto event : fast.eventsA) { event.timestamp+=offset; mixed.eventsA.push_back(event); }
    auto slow=LatencySession(0,125,125);
    const auto slowOffset=mixed.eventsA.back().timestamp-slow.eventsA.front().timestamp+1000000;
    for (auto event : slow.eventsA) { event.timestamp+=slowOffset; mixed.eventsA.push_back(event); }
    Check(MouseLibrary::DetectRate(mixed.eventsA,mixed.qpcFrequency)==8000,
          "Rate detection must use the highest sustained standard rate despite slow movement and pauses");
    auto grouped=LatencySession();
    for (size_t i=0;i<grouped.eventsA.size();++i) grouped.eventsA[i].timestamp=grouped.startTimestamp+static_cast<int64_t>(i/100)*15000;
    Check(MouseLibrary::DetectRate(grouped.eventsA,grouped.qpcFrequency)==0,"Batched arrivals must not receive a confident Hz label");
    Check(MouseLibrary::DetectRate({},1000000)==0,"No movement means unknown Hz");
    auto sparse=LatencySession();
    for (auto& e : sparse.eventsA) { e.deltaX=1; e.deltaY=0; }
    Check(MouseLibrary::DetectRate(sparse.eventsA,sparse.qpcFrequency)==0,"Sparse one-count movement must not imply a hardware polling rate");
    const auto directory=std::filesystem::temp_directory_path()/(L"RLA-library-test-"+std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory); const auto path=directory/L"library.json";
    Check(library.Save(path).empty(),"Library save must succeed");
    MouseLibrary restored; std::string error;
    Check(restored.Load(path,error) && restored.Comparisons().size()==library.Comparisons().size() && restored.BoundSetup("hid-b")==sb,
          "Profiles, links, and comparisons must survive restart");
    Check(std::any_of(restored.Comparisons().begin(),restored.Comparisons().end(),[](const auto& run){return run.method==LatencyMethod::DataAge;}) &&
          std::any_of(restored.Comparisons().begin(),restored.Comparisons().end(),[](const auto& run){return run.method==LatencyMethod::Pipeline;}),
          "Pipeline and data age results must both survive restart");
    auto deleted=library;
    const auto first=deleted.Comparisons().front();
    const auto runCount=deleted.Comparisons().size();
    deleted.DeleteComparison(first.recordingKey,first.method);
    Check(deleted.Comparisons().size()==runCount-1 && deleted.FindSetup(sa),"Deleting a result must keep mouse setups");
    deleted.DeleteSetup(sb);
    Check(!deleted.FindSetup(sb) && deleted.FindMouse(b) && deleted.BoundSetup("hid-b").empty(),
          "Deleting a setup must clear its device links but keep its mouse");
    for (const auto& item : deleted.Comparisons()) Check(item.setupA!=sb && item.setupB!=sb,"Deleted setups must leave no dangling ranking results");
    deleted.DeleteMouse(a);
    Check(!deleted.FindMouse(a) && !deleted.FindSetup(sa) && !deleted.FindSetup(wiredB) && deleted.FindSetup(sc),
          "Deleting a mouse must remove its setups and preserve other mice");
    Check(deleted.BoundSetup("hid-a").empty(),"Deleting a mouse must remove device links");
    const auto deletedPath=directory/L"deleted.json";
    Check(deleted.Save(deletedPath).empty(),"Deleted library must save");
    MouseLibrary deletedReloaded;
    Check(deletedReloaded.Load(deletedPath,error) && !deletedReloaded.FindMouse(a) && !deletedReloaded.FindSetup(sb),
          "Deletion must survive restart without invalid references");
    std::filesystem::remove(deletedPath);
    nlohmann::json document; {std::ifstream input(path); input>>document;}
    document["comparisons"][0]["setupA"]="missing";
    {std::ofstream output(path); output<<document;}
    Check(!restored.Load(path,error) && restored.Mice().size()==library.Mice().size(),"Invalid library loads must preserve memory and report failure");
    DataStore store; const auto recordingPath=directory/L"session.json";
    Check(store.SaveToJson(recordingPath,session,{},L"A",L"B"),"Profile session save must succeed");
    const auto loaded=store.LoadFromJson(recordingPath);
    Check(loaded && loaded->mouseB.setupId==sb && loaded->mouseB.name=="Renamed test" && loaded->mouseB.pollingHz==4000,
          "Saved sessions must retain names, setup IDs, and rates");
    MouseLibrary imported; imported.ImportIdentity(loaded->mouseA); imported.ImportIdentity(loaded->mouseB);
    Check(imported.Mice().size()==2 && imported.FindSetup(sb),"Session identities must import without live hardware");
    AppRegressionAccess::RunLibrary(LatencySession(),directory);
    std::filesystem::remove(path); std::filesystem::remove(recordingPath); std::filesystem::remove(directory);
    std::cout << "Mouse profiles, links, rates, ranking graphs, deduplication, persistence and UI checks passed.\n";
}

static void RunAutosaveChecks() {
    using namespace RLA;
    const auto directory = std::filesystem::temp_directory_path() / (L"RLA-autosave-test-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto manual = directory / L"RLA-autosave-manual.json";
    { std::ofstream file(manual); file << "keep me"; }
    const auto child = directory / L"RLA-autosave-20261211-123456-789-1-2.json";
    std::filesystem::create_directory(child);
    auto wait = [](Autosave& archive) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (archive.GetStatus().busy && std::chrono::steady_clock::now() < deadline) Sleep(1);
        Check(!archive.GetStatus().busy, "Autosave worker must complete");
        return archive.GetStatus();
    };
    {
        Autosave archive(directory);
        archive.Save(LatencySession(), L"Reference", L"Test");
        archive.Save(LatencySession(-1.0), L"Reference", L"Test");
        const auto status = wait(archive);
        Check(!status.lastFile.empty(), "Completed recording must autosave");
        DataStore store;
        const auto loaded = store.LoadFromJson(status.lastFile);
        Check(loaded && loaded->eventsB.front().timestamp == LatencySession(-1.0).eventsB.front().timestamp,
              "Autosave must preserve the recording snapshot");
        size_t files = 0;
        for (const auto& entry : std::filesystem::directory_iterator(directory))
            if (entry.is_regular_file() && entry.path() != manual) ++files;
        Check(files == 2, "Consecutive recordings must have distinct autosaves");
        Check(archive.Clear(), "Clear must start when idle");
        Check(wait(archive).lastFile.empty(), "Clearing must remove the last autosave reference");
        Check(std::filesystem::exists(manual) && std::filesystem::is_directory(child), "Clear must preserve manual saves and directories");
        files = 0;
        for (const auto& entry : std::filesystem::directory_iterator(directory)) if (entry.is_regular_file()) ++files;
        Check(files == 1, "Clear must remove owned autosaves");
        archive.Save(LatencySession(), L"Reference", L"Test");
        // Destructor must finish a queued save.
    }
    { Autosave archive(directory); Check(archive.Clear(), "Reopened archive must clear saved files"); wait(archive); }
    {
        Autosave badArchive(manual); // File where a directory is required.
        badArchive.Save(LatencySession(), L"Reference", L"Test");
        Check(wait(badArchive).message.starts_with("Autosave failed:"), "Disk failures must reach the UI status");
    }
    std::filesystem::remove(child);
    std::filesystem::remove(manual);
    std::filesystem::remove(directory);
    std::cout << "Autosave snapshot, queue, clear, shutdown and error checks passed.\n";
}


static RLA::RecordingSession RotateB(RLA::RecordingSession session, double degrees) {
    const double angle = degrees * 3.14159265358979323846 / 180;
    for (auto& e : session.eventsB) {
        const double x = e.deltaX, y = e.deltaY;
        e.deltaX = static_cast<int32_t>(std::lround(x * std::cos(angle) - y * std::sin(angle)));
        e.deltaY = static_cast<int32_t>(std::lround(x * std::sin(angle) + y * std::cos(angle)));
    }
    return session;
}

static void RunPlacementChecks() {
    using namespace RLA;
    for (double degrees : {0.0, 10.0, -25.0}) {
        const auto fit = Analyzer::FitOrientation(RotateB(LatencySession(), degrees));
        std::cout << "Mouse angle rotated=" << degrees << " fit=" << fit.angleDeg << " agreement=" << fit.coherence << '\n';
        Check(fit.valid && std::abs(fit.angleDeg + degrees) < 1.0 && fit.coherence > 0.95,
              "Mouse angle must recover the rotation of B against A");
    }
    auto still = LatencySession(); still.eventsB.resize(10);
    Check(!Analyzer::FitOrientation(still).valid, "Mouse angle needs shared movement");

    MouseLibrary library;
    const auto a = library.AddMouse("Reference"), b = library.AddMouse("Test");
    const auto sa = library.AddSetup(a, "Wired", 8000, ""), sb = library.AddSetup(b, "Wireless", 4000, "");
    int run = 0;
    auto add = [&](double degrees, double differenceMs, bool swapped) {
        auto session = RotateB(LatencySession(), degrees); session.endTimestamp += ++run;
        session.mouseA = library.Identity(sa); session.mouseB = library.Identity(sb);
        if (swapped) { std::swap(session.eventsA, session.eventsB); std::swap(session.mouseA, session.mouseB); differenceMs = -differenceMs; }
        auto fit = Analyzer::FitLatency(session); fit.differenceMs = differenceMs;
        Check(library.AddComparison(session, fit, LatencyMethod::Pipeline), "Placement test run must be stored");
        return MouseLibrary::RecordingKey(session);
    };
    add(10, 0.6, false); add(10, 0.8, false); add(-10, -0.2, false);
    add(10, 0.7, true); // Same placement, recorded with A and B swapped.
    Check(library.KeysWithoutAngle().empty(), "New results must store their mouse angle");
    auto rows = library.Placements(false);
    Check(rows.size() == 1, "One setup pair must give one placement row");
    const double sign = rows[0].first == sa ? 1 : -1; // Values are second minus first.
    const auto& tilted = sign > 0 ? rows[0].negative : rows[0].positive; // B rotated +10: angle B onto A is -10.
    const auto& other = sign > 0 ? rows[0].positive : rows[0].negative;
    Check(tilted.runs == 3 && std::abs(tilted.medianMs - sign * 0.7) < 1e-9 && std::abs(std::abs(tilted.meanAngleDeg) - 10) < 1,
          "Swapped A/B runs must join their placement with consistent signs");
    Check(other.runs == 1 && std::abs(other.medianMs + sign * 0.2) < 1e-9, "The other placement must be kept apart");
    auto rankedMs = [&](bool corrected) {
        double first = 0, second = 0;
        for (const auto& rank : library.Ranking(LatencyMethod::Pipeline, corrected)) {
            if (rank.setupId == sa) first = rank.relativeMs;
            if (rank.setupId == sb) second = rank.relativeMs;
        }
        return second - first;
    };
    Check(std::abs(rankedMs(false) - 0.65) < 1e-9, "Without correction, the ranking must use the median of all runs");
    Check(std::abs(rankedMs(true) - 0.25) < 1e-9, "With correction, the ranking must use the mean of the placement medians");
    Check(rows[0].balanced && std::abs(rows[0].balancedMs - sign * 0.25) < 1e-9, "Balanced must average the two placement means");
    const auto note = library.Placement(sa, sb, -10, "");
    Check(note.same == 3 && note.opposite == 1 && std::abs(note.oppositeAngleDeg - 10) < 1,
          "A new run must be compared with earlier runs of both placements");
    Check(library.SetAngle(std::string(64, 'f'), 5) == 0 && library.SetAngle(library.Comparisons()[0].recordingKey, 400) == 0,
          "Unknown recordings and invalid angles must not be stored");
    const auto directory = std::filesystem::temp_directory_path() / (L"RLA-placement-" + std::to_wstring(GetCurrentProcessId()));
    const auto path = directory / L"mice.json";
    Check(library.Save(path).empty(), "Library with angles must save");
    MouseLibrary loaded; std::string error;
    Check(loaded.Load(path, error) && loaded.Comparisons().size() == library.Comparisons().size() &&
          std::abs(loaded.Comparisons()[0].angleDeg - library.Comparisons()[0].angleDeg) < 1e-9, "Mouse angles must survive save and load");
    {
        nlohmann::json j; { std::ifstream input(path); input >> j; }
        for (auto& c : j["comparisons"]) c.erase("angleDeg");
        { std::ofstream output(path); output << j; }
        MouseLibrary old;
        Check(old.Load(path, error) && old.KeysWithoutAngle().size() == 4 && old.Placements(false).empty(),
              "Libraries saved before mouse angles must still load");
        j["comparisons"][0]["angleDeg"] = "x"; { std::ofstream output(path); output << j; }
        Check(!old.Load(path, error), "An invalid stored angle must be rejected");
    }
    std::error_code ignored; std::filesystem::remove_all(directory, ignored);
}


static void RunEnvironmentChecks() {
    using namespace RLA;
    Environment::CpuTimes start{100, 200, 100, true}, end{150, 300, 200, true};
    Check(std::abs(Environment::CpuLoadPercent(start, end) - 75) < 1e-9, "CPU load must count kernel time without idle time");
    Check(Environment::CpuLoadPercent(end, start) < 0 && Environment::CpuLoadPercent({}, end) < 0, "Invalid CPU readings must be unknown");
    const auto matched = Environment::MatchKnownPrograms({"Synergy.exe", "explorer.exe", "AutoHotkey64.exe", "synergy-core.exe"});
    Check(matched == std::vector<std::string>{"AutoHotkey", "Synergy"}, "Known programs must match case-insensitively, once per name");
    Check(Environment::InstanceIdFromPath(L"\\\\?\\HID#VID_36A7&PID_A866&MI_00#b&143ad9a1&0&0000#{378de44c-56ef-11d1-bc8c-00a0c91405dd}") ==
          L"HID\\VID_36A7&PID_A866&MI_00\\b&143ad9a1&0&0000", "Device paths must convert to instance IDs");
    RecordingSession session = LatencySession();
    Environment::CpuTimes cpu;
    Environment::Begin(session, cpu);
    Environment::End(session, cpu);
    const auto& e = session.environment;
    Check(e.available && !e.windowsVersion.empty() && e.timerResolutionMs > 0 && e.usbHubsA == -1,
          "A snapshot must read this PC and leave unknown devices unknown");
    std::cout << "Environment: " << Environment::Summary(e) << '\n';
    const auto directory = std::filesystem::temp_directory_path() / (L"RLA-environment-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto path = directory / L"session.json";
    session.environment.knownPrograms = {"Synergy"}; session.environment.usbControllerA = "Test controller";
    session.environment.usbControllerIdA = "PCI\\VEN_1"; session.environment.usbHubsA = 2; session.environment.cpuLoadPercent = 12.5;
    DataStore store;
    Check(store.SaveToJson(path, session, {}, L"Mouse A", L"Mouse B"), "Session with environment must save");
    auto loaded = store.LoadFromJson(path);
    Check(loaded && loaded->environment.available && loaded->environment.knownPrograms == session.environment.knownPrograms &&
          loaded->environment.usbControllerIdA == "PCI\\VEN_1" && loaded->environment.usbHubsA == 2 &&
          std::abs(loaded->environment.cpuLoadPercent - 12.5) < 1e-9 && loaded->environment.windowsVersion == e.windowsVersion,
          "Environment must survive save and load");
    Check(MouseLibrary::RecordingKey(*loaded) == MouseLibrary::RecordingKey(session), "Environment must not change the recording identity");
    session.environment.cpuLoadPercent = 101;
    Check(!store.SaveToJson(path, session, {}, L"Mouse A", L"Mouse B"), "Invalid CPU load must fail before saving");
    loaded = store.LoadFromJson(path);
    Check(loaded && loaded->environment.cpuLoadPercent == 12.5, "Failed saves must preserve the previous recording");
    session.environment = {};
    Check(store.SaveToJson(path, session, {}, L"Mouse A", L"Mouse B"), "Saving without environment must succeed");
    loaded = store.LoadFromJson(path);
    Check(loaded && !loaded->environment.available, "Recordings without environment must load without it");
    MouseLibrary library; library.recordEnvironment = true;
    Check(library.Save(directory / L"mice.json").empty(), "Library must save the environment option");
    MouseLibrary reloaded; std::string error;
    Check(reloaded.Load(directory / L"mice.json", error) && reloaded.recordEnvironment && !MouseLibrary{}.recordEnvironment,
          "The environment option must persist and be off by default");
    std::error_code ignored; std::filesystem::remove_all(directory, ignored);
}

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) == "--soak") {
            auto session=LatencySession();
            if (argc>3) { RLA::DataStore store; auto loaded=store.LoadFromJson(argv[3]); Check(loaded.has_value(),"Could not load soak recording"); session=std::move(*loaded); }
            RLA::AppRegressionAccess::RunSoak(session, argc > 2 ? std::stoi(argv[2]) : 360); return 0;
        }
        // Optional targeted check on a local recording with a user-supplied scale.
        if (argc > 1) {
            RLA::DataStore store;
            const auto recording = store.LoadFromJson(argv[1]);
            Check(recording.has_value(), "Could not load the supplied recording");
            if (argc > 2 && std::string_view(argv[2]) == "--latency") {
                for (auto binning : {RLA::LatencyBinning::TimeWeighted, RLA::LatencyBinning::Arrival}) {
                const auto started = std::chrono::steady_clock::now();
                const auto latency = RLA::Analyzer::FitLatency(*recording, 4, binning);
                std::array<size_t,4> features{};
                for (const auto& match:latency.matches) ++features[static_cast<size_t>(match.feature)];
                std::cout << (binning == RLA::LatencyBinning::Arrival ? "Data age (arrival time)" : "Pipeline (time-weighted)")
                          << " valid=" << latency.valid << " B-A=" << latency.differenceMs
                          << " ms MAD=" << latency.spreadMs << " bins=" << latency.binMs << " cycles=" << latency.matchedCycles
                          << " points=" << latency.matches.size() << " candidates=" << latency.candidatePairs << " elapsed="
                          << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-started).count() << " ms\n"
                          << "Minimum=" << features[0] << " Falling=" << features[1]
                          << " Rising=" << features[2] << " Maximum=" << features[3] << '\n'
                          << latency.message << '\n';
                }
                return 0;
            }
            const auto fit = RLA::Analyzer::FitScaleB(*recording);
            Check(fit.valid, "The supplied recording must have a valid scale fit");
            std::cout << "Recording scale=" << fit.scale << ", matched sections=" << fit.matchedWindows
                      << "/" << fit.testedWindows << '\n';
            if (argc > 2) {
                const double expected = std::stod(argv[2]);
                Check(expected > 0 && std::abs(fit.scale / expected - 1) < 0.01,
                      "Recording fit must be within 1 percent of the supplied manual scale");
                std::cout << "Manual scale check passed (within 1 percent).\n";
            }
            return 0;
        }
        RLA::InputEngineRegressionAccess::Run();
        RunWindowMessageChecks();
        RunFramePacingChecks();
        RLA::AppRegressionAccess::CheckPlotProcessing();
        RLA::AppRegressionAccess::CheckMovementCache(LatencySession());
        RLA::AppRegressionAccess::RunCaptureTest();
        RLA::RendererRegressionAccess::Run();
        RunLatencyChecks();
        RunDataAgeChecks();
        RunMouseLibraryChecks();
        RunRankingFilterChecks();
        RunPlacementChecks();
        RunEnvironmentChecks();
        RunAutosaveChecks();
        RunBinningChecks();
        RunTimingPauseChecks();
        RunComparisonChecks();
        using namespace RLA;
        using json = nlohmann::json;
        const auto directory = std::filesystem::temp_directory_path() /
            (L"RLA-regression-" + std::to_wstring(GetCurrentProcessId()));
        std::filesystem::create_directories(directory);
        const auto path = directory / L"Messung-\u9f20\u6807.json";
        const auto csv = directory / L"Messung-\u9f20\u6807.csv";
        const auto invalidPath = directory / L"invalid.json";
        RecordingSession session;
        session.startTimestamp = 100;
        session.endTimestamp = 110;
        session.qpcFrequency = 1000;
        session.capture = {true, 16000, 12000, 64, 1, 2, ERROR_ACCESS_DENIED, true};
        session.captureTestMode=3; session.testCursorConfined=true; session.testStartDrops=1; session.testStartErrors=1;
        session.eventsA = { {nullptr, 101, 300000, 400000},
                            {nullptr, 102, (std::numeric_limits<int32_t>::min)(), 0} };
        DataStore store;
        Check(store.SaveToJson(path, session, {}, L"Mouse A", L"Mouse B"), "Save failed");
        auto loaded = store.LoadFromJson(path);
        Check(loaded && loaded->capture.available && loaded->capture.packets == 16000 &&
              loaded->capture.groupedPackets == 12000 && loaded->capture.maxBatch == 64 &&
              loaded->capture.readErrors == 1 && loaded->capture.droppedEvents == 2 &&
              loaded->capture.lastError == ERROR_ACCESS_DENIED && loaded->capture.legacySuppressed,
              "Capture diagnostics must survive JSON round trip");
        Check(loaded && loaded->eventsA.size() == 2 && loaded->eventsA[1].deltaX == session.eventsA[1].deltaX,
              "JSON round trip must preserve movement values");
        Check(loaded->captureTestMode==3 && loaded->testCursorConfined && loaded->testStartDrops==1 && loaded->testStartErrors==1,"Test settings must survive save/load");
        AppRegressionAccess::Run(*loaded);
        Check(store.ExportToCsv(csv, *loaded), "CSV export failed");
        std::ifstream csvInput(csv);
        std::string csvText((std::istreambuf_iterator<char>(csvInput)), {});
        Check(csvText.find("1000.00,A,300000,400000,500000.00") != std::string::npos,
              "CSV must use the saved clock and correct magnitude");
        Check(csvText.find("2147483648.00") != std::string::npos, "INT32_MIN magnitude must be valid");
        csvInput.close();

        json baseline;
        { std::ifstream input(path); input >> baseline; }
        {
            auto changed = session;
            changed.eventsA[0].deltaX = 0;
            Check(!store.SaveToJson(path, changed, {}, L"A", L"B", SaveMode::CreateNew),
                  "An autosave collision must never replace a file");
            changed.mouseA.name = std::string(1, static_cast<char>(0xff));
            Check(!store.SaveToJson(path, changed, {}, L"A", L"B"), "Malformed UTF-8 must fail during serialization");
            json unchanged;
            { std::ifstream input(path); input >> unchanged; }
            Check(unchanged == baseline, "Serialization failure must preserve the previous file");
            const HANDLE lock = CreateFileW(csv.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            Check(lock != INVALID_HANDLE_VALUE, "CSV test must be able to hold a read lock");
            const bool replaced = store.ExportToCsv(csv, changed);
            CloseHandle(lock);
            Check(!replaced && !store.GetLastError().empty(), "A blocked replacement must report failure");
            for (const auto& entry : std::filesystem::directory_iterator(directory))
                Check(entry.path().extension() != L".part", "Failed writes must clean up temporary files");
        }
        auto reject = [&](json document) {
            { std::ofstream output(invalidPath); output << document; }
            Check(!store.LoadFromJson(invalidPath), "Invalid session must be rejected");
            Check(!store.GetLastError().empty(), "Load failure must have an error message");
        };
        auto invalid = baseline; invalid.erase("session"); reject(invalid);
        invalid = baseline; invalid["capture"]["packets"] = -1; reject(invalid);
        invalid = baseline; invalid["version"] = 2; reject(invalid);
        invalid = baseline; invalid["session"]["qpcFrequency"] = 0; reject(invalid);
        invalid = baseline; invalid["session"]["qpcFrequency"] = 0.5; reject(invalid);
        invalid = baseline; invalid["eventsA"] = json::object(); reject(invalid);
        invalid = baseline; invalid["mouseA"]["eventCount"] = 1; reject(invalid);
        invalid = baseline; invalid["mouseA"]["profile"]["pollingHz"] = -1; reject(invalid);
        invalid = baseline; invalid["eventsA"][0]["dx"] = 2147483648LL; reject(invalid);
        invalid = baseline; invalid["eventsA"][0]["t"] = 99; reject(invalid);
        invalid = baseline; invalid["eventsA"][1]["t"] = 100; reject(invalid);
        invalid = baseline; invalid["eventsA"][1]["t"] = 111; reject(invalid);
        Check(store.LoadFromJson(path).has_value() && store.GetLastError().empty(),
              "A successful operation must clear the previous error");
        const auto legacy = store.LoadFromJson(testData / "legacy-v1.json");
        Check(legacy && legacy->eventsA.size() == 6735 && legacy->eventsB.size() == 6766 &&
              !legacy->capture.available && legacy->mouseA.setupId.empty(),
              "Original v1 sessions without profiles or capture diagnostics must still load");

        // Invalid export must leave an existing file intact.
        session.qpcFrequency = 0;
        Check(!store.ExportToCsv(csv, session), "Invalid export must fail");
        { std::ifstream input(csv); std::string text((std::istreambuf_iterator<char>(input)), {});
          Check(text == csvText, "Invalid export must preserve the previous file"); }
        std::filesystem::remove(path);
        std::filesystem::remove(csv);
        std::filesystem::remove(invalidPath);
        std::filesystem::remove(directory);
        std::cout << "All regression checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
