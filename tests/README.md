# Regression checks

Run `.\tests\run.ps1` from PowerShell. It uses the [same CMake build](../docs/BUILD.md) as `.\build.ps1 -Test`. Both commands run the RLA suite and two probe checks. The wrapper also copies the test executable to `x64/Regression/Regression.exe` for the commands below.

The tests use `tests/data/legacy-v1.json` and `tests/data/latency-500hz-8000hz.json`. Both are fixed inputs. A manual save to `session.json` cannot change either fixture.

## Plots and recordings

The checks cover imported plot data, saved timer frequency, movement magnitude, recording boundaries, assignment cancellation, rate resets, JSON validation, CSV output, Unicode paths, and legacy sessions. A locked CSV, a duplicate autosave name, or a JSON serialization error must leave the previous file intact. Failed writes must remove temporary files.

Scale checks cover delay, different event rates (including 125 Hz and 8 kHz), independent movement, collision outliers, conflicting scale estimates, insufficient data, and clearing stale settings. Timing checks cover exact 8 kHz intervals, moving means, idle windows, duplicate timestamps, and interval statistics. All three plot modes generate ImGui/ImPlot frames without a GPU. These checks do not test real mouse timing or visible window interaction.

Binning checks reproduce whole-report boundary spikes with a steady signal and timestamp jitter. They compare the error with time weighting, verify signed count conservation at fractional bin widths, and cover clock drift, duplicate timestamps, long idle gaps, and invalid parameters. The centered motion tests check steady movement under arrival jitter, signed area, timing centroids, sparse gaps and invalid input for both timing models.

Scale regression coverage also includes a small axis rotation in the dominant matching movement, with a minority of aligned sections at a different scale. This prevents vector-based selection from choosing the wrong amplitude for the magnitude plot.

After building, run `./x64/Regression/Regression.exe <session.json> <manual-scale>` for a targeted check of a local recording. This prints the automatic scale and accepted section count, then requires agreement with the supplied manual scale within 1%. It does not copy the recording into the repository.

Stop/restart checks use two 2 kHz movement segments separated by a one-second pause. They verify a break in the mean curve, immediate mean recovery, preserved raw gap statistics, zero window rates during idle time, and the configurable gap threshold. The UI tests inspect actual ImPlot axis ranges after showing/hiding gaps and resetting an excessively wide view.

