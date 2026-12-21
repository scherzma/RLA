#include "DataStore.h"
#include "Text.h"

#include <nlohmann/json.hpp>
#include <fstream>
#include <iomanip>
#include <chrono>
#include <ctime>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace RLA {

using json = nlohmann::json;

// JSON numeric conversions do not check the target integer range.
template<typename T>
static T ReadInteger(const json& value) {
    if (value.is_number_unsigned()) {
        if (value.get<uint64_t>() <= static_cast<uint64_t>((std::numeric_limits<T>::max)())) {
            return value.get<T>();
        }
    } else if (value.is_number_integer()) {
        const auto number = value.get<int64_t>();
        if constexpr (std::is_unsigned_v<T>) {
            if (number >= 0 && static_cast<uint64_t>(number) <= (std::numeric_limits<T>::max)())
                return static_cast<T>(number);
        } else if (number >= (std::numeric_limits<T>::min)() && number <= (std::numeric_limits<T>::max)()) {
            return static_cast<T>(number);
        }
    }
    throw std::runtime_error("Expected an integer within the supported range");
}

static void ValidateSession(const RecordingSession& session) {
    if (session.captureTestMode<0 || session.captureTestMode>3) throw std::runtime_error("Invalid capture test mode");
    if (!std::isfinite(session.qpcFrequency) || session.qpcFrequency < 1.0 ||
        session.qpcFrequency >= std::ldexp(1.0, 63) ||
        std::floor(session.qpcFrequency) != session.qpcFrequency) {
        throw std::runtime_error("Invalid QPC frequency");
    }
    if (session.startTimestamp < 0 || session.endTimestamp < session.startTimestamp) {
        throw std::runtime_error("Invalid recording time range");
    }
    for (const auto* profile : {&session.mouseA, &session.mouseB}) {
        const auto& mouse = *profile;
        if (mouse.pollingHz<0 || mouse.pollingHz>32000 || mouse.mouseId.size()>128 || mouse.setupId.size()>128 ||
            mouse.name.size()>160 || mouse.label.size()>160 || mouse.devicePath.size()>32768 ||
            (!mouse.setupId.empty() && (mouse.mouseId.empty() || mouse.name.empty() ||
                (mouse.connection!="Wired" && mouse.connection!="Wireless" && mouse.connection!="Bluetooth" && mouse.connection!="Other"))))
            throw std::runtime_error("Invalid saved mouse profile");
    }
    if (session.environment.available) {
        const auto& e = session.environment;
        if (!(e.cpuLoadPercent == -1 || (e.cpuLoadPercent >= 0 && e.cpuLoadPercent <= 100)) ||
            !(e.timerResolutionMs == -1 || (e.timerResolutionMs > 0 && e.timerResolutionMs <= 1e6)) ||
            e.usbHubsA < -1 || e.usbHubsA > 32 || e.usbHubsB < -1 || e.usbHubsB > 32 ||
            e.knownPrograms.size() > 64)
            throw std::runtime_error("Invalid environment metadata");
        for (const auto* value : {&e.windowsVersion, &e.powerPlan, &e.usbControllerA, &e.usbControllerB,
                                  &e.usbControllerIdA, &e.usbControllerIdB})
            if (value->size() > 512) throw std::runtime_error("Invalid environment metadata");
        for (const auto& name : e.knownPrograms)
            if (name.size() > 512) throw std::runtime_error("Invalid environment metadata");
    }
    for (const auto* events : { &session.eventsA, &session.eventsB }) {
        int64_t previous = session.startTimestamp;
        for (const auto& event : *events) {
            if (event.timestamp < previous || event.timestamp > session.endTimestamp) {
                throw std::runtime_error("Events must be ordered and within the recording time range");
            }
            previous = event.timestamp;
        }
    }
}

