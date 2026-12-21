#include "DeviceManager.h"

#include <climits>
#include <cstdlib>
#include <utility>

namespace RLA {

DeviceManager::DeviceManager() {
    EnumerateDevices();
}

namespace {
std::wstring DeviceName(const std::wstring& path) {
    if (path.empty()) return L"Unknown Device";
    const auto vid = path.find(L"VID_");
    const auto pid = path.find(L"PID_");
    if (vid == std::wstring::npos || pid == std::wstring::npos || vid + 8 > path.size() || pid + 8 > path.size())
        return L"Mouse Device";
    return L"Mouse [VID:" + path.substr(vid + 4, 4) + L" PID:" + path.substr(pid + 4, 4) + L"]";
}
} // namespace

void DeviceManager::EnumerateDevices() {
    UINT capacity = 0;
    if (GetRawInputDeviceList(nullptr, &capacity, sizeof(RAWINPUTDEVICELIST)) == UINT_MAX) return;

    // Hardware can change between the size query and the read. The return value
    // is the actual count on success, and capacity is updated on buffer growth.
    std::vector<RAWINPUTDEVICELIST> list;
    for (int attempt = 0; capacity && attempt < 3; ++attempt) {
        list.resize(capacity);
        const UINT count = GetRawInputDeviceList(list.data(), &capacity, sizeof(RAWINPUTDEVICELIST));
        if (count != UINT_MAX) {
            list.resize(count);
            break;
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || attempt == 2) return;
    }
    devices_.clear();
    for (const auto& device : list) {
        if (device.dwType != RIM_TYPEMOUSE || !device.hDevice) continue;
        auto path = GetDevicePath(device.hDevice);
        devices_.push_back({device.hDevice, DeviceName(path), std::move(path),
                            device.hDevice == mouseA_ || device.hDevice == mouseB_});
    }
}

std::wstring DeviceManager::GetDevicePath(HANDLE hDevice) {
    UINT size = 0;
    GetRawInputDeviceInfoW(hDevice, RIDI_DEVICENAME, nullptr, &size);

    if (size == 0) return L"";

    std::wstring path(size, L'\0');
    if (GetRawInputDeviceInfoW(hDevice, RIDI_DEVICENAME, path.data(), &size) == static_cast<UINT>(-1)) {
        return L"";
    }

    if (const auto end = path.find(L'\0'); end != path.npos) path.resize(end);
    return path;
}

void DeviceManager::StartAssigningMouseA() {
    assigningMouseA_ = true;
    assigningMouseB_ = false;
    movementAccumulator_.clear();
}

void DeviceManager::StartAssigningMouseB() {
    assigningMouseA_ = false;
    assigningMouseB_ = true;
    movementAccumulator_.clear();
}

void DeviceManager::CancelAssignment() {
    assigningMouseA_ = false;
    assigningMouseB_ = false;
    movementAccumulator_.clear();
}

bool DeviceManager::ProcessEvent(const MouseEvent& event) {
    if (!IsAssigning() || !event.deviceHandle) {
        return false;
    }

    // Skip if this device is already assigned to the other slot
    if (assigningMouseA_ && event.deviceHandle == mouseB_) {
        return false;
    }
    if (assigningMouseB_ && event.deviceHandle == mouseA_) {
        return false;
    }

    // Accumulate movement
    int64_t movement = std::abs(static_cast<int64_t>(event.deltaX)) +
                       std::abs(static_cast<int64_t>(event.deltaY));
    auto& accumulated = movementAccumulator_[event.deviceHandle];
    accumulated += movement;
    if (accumulated >= assignmentThreshold_) {
        if (assigningMouseA_) {
            mouseA_ = event.deviceHandle;
            assigningMouseA_ = false;
        } else if (assigningMouseB_) {
            mouseB_ = event.deviceHandle;
            assigningMouseB_ = false;
        }

        movementAccumulator_.clear();
        EnumerateDevices(); // Refresh assigned status
        return true;
    }

    return false;
}

const MouseDevice* DeviceManager::GetMouseADevice() const {
    if (!mouseA_) return nullptr;

    for (const auto& device : devices_) {
        if (device.handle == mouseA_) {
            return &device;
        }
    }
    return nullptr;
}

const MouseDevice* DeviceManager::GetMouseBDevice() const {
    if (!mouseB_) return nullptr;

    for (const auto& device : devices_) {
        if (device.handle == mouseB_) {
            return &device;
        }
    }
    return nullptr;
}

void DeviceManager::ResetAssignments() {
    mouseA_ = nullptr;
    mouseB_ = nullptr;
    assigningMouseA_ = false;
    assigningMouseB_ = false;
    movementAccumulator_.clear();
    EnumerateDevices();
}

} // namespace RLA
