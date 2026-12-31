#include "Analyzer.h"

#include <cmath>
#include <algorithm>
#include <limits>
#include <map>

namespace RLA {

namespace {
    double MedianInterval(const std::vector<MouseEvent>& events, double frequency) {
        std::vector<double> intervals;
        intervals.reserve(events.size());
        for (size_t i = 1; i < events.size(); ++i) {
            if (events[i].timestamp > events[i - 1].timestamp)
                intervals.push_back((events[i].timestamp - events[i - 1].timestamp) * 1000.0 / frequency);
        }
        if (intervals.empty()) return 0.0;
        auto middle = intervals.begin() + intervals.size() / 2;
        std::nth_element(intervals.begin(), middle, intervals.end());
        return *middle;
    }
}

std::vector<MovementBin> Analyzer::BinMovement(const std::vector<MouseEvent>& events,
    int64_t startTimestamp, double frequency, double binMs, bool timeWeighted) {
    std::vector<MovementBin> bins;
    if (events.empty() || startTimestamp < 0 || !std::isfinite(frequency) || frequency <= 0 ||
        !std::isfinite(binMs) || binMs < 0.01) return bins;
    int64_t previous = startTimestamp;
    for (const auto& event : events) {
        if (event.timestamp < previous) return bins;
        previous = event.timestamp;
    }
    // Avoid spreading the next report across an idle gap. The first report and
    // duplicate timestamps have no usable interval and remain at arrival time.
    const double maxInterval = timeWeighted ? (std::min)(50.0, 3.0 * MedianInterval(events, frequency)) : 0.0;
    auto add = [&](int64_t index, const MouseEvent& event, double fraction) {
        if (fraction <= 0) return;
        if (bins.empty() || bins.back().index != index) bins.push_back({index});
        bins.back().x += event.deltaX * fraction;
        bins.back().y += event.deltaY * fraction;
    };
    for (size_t i = 0; i < events.size(); ++i) {
        const auto& event = events[i];
        const double end = (event.timestamp - startTimestamp) * 1000.0 / frequency;
        // Keep bin indices within exact integer precision for boundary arithmetic.
        if (!std::isfinite(end) || end / binMs >= 4503599627370496.0) return {};
        const double begin = i ? (events[i - 1].timestamp - startTimestamp) * 1000.0 / frequency : end;
        const double duration = end - begin;
        if (!timeWeighted || duration <= 0 || duration > maxInterval) {
            add(static_cast<int64_t>(std::floor(end / binMs)), event, 1.0);
            continue;
        }
        // Integrate a constant rate over the overlap with each destination bin.
        // Integer bin indices avoid a floating-point boundary loop that can stall.
        const auto first = static_cast<int64_t>(std::floor(begin / binMs));
        const auto last = static_cast<int64_t>(std::ceil(end / binMs)) - 1;
        for (int64_t index = first; index <= last; ++index) {
            const double overlap = (std::min)(end, (index + 1) * binMs) -
                                   (std::max)(begin, index * binMs);
            add(index, event, overlap / duration);
        }
    }
    return bins;
}

std::vector<MovementBin> Analyzer::BinArrival(const std::vector<MouseEvent>& events,
    int64_t startTimestamp, double frequency, double binMs) {
    std::vector<MovementBin> bins;
    if (events.empty() || startTimestamp < 0 || !std::isfinite(frequency) || frequency <= 0 ||
        !std::isfinite(binMs) || binMs < 0.01) return bins;
    int64_t previous = startTimestamp;
    for (const auto& event : events) {
        if (event.timestamp < previous) return bins;
        previous = event.timestamp;
    }
    // Lower indices never decrease, so a target is one of the last two bins.
    auto add = [&](int64_t index, const MouseEvent& event, double fraction) {
        if (fraction <= 0) return;
        MovementBin* target = nullptr;
        for (size_t back = 1; back <= 2 && back <= bins.size(); ++back)
            if (bins[bins.size() - back].index == index) target = &bins[bins.size() - back];
        if (!target) {
            if (!bins.empty() && bins.back().index > index) return;
            bins.push_back({index}); target = &bins.back();
        }
        target->x += event.deltaX * fraction;
        target->y += event.deltaY * fraction;
    };
    for (const auto& event : events) {
        const double time = (event.timestamp - startTimestamp) * 1000.0 / frequency;
        if (!std::isfinite(time) || time / binMs >= 4503599627370496.0) return {};
        // Bin i is centered at (i + 0.5) * binMs. Floor binning alone would move
        // every report to its bin center, a bias of up to half a bin.
        const double position = time / binMs - 0.5;
        const auto lower = static_cast<int64_t>(std::floor(position));
        const double upper = position - lower;
        add(lower, event, 1.0 - upper);
        add(lower + 1, event, upper);
    }
    return bins;
}

namespace {
// Cubic B-spline of unit area, supported on [-2, 2]. The same symmetric
// kernel is used for both mice. Its integral gives the weight of an entire
// report interval without assigning it to one side of a bin boundary.
double MotionWeight(double u) {
    const double x = std::abs(u);
    if (x >= 2) return 0;
    if (x < 1) return 2.0/3 - x*x*(1 - x/2);
    const double t = 2 - x;
    return t*t*t/6;
}

double MotionIntegral(double u) {
    const double x = std::abs(u);
    const double t = (std::max)(0.0, 2 - x);
    const double tail = x < 1 ? 0.5 - x*(2.0/3 - x*x*(1.0/3 - x/8)) : t*t*t*t/24;
    return u < 0 ? tail : 1 - tail;
}
}

std::vector<MovementBin> Analyzer::SmoothMotion(const std::vector<MouseEvent>& events,
        double frequency, double stepMs, LatencyBinning mode) {
    if (events.empty() || events.front().timestamp < 0 || !std::isfinite(frequency) || frequency <= 0 ||
        !std::isfinite(stepMs) || stepMs < 0.1) return {};
    for (size_t i = 1; i < events.size(); ++i)
        if (events[i].timestamp < events[i - 1].timestamp) return {};
    const double maxInterval = mode == LatencyBinning::TimeWeighted ?
        (std::min)(50.0, 3 * MedianInterval(events, frequency)) : 0;
    constexpr double width = MotionRadiusMs / 2;
    std::vector<MovementBin> curve;
    curve.reserve(events.size());
    // Keep only the support around reports. Even an hours-long idle period
    // needs just the two shoulders, never a dense array of empty samples.
    double previous = 0;
    for (const auto& event : events) {
        const double end = (event.timestamp - events.front().timestamp) * 1000.0 / frequency;
        if (!std::isfinite(end) || end / stepMs >= 4503599627370496.0) return {};
        const double duration = end - previous;
        // For effectively simultaneous events use the impulse limit instead
        // of subtracting nearly equal integral values.
        const bool integrate = duration > 1e-7 && duration <= maxInterval;
        const double begin = integrate ? previous : end;
        const auto first = static_cast<int64_t>(std::floor((begin - MotionRadiusMs) / stepMs));
        const auto last = static_cast<int64_t>(std::ceil((end + MotionRadiusMs) / stepMs));
        // Consecutive supports overlap in a contiguous suffix. Their left
        // and right bounds are monotone, including duplicates and gaps.
        const auto next = curve.empty() ? first : (std::max)(first, curve.back().index + 1);
        for (auto k = next; k <= last; ++k) curve.push_back({k});
        auto point = curve.end() - (last - first + 1);
        for (auto k = first; k <= last; ++k, ++point) {
            const double t = k * stepMs;
            const double weight = integrate ?
                (MotionIntegral((t - begin) / width) - MotionIntegral((t - end) / width)) / duration :
                MotionWeight((t - end) / width) / width;
            point->x += weight * event.deltaX;
            point->y += weight * event.deltaY;
        }
        previous = end;
    }
    return curve;
}

OrientationFit Analyzer::FitOrientation(const RecordingSession& session) {
    OrientationFit result;
    result.message = "Not enough movement of both mice to measure their angle.";
    if (!std::isfinite(session.qpcFrequency) || session.qpcFrequency <= 0 ||
        session.eventsA.empty() || session.eventsB.empty()) return result;
    // Windows of a few reports of the slower mouse. A latency difference of a
    // few milliseconds lowers the agreement slightly but leaves the angle intact.
    const double binMs = (std::max)(2.0, std::round((std::max)(
        MedianInterval(session.eventsA, session.qpcFrequency), MedianInterval(session.eventsB, session.qpcFrequency))));
    if (binMs > 50.0) return result;
    const double windowMs = (std::max)(8.0, 4 * binMs);
    struct Delta { double x = 0, y = 0; };
    const auto origin = (std::min)(session.eventsA.front().timestamp, session.eventsB.front().timestamp);
    auto windows = [&](const std::vector<MouseEvent>& events) {
        std::map<int64_t, Delta> out;
        for (const auto& bin : BinMovement(events, origin, session.qpcFrequency, binMs, true)) {
            auto& d = out[static_cast<int64_t>(std::floor(bin.index * binMs / windowMs))];
            d.x += bin.x; d.y += bin.y;
        }
        return out;
    };
    const auto a = windows(session.eventsA), b = windows(session.eventsB);
    if (a.empty() || b.empty()) return result;
    // Complex least squares: A ~ s * exp(i * angle) * B, with z = x + i y.
    double re = 0, im = 0, energyA = 0, energyB = 0;
    for (const auto& [index, da] : a) {
        energyA += da.x * da.x + da.y * da.y;
        const auto it = b.find(index);
        if (it == b.end()) continue;
        const auto& db = it->second;
        re += db.x * da.x + db.y * da.y;
        im += db.x * da.y - db.y * da.x;
        if (da.x || da.y) ++result.windows;
    }
    for (const auto& [index, db] : b) energyB += db.x * db.x + db.y * db.y;
    const double magnitude = std::hypot(re, im);
    if (energyA <= 0 || energyB <= 0 || magnitude <= 0) return result;
    result.angleDeg = std::atan2(im, re) * 180.0 / 3.14159265358979323846;
    result.scale = magnitude / energyB;
    result.coherence = magnitude / std::sqrt(energyA * energyB);
    if (result.windows < 50) return result;
    if (result.coherence < 0.8) {
        result.message = "The two mice did not move together closely enough to measure their angle.";
        return result;
    }
    result.valid = true;
    result.message.clear();
    return result;
}

ScaleFit Analyzer::FitScaleB(const RecordingSession& session) {
    ScaleFit result;
    result.message = "Not enough matching movement. Record both mice moving together for longer.";
    if (!std::isfinite(session.qpcFrequency) || session.qpcFrequency <= 0 ||
        session.eventsA.empty() || session.eventsB.empty()) return result;
    // At least one typical report from the slower mouse per bin. Round to a
    // whole millisecond so small timestamp jitter does not shift every bin.
    result.binMs = (std::max)(2.0, std::round((std::max)(
        MedianInterval(session.eventsA, session.qpcFrequency), MedianInterval(session.eventsB, session.qpcFrequency))));
    if (result.binMs > 50.0) return result;
    const int windowBins = (std::max)(8, static_cast<int>(std::ceil(50.0 / result.binMs)));
    result.windowMs = windowBins * result.binMs;
    const int maxLagBins = static_cast<int>(10.0 / result.binMs);
    // Sparse common bins keep memory proportional to movement, not idle time.
    struct Delta { double x = 0, y = 0; };
    using Bins = std::map<int64_t, Delta>;
    const auto origin = (std::min)(session.eventsA.front().timestamp, session.eventsB.front().timestamp);
    auto binEvents = [&](const std::vector<MouseEvent>& events) {
        Bins bins;
        for (const auto& bin : BinMovement(events, origin, session.qpcFrequency, result.binMs, true)) {
            bins[bin.index] = {bin.x, bin.y};
        }
        return bins;
    };
    const auto a = binEvents(session.eventsA), b = binEvents(session.eventsB);
    auto at = [](const Bins& bins, int64_t index) {
        const auto it = bins.find(index);
        return it == bins.end() ? Delta{} : it->second;
    };
    std::vector<double> slopes;
    int64_t lastWindow = -1;
    for (const auto& [index, delta] : a) {
        const int64_t window = index / windowBins;
        if (window == lastWindow) continue;
        lastWindow = window;
        ++result.testedWindows;
        const int64_t first = window * windowBins;
        double bestError = 0.04, bestScale = 0;
        // Allow up to 10 ms of delay for matching only; plots retain original time.
        for (int lag = -maxLagBins; lag <= maxLagBins; ++lag) {
            double aa = 0, bb = 0, ab = 0, sumA = 0, sumB = 0;
            int active = 0, sameDirection = 0;
            for (int j = 0; j < windowBins; ++j) {
                const auto va = at(a, first + j), vb = at(b, first + j + lag);
                const double a2 = va.x * va.x + va.y * va.y;
                const double b2 = vb.x * vb.x + vb.y * vb.y;
                const double dot = va.x * vb.x + va.y * vb.y;
                const double magnitudeA = std::sqrt(a2), magnitudeB = std::sqrt(b2);
                aa += a2; bb += b2; ab += magnitudeA * magnitudeB;
                sumA += magnitudeA; sumB += magnitudeB;
                if (a2 >= 4 && b2 >= 4) {
                    ++active;
                    if (dot > 0.9 * std::sqrt(a2 * b2)) ++sameDirection;
                }
            }
            if (active < windowBins * 0.6 || sameDirection < active * 0.9 || aa <= 0 || bb <= 0) continue;
            // Direction is a match gate, not an amplitude measurement. Fitting
            // vector projections would shrink the scale when mouse axes differ.
            // Match the magnitude shape that the user sees in the plot.
            const double varA = aa - sumA * sumA / windowBins;
            const double varB = bb - sumB * sumB / windowBins;
            if (varA < aa * 0.02 || varB < bb * 0.02) continue;
            const double correlation = (ab - sumA * sumB / windowBins) / std::sqrt(varA * varB);
            if (correlation < 0.9) continue;
            // Matched path-length ratio treats both measured streams equally.
            // The median across sections below limits the effect of outliers.
            const double scale = sumA / sumB;
            const double error = (std::max)(0.0, (aa - 2 * scale * ab + scale * scale * bb) / aa);
            if (scale >= 0.01 && scale <= 100 && error < bestError) {
                bestError = error;
                bestScale = scale;
            }
        }
        if (bestScale > 0) slopes.push_back(std::log(bestScale));
    }
    if (slopes.size() < 3) return result;
    std::sort(slopes.begin(), slopes.end());
    // Use the largest group of ratios within 15%. A collision cannot dominate
    // the fit through its amplitude. Equally plausible groups cause refusal.
    size_t bestBegin = 0, bestEnd = 0, left = 0;
    for (size_t right = 0; right < slopes.size(); ++right) {
        while (slopes[right] - slopes[left] > std::log(1.15)) ++left;
        if (right + 1 - left > bestEnd - bestBegin) {
            bestBegin = left;
            bestEnd = right + 1;
        }
    }
    result.matchedWindows = bestEnd - bestBegin;
    if (result.matchedWindows < 3 || result.matchedWindows * 3 < slopes.size() * 2) {
        result.message = "Matching sections give conflicting scales. Use a recording with more shared movement.";
        return result;
    }
    const size_t middle = bestBegin + result.matchedWindows / 2;
    result.scale = std::exp(result.matchedWindows % 2 ? slopes[middle] :
        (slopes[middle - 1] + slopes[middle]) * 0.5);
    result.valid = true;
    result.message = "Scale fitted from matching movement with common time bins.";
    return result;
}

EventTiming Analyzer::BuildEventTiming(const std::vector<MouseEvent>& events,
    int64_t startTimestamp, double frequency, double endMs, double windowMs, double longGapMs) {
    EventTiming result;
    if (!std::isfinite(frequency) || frequency <= 0 || !std::isfinite(endMs) ||
        endMs <= 0 || !std::isfinite(windowMs) || windowMs <= 0 ||
        !std::isfinite(longGapMs) || longGapMs <= 0) return result;
    const double missing = std::numeric_limits<double>::quiet_NaN();
    std::vector<double> positive;
    positive.reserve(events.size());
    result.timesMs.reserve(events.size());
    result.intervalsMs.reserve(events.size());
    result.instantHz.reserve(events.size());
    result.meanIntervalsMs.reserve(events.size());
    result.shortIntervalsMs.reserve(events.size());
    for (size_t i = 1; i < events.size(); ++i) {
        const double interval = (events[i].timestamp - events[i - 1].timestamp) * 1000.0 / frequency;
        result.timesMs.push_back((events[i].timestamp - startTimestamp) * 1000.0 / frequency);
        result.intervalsMs.push_back(interval >= 0 ? interval : missing);
        result.shortIntervalsMs.push_back(interval >= 0 && interval <= longGapMs ? interval : missing);
        if (interval > longGapMs) ++result.longGapCount;
        result.instantHz.push_back(interval > 0 ? 1000.0 / interval : missing);
        if (interval > 0) positive.push_back(interval);
        else ++result.nonPositiveIntervals;
    }
    size_t meanStart = 0, meanCount = 0;
    double meanSum = 0;
    for (size_t i = 0; i < result.timesMs.size(); ++i) {
        const double interval = result.intervalsMs[i];
        if (!std::isfinite(interval) || interval <= 0 || interval > longGapMs) {
            // Keep long gaps out of the moving mean. Reset the averaging window
            // and break the plotted line so it cannot bridge a stop/restart.
            meanStart = i + 1;
            meanCount = 0;
            meanSum = 0;
            result.meanIntervalsMs.push_back(missing);
            continue;
        }
        meanSum += interval;
        ++meanCount;
        while (meanStart < i && result.timesMs[meanStart] <= result.timesMs[i] - windowMs) {
            if (result.intervalsMs[meanStart] > 0) { meanSum -= result.intervalsMs[meanStart]; --meanCount; }
            ++meanStart;
        }
        result.meanIntervalsMs.push_back(meanCount ? meanSum / meanCount : missing);
    }
    if (!positive.empty()) {
        const size_t n = positive.size();
        result.maxMs = *std::max_element(positive.begin(), positive.end());
        auto middle = positive.begin() + n / 2;
        std::nth_element(positive.begin(), middle, positive.end());
        result.medianMs = n % 2 ? *middle : (*std::max_element(positive.begin(), middle) + *middle) * 0.5;
        auto percentile = positive.begin() + static_cast<size_t>(std::ceil(n * 0.95)) - 1;
        std::nth_element(positive.begin(), percentile, positive.end());
        result.p95Ms = *percentile;
    }
    // Fixed elapsed-time windows include idle sections as zero Hz. Two cursors
    // count (t-window, t], including events with identical timestamps.
    if (!std::is_sorted(events.begin(), events.end(), [](const MouseEvent& x, const MouseEvent& y) {
        return x.timestamp < y.timestamp;
    })) return result;
    const double step = (std::max)(windowMs / 4.0, endMs / 200000.0);
    size_t left = 0, right = 0;
    auto time = [&](size_t i) { return (events[i].timestamp - startTimestamp) * 1000.0 / frequency; };
    for (double t = (std::min)(windowMs, endMs); ; t = (std::min)(t + step, endMs)) {
        while (right < events.size() && time(right) <= t) ++right;
        while (left < right && time(left) <= t - windowMs) ++left;
        result.rateTimesMs.push_back(t);
        result.ratesHz.push_back((right - left) * 1000.0 / (std::min)(t, windowMs));
        if (t >= endMs) break;
    }
    return result;
}

double Analyzer::EventRateInRange(const std::vector<MouseEvent>& events, int64_t startTimestamp,
    double frequency, double beginMs, double endMs) {
    if (!std::isfinite(frequency) || frequency<=0 || !std::isfinite(beginMs) ||
        !std::isfinite(endMs) || endMs<=beginMs) return 0;
    auto upper=[&](double ms) {
        return std::upper_bound(events.begin(),events.end(),ms,[&](double time,const MouseEvent& e) {
            return time<(e.timestamp-startTimestamp)*1000.0/frequency;
        });
    };
    return (upper(endMs)-upper(beginMs))*1000.0/(endMs-beginMs);
}

Analyzer::Analyzer() {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    qpcFrequency_ = freq.QuadPart;
}

double Analyzer::TicksToMicroseconds(int64_t ticks) const {
    return (static_cast<double>(ticks) * 1000000.0) / static_cast<double>(qpcFrequency_);
}

double Analyzer::TicksToMilliseconds(int64_t ticks) const {
    return (static_cast<double>(ticks) * 1000.0) / static_cast<double>(qpcFrequency_);
}

double Analyzer::CalculateVelocity(int32_t dx, int32_t dy) {
    return std::hypot(static_cast<double>(dx), static_cast<double>(dy));
}

std::vector<VelocityPoint> Analyzer::BuildVelocityProfile(
    const std::vector<MouseEvent>& events,
    int64_t startTimestamp) {

    std::vector<VelocityPoint> profile;
    profile.reserve(events.size());

    double prevVelocity = 0.0;

    for (const auto& event : events) {
        VelocityPoint point;
        point.timeMs = TicksToMilliseconds(event.timestamp - startTimestamp);
        point.velocity = CalculateVelocity(event.deltaX, event.deltaY);
        point.acceleration = point.velocity - prevVelocity;
        prevVelocity = point.velocity;
        profile.push_back(point);
    }

    return profile;
}

std::vector<VelocityPoint> Analyzer::SmoothVelocityProfile(const std::vector<VelocityPoint>& profile) {
    if (profile.size() < static_cast<size_t>(movingAverageWindow_)) {
        return profile;
    }

    std::vector<VelocityPoint> smoothed;
    smoothed.reserve(profile.size());

    int halfWindow = movingAverageWindow_ / 2;

    for (size_t i = 0; i < profile.size(); ++i) {
        VelocityPoint point = profile[i];

        // Calculate moving average for velocity
        double sum = 0.0;
        int count = 0;

        for (int j = -halfWindow; j <= halfWindow; ++j) {
            int idx = static_cast<int>(i) + j;
            if (idx >= 0 && idx < static_cast<int>(profile.size())) {
                sum += profile[idx].velocity;
                ++count;
            }
        }

        if (count > 0) {
            point.velocity = sum / count;
        }

        smoothed.push_back(point);
    }

    // Recalculate acceleration after smoothing
    for (size_t i = 1; i < smoothed.size(); ++i) {
        smoothed[i].acceleration = smoothed[i].velocity - smoothed[i - 1].velocity;
    }

    return smoothed;
}

int Analyzer::FindImpactPoint(const std::vector<VelocityPoint>& profile) {
    if (profile.size() < 3) {
        return -1;
    }

    int bestIndex = -1;
    double maxDeceleration = 0.0;

    // Look for peak negative acceleration (deceleration = impact)
    for (size_t i = 1; i < profile.size(); ++i) {
        // Impact is characterized by sudden deceleration (negative acceleration)
        double deceleration = -profile[i].acceleration;

        if (deceleration > accelerationThreshold_ && deceleration > maxDeceleration) {
            maxDeceleration = deceleration;
            bestIndex = static_cast<int>(i);
        }
    }

    return bestIndex;
}

int Analyzer::FindCorrelatedImpact(
    const std::vector<VelocityPoint>& profile,
    double targetTimeMs,
    double windowMs) {

    if (profile.empty()) {
        return -1;
    }

    int bestIndex = -1;
    double maxDeceleration = 0.0;

    for (size_t i = 1; i < profile.size(); ++i) {
        double timeDiff = std::abs(profile[i].timeMs - targetTimeMs);

        if (timeDiff <= windowMs) {
            double deceleration = -profile[i].acceleration;

            // Find strongest deceleration within window
            if (deceleration > accelerationThreshold_ * 0.5 && deceleration > maxDeceleration) {
                maxDeceleration = deceleration;
                bestIndex = static_cast<int>(i);
            }
        }
    }

    return bestIndex;
}

AnalysisResult Analyzer::Analyze(const RecordingSession& session) {
    AnalysisResult result;
    result.valid = false;

    if (session.eventsA.empty() || session.eventsB.empty()) {
        result.errorMessage = "Insufficient data: one or both mice have no recorded events";
        return result;
    }

    // Update QPC frequency from session
    if (session.qpcFrequency > 0) {
        qpcFrequency_ = static_cast<int64_t>(session.qpcFrequency);
    }

    // Build velocity profiles
    result.mouseAData = BuildVelocityProfile(session.eventsA, session.startTimestamp);
    result.mouseBData = BuildVelocityProfile(session.eventsB, session.startTimestamp);

    // Apply smoothing
    auto smoothedA = SmoothVelocityProfile(result.mouseAData);
    auto smoothedB = SmoothVelocityProfile(result.mouseBData);

    // Find impact point in Mouse A (reference)
    int impactIndexA = FindImpactPoint(smoothedA);

    if (impactIndexA < 0) {
        result.errorMessage = "No impact detected in reference mouse (Mouse A). Try a stronger collision.";
        return result;
    }

    double impactTimeA = smoothedA[impactIndexA].timeMs;

    // Find correlated impact in Mouse B
    int impactIndexB = FindCorrelatedImpact(smoothedB, impactTimeA, correlationWindowMs_);

    if (impactIndexB < 0) {
        result.errorMessage = "No correlated impact found in test mouse (Mouse B). Ensure both mice collide simultaneously.";
        return result;
    }

    double impactTimeB = smoothedB[impactIndexB].timeMs;

    // Calculate latency difference in microseconds
    result.latencyDiffMicroseconds = (impactTimeB - impactTimeA) * 1000.0;

    // Store original timestamps (approximate - based on profile index)
    if (impactIndexA < static_cast<int>(session.eventsA.size())) {
        result.impactTimestampA = session.eventsA[impactIndexA].timestamp;
    }
    if (impactIndexB < static_cast<int>(session.eventsB.size())) {
        result.impactTimestampB = session.eventsB[impactIndexB].timestamp;
    }

    result.valid = true;
    return result;
}

} // namespace RLA
