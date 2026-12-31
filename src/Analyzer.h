#pragma once

#include "Types.h"

#include <vector>

namespace RLA {

struct MovementBin {
    int64_t index = 0;
    double x = 0.0, y = 0.0;
};

struct ScaleFit {
    bool valid = false;
    double scale = 1.0;
    double binMs = 2.0;
    double windowMs = 50.0;
    size_t matchedWindows = 0;
    size_t testedWindows = 0;
    std::string message;
};

struct EventTiming {
    std::vector<double> timesMs, intervalsMs, instantHz;
    std::vector<double> meanIntervalsMs;
    std::vector<double> shortIntervalsMs;
    size_t longGapCount = 0;
    std::vector<double> rateTimesMs, ratesHz;
    size_t nonPositiveIntervals = 0;
    double medianMs = 0.0, p95Ms = 0.0, maxMs = 0.0;
};

// Relative rotation of the two sensors, from the 2D motion of both mice.
// angleDeg rotates B's counts onto A's axes (x right, y down, as reported).
// A change of placement between sessions changes this angle and can shift a
// latency result by up to about 1 ms; see MouseLibrary::Placements.
struct OrientationFit {
    bool valid = false;
    double angleDeg = 0, scale = 1, coherence = 0; // coherence: 0 to 1 agreement after rotation.
    size_t windows = 0;
    std::string message;
};

enum class LatencyFeature { Minimum, Falling, Rising, Maximum };
struct LatencyMatch {
    double timeA = 0, timeB = 0, differenceMs = 0, quality = 0;
    LatencyFeature feature = LatencyFeature::Minimum;
};
// TimeWeighted spreads each report over the interval since the previous one and
// measures pipeline delay. Arrival keeps counts at arrival time and also
// includes the sampling age of the report interval (about half an interval).
enum class LatencyBinning { TimeWeighted, Arrival };
struct LatencyFit {
    bool valid = false;
    LatencyBinning binning = LatencyBinning::TimeWeighted;
    double differenceMs = 0, spreadMs = 0, binMs = 0;
    size_t candidatePairs = 0, matchedCycles = 0;
    std::vector<LatencyMatch> matches;
    std::string message;
};

class Analyzer {
public:
    Analyzer();
    ~Analyzer() = default;

    // Set QPC frequency for timestamp conversion
    void SetQPCFrequency(int64_t frequency) { qpcFrequency_ = frequency; }

    // Analyze recorded data and detect bump/collision
    AnalysisResult Analyze(const RecordingSession& session);

    // Fits B to A from shared movement only. Does not change event timestamps.
    static ScaleFit FitScaleB(const RecordingSession& session);
    static OrientationFit FitOrientation(const RecordingSession& session);
    // Positive B-A means B appears later. Modes: 0 minima, 1 slopes, 2 both (legacy), 3 maxima, 4 all.
    // The timing model changes only how each report contributes to the curve.
    static LatencyFit FitLatency(const RecordingSession& session, int featureMode = 4,
        LatencyBinning binning = LatencyBinning::TimeWeighted);
    // Sparse bins preserve signed counts. Weighted bins estimate uniform motion
    // between nearby reports; first reports and reports after long gaps stay local.
    static std::vector<MovementBin> BinMovement(const std::vector<MouseEvent>& events,
        int64_t startTimestamp, double frequency, double binMs, bool timeWeighted);
    // Keeps each report's centroid at its arrival time, independent of the bin
    // grid, by splitting it linearly between the two nearest bin centers.
    static std::vector<MovementBin> BinArrival(const std::vector<MouseEvent>& events,
        int64_t startTimestamp, double frequency, double binMs);
    // Centered velocity in counts/ms. Index zero is the first report of this
    // mouse. The caller adds that report's actual time on the shared clock.
    static constexpr double MotionRadiusMs = 8.0;
    static std::vector<MovementBin> SmoothMotion(const std::vector<MouseEvent>& events,
        double frequency, double stepMs, LatencyBinning mode);
    static EventTiming BuildEventTiming(const std::vector<MouseEvent>& events,
        int64_t startTimestamp, double frequency, double endMs, double windowMs, double longGapMs = 20.0);
    // Events must be sorted by timestamp. Counts movement reports in (beginMs,endMs].
    static double EventRateInRange(const std::vector<MouseEvent>& events, int64_t startTimestamp,
        double frequency, double beginMs, double endMs);

    // Configuration
    void SetAccelerationThreshold(double threshold) { accelerationThreshold_ = threshold; }
    double GetAccelerationThreshold() const { return accelerationThreshold_; }

    void SetCorrelationWindow(double windowMs) { correlationWindowMs_ = windowMs; }
    double GetCorrelationWindow() const { return correlationWindowMs_; }

    void SetMovingAverageWindow(int window) { movingAverageWindow_ = window; }
    int GetMovingAverageWindow() const { return movingAverageWindow_; }

private:
    // Convert QPC ticks to microseconds
    double TicksToMicroseconds(int64_t ticks) const;

    // Convert QPC ticks to milliseconds
    double TicksToMilliseconds(int64_t ticks) const;

    // Calculate velocity from delta values
    static double CalculateVelocity(int32_t dx, int32_t dy);

    // Build velocity profile from events
    std::vector<VelocityPoint> BuildVelocityProfile(
        const std::vector<MouseEvent>& events,
        int64_t startTimestamp);

    // Apply moving average smoothing
    std::vector<VelocityPoint> SmoothVelocityProfile(const std::vector<VelocityPoint>& profile);

    // Find peak deceleration (impact point)
    // Returns index of peak, or -1 if not found
    int FindImpactPoint(const std::vector<VelocityPoint>& profile);

    // Find corresponding impact in other mouse within correlation window
    int FindCorrelatedImpact(
        const std::vector<VelocityPoint>& profile,
        double targetTimeMs,
        double windowMs);

    int64_t qpcFrequency_ = 10000000; // Default 10MHz
    double accelerationThreshold_ = 500.0; // Minimum deceleration for impact detection
    double correlationWindowMs_ = 50.0; // Window to search for correlated impact
    int movingAverageWindow_ = 5; // Window size for smoothing
};

} // namespace RLA
