# Relative Latency Analyzer (RLA)

Compare the input latency of two mice on Windows, side by side, from one recording.

Move both mice together. RLA timestamps the movement reports that Windows delivers. It finds matching movements in both curves and estimates which mouse reports them first. The library stores and ranks results by mouse, connection, and polling rate.

**[Download for Windows x64](https://github.com/scherzma/RLA/releases/latest)** · [Installation guide](docs/INSTALL.md) · [Build from source](docs/BUILD.md) · [Technical details](docs/TECHNICAL.md)

![Hold both mice in one hand, press them together, and move them back and forth. RLA records the movement speed of each mouse on one clock; B arrives later than A.](docs/images/move-both-mice.gif)

## Highlights

- **Two mice, one recording.** Both mice share the same clock, so there is no external reference to calibrate.
- **Data age: when the movement reaches the PC.** The main result includes everything from the hand's motion to the application: sensor, firmware, link, Windows, and the sampling delay of the polling rate. **Pipeline** is the same without the sampling delay. [Read more](#data-age-and-pipeline).
- **Checks before results.** Matching minima, maxima, and slope points must agree in shape and direction over at least three movement cycles. Pauses, independent movement, and conflicting estimates are rejected.
- **Mouse library.** Name each physical mouse, keep wired and wireless setups apart, and rank all mice against a reference. The polling rate is detected from each recording.
- **Portable.** One executable. No installer, no runtime, no driver.

## Quick start

1. Download **RLA-*version*-windows-x64.zip** from [Releases](https://github.com/scherzma/RLA/releases/latest), extract it, and open **RLA.exe**. Windows 10 or 11, x64, DirectX 11.
2. **Assign A and B.** Select **Assign A**. Move only the reference mouse. When RLA asks for B, move only the test mouse. Use **Mouse settings** to name each mouse and set its connection.
3. **Start recording.** Hold both mice in one hand, press them together, and move them back and forth through several smooth cycles.
4. **Stop** with a click or Esc. The recording is saved automatically.
5. **Analyze latency.** RLA shows both results, names the faster mouse, and gives the spread and the number of matched cycles. Linked mice are analyzed and ranked automatically.
6. **Inspect the graph.** Use **Previous**, **Next**, and **Zoom to match**. In a narrow window, open **Matches** first. Select **Fit view** to see the full recording again.

Select **Load session** to open an existing recording. Use **Mouse library** to manage profiles. Open **Rankings** to compare saved results. Select **Recording** to return to the graph.

The [installation guide](docs/INSTALL.md) covers updates, saved files, and troubleshooting.

## How it works

![Both curves are drawn, then matching minima, maxima, and 50 % slope points are marked, and B−A is the median offset over the matched cycles.](docs/images/how-it-works.svg)

1. Both mice make the same movement, because they are held and pressed together.
2. RLA builds a smooth movement curve for each mouse using the recorded times. Both curves use the same time scale, even at different polling rates.
3. It finds the same features in both curves: minima, maxima, and the 50 % points on each slope. A feature counts only if the shape and direction around it match.
4. Each matched cycle votes once. **B−A** is the median, and **Spread** is how much the matched points vary.

![RLA after Analyze latency: both curves, the Data age and Pipeline results, and the matched features.](docs/images/movement.png)

*In the [sample recording](tests/data/latency-500hz-8000hz.json), the WLMouse Miao (A, 500 Hz) leads by 0.166 ms in Pipeline. The OP1 8k v2 (B, 8000 Hz) leads by 0.774 ms in Data age. The difference is close to the 0.94 ms of extra sampling age expected at 500 Hz.*

**Display > Smooth comparison** shows movement in counts per millisecond. Select **Raw reports** to inspect individual events or **Time bins** to compare fixed windows. Analyzing a recording keeps your chosen view.

## Data age and pipeline

A mouse sends one report per polling interval T. Each report holds the motion of the whole interval before it. On average, that motion is T/2 old when the report is sent.

![A 500 Hz report covers 2 ms of motion and arrives after the pipeline time P. Pipeline spreads its counts over the interval and shifts by P; Data age places them at arrival and shifts by P + T/2.](docs/images/pipeline-vs-data-age.svg)

| Result | What it measures | Use it for |
| --- | --- | --- |
| **Data age (arrival time)**, default | When the movement reaches the PC: Pipeline plus the mean sampling age T/2. The counts stay at the time they arrive. | Which mouse moves the cursor sooner |
| **Pipeline (time-weighted)** | Delay after sampling: sensor, firmware, link, and Windows. The counts of each report are spread over its interval, which removes the sampling age. | Is a difference caused by the polling rate, or by the sensor, firmware, or link? |

For a steady report rate, the expected relationship is **Data age ≈ Pipeline + (T_B - T_A) / 2** for B-A.

| Polling rate | 125 Hz | 250 Hz | 500 Hz | 1000 Hz | 2000 Hz | 4000 Hz | 8000 Hz |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Mean sampling age T/2 | 4 ms | 2 ms | 1 ms | 0.5 ms | 0.25 ms | 0.125 ms | 0.0625 ms |

With A at 8000 Hz and B at 500 Hz, equal pipeline delays give a Pipeline result near 0 ms. Data age puts B about (2 - 0.125) / 2 = 0.94 ms later. The [regression checks](tests/Regression.cpp) allow an error below 0.05 ms for each result on synthetic recordings from 500 to 8000 Hz. In [32 recordings analyzed before v1.4.1](docs/TECHNICAL.md), measured Data age minus Pipeline matched (T_B - T_A) / 2 with a median deviation of 0.017 ms.

## Library and rankings

![Mouse library: one name per physical mouse, with its wired and wireless setups and detected polling rates.](docs/images/library.png)

Use one name for each physical mouse and link its wired and wireless connections to it. Each connection and detected polling rate gets its own ranking entry; DPI does not. Add setup notes to compare other settings separately.

![Rankings: both results of the latest recording, the Result selector, and the Data age ranking against a reference.](docs/images/rankings.png)

- **Result:** **Data age** (default) or **Pipeline**. They are ranked separately.
- **Runs per setup** defaults to **All**. Choose **Latest** for the most recently saved runs or **Best** for the lowest latencies. The number limits the total runs per setup across all comparison mice. **Saved runs > Counts for** shows which setup uses each run.
- Type `wireless` or `wireless 2000` in the filter. Clear **Keep reference row** to hide a reference that does not match. The filter keeps the original places and time differences.
- Recordings saved before Data age existed get a calculated Data age: their Pipeline result + (T_B - T_A) / 2 from the detected Hz. **Saved runs** marks these as *calc.*; opening and analyzing a run measures it.
- **Correct for mouse placement** is on by default. **Best 4** takes two runs from each placement when possible. RLA matches opposite placements against the same setup. It fills any extra slots by corrected latency. An asterisk in **Runs** marks results that lack a full correction. Check **Mouse placement** and record the same pair with the mice on opposite sides.
- **Typical** combines the selected runs and sets the order. **Fastest run** and **Latest run** show selected runs against the named reference. Click one to open its recording.

**Negative means faster, positive means slower.** Separate tables appear only when no comparison connects their mice. The screenshots show one [test recording](tests/data/latency-500hz-8000hz.json). Other recordings can give different results.

## Saved files

Automatic recordings and library data are stored in `%LOCALAPPDATA%\RLA`. Updates keep this folder. You choose the location for manual saves and CSV exports.

| Path | Contents |
| --- | --- |
| `Autosaves` | Completed recordings |
| `Runs` | Recordings that belong to ranking results |
| `mice.json` | Mouse names, device links, and results |
| `Diagnostics` | Logs if the app stops responding |

**Autosaves > Open folder** shows the recordings; **File > Load Session** opens one again. Results from earlier analysis methods stay in the library. A library with Data age results cannot be opened by RLA versions before Data age was added.

## Measurement limits

- RLA compares two mice. It does not measure absolute click-to-photon or USB latency.
- The result includes everything from the motion to the application timestamp: sensor, firmware, wireless link, USB, and Windows input handling. Differences in how the two mice move also count.
- **Spread** shows how much the matched points vary. It is not an accuracy figure. Repeat runs and inspect the curves.
- **Placement.** The hand also rotates a little, so two mice at different spots do not reverse at exactly the same time. Changing how the mice sit can shift a result by up to about 1 ms. RLA measures the angle between the two sensors in each run (**Mouse angle**) and warns when it differs from earlier runs of the same pair. **Rankings > Mouse placement** groups runs by the sign of the angle and shows **Corrected result**, the mean of both placements. Swap the two mice halfway through a session to get both.
- Close input-sharing software. In local tests, an active Synergy reduced the observed event rate; closing it restored the rate.
- **Capture options > Record environment** (off by default) saves the Windows version, power plan, CPU load, timer resolution, each mouse's USB controller, and which known input-affecting programs were running, with each recording. It warns when such a program is running.

## Build from source

Install Microsoft C++ Build Tools with **Desktop development with C++** and **C++ CMake tools for Windows**. Then, in PowerShell:

```powershell
git clone https://github.com/scherzma/RLA.git
cd RLA
git clone https://github.com/microsoft/vcpkg.git ..\vcpkg
..\vcpkg\bootstrap-vcpkg.bat
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -VcpkgRoot ..\vcpkg -Test -Package
```

This builds with CMake, Ninja, and vcpkg, runs the regression checks, and writes `out/cmake-release/RLA.exe` and a portable ZIP. Pass `-VcpkgRoot` with the path of an existing vcpkg checkout if you have one. [Build from source](docs/BUILD.md) covers direct CMake commands and Visual Studio.

## More

[Technical details](docs/TECHNICAL.md) · [Source guide](docs/SOURCE.md) · [Regression checks](tests/README.md) · [Capture diagnostic tools](tools/RawInputProbe/README.md)

[Render the screenshots](docs/SOURCE.md#screenshots) with the test recording. The diagrams come from `tools/Screenshots/diagrams.py` and `move_gif.py`.