// Get current ISO 8601 timestamp
static std::string GetIsoTimestamp() {
    auto now = std::chrono::system_clock::now();
    auto time = std::chrono::system_clock::to_time_t(now);

    std::tm tm;
    gmtime_s(&tm, &time);

    std::ostringstream oss;
    oss << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

bool DataStore::SaveToJson(const std::filesystem::path& path,
                           const RecordingSession& session,
                           const AnalysisResult& result,
                           const std::wstring& mouseAName,
                           const std::wstring& mouseBName,
                           SaveMode mode) {
    lastError_.clear();
    try {
        ValidateSession(session);
        json j;

        j["version"] = 1;
        j["timestamp"] = GetIsoTimestamp();

        j["mouseA"] = {
            {"name", session.mouseA.name.empty() ? WideToUtf8(mouseAName) : session.mouseA.name},
            {"eventCount", session.eventsA.size()}
        };

        j["mouseB"] = {
            {"name", session.mouseB.name.empty() ? WideToUtf8(mouseBName) : session.mouseB.name},
            {"eventCount", session.eventsB.size()}
        };
        auto identity = [](const RecordingMouse& mouse) {
            return json{{"mouseId",mouse.mouseId},{"setupId",mouse.setupId},{"name",mouse.name},
                {"connection",mouse.connection},{"pollingHz",mouse.pollingHz},{"label",mouse.label},{"devicePath",mouse.devicePath}};
        };
        j["mouseA"]["profile"] = identity(session.mouseA);
        j["mouseB"]["profile"] = identity(session.mouseB);

        j["analysis"] = {
            {"valid", result.valid},
            {"latencyDiffMicroseconds", result.latencyDiffMicroseconds},
            {"impactTimestampA", result.impactTimestampA},
            {"impactTimestampB", result.impactTimestampB},
            {"errorMessage", result.errorMessage}
        };

        j["session"] = {
            {"startTimestamp", session.startTimestamp},
            {"endTimestamp", session.endTimestamp},
            {"qpcFrequency", session.qpcFrequency}
        };

        if (session.capture.available) {
            const auto& c = session.capture;
            j["capture"] = {{"method", "buffered"}, {"scope", "application"},
                {"timestampMode", "batch-read-qpc"}, {"packets", c.packets},
                {"groupedPackets", c.groupedPackets}, {"maxBatch", c.maxBatch},
                {"readErrors", c.readErrors}, {"droppedEvents", c.droppedEvents}, {"lastError", c.lastError},
                {"legacySuppressed", c.legacySuppressed}};
        }

        if (session.environment.available) {
            const auto& e = session.environment;
            auto usb = [](const std::string& name, const std::string& id, int hubs) {
                return json{{"controller", name}, {"controllerId", id}, {"hubs", hubs}};
            };
            j["environment"] = {{"version", 1}, {"windowsVersion", e.windowsVersion}, {"powerPlan", e.powerPlan},
                {"cpuLoadPercent", e.cpuLoadPercent}, {"timerResolutionMs", e.timerResolutionMs},
                {"knownPrograms", e.knownPrograms},
                {"usbA", usb(e.usbControllerA, e.usbControllerIdA, e.usbHubsA)},
                {"usbB", usb(e.usbControllerB, e.usbControllerIdB, e.usbHubsB)}};
        }
        if (session.captureTestMode) {
            j["captureTest"] = {{"version",1},{"mode",session.captureTestMode},
                {"cursorConfined",session.testCursorConfined},{"startDrops",session.testStartDrops},
                {"startErrors",session.testStartErrors}};
        }
        // Serialize metadata with the JSON library. Stream the integer-only event
        // arrays in bounded chunks instead of allocating a JSON object per report.
        FileOutput file(path);
        file.Print("{{\n");
        for (const auto& [key, value] : j.items())
            file.Print("  {}: {},\n", json(key).dump(), value.dump());
        auto writeEvents = [&](const char* key, const std::vector<MouseEvent>& events) {
            file.Print("  \"{}\": [", key);
            bool first = true;
            for (const auto& e : events) {
                file.Print("{}\n    {{\"dx\":{},\"dy\":{},\"t\":{}}}", first ? "" : ",", e.deltaX, e.deltaY, e.timestamp);
                first = false;
            }
            file.Print("\n  ]");
        };
        writeEvents("eventsA", session.eventsA);
        file.Print(",\n");
        writeEvents("eventsB", session.eventsB);
        file.Print("\n}}\n");
        file.Commit(mode);
        return true;
    }
    catch (const std::exception& e) {
        lastError_ = std::string("JSON save error: ") + e.what();
        return false;
    }
}

std::optional<RecordingSession> DataStore::LoadFromJson(const std::filesystem::path& path) {
    lastError_.clear();
    try {
        std::ifstream file(path);
        if (!file) {
            lastError_ = "Failed to open file for reading: " + WideToUtf8(path.native());
            return std::nullopt;
        }

        json j = json::parse(file);

        if (ReadInteger<int>(j.at("version")) != 1) {
            throw std::runtime_error("Unsupported session version");
        }
        RecordingSession session;
        const auto& metadata = j.at("session");
        session.startTimestamp = ReadInteger<int64_t>(metadata.at("startTimestamp"));
        session.endTimestamp = ReadInteger<int64_t>(metadata.at("endTimestamp"));
        session.qpcFrequency = metadata.at("qpcFrequency").get<double>();
        auto readIdentity = [](const json& source) {
            RecordingMouse mouse;
            if (!source.contains("profile")) return mouse;
            const auto& p=source.at("profile");
            mouse={p.at("mouseId"),p.at("setupId"),p.at("name"),p.at("connection"),p.at("label"),p.at("devicePath"),ReadInteger<int>(p.at("pollingHz"))};
            return mouse;
        };
        session.mouseA=readIdentity(j.at("mouseA")); session.mouseB=readIdentity(j.at("mouseB"));
        if (j.contains("capture")) {
            const auto& c = j.at("capture");
            if (c.at("method") != "buffered" || c.at("scope") != "application" ||
                c.at("timestampMode") != "batch-read-qpc") throw std::runtime_error("Unsupported capture metadata");
            session.capture = {true, ReadInteger<uint64_t>(c.at("packets")),
                ReadInteger<uint64_t>(c.at("groupedPackets")), ReadInteger<uint64_t>(c.at("maxBatch")),
                ReadInteger<uint64_t>(c.at("readErrors")), ReadInteger<uint64_t>(c.at("droppedEvents")),
                ReadInteger<uint32_t>(c.at("lastError")), c.value("legacySuppressed", false)};
        }
        if (j.contains("environment")) {
            const auto& e = j.at("environment");
            if (ReadInteger<int>(e.at("version")) != 1) throw std::runtime_error("Unsupported environment metadata");
            auto& out = session.environment;
            out.available = true;
            e.at("windowsVersion").get_to(out.windowsVersion);
            e.at("powerPlan").get_to(out.powerPlan);
            e.at("cpuLoadPercent").get_to(out.cpuLoadPercent);
            e.at("timerResolutionMs").get_to(out.timerResolutionMs);
            const auto& programs = e.at("knownPrograms");
            if (!programs.is_array() || programs.size() > 64) throw std::runtime_error("Invalid program list");
            programs.get_to(out.knownPrograms);
            auto usb = [](const json& value, std::string& name, std::string& id, int& hubs) {
                value.at("controller").get_to(name);
                value.at("controllerId").get_to(id);
                hubs = ReadInteger<int>(value.at("hubs"));
            };
            usb(e.at("usbA"), out.usbControllerA, out.usbControllerIdA, out.usbHubsA);
            usb(e.at("usbB"), out.usbControllerB, out.usbControllerIdB, out.usbHubsB);
        }
        if (j.contains("captureTest")) {
            const auto& test=j.at("captureTest");
            session.captureTestMode=ReadInteger<int>(test.at("mode"));
            if (ReadInteger<int>(test.at("version"))!=1 || session.captureTestMode<1 || session.captureTestMode>3)
                throw std::runtime_error("Unsupported capture test");
            session.testCursorConfined=test.at("cursorConfined").get<bool>();
            session.testStartDrops=ReadInteger<uint64_t>(test.at("startDrops"));
            session.testStartErrors=ReadInteger<uint64_t>(test.at("startErrors"));
        }
        auto readEvents = [](const json& source, const json& mouse, std::vector<MouseEvent>& events) {
            if (!source.is_array()) throw std::runtime_error("Expected an event array");
            if (mouse.contains("eventCount") && ReadInteger<size_t>(mouse.at("eventCount")) != source.size())
                throw std::runtime_error("Event count does not match the saved reports");
            events.reserve(source.size());
            for (const auto& e : source) {
                events.push_back({ nullptr, ReadInteger<int64_t>(e.at("t")),
                    ReadInteger<int32_t>(e.at("dx")), ReadInteger<int32_t>(e.at("dy")) });
            }
        };
        readEvents(j.at("eventsA"), j.at("mouseA"), session.eventsA);
        readEvents(j.at("eventsB"), j.at("mouseB"), session.eventsB);
        ValidateSession(session);
        return session;
    }
    catch (const std::exception& e) {
        lastError_ = std::string("JSON load error: ") + e.what();
        return std::nullopt;
    }
}

bool DataStore::ExportToCsv(const std::filesystem::path& path,
                            const RecordingSession& session) {
    lastError_.clear();
    try {
        ValidateSession(session);
        FileOutput file(path);
        file.Print("timestamp_us,mouse,deltaX,deltaY,velocity\r\n");
        const double usPerTick = 1000000.0 / session.qpcFrequency;
        auto writeEvents = [&](char mouse, const std::vector<MouseEvent>& events) {
            for (const auto& e : events) {
                const double us = (e.timestamp - session.startTimestamp) * usPerTick;
                const double magnitude = std::hypot(static_cast<double>(e.deltaX), static_cast<double>(e.deltaY));
                file.Print("{:.2f},{},{},{},{:.2f}\r\n", us, mouse, e.deltaX, e.deltaY, magnitude);
            }
        };
        writeEvents('A', session.eventsA);
        writeEvents('B', session.eventsB);
        file.Commit();
        return true;
    }
    catch (const std::exception& e) {
        lastError_ = std::string("CSV export error: ") + e.what();
        return false;
    }
}

} // namespace RLA
