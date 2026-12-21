# Source guide

RLA is a Windows x64 application. [Build and test it](BUILD.md) with PowerShell or Visual Studio.

## From input to result

| Task | Start here |
| --- | --- |
| Window messages and frame timing | [main.cpp](../main.cpp), [WindowMessages.h](../src/WindowMessages.h), [FramePacer.h](../src/FramePacer.h) |
| Device assignment | [DeviceManager.cpp](../src/DeviceManager.cpp) |
| Raw Input and the queue | [InputEngine.cpp](../src/InputEngine.cpp), [RingBuffer.h](../src/RingBuffer.h) |
| Recording control and background tasks | [App.cpp](../src/App.cpp), [App.h](../src/App.h) |
| Navigation, device setup and recording controls | [RecordingUI.cpp](../src/RecordingUI.cpp), [Ui.h](../src/Ui.h) |
| Optional environment data | [Environment.cpp](../src/Environment.cpp) |
| Bins, scale, sensor angle and event timing | [Analyzer.cpp](../src/Analyzer.cpp) |
| Pipeline and Data age estimates | [Latency.cpp](../src/Latency.cpp) |
| Plot controls, smoothing and display cache | [Plots.cpp](../src/Plots.cpp) |
| Direct3D, fonts and display scaling | [Renderer.cpp](../src/Renderer.cpp) |
| Profiles, setup links and rankings | [MouseLibrary.cpp](../src/MouseLibrary.cpp), [MouseLibraryUI.cpp](../src/MouseLibraryUI.cpp) |
| Recording format, exports and autosaves | [Types.h](../src/Types.h), [DataStore.cpp](../src/DataStore.cpp), [FileOutput.h](../src/FileOutput.h), [Autosave.cpp](../src/Autosave.cpp) |

The input thread puts movement reports in a queue. The UI thread assigns the reports to A or B. Latency analysis runs on a copy of the recording. The UI discards results if a different recording is now open.

Use the saved counter frequency when reading a recording. Display settings must leave the original events unchanged. See [measurement details](TECHNICAL.md) and [regression checks](../tests/README.md).

## Build targets

- `RLA` is the desktop application. `rla_core` contains the code shared with the regression and screenshot tools.
- `RLARegression` runs the [tests](../tests/Regression.cpp). The two recordings in [tests/data](../tests/data) cover older files and a measured mouse pair.
- `RawInputProbe` is an [independent diagnostic](../tools/RawInputProbe/README.md). It uses its own capture code.
- `RLAScreenshots` uses a test recording or the local library to [render documentation images](../tools/Screenshots/Screenshots.cpp).

When you add an application source file, update [CMake](../CMakeLists.txt), the [Visual Studio project](../RLA.vcxproj) and its [filters](../RLA.vcxproj.filters). Both builds restore the dependencies from [vcpkg.json](../vcpkg.json). Keep generated packages and local recordings out of Git.

## Screenshots

After a [test build](BUILD.md), run this command from the repository root.

```powershell
.\out\cmake-release\RLAScreenshots.exe out\screenshots --sample 1280 720 1.0
```

The last three values set the width, height and text scale. Use `800 600 1.3` to check large text in a small window. The tool writes BMP files for setup, all three plots, the library and rankings. With `--sample`, it uses the [test recording](../tests/data/latency-500hz-8000hz.json) in memory. It does not read or change the local library. Omit the sample flag and dimensions to render the latest local pipeline result.