The UI test opens the recording at 1280 x 720 and 640 x 480. It checks the fixed navigation, opens the result review, returns to device setup and verifies the recording key. It also starts and cancels reference assignment. [Render all pages](../docs/SOURCE.md#screenshots) to check the layout with Windows fonts.

View tests verify that manual panning below zero remains intact, hiding settings and summary increases graph height, and both single-graph modes use the available height.

References used for the fixes:

- [Microsoft: QueryPerformanceFrequency](https://learn.microsoft.com/en-us/windows/win32/api/profileapi/nf-profileapi-queryperformancefrequency). The counter frequency is fixed at system boot. Imported recordings must use their stored frequency.
- [nlohmann JSON: Number handling](https://json.nlohmann.me/features/types/number_handling/). Numeric conversions can change the value. The loader checks integer types and ranges before conversion.

## Capture and UI

Buffered-input checks simulate 16,000 separate reports from two mice. They check report order, device identity, unchanged counts, shared batch timestamps, buffer growth, empty queues, invalid packets, read failures, queue overflow, and stopped input. A real message-only window checks registration and thread shutdown. JSON round trips preserve optional capture diagnostics; negative counters are rejected. These tests do not emulate USB hardware or prove real 8 kHz performance.

UI message-loop checks simulate continuously available client and title-bar cursor movement. They require a bounded drain, delivery of button/key/wheel/resize messages, continued movement on the next frame, and immediate handling of quit. Cursor confinement requires a foreground RLA window; headless recording checks must leave the system cursor unrestricted. Actual focus changes and cursor confinement require a manual window check.

Raw-capture checks verify the mouse-only `RIDEV_NOLEGACY` registration, restoration of the previous registration flags, explicit registration failure reporting, one-shot stop clicks with zero movement, Esc and focus-loss stopping, and capture-mode metadata round trips. Failure tests use a fake API. A native Windows check also enables and restores the mode and queries the actual registered flags. Physical capture performance and interactive controls still need a new recording.

## Latency and rankings

Pipeline and data age checks sample a smooth motion at each mouse's report rate. A runs at 8 kHz with a 0.5 ms pipeline; B runs at 500, 1000, 2000, 4000, and 8000 Hz with a 1.0 ms pipeline, at three sample phases. The time-weighted difference must be +0.5 ms and the arrival-time difference +0.5 + (T_B - T_A)/2 ms, each within 0.05 ms. A saved 500 Hz vs 8 kHz recording in `tests/data` pins the v1.4.1 pipeline fit. Moving the recording start must preserve the matched features, spread and latency in both models. Adding a fractional delay to B must change the estimate by that delay. Swapping the mice must reverse its sign. App and library checks verify that both results are saved under separate method ids, re-analysis replaces them, and pipeline rankings ignore data age results. Recordings without a measured data age get one calculated from their newest pipeline result plus (T_B - T_A)/2; a measured value is never replaced, also when it is excluded.

Latency checks use integrated sinusoidal movement at 8 kHz and 4 kHz with different amplitudes and known positive, negative, and zero shifts. They exercise minima, maxima, rising and falling half-height crossings, mismatched direction, collision outliers, pauses, flat curves, and invalid data. UI checks verify background completion, rejection of stale results after a new session, fit-marker rendering, and centering a selected pair. To inspect a local recording without an expected answer, run `./x64/Regression/Regression.exe <session.json> --latency`. This prints the Pipeline and Data age results and run times. Synthetic accuracy is not hardware measurement accuracy.

## Storage and environment

Environment checks cover CPU load, device paths, program matching, and the optional environment snapshot. The setting must default to off and survive a library reload. Invalid CPU load must fail validation.

Autosave tests use a temporary directory. They cover distinct files, snapshot round trips, queued saves, completion at shutdown, disk errors, and clearing only owned files while preserving manual files and directories. No user autosaves are deleted by tests. Responsiveness checks also cover continuous non-motion messages, producer activity during event consumption, invalid gap spacing, and very long idle gaps.

Mouse-library checks cover profile names, wired/wireless links, separate polling settings, imported identities, content-based recording IDs, duplicate analysis, excluded runs, and connected ranking groups. Synthetic steady movement checks rate estimates from 125 Hz to 8 kHz; grouped arrivals and sparse one-count movement must remain unknown. Persistence tests use a temporary folder, exercise disk errors and retry, and require all retained recordings to exist before publishing the library. The library UI also generates ImGui frames.

## Replay and responsiveness

The capture regression reads the report removed by `GetMessageW` through `GetRawInputData` before testing buffered reads. Run `./x64/Regression/Regression.exe --soak 360 [session.json]` for a six-minute test with a hidden native window, real rendering, and the capture thread. It loads the optional recording (or synthetic movement), fits scale and latency, resizes the render target, and checks capture-thread responsiveness every 30 seconds. It does not add library results or inject physical USB reports.

Frame-pacing checks print the old and new mean wait intervals on the current system. Movement-cache checks require reuse across unchanged frames, invalidation after scaling or loading an equal-length recording, exact raw-mode values, and unchanged saved events. Switching between Data age and Pipeline must refresh the smooth curve and retain the correct time origin. Both movement plots must bound the number of gap points. Signed X/Y values must use the same time windows and the selected sample count. Native renderer checks remain enabled.

Latency regression checks also reduce movement counts, add timestamp jitter, and combine occasional reports. All feature modes must retain known positive, zero, and negative differences. Native renderer checks require deferred/coalesced resizes and a supported nonblocking presentation call. The monitor test keeps a window responsive inside a message loop without completing frames; the log must still report the stopped frame progress.
